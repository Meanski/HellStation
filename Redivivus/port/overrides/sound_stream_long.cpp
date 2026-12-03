// Long sounds stream from the archive instead of loading whole, on a small-RAM target.
//
// The client keeps every sound it plays as a whole WAV in main RAM, under a
// budget (SoundHdr's cache, capped in sprite_cache_cap.cpp) that a file bigger
// than the whole budget gets past: SOUNDHDR_EvictLeastRecentlyUsed computes
// its target unsigned and reports success at once. Town ambience alone is a
// 656 KiB file. Sounds.txt already has a Stream column, which plays a sound
// through Storm's streaming (SFileDdaBeginEx into the channel's own buffer, a
// chunk at a time, looping if the row loops), as the game does for music.
//
// So after the client loads sounds.txt (SOUNDHDR_Init, wrapped), every sound
// whose file is over kStreamFrom bytes is switched to Stream, with its Stereo
// column set from the file's header: a streamed sound plays into a channel
// buffer of the row's channel count, where a loaded one's count comes from the
// file. Off on targets reporting more than 32 MB. Checking every sound means
// opening 4,700 files, which from a disc took 29 s of seeks: the result is kept
// in the writable root (hs_stream.txt, on the PS2 the memory card) and reused
// while sounds.txt has the same number of rows.
//
// The main menu's own sounds (D2Sound's SOUND_LoadWavFile, wrapped) load whole
// at the menu's start and stay: with the class-select voice lines that's
// 3.9 MB, and creating a character ran out of memory with them (PORTING_LOG,
// 2026-11-20). On a small-RAM target the voice lines (sfx\cursor\intro\) are
// loaded when one is played instead (SOUND_PlaySoundEffect, wrapped), and the
// other voice lines are let go once no effect buffer is playing them: one
// class's line at a time, at most 616 KiB.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#  define HS_SC
#else
#  define HS_FC __attribute__((__fastcall__))
#  define HS_SC __attribute__((__stdcall__))
#endif

struct D2MPQFileStrc;
extern "C" {
HS_FC void hs_orig_SOUNDHDR_Init(uint32_t bBackground) __asm__("hs_orig__ZN8D2Client5Sound8SoundHdr13SOUNDHDR_InitEj");
HS_FC void hs_orig_SOUND_LoadWavFile(char* path) __asm__("hs_orig__ZN7D2Sound3Src11D2SoundFast17SOUND_LoadWavFileEPc");
HS_FC void hs_orig_SOUND_PlaySoundEffect(uint8_t* path)
    __asm__("hs_orig__ZN7D2Sound3Src11D2SoundFast21SOUND_PlaySoundEffectEPh");
HS_FC int hs_orig_OpenAndStreamFile(int** smp, char* path, int32_t pos, int32_t loop)
    __asm__("hs_orig__ZN7D2Sound3Src10D2SoundSmp26SOUNDSMP_OpenAndStreamFileEPPiPcii");
int hs_dsound_voice_of(void* buffer);
HS_SC int hs_DdaGetPos(D2MPQFileStrc* f, uint32_t* pos, uint32_t* end)
    __asm__("_ZN5Storm6Source5SFile14SFileDdaGetPosEP13D2MPQFileStrcPjS4_");
HS_FC int hs_FreeClient(void* p, const char* file, int32_t line, int32_t z)
    __asm__("_ZN3Fog6Memory16FreeClientMemoryEPvPcii");
HS_FC uint8_t* hs_SoundRow(int32_t id) __asm__("_ZN8D2Client5Sound8SoundHdr27TXT_sounds_GetLineBySoundIdEi");
HS_FC void hs_SoundPath(int32_t id, char* out) __asm__("_ZN8D2Client5Sound8SoundHdr23SOUNDHDR_BuildSoundPathEiPc");
HS_FC int32_t hs_FileOpen(char* path, D2MPQFileStrc** out) __asm__("_ZN3Fog6Source5SFile22ARCHIVE_OpenD2FileWrapEPcPP13D2MPQFileStrc");
HS_FC void hs_FileClose(D2MPQFileStrc* f) __asm__("_ZN3Fog6Source5SFile23ERRORMANAGER_FCloseFileEP13D2MPQFileStrc");
HS_FC uint32_t hs_FileSize(D2MPQFileStrc* f, uint32_t* high) __asm__("_ZN3Fog6Source5SFile25ERRORMANAGER_FGetFileSizeEP13D2MPQFileStrcPm");
HS_FC int hs_FileRead(D2MPQFileStrc* f, void* buf, uint32_t n, uint32_t* read, void* overlapped, void* completion,
                      int flags) __asm__("_ZN3Fog6Source5SFile22ERRORMANAGER_FReadFileEP13D2MPQFileStrcPvjPjP11_OVERLAPPEDP26D2StormAsyncCompletionStrci");
}

namespace {
constexpr uint32_t kStreamFrom = 128u << 10;  // a mono channel's whole buffer
// D2SoundsTxt (D2Client.h), packed: Filename at 0, then these.
constexpr size_t kLoop = 0x3e, kStream = 0x4f, kStereo = 0x50;

bool small_ram() {
    hs_mem_info mi = {};
    hs_mem_query(&mi);
    return mi.phys_total && mi.phys_total <= (32u << 20);
}

// The channel count from a RIFF/WAVE header: the "fmt " chunk's second field.
int channels_of(const uint8_t* h, uint32_t n) {
    if (n < 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    for (uint32_t at = 12; at + 8 <= n;) {
        uint32_t size;
        memcpy(&size, h + at + 4, 4);
        if (!memcmp(h + at, "fmt ", 4)) {
            if (at + 8 + 4 > n) return 0;
            uint16_t ch;
            memcpy(&ch, h + at + 8 + 2, 2);
            return ch;
        }
        at += 8 + size + (size & 1);
    }
    return 0;
}

// The cache: "hs_stream 1 <rows>", then "<id> <stereo>" per streamed sound.
std::string cache_path() { return std::string(hs_root_dir()) + "/hs_stream.txt"; }
bool load_cache(unsigned rows, unsigned* switched) {
    int fd = hs_file_open(cache_path().c_str(), HS_OPEN_READ, HS_OPEN_EXISTING);
    if (fd < 0) { hs_log("sound: no stream cache at %s (%d)", cache_path().c_str(), hs_errno()); return false; }
    std::string text;
    char buf[1024];
    for (int64_t n; (n = hs_file_read(fd, buf, sizeof buf)) > 0;) text.append(buf, (size_t)n);
    hs_file_close(fd);
    unsigned version = 0, cachedRows = 0;
    int used = 0;
    if (sscanf(text.c_str(), "hs_stream %u %u%n", &version, &cachedRows, &used) != 2 || version != 1 ||
        cachedRows != rows) {
        hs_log("sound: stream cache out of date (%u bytes, version %u, %u rows)", (unsigned)text.size(), version, cachedRows);
        return false;
    }
    const char* p = text.c_str() + used;
    int id, stereo, n;
    *switched = 0;
    while (sscanf(p, "%d %d%n", &id, &stereo, &n) == 2) {
        p += n;
        if (uint8_t* row = hs_SoundRow(id)) {
            row[kStream] = 1;
            row[kStereo] = stereo != 0;
            ++*switched;
        }
    }
    return true;
}
void save_cache(unsigned rows, const std::string& lines) {
    int fd = hs_file_open(cache_path().c_str(), HS_OPEN_WRITE, HS_CREATE_ALWAYS);
    if (fd < 0) { hs_log("sound: can't write %s (%d)", cache_path().c_str(), hs_errno()); return; }
    char head[64];
    int n = snprintf(head, sizeof head, "hs_stream 1 %u\n", rows);
    hs_file_write(fd, head, (uint32_t)n);
    hs_file_write(fd, lines.data(), (uint32_t)lines.size());
    hs_file_close(fd);
}
}  // namespace

namespace D2Client::Sound::SoundHdr {
HS_FC void SOUNDHDR_Init(uint32_t bBackground) {
    hs_orig_SOUNDHDR_Init(bBackground);
    if (!small_ram()) return;
    uint32_t t0 = hs_ticks_ms();
    unsigned switched = 0, rows = 0;
    while (hs_SoundRow((int32_t)rows + 1)) rows++;
    if (load_cache(rows, &switched)) {
        hs_log("sound: %u of %u sounds stream (from %s), %u ms", switched, rows, cache_path().c_str(),
               (unsigned)(hs_ticks_ms() - t0));
        return;
    }
    std::string lines;
    uint64_t bytes = 0;
    for (int32_t id = 1;; id++) {
        uint8_t* row = hs_SoundRow(id);
        if (!row) break;
        if (!row[0] || row[kStream]) continue;
        char path[260];
        hs_SoundPath(id, path);
        D2MPQFileStrc* f = nullptr;
        if (!hs_FileOpen(path, &f) || !f) continue;
        uint32_t size = hs_FileSize(f, nullptr);
        if (size > kStreamFrom) {
            uint8_t head[64];
            uint32_t got = 0;
            hs_FileRead(f, head, sizeof head, &got, nullptr, nullptr, 0);
            int ch = channels_of(head, got);
            if (ch == 1 || ch == 2) {
                row[kStream] = 1;
                row[kStereo] = ch == 2;
                switched++;
                bytes += size;
                char line[32];
                snprintf(line, sizeof line, "%d %d\n", (int)id, ch == 2);
                lines += line;
            }
        }
        hs_FileClose(f);
    }
    hs_log("sound: %u of %u sounds over %u KiB stream instead of loading (%u KiB of files), %u ms", switched, rows,
           (unsigned)(kStreamFrom >> 10), (unsigned)(bytes >> 10), (unsigned)(hs_ticks_ms() - t0));
    save_cache(rows, lines);
    (void)kLoop;
}
}  // namespace D2Client::Sound::SoundHdr

// D2SoundFast's menu sound cache and effect buffers (statics, globalized).
struct WavEntry {  // D2SoundWavCacheEntryStrc
    char szFileName[80];
    int* pWavData;
    uint32_t nDataSize;
    uint32_t bStereo;
    WavEntry* pNext;
};
extern "C" WavEntry* hs_wav_cache __asm__("hs_D2Sound_gpWavFileCacheListHead");
extern "C" uint8_t* hs_effect_buffers[8] __asm__("hs_D2Sound_gpaSoundEffectBuffers");  // D2SoundSmpStrc*

namespace {
bool is_voice_line(const char* path) { return path && strstr(path, "cursor\\intro\\"); }
// An effect buffer playing from inside e's data (D2SoundSmpStrc: pPcmData at
// 0x14, bIsPlaying at 0x1C).
bool playing(const WavEntry* e) {
    const uint8_t* lo = (const uint8_t*)e->pWavData;
    for (uint8_t* smp : hs_effect_buffers) {
        if (!smp) continue;
        const uint8_t* pcm;
        int32_t on;
        memcpy(&pcm, smp + 0x14, sizeof pcm);
        memcpy(&on, smp + 0x1C, sizeof on);
        if (on && pcm >= lo && pcm < lo + e->nDataSize) return true;
    }
    return false;
}
}  // namespace

// ---- Looping streams kept by the backend -------------------------------------------
// A looping sound that streams (an area's ambience, a fire) is read, unpacked and
// converted for as long as it plays, pass after pass. Where the backend can keep
// a loop whole in its own sound memory (the PS2: SPU2 memory, hardware looping),
// a looping stream of up to kLoopMost bytes plays from there instead:
// SOUNDSMP_OpenAndStreamFile (wrapped) asks for the buffer to be put on the kept
// loop, then starts the stream as before, so the game's and Storm's bookkeeping
// is unchanged; the buffer reports a play cursor that doesn't move, so Storm fills
// it once and then reads no more. The loop itself is read here, from a second
// handle on the file, 16 KiB a frame (hs_sound_loops_pump, called by the backend
// once a frame on the main thread), and stays kept after the stream ends.
// The music loops too, but is tens of MB: it streams as before.
extern "C" volatile int hs_sprite_main_thread;
extern "C" void hs_dsound_loop_next(void* buffer, int handle, uint32_t start);
extern "C" void hs_storm_stream_pace(void);  // storm_stream_pace.cpp
namespace {
constexpr uint32_t kLoopMost = 768u << 10;  // of PCM: 219 KiB of SPU2 memory
struct Feed {
    int loop;            // the backend's handle; 0: slot free
    D2MPQFileStrc* f;
    uint32_t left;       // bytes of sound still to read
    int ch;
};
Feed g_feeds[4];
int16_t g_feedBuf[8192];
unsigned g_feedsDone;

uint32_t key_of(const char* path) {
    uint32_t h = 2166136261u;
    for (; *path; path++) {
        char c = *path == '/' ? '\\' : *path;
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        h = (h ^ (uint8_t)c) * 16777619u;
    }
    return h ? h : 1;
}
bool read_all(D2MPQFileStrc* f, void* to, uint32_t n) {
    uint32_t got = 0;
    return hs_FileRead(f, to, n, &got, nullptr, nullptr, 0) && got == n;
}
// Opens a WAV and reads up to its samples: 16-bit PCM only.
D2MPQFileStrc* open_pcm(char* path, int* ch, uint32_t* bytes) {
    D2MPQFileStrc* f = nullptr;
    if (!hs_FileOpen(path, &f) || !f) return nullptr;
    uint8_t h[16];
    bool ok = read_all(f, h, 12) && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4), fmt = false;
    while (ok) {
        uint32_t size;
        if (!(ok = read_all(f, h, 8))) break;
        memcpy(&size, h + 4, 4);
        if (!memcmp(h, "data", 4)) {
            *bytes = size;
            if (fmt) return f;
            break;
        }
        uint32_t skip = size + (size & 1);
        if (!memcmp(h, "fmt ", 4) && size >= 16) {
            uint8_t w[16];
            if (!(ok = read_all(f, w, 16))) break;
            uint16_t tag, channels, bits;
            memcpy(&tag, w, 2);
            memcpy(&channels, w + 2, 2);
            memcpy(&bits, w + 14, 2);
            if (tag != 1 || bits != 16 || (channels != 1 && channels != 2)) break;
            *ch = channels;
            fmt = true;
            skip -= 16;
        }
        for (uint8_t junk[64]; ok && skip;) {
            uint32_t n = skip < sizeof junk ? skip : (uint32_t)sizeof junk;
            ok = read_all(f, junk, n);
            skip -= n;
        }
    }
    hs_FileClose(f);
    return nullptr;
}
// Reads and hands over the next 16 KiB. What the loop wants next (0: this feed is over).
int feed_step(Feed& fd) {
    uint32_t n = fd.left < sizeof g_feedBuf ? fd.left : (uint32_t)sizeof g_feedBuf;
    int wants = 0;
    if (n && read_all(fd.f, g_feedBuf, n)) {
        fd.left -= n;
        wants = hs_audio_loop_write(fd.loop, g_feedBuf, n / (2 * (uint32_t)fd.ch));
    }
    if (!wants || !fd.left) {
        hs_FileClose(fd.f);
        fd = Feed{};
        g_feedsDone++;
        return 0;
    }
    return wants;
}
// The kept loop for a looping stream about to start, made if there is room. 0: none.
int loop_for(char* path) {
    if (!hs_audio_loop_find || !path || hs_sprite_main_thread != (int)hs_thread_id()) return 0;
    uint32_t key = key_of(path);
    if (int have = hs_audio_loop_find(key)) return have;
    Feed* fd = nullptr;
    for (Feed& x : g_feeds)
        if (!x.loop && !fd) fd = &x;
    if (!fd) return 0;
    int ch = 0;
    uint32_t bytes = 0;
    D2MPQFileStrc* f = open_pcm(path, &ch, &bytes);
    if (!f) return 0;
    int loop = bytes <= kLoopMost ? hs_audio_loop_create(key, ch, bytes / (2 * (uint32_t)ch)) : 0;
    if (!loop) {
        hs_FileClose(f);
        return 0;
    }
    static int s_logs;
    if (s_logs < 40) {
        s_logs++;
        hs_log("sound loop: %s kept by the backend (%u KiB of sound, %d ch)", path, (unsigned)(bytes >> 10), ch);
    }
    *fd = Feed{loop, f, bytes, ch};
    feed_step(*fd);  // something to play at once
    return loop;
}
}  // namespace

extern "C" void hs_sound_loops_pump(void) {
    for (Feed& fd : g_feeds) {
        if (!fd.loop) continue;
        int wants = feed_step(fd);
        for (int more = 0; wants == 2 && more < 3; more++) wants = feed_step(fd);  // a voice is close behind
    }
}

// Each stream's start is logged with its backend voice, so the audio report's
// per-voice lines (backend/ps2/audio.cpp) can be read as files.
namespace D2Sound::Src::D2SoundSmp {
HS_FC int SOUNDSMP_OpenAndStreamFile(int** smp, char* path, int32_t pos, int32_t loop) {
    hs_storm_stream_pace();
    int kept = loop && smp && small_ram() ? loop_for(path) : 0;
    if (kept) hs_dsound_loop_next(smp[0], kept, (uint32_t)pos * 4);
    int ok = hs_orig_OpenAndStreamFile(smp, path, pos, loop);
    if (kept) hs_dsound_loop_next(smp[0], 0, 0);  // if the stream never began
    static int s_logs;
    if (smp && s_logs < 200) {
        s_logs++;
        uint32_t at = 0, bytes = 0;
        if (ok) hs_DdaGetPos((D2MPQFileStrc*)smp[0x12], &at, &bytes);
        hs_log("sound stream: %s on voice %d, %u KiB of sound from %u, buffer %u KiB%s%s", path ? path : "?",
               hs_dsound_voice_of(smp[0]), (unsigned)(bytes >> 10), (unsigned)pos * 4, (unsigned)((uintptr_t)smp[1] >> 10),
               loop ? ", looping" : "", ok ? "" : " (failed)");
    }
    return ok;
}
}  // namespace D2Sound::Src::D2SoundSmp

namespace D2Sound::Src::D2SoundFast {
HS_FC void SOUND_LoadWavFile(char* path) {
    if (is_voice_line(path) && small_ram()) return;  // loaded when played (below)
    hs_orig_SOUND_LoadWavFile(path);
}
HS_FC void SOUND_PlaySoundEffect(uint8_t* path) {
    const char* name = (const char*)path;
    if (is_voice_line(name) && small_ram()) {
        bool cached = false;
        for (WavEntry** link = &hs_wav_cache; *link;) {
            WavEntry* e = *link;
            if (!strcmp(e->szFileName, name)) { cached = true; link = &e->pNext; continue; }
            if (is_voice_line(e->szFileName) && !playing(e)) {
                *link = e->pNext;
                if (e->pWavData) hs_FreeClient(e->pWavData, "sound_stream_long.cpp", __LINE__, 0);
                hs_FreeClient(e, "sound_stream_long.cpp", __LINE__, 0);
                continue;
            }
            link = &e->pNext;
        }
        if (!cached) hs_orig_SOUND_LoadWavFile((char*)name);
    }
    hs_orig_SOUND_PlaySoundEffect(path);
}
}  // namespace D2Sound::Src::D2SoundFast

// How much of the client's sound cache is playing and how much is only kept for
// next time: sampled about once a second (backend/ps2/audio.cpp), reported with
// the peaks. Measures what keeping idle sounds out of main RAM could give back.
extern "C" void hs_sound_cache_sample(bool report) {
    static uint32_t s_peakPlaying, s_peakAll;
    uint32_t playing = 0, all = 0;
    for (int32_t id = 1;; id++) {
        uint8_t* row = hs_SoundRow(id);
        if (!row) break;
        void* data;
        int32_t bytes, refs;
        memcpy(&data, row + 0x6c, sizeof data);
        if (!data) continue;
        memcpy(&bytes, row + 0x70, 4);
        memcpy(&refs, row + 0x8a, 4);
        all += (uint32_t)bytes;
        if (refs > 0) playing += (uint32_t)bytes;
    }
    if (playing > s_peakPlaying) s_peakPlaying = playing;
    if (all > s_peakAll) s_peakAll = all;
    if (report)
        hs_log("sound cache: %u KiB kept, %u KiB of it playing (peaks %u and %u KiB)", all >> 10, playing >> 10,
               s_peakAll >> 10, s_peakPlaying >> 10);
}
