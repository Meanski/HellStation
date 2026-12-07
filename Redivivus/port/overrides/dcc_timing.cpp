// Time spent decoding DCC sprites (D2CMP's CODEC_DecompressAllFrames), per
// decode and per KiB produced, logged every 256 decodes. How often the game
// decodes depends on the sprite cache and on timing (the same scripted walk
// gave 45 and 205 ms frames), but the cost of a decode doesn't: this is the
// figure to compare when the decoder is changed. A port wrap
// (cmake/port.cmake, HS_PORT_WRAPS).
//
// It's also where decodes meet the second-level cache (platform.h hs_l2_*: on
// the PS2, the IOP's spare memory): a decode is looked up there first, by its
// file, frame range and compressed bytes, and a hit is copied back as the
// decoder would have left it (its output, allocated from the same pool with
// the same tag; the per-direction offsets it writes into the decode state; the
// size). A miss decodes and stores the result. The first 64 hits are decoded
// anyway and compared byte for byte.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "Redivivus/port/platform.h"

struct D2PoolManagerStrc;
struct D2CelDecodeStateStrc;
#if defined(HS_FAKE_I386)
#  define HS_CODEC_CC
#else
#  define HS_CODEC_CC __attribute__((__fastcall__))
#endif
extern "C" HS_CODEC_CC void* hs_orig_CODEC_DecompressAllFrames(uint32_t*, D2PoolManagerStrc*, int32_t, uint8_t*,
                                                              D2CelDecodeStateStrc*, int32_t, int32_t, size_t*, char*)
    __asm__("hs_orig__ZN5D2CMP3SRC5Codec25CODEC_DecompressAllFramesEPjP17D2PoolManagerStrciPhP20D2CelDecodeStateStrciiS2_Pc");

extern "C" HS_CODEC_CC int hs_FreeServerMemory(D2PoolManagerStrc*, void*, char*, int32_t, int32_t)
    __asm__("_ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii");
extern bool hs_dcc_whole_clear;  // overrides/dcc_clear.cpp
extern "C" HS_CODEC_CC void* hs_AllocServerMemory(D2PoolManagerStrc*, size_t, char*, int32_t, int32_t)
    __asm__("_ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcjPcii");
struct D2MPQFileStrc;
struct _OVERLAPPED;
struct D2StormAsyncCompletionStrc;
struct D2AsyncDataCallbackStrc;
struct D2AsyncData_Line0x128;
extern "C" HS_CODEC_CC int hs_orig_ERRORMANAGER_FReadFile(D2MPQFileStrc*, void*, uint32_t, uint32_t*, _OVERLAPPED*,
                                                         D2StormAsyncCompletionStrc*, int)
    __asm__("hs_orig__ZN3Fog6Source5SFile22ERRORMANAGER_FReadFileEP13D2MPQFileStrcPvjPjP11_OVERLAPPEDP26D2StormAsyncCompletionStrci");
extern "C" HS_CODEC_CC D2AsyncData_Line0x128* hs_orig_STRUCT_AllocAsyncData(D2PoolManagerStrc*, char*, int32_t, uint32_t,
                                                                           size_t, void*, D2AsyncDataCallbackStrc*, int,
                                                                           char*, int32_t)
    __asm__("hs_orig__ZN3Fog3Src9AsyncData31STRUCT_AllocAsyncData_Line0x128EP17D2PoolManagerStrcPcijjPvP23D2AsyncDataCallbackStrciS4_i");
extern "C" __attribute__((__stdcall__)) uint32_t hs_SPRITECACHE_DecodeFrameByIndex(uint32_t*, size_t, void*)
    __asm__("_ZN5D2CMP3SRC11SpriteCache30SPRITECACHE_DecodeFrameByIndexEPjjP25D2SpriteDecodeRequestStrc");

namespace {
#if defined(_EE)
constexpr uint64_t kTicksPerMs = 294912;  // the EE's Count register runs at the CPU clock
uint32_t now() {
    uint32_t c;
    __asm__ volatile("mfc0 %0, $9" : "=r"(c));
    return c;
}
#else
constexpr uint64_t kTicksPerMs = 1;
uint32_t now() { return hs_ticks_ms(); }
#endif
// How many decodes, and how many second-cache hits, are done twice and compared at
// the start of each run. They were 200 and 64 while the shortened clear and the
// cache were new; every run since 2026-11-19 has passed, and doubled decodes were
// a large part of the hitches in a session's first fight (PORTING_LOG, 2026-12-04).
constexpr unsigned kSelfChecks = 8;
unsigned g_decodes;
// Which files were decoded since the last line: the most-decoded name says
// what keeps falling out of the sprite cache.
struct Name { char s[32]; unsigned n; };
Name g_names[48];
void count_name(const char* f) {
    if (!f) return;
    const char* b = f;
    for (const char* c = f; *c; c++)
        if (*c == '\\' || *c == '/') b = c + 1;
    Name* free_slot = nullptr;
    for (Name& n : g_names) {
        if (n.n && !strncmp(n.s, b, sizeof n.s - 1)) { n.n++; return; }
        if (!n.n && !free_slot) free_slot = &n;
    }
    if (free_slot) { snprintf(free_slot->s, sizeof free_slot->s, "%s", b); free_slot->n = 1; }
}
void log_names() {
    char line[220];
    int len = 0;
    for (int k = 0; k < 6; k++) {
        Name* best = nullptr;
        for (Name& n : g_names)
            if (n.n && (!best || n.n > best->n)) best = &n;
        if (!best) break;
        len += snprintf(line + len, sizeof line - len, " %s %u", best->s, best->n);
        best->n = 0;
    }
    for (Name& n : g_names) n.n = 0;
    if (len) hs_log("dcc: most decoded:%s", line);
}
uint64_t g_ticks, g_inBytes, g_outBytes;

uint32_t fnv(const void* p, size_t n, uint32_t h = 2166136261u) {
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t*)p)[i]) * 16777619u;
    return h;
}
// The key is the sprite file's name and the frames' place in it (first frame,
// count, bytes): archive data doesn't change, so that names the decoded
// output, and it is known before the file is read, which lets a hit skip the
// read (below). It was a hash of the read bytes as well (layout 1); the first
// 64 hits are still decoded from the read bytes and compared.
bool make_key(uint32_t key[8], int32_t readSize, int32_t start, int32_t count, const char* name) {
    if (!name || readSize <= 0 || count <= 0 || count > 64) return false;
    key[0] = fnv(name, strlen(name));
    key[1] = (uint32_t)start;
    key[2] = (uint32_t)count;
    key[3] = (uint32_t)readSize;
    key[4] = fnv(name, strlen(name), 0x811c9dc5u ^ 0x5bd1e995u);  // a second hash of the name
    key[5] = (uint32_t)strlen(name);
    key[6] = 0;
    key[7] = 2;  // layout version: output, then the direction offsets; keyed by place, not bytes
    return true;
}
struct HitCtx { D2PoolManagerStrc* pool; void* out; uint32_t size; };
void* alloc_like_decoder(void* c, uint32_t size) {
    HitCtx* h = (HitCtx*)c;
    h->size = size;
    h->out = hs_AllocServerMemory(h->pool, size, (char*)".\\SRC\\Codec.cpp", 0x561, 0);
    return h->out;
}
// A sprite load the IOP cache can answer skips its archive read: the load's
// wrap (STRUCT_AllocAsyncData, below) fetches the decoded frames first, the
// read it then makes is skipped (ERRORMANAGER_FReadFile, below), and the
// decode it calls takes the fetched frames. All on the loading thread, inside
// the one synchronous call.
struct Prefetch {
    bool on;            // fetched frames waiting for the decode
    int thread;
    uint32_t key[8];
    void* out;          // the fetched block (output, then direction offsets)
    uint32_t size;
    bool skipArmed;     // the next plain read of `want` bytes into a fresh buffer is skipped
    uint32_t want;
    void* unread;       // the buffer a skipped read left unread, and its file
    D2MPQFileStrc* file;
};
Prefetch g_pre;
unsigned g_skipped, g_skipFallback;
unsigned g_l2Hits, g_l2Misses, g_l2Checked, g_l2Differ;
uint64_t g_l2HitTicks, g_l2HitBytes, g_l2StoreTicks;
}  // namespace

extern "C" { extern volatile int hs_sprite_main_thread, hs_sprite_main_depth; }
extern "C" void hs_tile_prefetch_frame(void);  // sprite_frame_check.cpp
// overrides/sprite_async.cpp: bytes read in the background for a sprite load the game is
// now making, and for a sprite file's header.
extern "C" {
const uint8_t* hs_sprite_async_take(const char* path, uint32_t offset, uint32_t size, uint32_t* got);
void hs_sprite_async_release(const uint8_t* buf);
void hs_sprite_async_fed(void);
void hs_sprite_async_frame(void);
extern const uint8_t* hs_sprite_header_feed;
extern uint32_t hs_sprite_header_size, hs_sprite_header_pos;
extern int hs_sprite_header_thread;
}
namespace {
struct Feed { const uint8_t* buf; uint32_t size; int thread; };
Feed g_feed;
}  // namespace
// For comparing: a file named sprite-async beside the ELF (host: boots) leaves them in the background.
extern "C" { int hs_keep_background_sprite_loads; }

// Background sprite loads with their decode on the drawing thread. The game asks for a
// sprite's frames in the background (SpriteCache.cpp:0x3da): Storm's I/O thread reads
// them and calls SPRITECACHE_DecodeFrameByIndex, whose last step evicts sprites with no
// lock while the drawing thread may be inside the cache (PORTING_LOG, 2026-12-02). Doing
// the whole load on the asking thread fixed that, and on a real PS2 made every sprite
// read block a frame: USB or the network answer in ~10 ms a read, a DVD slower, and town
// stuttered whenever the player moved (2026-12-04). Here the read stays in the
// background; the I/O thread hands the decode to the drawing thread and waits, and the
// drawing thread runs it between frames (hs_video_present) or whenever it waits itself
// (hs_sprite_decodes_run from the wait and critical-section paths), where its own
// same-thread loads decode too. The request completes after the decode, as before, so
// the game sees nothing different. A file sprite-sync beside the ELF goes back to
// loading on the asking thread.
extern "C" { int hs_sync_sprite_loads; volatile int hs_sprite_draw_thread = -1; }
namespace {
struct DecodeJob {
    uint32_t* buf;
    size_t size;
    void* request;
    volatile uint32_t result;
    volatile int done;
};
DecodeJob* volatile g_jobs[32];
hs_mutex* g_jobLock;
unsigned g_jobsRun, g_jobsDirect;
}  // namespace
extern "C" __attribute__((__stdcall__)) uint32_t hs_decode_via_draw_thread(uint32_t* buf, size_t size, void* request) {
    int self = (int)hs_thread_id();
    if (hs_sprite_draw_thread < 0 || self == hs_sprite_draw_thread || !g_jobLock) {
        g_jobsDirect++;
        return hs_SPRITECACHE_DecodeFrameByIndex(buf, size, request);
    }
    DecodeJob job = {buf, size, request, 0, 0};
    for (;;) {  // a free slot (32 at once is far beyond what a frame asks)
        hs_mutex_lock(g_jobLock);
        int slot = -1;
        for (int i = 0; i < 32 && slot < 0; i++)
            if (!g_jobs[i]) slot = i;
        if (slot >= 0) g_jobs[slot] = &job;
        hs_mutex_unlock(g_jobLock);
        if (slot >= 0) break;
        hs_sleep_ms(1);
    }
    while (!job.done) hs_sleep_ms(1);
    return job.result;
}
// On the drawing thread: run the decodes the I/O thread handed over. Anywhere else: nothing.
extern "C" void hs_sprite_decodes_run(void) {
    if (!g_jobLock || (int)hs_thread_id() != hs_sprite_draw_thread) return;
    for (int i = 0; i < 32; i++) {
        DecodeJob* job = g_jobs[i];
        if (!job) continue;
        job->result = hs_SPRITECACHE_DecodeFrameByIndex(job->buf, job->size, job->request);
        hs_mutex_lock(g_jobLock);
        g_jobs[i] = nullptr;
        hs_mutex_unlock(g_jobLock);
        job->done = 1;
        g_jobsRun++;
    }
}
// From hs_video_present: this is the drawing thread; and the frame's queued decodes.
extern "C" void hs_bg_frame(void);
extern "C" void hs_sprite_frame_boundary(void) {
    if (hs_sprite_draw_thread < 0) {
        g_jobLock = hs_mutex_create();
        hs_sprite_draw_thread = (int)hs_thread_id();
        hs_log("sprite loads: read in the background, decoded on the drawing thread (thread %d)%s", hs_sprite_draw_thread,
               hs_sync_sprite_loads ? "; off: sprite-sync" : "");
    }
    hs_sprite_decodes_run();
    hs_bg_frame();  // storm_decompress.cpp: the background readers' unpacking starts a new ration
    hs_sprite_async_frame();
    hs_tile_prefetch_frame();  // tile_prefetch.cpp: tiles read ahead go into the tile cache
    static unsigned s_frames;
    if (++s_frames % 1000 == 0 && (g_jobsRun || g_jobsDirect))
        hs_log("sprite loads: %u decodes handed to the drawing thread, %u run where they finished", g_jobsRun, g_jobsDirect);
}
// The cache entry a decode is filling (pDecodeState->pCacheEntry, at +0x94), while the
// decode's output is being allocated: sprites may be evicted to make room for it, and
// this one has to be left alone (d2cmp.cpp, hs_sprite_make_room).
extern "C" { void* volatile hs_sprite_decoding_entry; }
namespace {
struct DecodingEntry {
    void* prev;
    explicit DecodingEntry(const void* state) : prev(hs_sprite_decoding_entry) {
        void* e = nullptr;
        if (state) memcpy(&e, (const char*)state + 0x94, sizeof e);
        hs_sprite_decoding_entry = e;
    }
    ~DecodingEntry() { hs_sprite_decoding_entry = prev; }
};
}  // namespace

namespace D2CMP::SRC::Codec {
HS_CODEC_CC void* CODEC_DecompressAllFrames(uint32_t* pdwCompressedData, D2PoolManagerStrc* pMemory, int32_t nReadSize,
                                            uint8_t* pCelHeader, D2CelDecodeStateStrc* pDecodeState, int32_t nStartFrame,
                                            int32_t nFrameCount, size_t* pnSize, char* szFileName) {
    DecodingEntry decoding(pDecodeState);
    {
        // A decode off the drawing thread ends by charging the sprite cache and evicting
        // (SPRITECACHE_DecodeFrameByIndex -> SPRITECACHE_FreeMemory): counted, and whether
        // the drawing thread was inside the cache at the time (sprite_frame_check.cpp).
        static unsigned s_off, s_overlap;
        int me = (int)hs_thread_id(), mainId = hs_sprite_main_thread;
        if (mainId && me != mainId) {
            s_off++;
            bool overlap = hs_sprite_main_depth > 0;
            if (overlap) s_overlap++;
            if ((overlap && (s_overlap <= 6 || !(s_overlap & (s_overlap - 1)))) || s_off == 1 || !(s_off & 1023))
                hs_log("sprite decode on thread %d, not the drawing thread %d%s: %u such decodes, %u of them while it was",
                       me, mainId, overlap ? ", which is inside the sprite cache" : "", s_off, s_overlap);
        }
    }
    uint32_t key[8];
    bool keyed = pnSize && pDecodeState && pdwCompressedData && make_key(key, nReadSize, nStartFrame, nFrameCount, szFileName);
    uint32_t* dirs = keyed ? (uint32_t*)((char*)pDecodeState + 0xc + nStartFrame * 4) : nullptr;
    if (g_pre.on && g_pre.thread == (int)hs_thread_id()) {
        g_pre.on = false;
        uint32_t dirBytes = (uint32_t)nFrameCount * 4;
        if (keyed && !memcmp(key, g_pre.key, sizeof key) && g_pre.size > dirBytes) {
            uint32_t outBytes = g_pre.size - dirBytes;
            memcpy(dirs, (uint8_t*)g_pre.out + outBytes, dirBytes);
            *pnSize = outBytes;
            g_l2Hits++;
            g_pre.unread = nullptr;
            if (++g_skipped % 1024 == 0)
                hs_log("dcc cache: %u sprite loads answered without reading the archive (%u read after all)", g_skipped,
                       g_skipFallback);
            return g_pre.out;
        }
        hs_FreeServerMemory(pMemory, g_pre.out, (char*)"dcc_timing.cpp", __LINE__, 0);
    }
    if (g_pre.unread && g_pre.unread == pdwCompressedData) {  // skipped, but not answered: read it now
        g_pre.unread = nullptr;
        g_skipFallback++;
        hs_orig_ERRORMANAGER_FReadFile(g_pre.file, pdwCompressedData, (uint32_t)nReadSize, nullptr, nullptr, nullptr, 0);
    }
    static unsigned checkLimit = kSelfChecks;
    if (keyed) {
        HitCtx hit = {pMemory, nullptr, 0};
        uint32_t th = now();
        int got = hs_l2_fetch(key, alloc_like_decoder, &hit);
        if (got == 1) { g_l2HitTicks += (uint32_t)(now() - th); g_l2HitBytes += hit.size; }
        uint32_t dirBytes = (uint32_t)nFrameCount * 4;
        if (got != 0) {
            // A hit: the entry is the output, then the direction offsets (the
            // block is dirBytes longer than the output the game is told
            // about). A broken one (overwritten while read) goes back and the
            // sprite is decoded.
            uint8_t* out = (uint8_t*)hit.out;
            if (got == 1 && hit.size > dirBytes) {
                uint32_t outBytes = hit.size - dirBytes;
                memcpy(dirs, out + outBytes, dirBytes);
                *pnSize = outBytes;
                if (++g_l2Hits % 512 == 0)
                    hs_log("dcc cache: %u hits, %u misses; a hit %u us (%u KiB), a store %u us", g_l2Hits, g_l2Misses,
                           (unsigned)(g_l2HitTicks * 1000 / kTicksPerMs / g_l2Hits),
                           (unsigned)((g_l2HitBytes >> 10) / g_l2Hits),
                           (unsigned)(g_l2Misses ? g_l2StoreTicks * 1000 / kTicksPerMs / g_l2Misses : 0));
                if (g_l2Checked < checkLimit) {  // decode it anyway and compare
                    size_t n2 = 0;
                    uint32_t dirsHit[64];
                    memcpy(dirsHit, dirs, dirBytes);
                    void* r2 = hs_orig_CODEC_DecompressAllFrames(pdwCompressedData, pMemory, nReadSize, pCelHeader,
                                                                 pDecodeState, nStartFrame, nFrameCount, &n2, szFileName);
                    g_l2Checked++;
                    bool same = r2 && n2 == outBytes && !memcmp(r2, out, outBytes) && !memcmp(dirsHit, dirs, dirBytes);
                    if (!same) {
                        g_l2Differ++;
                        // Which is wrong? Decode a third time with the game's own whole-table
                        // clear (dcc_clear.cpp) and see which it matches; and where they differ.
                        size_t n3 = 0;
                        uint32_t dirsFresh[64];
                        memcpy(dirsFresh, dirs, dirBytes);
                        hs_dcc_whole_clear = true;
                        void* r3 = hs_orig_CODEC_DecompressAllFrames(pdwCompressedData, pMemory, nReadSize, pCelHeader,
                                                                     pDecodeState, nStartFrame, nFrameCount, &n3, szFileName);
                        hs_dcc_whole_clear = false;
                        uint32_t nDiff = 0, first = 0xffffffff;
                        uint32_t n = r2 && n2 < outBytes ? (uint32_t)n2 : outBytes;
                        for (uint32_t i = 0; r2 && i < n; i++)
                            if (((uint8_t*)r2)[i] != out[i]) { if (!nDiff) first = i; nDiff++; }
                        bool wholeIsFresh = r3 && r2 && n3 == n2 && !memcmp(r3, r2, n2);
                        bool wholeIsCached = r3 && n3 == outBytes && !memcmp(r3, out, outBytes);
                        hs_log("dcc cache differs: %s frames %d+%d, sizes %u/%u, %u bytes differ from %u, dirs %s; the "
                               "whole-clear decode matches %s",
                               szFileName ? szFileName : "?", (int)nStartFrame, (int)nFrameCount, outBytes, (unsigned)n2,
                               nDiff, first, memcmp(dirsHit, dirsFresh, dirBytes) ? "differ" : "same",
                               wholeIsFresh && wholeIsCached ? "both" : wholeIsFresh ? "the fresh decode"
                               : wholeIsCached ? "the cached copy" : "neither");
                        if (r3) hs_FreeServerMemory(pMemory, r3, (char*)"dcc_timing.cpp", __LINE__, 0);
                        memcpy(dirs, dirsFresh, dirBytes);
                    }
                    if (g_l2Checked == checkLimit || (!same && g_l2Differ <= 4))
                        hs_log("dcc cache check: %u of %u hits identical to a fresh decode%s%s", g_l2Checked - g_l2Differ,
                               g_l2Checked, same ? "" : "; differs: ", same ? "" : (szFileName ? szFileName : "?"));
                    if (!same && r2) {  // trust the decoder: keep its output
                        hs_FreeServerMemory(pMemory, out, (char*)"dcc_timing.cpp", __LINE__, 0);
                        *pnSize = n2;
                        return r2;
                    }
                    if (r2) hs_FreeServerMemory(pMemory, r2, (char*)"dcc_timing.cpp", __LINE__, 0);
                    memcpy(dirs, dirsHit, dirBytes);
                    *pnSize = outBytes;
                }
                return out;
            }
            if (out) hs_FreeServerMemory(pMemory, out, (char*)"dcc_timing.cpp", __LINE__, 0);
        }
    }
    uint32_t t0 = now();
    void* r = hs_orig_CODEC_DecompressAllFrames(pdwCompressedData, pMemory, nReadSize, pCelHeader, pDecodeState,
                                                nStartFrame, nFrameCount, pnSize, szFileName);
    if (keyed && r) {
        g_l2Misses++;
        uint32_t ts = now();
        hs_l2_store(key, r, (uint32_t)*pnSize, dirs, (uint32_t)nFrameCount * 4);
        g_l2StoreTicks += (uint32_t)(now() - ts);
    }
    {   // A decode of 40 ms and up, by name: the single decodes a player feels.
        static unsigned s_slow;
        uint32_t us = (uint32_t)((uint64_t)(uint32_t)(now() - t0) * 1000 / kTicksPerMs);
        if (us >= 40000 && s_slow < 300) {
            s_slow++;
            hs_log("slow decode: %s, %u ms, %u KiB in, %u KiB out, %d frames from %d", szFileName ? szFileName : "?",
                   (unsigned)(us / 1000), (unsigned)(nReadSize >> 10), (unsigned)(pnSize ? *pnSize >> 10 : 0), (int)nFrameCount,
                   (int)nStartFrame);
        }
    }
    g_ticks += (uint32_t)(now() - t0);
    g_inBytes += nReadSize > 0 ? (uint32_t)nReadSize : 0;
    g_outBytes += pnSize ? *pnSize : 0;
    count_name(szFileName);
    // Check the shortened clear (dcc_clear.cpp): decode again with the game's
    // whole-table clear and compare. Costs a second decode, kSelfChecks times.
    static unsigned checked, differ;
    static uint64_t ticksShort, ticksWhole;
    if (r && pnSize && checked < kSelfChecks) {
        size_t n2 = 0;
        hs_dcc_whole_clear = true;
        uint32_t t1 = now();
        void* r2 = hs_orig_CODEC_DecompressAllFrames(pdwCompressedData, pMemory, nReadSize, pCelHeader, pDecodeState,
                                                     nStartFrame, nFrameCount, &n2, szFileName);
        ticksWhole += (uint32_t)(now() - t1);
        ticksShort += (uint32_t)(t1 - t0);  // includes the timing wrapper's bookkeeping, a few hundred cycles
        hs_dcc_whole_clear = false;
        if (!r2 || n2 != *pnSize || memcmp(r, r2, n2)) differ++;
        if (r2) hs_FreeServerMemory(pMemory, r2, (char*)"dcc_timing.cpp", __LINE__, 0);
        if (++checked == kSelfChecks || differ == 1)
            hs_log("dcc clear check: %u of %u decodes identical with the whole-table clear; %u us against %u us a decode",
                   checked - differ, checked, (unsigned)(ticksShort * 1000 / kTicksPerMs / checked),
                   (unsigned)(ticksWhole * 1000 / kTicksPerMs / checked));
    }
    if (++g_decodes % 256 == 0) {
        uint64_t us = g_ticks * 1000 / kTicksPerMs;
        hs_log("dcc: %u decodes, %u ms, %u KiB in, %u KiB out: %u us a decode, %u us a KiB out", g_decodes,
               (unsigned)(us / 1000), (unsigned)(g_inBytes >> 10), (unsigned)(g_outBytes >> 10),
               (unsigned)(us / g_decodes), (unsigned)(g_outBytes >> 10 ? us / (g_outBytes >> 10) : 0));
        log_names();
        if (g_l2Hits + g_l2Misses)
            hs_log("dcc cache: %u hits, %u misses since start; a hit %u us (%u KiB), a store %u us", g_l2Hits, g_l2Misses,
                   (unsigned)(g_l2Hits ? g_l2HitTicks * 1000 / kTicksPerMs / g_l2Hits : 0),
                   (unsigned)(g_l2Hits ? (g_l2HitBytes >> 10) / g_l2Hits : 0),
                   (unsigned)(g_l2Misses ? g_l2StoreTicks * 1000 / kTicksPerMs / g_l2Misses : 0));
    }
    return r;
}
}  // namespace D2CMP::SRC::Codec

// The two wraps of the read skip (see Prefetch above).
namespace Fog::Src::AsyncData {
HS_CODEC_CC D2AsyncData_Line0x128* STRUCT_AllocAsyncData_Line0x128(D2PoolManagerStrc* pMemory, char* szText1, int32_t bAsync,
                                                                  uint32_t nFileOffset, size_t nReadSize, void* pReadBuffer,
                                                                  D2AsyncDataCallbackStrc* pCallback, int nPriority,
                                                                  char* szText2, int32_t nLine) {
    void* pfn = nullptr;
    if (pCallback) memcpy(&pfn, pCallback, sizeof pfn);
    // A sprite load asked for in the background runs here instead, on the thread that
    // asked. In the background its decode finishes on Storm's I/O thread, and the
    // decode's last step charges the sprite cache and evicts sprites
    // (SPRITECACHE_DecodeFrameByIndex -> SPRITECACHE_FreeMemory -> SPRITECACHE_EvictEntry,
    // whose list handling takes no lock) while the drawing thread may be in the middle
    // of a cache call of its own: counted on the PS2, 3 of 45 such decodes in one town
    // load (PORTING_LOG, 2026-12-01). The game's own same-thread path is the one its
    // other sprite loads already take (SpriteCache.cpp:0x369).
    if (bAsync && pfn == (void*)&hs_SPRITECACHE_DecodeFrameByIndex && !hs_keep_background_sprite_loads &&
        !hs_sync_sprite_loads) {
        // Fog copies the request (the caller's local) before the read starts.
        void* via = (void*)&hs_decode_via_draw_thread;
        memcpy(pCallback, &via, sizeof via);
        pfn = via;
    }
    if (bAsync && pfn == (void*)&hs_SPRITECACHE_DecodeFrameByIndex && !hs_keep_background_sprite_loads) {
        static unsigned s_count;
        if (!(s_count & s_count++)) hs_log("sprite cache: %u background sprite loads run on the asking thread instead", s_count);
        bAsync = 0;
    }
    // A synchronous sprite load (the game's whole-direction decode request),
    // once the first cache hits (kSelfChecks) have been checked against fresh decodes.
    if (!bAsync && !pReadBuffer && (int)nReadSize > 0 && pfn == (void*)&hs_SPRITECACHE_DecodeFrameByIndex &&
        g_l2Checked >= kSelfChecks && g_l2Differ == 0 && !g_pre.on) {
        uint8_t* celHeader;
        int32_t start, count;
        memcpy(&celHeader, (char*)pCallback + 0x04, sizeof celHeader);
        memcpy(&start, (char*)pCallback + 0x0c, sizeof start);
        memcpy(&count, (char*)pCallback + 0x10, sizeof count);
        uint32_t key[8];
        if (celHeader && make_key(key, (int32_t)nReadSize, start, count, (char*)celHeader + 0xa0)) {
            void* state = nullptr;  // the request's pDecodeState, at +8
            memcpy(&state, (char*)pCallback + 0x08, sizeof state);
            DecodingEntry decoding(state);
            HitCtx hit = {pMemory, nullptr, 0};
            uint32_t th = now();
            int got = hs_l2_fetch(key, alloc_like_decoder, &hit);
            if (got == 1) { g_l2HitTicks += (uint32_t)(now() - th); g_l2HitBytes += hit.size; }
            if (got == 1 && hit.size > (uint32_t)count * 4) {
                g_pre.on = true;
                g_pre.thread = (int)hs_thread_id();
                memcpy(g_pre.key, key, sizeof key);
                g_pre.out = hit.out;
                g_pre.size = hit.size;
                g_pre.skipArmed = true;
                g_pre.want = (uint32_t)nReadSize;
            } else if (got != 0 && hit.out) {
                hs_FreeServerMemory(pMemory, hit.out, (char*)"dcc_timing.cpp", __LINE__, 0);
            }
        }
    }
    // A sprite file kept as read (SpriteCache.cpp:0x379: not a DCC): which, and how big.
    if (nLine == 0x379 && nReadSize >= 32 * 1024) {
        static unsigned s_raw;
        if (s_raw++ < 96) hs_log("sprite cache: kept as read: %s, %u KiB from offset %u", szText1 ? szText1 : "?",
                                 (unsigned)(nReadSize >> 10), (unsigned)nFileOffset);
    }
    // A sprite load whose bytes were read in the background (sprite_async.cpp): its read
    // below is handed them.
    const uint8_t* fed = nullptr;
    if (!bAsync && !pReadBuffer && szText1 && (int)nReadSize > 0 && (nLine == 0x369 || nLine == 0x379)) {
        fed = hs_sprite_async_take(szText1, nFileOffset, (uint32_t)nReadSize, nullptr);
        if (fed) g_feed = {fed, (uint32_t)nReadSize, (int)hs_thread_id()};
    }
    D2AsyncData_Line0x128* r = hs_orig_STRUCT_AllocAsyncData(pMemory, szText1, bAsync, nFileOffset, nReadSize, pReadBuffer,
                                                              pCallback, nPriority, szText2, nLine);
    if (fed) {
        g_feed.buf = nullptr;
        hs_sprite_async_release(fed);
    }
    if (g_pre.on && g_pre.thread == (int)hs_thread_id()) {  // the decode never came: give the frames back
        g_pre.on = false;
        hs_FreeServerMemory(pMemory, g_pre.out, (char*)"dcc_timing.cpp", __LINE__, 0);
    }
    g_pre.skipArmed = false;
    g_pre.unread = nullptr;
    return r;
}
}  // namespace Fog::Src::AsyncData

void hs_main_read_note(D2MPQFileStrc* file, uint32_t bytes, uint32_t ms);
extern "C" volatile int hs_main_reading;
// The calling thread's next read of exactly `size` bytes is answered from `buf` (tile_prefetch.cpp); null takes it back.
extern "C" void hs_file_feed(const void* buf, uint32_t size) {
    if (buf) g_feed = {(const uint8_t*)buf, size, (int)hs_thread_id()};
    else if (g_feed.thread == (int)hs_thread_id()) g_feed.buf = nullptr;
}
namespace Fog::Source::SFile {
HS_CODEC_CC int ERRORMANAGER_FReadFile(D2MPQFileStrc* pFileHandle, void* pOutputBuffer, uint32_t nBytesToRead,
                                       uint32_t* pBytesRead, _OVERLAPPED* lpOverlapped, D2StormAsyncCompletionStrc* pCompletion,
                                       int dwReadFlags) {
    if (g_pre.skipArmed && g_pre.thread == (int)hs_thread_id() && !lpOverlapped && pOutputBuffer &&
        nBytesToRead == g_pre.want) {
        g_pre.skipArmed = false;
        g_pre.unread = pOutputBuffer;
        g_pre.file = pFileHandle;
        if (pBytesRead) memcpy(pBytesRead, &nBytesToRead, sizeof nBytesToRead);
        return 1;
    }
    if (g_feed.buf && g_feed.thread == (int)hs_thread_id() && !lpOverlapped && pOutputBuffer && nBytesToRead == g_feed.size) {
        memcpy(pOutputBuffer, g_feed.buf, nBytesToRead);
        g_feed.buf = nullptr;
        if (pBytesRead) memcpy(pBytesRead, &nBytesToRead, sizeof nBytesToRead);
        hs_sprite_async_fed();
        return 1;
    }
    if (hs_sprite_header_feed && hs_sprite_header_thread == (int)hs_thread_id() && !lpOverlapped && pOutputBuffer &&
        hs_sprite_header_pos + nBytesToRead <= hs_sprite_header_size) {
        memcpy(pOutputBuffer, hs_sprite_header_feed + hs_sprite_header_pos, nBytesToRead);
        hs_sprite_header_pos += nBytesToRead;
        if (pBytesRead) memcpy(pBytesRead, &nBytesToRead, sizeof nBytesToRead);
        return 1;
    }
    // The main thread's own reads, by kind of file (hs_main_reads_report, with the frame
    // report): on the console they were 7.5 s of a fight's 20 (2026-12-06), and not
    // sprites, which the loader thread reads.
    if (hs_sprite_main_thread != (int)hs_thread_id() || lpOverlapped)
        return hs_orig_ERRORMANAGER_FReadFile(pFileHandle, pOutputBuffer, nBytesToRead, pBytesRead, lpOverlapped, pCompletion,
                                              dwReadFlags);
    uint32_t t0 = hs_ticks_ms();
    hs_main_reading = 1;  // storm_decompress.cpp: no ration on the unpacking this thread waits for
    int r = hs_orig_ERRORMANAGER_FReadFile(pFileHandle, pOutputBuffer, nBytesToRead, pBytesRead, lpOverlapped, pCompletion,
                                           dwReadFlags);
    hs_main_reading = 0;
    hs_main_read_note(pFileHandle, nBytesToRead, hs_ticks_ms() - t0);
    return r;
}
}  // namespace Fog::Source::SFile

namespace {
struct ReadKind { char ext[8]; uint32_t ms, n, bytes; };
ReadKind g_readKinds[12];
struct SlowRead { char name[72]; uint32_t ms, bytes; };
SlowRead g_slowReads[4];
}  // namespace
#if defined(__i386__)
#  define HS_STDCALL __attribute__((__stdcall__))
#else
#  define HS_STDCALL
#endif
extern "C" HS_STDCALL int hs_SFileGetFileName(D2MPQFileStrc*, char*, int32_t)
    __asm__("_ZN5Storm6Source5SFile16SFileGetFileNameEP13D2MPQFileStrcPci");
void hs_main_read_note(D2MPQFileStrc* file, uint32_t bytes, uint32_t ms) {
    char name[260] = "";
    hs_SFileGetFileName(file, name, sizeof name);
    const char* dot = strrchr(name, '.');
    char ext[8] = "none";
    if (dot && strlen(dot + 1) < sizeof ext) {
        size_t i = 0;
        for (; dot[1 + i]; i++) ext[i] = (char)(dot[1 + i] | 0x20);
        ext[i] = 0;
    }
    for (ReadKind& k : g_readKinds) {
        if (k.n && strcmp(k.ext, ext)) continue;
        if (!k.n) memcpy(k.ext, ext, sizeof ext);
        k.ms += ms; k.n++; k.bytes += bytes;
        break;
    }
    {   // Who reads spell effects and item pictures on this thread (a few, with the callers).
        static unsigned said[3];
        auto has = [&](const char* word) {
            size_t n = strlen(word);
            for (const char* c = name; *c; c++)
                if (!strncasecmp(c, word, n)) return true;
            return false;
        };
        // Player layers: the first few are the character list's, not a fight's.
        int kind = has("\\items\\flp") ? 0 : has(".ds1") ? 1 : has("\\CHARS\\") ? 2 : -1;
        if (kind >= 0 && ms >= 20 && said[kind]++ >= (kind == 2 ? 8u : 0u) && said[kind] <= (kind == 2 ? 12u : 4u)) {
            hs_log("main thread read: %u bytes of %s, %u ms; callers:", (unsigned)bytes, name, (unsigned)ms);
            hs_backtrace("main thread read");
        }
    }
    SlowRead* least = &g_slowReads[0];
    for (SlowRead& sr : g_slowReads)
        if (sr.ms < least->ms) least = &sr;
    if (ms > least->ms) {
        size_t len = strlen(name), from = len > sizeof least->name - 1 ? len - (sizeof least->name - 1) : 0;
        memcpy(least->name, name + from, len - from + 1);
        least->ms = ms;
        least->bytes = bytes;
    }
}
extern "C" void hs_main_reads_report(void) {
    char line[400];
    int at = snprintf(line, sizeof line, "  main thread's file reads by kind:");
    bool any = false;
    for (ReadKind& k : g_readKinds) {
        if (k.n && k.ms)
            at += snprintf(line + at, sizeof line - (size_t)at, " %s %u ms (%u, %u KiB)", k.ext, (unsigned)k.ms, (unsigned)k.n,
                           (unsigned)(k.bytes >> 10)), any = true;
        k = ReadKind();
    }
    if (any) hs_log("%s", line);
    for (SlowRead& sr : g_slowReads) {
        if (sr.ms >= 20) hs_log("    %u ms for %u bytes of %s", (unsigned)sr.ms, (unsigned)sr.bytes, sr.name);
        sr = SlowRead();
    }
}

// How many sprite decodes so far: the sprite cache's cap watches the rate (d2cmp.cpp).
extern "C" unsigned hs_dcc_decodes(void) { return g_decodes; }
// Running totals for the backend's report of long frames: decodes and the time in
// them, and the time in the second cache's hits and stores, in microseconds.
extern "C" void hs_dcc_totals(uint32_t* decodes, uint32_t* decodeUs, uint32_t* cacheUs) {
    *decodes = g_decodes;
    *decodeUs = (uint32_t)(g_ticks * 1000 / kTicksPerMs);
    *cacheUs = (uint32_t)((g_l2HitTicks + g_l2StoreTicks) * 1000 / kTicksPerMs);
}

