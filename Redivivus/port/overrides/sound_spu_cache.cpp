// Sounds replayed from SPU2 memory, so the game's main-RAM copy of a sound can
// go once it has played (small-RAM targets with a replay store: the PS2).
//
// The client keeps each sound it plays as the whole WAV file in main RAM
// (SoundHdr's cache, 448 KiB here) so a replay needn't read the file again.
// But a sound that doesn't loop and is shorter than its channel's buffer is
// copied into the buffer whole when it starts (SOUNDSMP_LoadWavDataIntoBuffer:
// one write of the PCM, then silence), and its PCM is never read again. On the
// PS2 that write is converted into the voice's ring in SPU2 memory; the
// backend can keep a copy of those blocks (hs_audio_store_take) and put them
// back into a ring later (hs_audio_store_put), with no file read and no
// conversion. In a fight the cache held up to 438 KiB, 388 KiB of it sounds
// that were playing (PORTING_LOG, 2026-11-27).
//
// So, two wraps:
// - SOUNDSMP_LoadWavDataIntoBuffer (called from D2Client's Sound.cpp): after a
//   sound of that kind is loaded into a channel from its file, keep it in the
//   store and swap the row's file for a 16-byte token (the file is freed, and
//   taken off SoundHdr's byte count: the token's nSoundDataBytes is 0). Given a token, fill the channel from the store and set the
//   channel's fields as the original would; if the store has overwritten it,
//   read the file once into a temporary block and keep it again.
// - SOUNDHDR_LoadSoundFile (called from Sound.cpp): a sound that is unloaded
//   but kept in the store is "loaded" as a token without reading the file
//   (nSoundDataBytes 0, so the byte count is untouched).
// Looping sounds, streamed sounds and the menu's own sounds (D2SoundFast, not
// SoundHdr rows) are left as they were.
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#else
#  define HS_FC __attribute__((__fastcall__))
#endif

#if defined(HS_FAKE_I386)
#  define HS_SC_STD
#elif defined(__i386__)
#  define HS_SC_STD __attribute__((__stdcall__))
#else
#  define HS_SC_STD
#endif
extern "C" {
HS_FC int hs_orig_LoadWavData(void* smp, int* wav, uint32_t bytes)
    __asm__("hs_orig__ZN7D2Sound3Src10D2SoundSmp30SOUNDSMP_LoadWavDataIntoBufferEP14D2SoundSmpStrcPij");
HS_FC void hs_orig_LoadSoundFile(int32_t id, int32_t forceSync, int32_t respectRecency)
    __asm__("hs_orig__ZN8D2Client5Sound8SoundHdr22SOUNDHDR_LoadSoundFileEiii");
HS_FC uint8_t* hs_sc_SoundRow(int32_t id) __asm__("_ZN8D2Client5Sound8SoundHdr27TXT_sounds_GetLineBySoundIdEi");
HS_SC_STD int hs_sc_Evict(int32_t bytes, int32_t multiPass, int32_t respectRecency)
    __asm__("_ZN8D2Client5Sound8SoundHdr31SOUNDHDR_EvictLeastRecentlyUsedEiii");
HS_FC void hs_sc_UpdateLRU(int32_t id) __asm__("_ZN8D2Client5Sound8SoundHdr27SOUNDHDR_UpdateLRUTimestampEi");
HS_FC void hs_sc_SoundPath(int32_t id, char* out) __asm__("_ZN8D2Client5Sound8SoundHdr23SOUNDHDR_BuildSoundPathEiPc");
HS_FC void* hs_sc_Alloc(uint32_t n, const char* file, int32_t line, int32_t z)
    __asm__("_ZN3Fog6Memory17AllocClientMemoryEjPcii");
HS_FC int hs_sc_Free(void* p, const char* file, int32_t line, int32_t z) __asm__("_ZN3Fog6Memory16FreeClientMemoryEPvPcii");
HS_FC void hs_sc_AsyncFree(void* a) __asm__("_ZN3Fog3Src9AsyncData14ASYNCDATA_FreeEP21D2AsyncData_Line0x128");
HS_FC void* hs_sc_LoadFile(void* pool, char* path, uint32_t* size, const char* file, int32_t line)
    __asm__("_ZN6D2Hell25D2FILE_AllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i");
int hs_dsound_keep(void* buffer, uint32_t bytes);
int hs_dsound_fill_kept(void* buffer, int handle);
}
extern "C" { int hs_sound_wait __attribute__((weak)); }  // backend/ps2/main.cpp: a file sound-wait
extern CRITICAL_SECTION gSoundSmpCs;  // D2Sound's sample lock (Sound.cpp)
extern uint32_t hs_D2Client_gnSoundBufferBytesLoaded;  // SoundHdr.cpp's byte count, globalized by rename

namespace {
const char kFile[] = ".\\Sound\\SoundHdr.cpp";

// D2SoundsTxt (D2Client.h), packed.
constexpr size_t kLoop = 0x3e, kStream = 0x4f, kData = 0x6c, kDataBytes = 0x70, kWav = 0x74, kWavBytes = 0x78,
                 kNotFound = 0x81, kAsync = 0x82, kLoadState = 0x86;
// D2SoundSmpStrc (D2Client.h).
struct Smp {
    void* pDSBuffer;
    uint32_t nBufSize, nHalfBufSize;
    void *pDS3DBuffer, *pEaxInterface;
    uint8_t* pPcmData;
    uint32_t nPcmSize;
    int32_t bIsPlaying;
    uint32_t field_08, nWritePos;
    int32_t bLoaded, bAtEnd;
    uint32_t nLoopEnd;
    int32_t dwFlags, nVolume;
    float fEaxObstruction;
    int32_t bLooping;
    uint32_t nMinBufSize;
};
static_assert(offsetof(Smp, nPcmSize) == 0x18 && offsetof(Smp, nWritePos) == 0x24 && offsetof(Smp, bLooping) == 0x40,
              "D2SoundSmpStrc layout");

template <class T> T get(const uint8_t* row, size_t at) { T v; memcpy(&v, row + at, sizeof v); return v; }
template <class T> void put(uint8_t* row, size_t at, T v) { memcpy(row + at, &v, sizeof v); }

constexpr uint32_t kMagic = 0x4b545348;  // "HSTK"
struct Token {
    uint32_t magic;
    int32_t id, handle;
    uint32_t pcmBytes;  // the PCM's size (the WAV's data chunk)
};

// Sound id -> store handle, for loading a sound as a token (open addressing;
// the store holds at most 256 entries, so 512 slots).
struct Kept { int32_t id, handle; uint32_t pcmBytes; };
Kept g_kept[512];
Kept* kept_slot(int32_t id) {
    for (uint32_t i = 0, h = (uint32_t)id * 2654435761u >> 23; i < 512; i++) {
        Kept& k = g_kept[(h + i) & 511];
        if (k.id == id || k.id == 0) return &k;
    }
    return &g_kept[(uint32_t)id & 511];  // full: overwrite (a stale handle only costs a file read)
}

uint32_t g_tokensMade, g_swapped, g_filled, g_refilled, g_firstPlaysPutOff, g_playsWhileLoading;
uint64_t g_keepUs, g_fillUs;  // time in the store's copies, for the report
uint64_t hs_ticks_us() { return hs_perf_counter() * 1000000 / hs_perf_frequency(); }

bool on() {
    static int s_on = -1;
    if (s_on < 0) {
        hs_mem_info mi = {};
        hs_mem_query(&mi);
        s_on = hs_audio_store_take && mi.phys_total && mi.phys_total <= (32u << 20);
        hs_log("sound: replay from SPU2 memory %s", s_on ? "on" : "off");
    }
    return s_on == 1;
}

// The row whose loaded file is at `wav`, or -1.
int32_t row_of(const void* wav, uint8_t** rowOut) {
    for (int32_t id = 1;; id++) {
        uint8_t* row = hs_sc_SoundRow(id);
        if (!row) return -1;
        if (get<void*>(row, kData) == wav) {
            *rowOut = row;
            return id;
        }
    }
}

bool replayable(const uint8_t* row, const Smp* s) {
    return !row[kLoop] && !row[kStream] && !s->bLooping && s->nPcmSize && s->nPcmSize < s->nBufSize && s->bAtEnd;
}

// After a load from the file: keep it, and swap the row's file for a token.
void keep_and_swap(Smp* s, int32_t id, uint8_t* row) {
    uint64_t t0 = hs_ticks_us();
    int handle = hs_dsound_keep(s->pDSBuffer, s->nPcmSize);
    g_keepUs += hs_ticks_us() - t0;
    if (!handle) return;
    *kept_slot(id) = {id, handle, s->nPcmSize};
    Token* t = (Token*)hs_sc_Alloc(sizeof(Token), kFile, 0x301, 0);
    if (!t) return;
    *t = {kMagic, id, handle, s->nPcmSize};
    if (void* async = get<void*>(row, kAsync)) {
        hs_sc_AsyncFree(async);
        put<void*>(row, kAsync, nullptr);
    } else {
        hs_sc_Free(get<void*>(row, kData), kFile, 0x272, 0);
    }
    put<void*>(row, kData, t);
    put<void*>(row, kWav, t);
    hs_D2Client_gnSoundBufferBytesLoaded -= (uint32_t)get<int32_t>(row, kDataBytes);  // a token costs nothing
    put<int32_t>(row, kDataBytes, 0);
    s->pPcmData = (uint8_t*)t;  // never read again: the whole sound is written (bAtEnd)
    g_swapped++;
}
}  // namespace

extern "C" HS_FC int hs_sc_LoadWavData(void* smpIn, int* wav, uint32_t bytes)
    __asm__("_ZN7D2Sound3Src10D2SoundSmp30SOUNDSMP_LoadWavDataIntoBufferEP14D2SoundSmpStrcPij");
extern "C" HS_FC int hs_sc_LoadWavData(void* smpIn, int* wav, uint32_t bytes) {
    Smp* s = (Smp*)smpIn;
    if (!on() || !s || !wav) return hs_orig_LoadWavData(smpIn, wav, bytes);
    Token t;
    memcpy(&t, wav, sizeof t);
    if (t.magic != kMagic) {
        int ok = hs_orig_LoadWavData(smpIn, wav, bytes);
        uint8_t* row = nullptr;
        int32_t id = ok ? row_of(wav, &row) : -1;
        if (id > 0) {
            EnterCriticalSection(&gSoundSmpCs);
            if (replayable(row, s)) keep_and_swap(s, id, row);
            LeaveCriticalSection(&gSoundSmpCs);
        }
        return ok;
    }
    // A token: as the original would leave a non-looping sound shorter than the
    // buffer, written whole from offset 0 (SOUNDSMP_WriteToBuffer from a Reset).
    EnterCriticalSection(&gSoundSmpCs);
    bool fits = !s->bLooping && t.pcmBytes > s->nMinBufSize && t.pcmBytes < s->nBufSize;
    uint64_t t0 = hs_ticks_us();
    bool filled = fits && hs_dsound_fill_kept(s->pDSBuffer, t.handle);
    g_fillUs += hs_ticks_us() - t0;
    if (filled) {
        s->nPcmSize = t.pcmBytes;
        s->pPcmData = (uint8_t*)wav;
        s->nWritePos += t.pcmBytes;
        s->bAtEnd = 1;
        s->bLoaded = 1;
        s->nLoopEnd = t.pcmBytes;
        LeaveCriticalSection(&gSoundSmpCs);
        g_filled++;
        return 1;
    }
    LeaveCriticalSection(&gSoundSmpCs);
    // Overwritten in the store (or a channel it doesn't fit): the file, once.
    char path[260];
    hs_sc_SoundPath(t.id, path);
    uint32_t size = 0;
    void* file = hs_sc_LoadFile(nullptr, path, &size, kFile, 0x301);
    if (!file) return 0;
    int ok = hs_orig_LoadWavData(smpIn, (int*)file, size);
    if (ok) {
        EnterCriticalSection(&gSoundSmpCs);
        uint8_t* row = hs_sc_SoundRow(t.id);
        if (row && replayable(row, s)) {
            if (int handle = hs_dsound_keep(s->pDSBuffer, s->nPcmSize)) {
                *kept_slot(t.id) = {t.id, handle, s->nPcmSize};
                ((Token*)wav)->handle = handle;
            }
        }
        bool whole = s->bAtEnd;
        if (whole) s->pPcmData = (uint8_t*)wav;  // the temporary block goes now; never read again
        LeaveCriticalSection(&gSoundSmpCs);
        if (!whole) {  // can't happen for a row that was kept; keep the block rather than free it under the channel
            hs_log("sound replay: sound %d not written whole; its file stays", (int)t.id);
            g_refilled++;
            return ok;
        }
    }
    hs_sc_Free(file, kFile, 0x301, 0);
    g_refilled++;
    return ok;
}

extern "C" HS_FC void hs_sc_LoadSoundFile(int32_t id, int32_t forceSync, int32_t respectRecency)
    __asm__("_ZN8D2Client5Sound8SoundHdr22SOUNDHDR_LoadSoundFileEiii");
extern "C" HS_FC void hs_sc_LoadSoundFile(int32_t id, int32_t forceSync, int32_t respectRecency) {
    uint8_t* row = on() ? hs_sc_SoundRow(id) : nullptr;
    if (row && get<int32_t>(row, kLoadState) == 0 && !row[kNotFound] && !row[kLoop] && !row[kStream]) {
        Kept* k = kept_slot(id);
        if (k->id == id) {
            if (Token* t = (Token*)hs_sc_Alloc(sizeof(Token), kFile, 0x301, 0)) {
                *t = {kMagic, id, k->handle, k->pcmBytes};
                put<void*>(row, kData, t);
                put<int32_t>(row, kDataBytes, 0);
                put<void*>(row, kWav, t);
                put<int32_t>(row, kWavBytes, (int32_t)k->pcmBytes);
                put<void*>(row, kAsync, nullptr);
                put<int32_t>(row, kLoadState, 2);
                hs_sc_UpdateLRU(id);
                g_tokensMade++;
                return;
            }
        }
    }
    // A sound about to play that isn't loaded (GAME/Sound.cpp asks with forceSync set
    // and respectRecency 0, unless the row is Async_Only): the game read the file there
    // and then, on the drawing thread: 68-200 ms each on the console's stick, 18 of them
    // in 250 frames of a fight (2026-12-06). Asked for in the background instead, as an
    // Async_Only row is: this play is skipped (the caller plays nothing unless the row
    // is loaded on return) and the next one finds it loaded. A file sound-wait beside
    // the ELF keeps the game's way.
    // Room is made first, as the game's forced load makes it (the eviction's second
    // pass, which takes sounds held for units in range): asked without force, a full
    // cache refuses every load and nothing ever plays (the first bench of this: 351
    // plays skipped, 2 sounds heard).
    if (on() && forceSync && !respectRecency && !hs_sound_wait && row && get<int32_t>(row, kLoadState) == 0) {
        const uint32_t kBudget = 256u << 10, kRoom = 96u << 10;  // sprite_cache_cap.cpp's sound cache; a large effect
        if (hs_D2Client_gnSoundBufferBytesLoaded + kRoom > kBudget)
            hs_sc_Evict((int32_t)(hs_D2Client_gnSoundBufferBytesLoaded + kRoom - kBudget), 1, 0);
        forceSync = 0;
        g_firstPlaysPutOff++;
    }
    // Still loading from an earlier ask: forced, the game would wait here for the read.
    if (on() && forceSync && !respectRecency && !hs_sound_wait && row && get<int32_t>(row, kLoadState) == 1) {
        forceSync = 0;
        g_playsWhileLoading++;
    }
    hs_orig_LoadSoundFile(id, forceSync, respectRecency);
}

// For the 30 s audio report (backend/ps2/audio.cpp, via hs_sound_cache_sample).
extern "C" void hs_sound_replay_report(void) {
    if (on()) {
        // Rows by load state: 1 is a background load still under way, 2 loaded (a token or a file).
        uint32_t pending = 0, loaded = 0, pendingBytes = 0, loadedBytes = 0;
        for (int32_t id = 1; id < 8192; id++) {
            uint8_t* row = hs_sc_SoundRow(id);
            if (!row) break;
            int32_t st = get<int32_t>(row, kLoadState);
            if (st == 1) { pending++; pendingBytes += (uint32_t)get<int32_t>(row, kDataBytes); }
            if (st == 2) { loaded++; loadedBytes += (uint32_t)get<int32_t>(row, kDataBytes); }
        }
        hs_log("sound rows: %u loading in the background (%u KiB), %u loaded (%u KiB of files); %u plays skipped while their file was loading",
               (unsigned)pending, (unsigned)(pendingBytes >> 10), (unsigned)loaded, (unsigned)(loadedBytes >> 10),
               (unsigned)g_playsWhileLoading);
    }
    if (on())
        hs_log("sound replay: %u files swapped for tokens, %u loaded as tokens, %u filled from SPU2 (%u ms), %u read again; "
               "keeping took %u ms; %u first plays skipped, their files asked for in the background",
               (unsigned)g_swapped, (unsigned)g_tokensMade, (unsigned)g_filled, (unsigned)(g_fillUs / 1000),
               (unsigned)g_refilled, (unsigned)(g_keepUs / 1000), (unsigned)g_firstPlaysPutOff);
}

// For the report of long frames (backend/ps2/video.cpp): the main thread's time
// keeping sounds in the store and putting them back, which counts as sound there.
extern "C" uint32_t hs_sound_replay_us(void) { return (uint32_t)(g_fillUs + g_keepUs); }
