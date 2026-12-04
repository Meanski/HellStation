// Sprites read in the background while the world is drawn (PS2).
//
// The game loads a sprite the moment it is first drawn, on the drawing thread, and
// waits for the read. From a USB stick on a real PS2 a read is ~26 ms for 16 KiB
// (620 KB/s), so every new monster, facing or animation froze the frame: 67 s of
// waiting in a 200 s walk-and-fight, and no cache design at the storage level brought
// that under 38 s, because most of it is data never read before (PORTING_LOG,
// 2026-12-04 (midnight); tools/port/readtrace-sim.py).
//
// The game never draws a sprite "not ready yet": its own background loads are waited
// for when the draw comes (ASYNCDATA_GetResult). An attempt to leave a half-loaded
// block in its cache (2026-12-04) lost monsters and auras: some callers ask once and
// keep the answer (GFXUTIL_GetOverlayFrameDelay gives an overlay one frame of life when
// its sprite isn't there). So here nothing of the game's is ever half-loaded:
//
//  - Only while the world is being drawn (inside ViewDraw2, wrapped), a request for a
//    sprite that isn't in the sprite cache is looked up before the game sees it
//    (hs_sprite_defer, from the SPRITECACHE_GetOrLoadSprite wrap in
//    sprite_frame_check.cpp). What the game would read is worked out the way it does
//    (the file's header entry, the cache's hash, the direction's byte range in the
//    file), and the read is queued for the loader thread here. The request answers
//    "not loaded", which every draw path handles by drawing nothing, and asks again
//    next frame. No cache block, no hash entry, nothing for the game to trip on.
//  - When the bytes are in, the same request is let through. The game's ordinary
//    load then runs, and its one file read is handed the bytes instead of going to
//    the stick (hs_sprite_async_take, from the read wraps in dcc_timing.cpp). The
//    decode is on the drawing thread as always.
//  - A file's header (the first 15 bytes and the direction table) goes the same way:
//    read in the background, then handed to the game's own header loader.
//  - Any request outside the world draw loads at once, as before.
//
// The loader thread opens, seeks, reads and closes through Storm, whose calls take
// its one lock; the read itself runs on Storm's I/O thread like every other.
// A file sprite-wait beside the ELF turns all this off.
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "Redivivus/port/platform.h"
#include "Source/D2CMP/D2CMP.h"
#include "Source/D2CMP/SRC/CelDataHash.h"
#include "Source/D2Client/D2GfxDataStrc.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#  define HS_SC
#else
#  define HS_FC __attribute__((__fastcall__))
#  define HS_SC __attribute__((__stdcall__))
#endif

struct D2GameViewStrc;
struct D2MPQFileStrc;
struct D2GfxHashEntryStrc;
struct _OVERLAPPED;
struct D2StormAsyncCompletionStrc;

extern "C" HS_FC void hs_orig_ViewDraw2(D2GameViewStrc* pGameView) __asm__("hs_orig__ZN8D2Client4GAME4View9ViewDraw2EP14D2GameViewStrc");

extern "C" {
int hs_sprite_async_off;            // set by a file sprite-wait (backend/ps2/main.cpp)
volatile int hs_world_draw_depth;   // inside ViewDraw2
extern volatile int hs_sprite_draw_thread;  // dcc_timing.cpp
}

// The world draw, marked: only requests made inside it may be put off.
namespace D2Client::GAME::View {
HS_FC void ViewDraw2(D2GameViewStrc* pGameView) {
    hs_world_draw_depth = hs_world_draw_depth + 1;
    hs_orig_ViewDraw2(pGameView);
    hs_world_draw_depth = hs_world_draw_depth - 1;
}
}  // namespace D2Client::GAME::View

#if defined(_EE)
extern "C" {
HS_FC int32_t hs_OpenD2File(char*, D2MPQFileStrc**) __asm__("_ZN3Fog6Source5SFile22ARCHIVE_OpenD2FileWrapEPcPP13D2MPQFileStrc");
HS_FC void hs_CloseD2File(D2MPQFileStrc*) __asm__("_ZN3Fog6Source5SFile23ERRORMANAGER_FCloseFileEP13D2MPQFileStrc");
HS_FC uint32_t hs_SizeD2File(D2MPQFileStrc*, unsigned long*) __asm__("_ZN3Fog6Source5SFile25ERRORMANAGER_FGetFileSizeEP13D2MPQFileStrcPm");
HS_FC uint32_t hs_SeekD2File(D2MPQFileStrc*, int32_t, int*, uint32_t)
    __asm__("_ZN3Fog6Source5SFile25SFILE_SetFilePointerThunkEP13D2MPQFileStrciPij");
HS_FC int hs_orig_ReadD2File(D2MPQFileStrc*, void*, uint32_t, uint32_t*, _OVERLAPPED*, D2StormAsyncCompletionStrc*, int)
    __asm__("hs_orig__ZN3Fog6Source5SFile22ERRORMANAGER_FReadFileEP13D2MPQFileStrcPvjPjP11_OVERLAPPEDP26D2StormAsyncCompletionStrci");
HS_FC D2CelDataHashEntryStrc* hs_CelDataFind(D2CelDataHashTableStrc*, char*)
    __asm__("_ZN5D2CMP3SRC11CelDataHash26CELDATAHASH_FindByFilenameEP22D2CelDataHashTableStrcPc");
HS_FC D2GfxHashEntryStrc* hs_GfxHashFind(uint8_t*, D2GfxDataStrc*, int*, uint32_t*, D2CelFileCacheEntryStrc*)
    __asm__("_ZN5D2CMP3SRC7GfxHash26GFXHASH_FindEntryByGfxDataEPhP13D2GfxDataStrcPiPjP23D2CelFileCacheEntryStrc");
HS_SC uint32_t hs_DirectionFrameTableIndex(int32_t, uint32_t) __asm__("_ZN5D2CMP3SRC6CelCmp34CELCMP_GetDirectionFrameTableIndexEij");
// SpriteCache.cpp's statics, globalized by rename (cmake/port.cmake).
int hs_D2CMP_SPRITECACHE_FindOrLoad(char* szName, D2GfxDataStrc* pGfxData);
HS_SC int hs_D2CMP_SPRITECACHE_LoadDC6(char* szName, D2GfxDataStrc* pGfxData, char* szPath);
HS_SC D2CelFileCacheEntryStrc* hs_D2CMP_SPRITECACHE_LoadDCC(char* szPath, char* szName, D2GfxDataStrc* pGfxData);
extern uint8_t hs_D2CMP_gaGfxHashTable[];
extern uint8_t gaCelDataHashTable[];
}

namespace {
// A job is a sprite file read whole (most are 10-20 KiB: every facing of one layer of
// one animation, and the header), or, for a file too big to hold, one direction's bytes.
// A whole file stays after it has been used, least recently asked-for out: the player
// turning, or a sprite decoded again after the sprite cache dropped it, reads nothing.
enum { kFree, kQueued, kLoading, kReady, kFailed };
struct Job {
    volatile int state;
    uint32_t hash, offset, size, got, seq, lastWanted;
    uint8_t* buf;
    bool whole;      // asked for as a whole file (offset 0; size set by the loader)
    bool full;       // a whole job that got the entire file (not just a big file's header)
    int pinned;      // being copied from
    char path[120];
};
constexpr int kJobs = 96;
constexpr uint32_t kBudget = 512u << 10;    // bytes held
constexpr uint32_t kWholeMax = 64u << 10;   // a file up to this size is read whole
constexpr uint32_t kHeaderBytes = 15 + 32 * 4;  // a DCC's header and its direction table at most
// A finished read nobody has asked about for 60 s is dropped; sooner when room is needed
// (the one longest unasked-for, past 1 s).
constexpr uint32_t kKeepFrames = 1500, kMinKeepFrames = 25;
Job g_jobs[kJobs];
hs_mutex* g_lock;
hs_cond* g_wake;
uint32_t g_seq, g_frame, g_bytes;
// counters for the frame log
uint32_t g_deferred, g_queued, g_fed, g_fedHeaders, g_dropped, g_full, g_failed, g_readMs, g_readBytes, g_waitFrames, g_heapShort, g_ranges;

uint32_t fnv(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)(*s | 0x20)) * 16777619u;
    return h;
}

void free_job(Job& j) {
    if (j.buf) { free(j.buf); g_bytes -= j.size; }
    j.buf = nullptr;
    j.state = kFree;
    j.pinned = 0;
}

// With the lock held: room for `bytes` more, dropping finished reads longest unasked-for.
bool make_room(uint32_t bytes) {
    while (g_bytes + bytes > kBudget) {
        Job* old = nullptr;
        for (Job& c : g_jobs)
            if (c.state == kReady && !c.pinned && g_frame - c.lastWanted > kMinKeepFrames &&
                (!old || g_frame - c.lastWanted > g_frame - old->lastWanted))
                old = &c;
        if (!old) return false;
        free_job(*old);
        g_dropped++;
    }
    return true;
}

// With the lock held: finished reads not being copied from are given back. heldOnly:
// only the whole files held for later, not a few KiB waiting for the frame that asked
// for them (dropping those from the request path would have two pending sprites free
// each other's bytes for ever).
uint32_t trim_locked(bool heldOnly) {
    uint32_t before = g_bytes;
    for (Job& j : g_jobs)
        if (j.state == kReady && !j.pinned && (j.whole || !heldOnly)) { free_job(j); g_dropped++; }
    return before - g_bytes;
}
extern "C" int hs_heap_room(size_t* freeBytes, size_t* largest) __attribute__((weak));  // backend/ps2/memory.cpp
bool heap_has(size_t n, size_t freeMin, size_t pieceOver) {
    size_t freeBytes = 0, largest = 0;
    return &hs_heap_room && hs_heap_room(&freeBytes, &largest) && freeBytes >= freeMin && largest >= n + pieceOver;
}
// Two tiers. Roomy (the rule sprite blocks follow, fog_exact_alloc.cpp: 1.5 MB free and
// a 768 KiB piece left over): files are read whole and held. Tight, which is most of the
// time after Act 1 on the retail heap: only the bytes being drawn are read, a few KiB,
// and freed as soon as the game has them; what was held is given back.
bool roomy() { return heap_has(kWholeMax, 1536u << 10, 768u << 10); }
// While the heap holds its largest block back for an act's big files (after every act
// change, for minutes) it reports no room at all: the five-act route loaded 2,082
// sprites the old way for that. A few KiB for a moment fits beside or inside that block.
bool small_ok(size_t n) {
    size_t freeBytes = 0, largest = 0;
    if (!&hs_heap_room) return false;
    if (!hs_heap_room(&freeBytes, &largest)) return n <= kWholeMax;  // a block is held: megabytes are free
    return freeBytes >= (384u << 10) && largest >= n + (128u << 10);
}

void loader(void*) {
    hs_thread_raise(hs_thread_native_self(), 1);  // above the drawing thread, like Storm's I/O thread: it only waits
    hs_mutex_lock(g_lock);
    for (;;) {
        Job* job = nullptr;
        for (Job& j : g_jobs)
            if (j.state == kQueued && (!job || (int32_t)(j.seq - job->seq) < 0)) job = &j;
        if (!job) {
            hs_cond_wait(g_wake, g_lock, 1000);
            continue;
        }
        job->state = kLoading;
        hs_mutex_unlock(g_lock);
        uint32_t t0 = hs_ticks_ms(), got = 0, size = job->size;
        uint8_t* buf = nullptr;
        bool room = true, heapShort = false, full = false;
        D2MPQFileStrc* file = nullptr;
        hs_OpenD2File(job->path, &file);
        if (file) {
            if (job->whole) {
                size = hs_SizeD2File(file, nullptr);
                full = size <= kWholeMax;
                if (!full) size = kHeaderBytes;  // too big to hold: its header only; directions are asked for one by one
            }
            hs_mutex_lock(g_lock);
            room = size && make_room(size);
            // The heap has to have it to spare: if it hasn't (it had when this was
            // queued), the game loads this sprite its old way.
            if (room && !(job->whole ? roomy() : small_ok(size))) {
                heapShort = true;
                room = false;
            }
            if (room) g_bytes += size;
            hs_mutex_unlock(g_lock);
            if (room) buf = (uint8_t*)malloc(size);
            if (buf) {
                if (job->offset) hs_SeekD2File(file, (int32_t)job->offset, nullptr, 0);
                hs_orig_ReadD2File(file, buf, size, &got, nullptr, nullptr, 0);
            }
            hs_CloseD2File(file);
        }
        hs_mutex_lock(g_lock);
        if (room && !buf && file) g_bytes -= size;  // no memory
        // A header asked for by itself (a tight heap) from a file shorter than the most a
        // header can be: what there is, is the file (some layers' files are 62 bytes).
        bool shortHeader = !job->whole && !job->offset && size == kHeaderBytes && got >= 15;
        job->buf = buf;
        if (job->whole) job->size = buf ? size : 0;  // a range keeps its size: it is the job's key
        job->got = got;
        job->full = full;
        if (buf && (got == size || shortHeader)) {
            job->state = kReady;
        } else if (file && !buf && !heapShort) {
            free_job(*job);  // no room just now: it is asked for again
            g_full++;
        } else {
            if (buf) { free(buf); g_bytes -= size; job->buf = nullptr; }
            job->state = kFailed;  // no such file, or a short read: the game's own load deals with it
            g_failed++;
        }
        g_readMs += hs_ticks_ms() - t0;
        g_readBytes += got;
    }
}

void start() {
    g_lock = hs_mutex_create();
    g_wake = hs_cond_create();
    hs_thread* t = hs_thread_start(loader, nullptr, 32 * 1024);
    if (t) hs_thread_detach(t);
    hs_log("sprite loads: read in the background while the world is drawn; a file sprite-wait turns it off");
}

Job* find(const char* path, uint32_t hash, bool whole, uint32_t offset, uint32_t size) {
    for (Job& j : g_jobs)
        if (j.state != kFree && j.hash == hash && j.whole == whole && (whole || (j.offset == offset && j.size == size)) &&
            !strcasecmp(j.path, path))
            return &j;
    return nullptr;
}

// With the lock held. The job for these bytes: the whole file if it is (being) held, else the range.
Job* job_for(const char* path, uint32_t hash, uint32_t offset, uint32_t size) {
    Job* w = find(path, hash, true, 0, 0);
    // An entire file answers for anything in it (and for a header's most, when the file is shorter).
    if (w && (w->state != kReady || w->full || offset + size <= w->got)) return w;
    return find(path, hash, false, offset, size);
}

// 1: the bytes are in. 0: not yet (queued now, or waiting for room). -1: can't be done here, load it the old way.
// whole: read the file whole (and its header with it); else just [offset, offset + size).
int want(const char* path, bool whole, uint32_t offset, uint32_t size) {
    if (strlen(path) >= sizeof g_jobs[0].path) return -1;
    uint32_t hash = fnv(path);
    hs_mutex_lock(g_lock);
    int r = 0;
    Job* j = job_for(path, hash, offset, size);
    if (j) {
        j->lastWanted = g_frame;
        if (j->state == kReady) r = 1;
        else if (j->state == kFailed) { free_job(*j); r = -1; }
        else g_waitFrames++;
    } else {
        Job* slot = nullptr;
        for (Job& c : g_jobs)
            if (c.state == kFree) { slot = &c; break; }
        if (!slot) {  // every slot taken: the finished (or failed) read longest unasked-for goes
            Job* old = nullptr;
            for (Job& c : g_jobs)
                if ((c.state == kReady || c.state == kFailed) && !c.pinned && g_frame - c.lastWanted > kMinKeepFrames &&
                    (!old || g_frame - c.lastWanted > g_frame - old->lastWanted))
                    old = &c;
            if (old) { free_job(*old); g_dropped++; slot = old; }
        }
        if (!slot) {
            g_full++;  // asked again next frame
        } else if (!(whole = whole && roomy()) && (trim_locked(true), !small_ok(size))) {
            g_heapShort++;
            r = -1;  // the heap has nothing to spare even for this: the game's own load, as before
        } else {
            if (!whole) g_ranges++;
            slot->hash = hash; slot->whole = whole; slot->offset = whole ? 0 : offset; slot->size = whole ? 0 : size;
            slot->got = 0; slot->full = false; slot->seq = g_seq++; slot->lastWanted = g_frame; slot->buf = nullptr; slot->pinned = 0;
            strcpy(slot->path, path);
            slot->state = kQueued;
            g_queued++;
            hs_cond_broadcast(g_wake);
        }
    }
    hs_mutex_unlock(g_lock);
    return r;
}
}  // namespace

// The bytes of a finished read, for the game's own read of the same range (dcc_timing.cpp);
// hs_sprite_async_release when that read is over. Null when there are none.
extern "C" const uint8_t* hs_sprite_async_take(const char* path, uint32_t offset, uint32_t size, uint32_t* got) {
    if (!g_lock || !path) return nullptr;
    const uint8_t* r = nullptr;
    hs_mutex_lock(g_lock);
    Job* j = job_for(path, fnv(path), offset, size);
    // got null: the caller will copy `size` bytes, so they must all be there.
    if (j && j->state == kReady && (j->whole ? offset < j->got && (got || offset + size <= j->got) : true)) {
        j->pinned++;
        j->lastWanted = g_frame;
        if (got) *got = j->got - (j->whole ? offset : 0);
        r = j->buf + (j->whole ? offset : 0);
    }
    hs_mutex_unlock(g_lock);
    return r;
}
extern "C" void hs_sprite_async_release(const uint8_t* buf) {
    if (!g_lock || !buf) return;
    hs_mutex_lock(g_lock);
    for (Job& j : g_jobs)
        if (j.state == kReady && j.buf && buf >= j.buf && buf < j.buf + j.size) {
            if (j.pinned > 0) j.pinned--;
            if (!j.whole && !j.pinned) free_job(j);  // one direction of a big file: used once
        }
    hs_mutex_unlock(g_lock);
}

// For the heap's last resort (d2cmp.cpp): what is held here is the cheapest thing to
// lose, read again in the background when next wanted. Bytes given back.
extern "C" uint32_t hs_sprite_async_trim(void) {
    if (!g_lock) return 0;
    hs_mutex_lock(g_lock);
    uint32_t freed = trim_locked(false);
    hs_mutex_unlock(g_lock);
    return freed;
}

// The header reads of the file being opened by SPRITECACHE_LoadDCC below, served from
// a finished read (the read wrap in dcc_timing.cpp).
extern "C" { const uint8_t* hs_sprite_header_feed; uint32_t hs_sprite_header_size, hs_sprite_header_pos; int hs_sprite_header_thread; }

// Once a frame, from the drawing thread (hs_sprite_frame_boundary, dcc_timing.cpp).
extern "C" void hs_sprite_async_frame(void) {
    if (!g_lock) return;
    hs_mutex_lock(g_lock);
    g_frame++;
    int held = 0;
    for (Job& j : g_jobs) {
        if (!j.pinned && ((j.state == kReady && g_frame - j.lastWanted > kKeepFrames) ||
                          (j.state == kFailed && g_frame - j.lastWanted > kMinKeepFrames))) {
            free_job(j);
            g_dropped++;
        }
        if (j.state == kReady) held++;
    }
    if (g_frame % 250 == 0 && (g_deferred || g_queued || g_fed || g_heapShort)) {
        hs_log("sprite loads in the background: %u requests put off (%u frames waited), %u reads (%u KiB, %u ms), %u loads fed "
               "(%u headers), %u dropped for room or age, %u failed, %u times no room, %u loaded the old way (heap short); "
               "%u of the reads not whole files; %d files, %u KiB held",
               g_deferred, g_waitFrames, g_queued, g_readBytes >> 10, g_readMs, g_fed, g_fedHeaders, g_dropped, g_failed, g_full,
               g_heapShort, g_ranges, held, g_bytes >> 10);
        g_deferred = g_queued = g_fed = g_fedHeaders = g_dropped = g_failed = g_full = g_readMs = g_readBytes = g_waitFrames = 0;
        g_heapShort = g_ranges = 0;
    }
    hs_mutex_unlock(g_lock);
}
extern "C" void hs_sprite_async_fed(void) { g_fed++; }

// 1: the sprite isn't in memory and its read is under way: answer "not loaded" this
// frame. 0: go on with the game's load (it is cached, or its bytes are in, or this
// isn't a request that can be put off).
extern "C" int hs_sprite_defer(D2GfxDataStrc* pGfxData) {
    if (hs_sprite_async_off || !hs_world_draw_depth || hs_sprite_draw_thread < 0 ||
        (int)hs_thread_id() != hs_sprite_draw_thread)
        return 0;
    if (!g_lock) start();
    D2GfxDataStrc g;
    memcpy(&g, pGfxData, sizeof g);  // the look-ahead works on a copy: the game's request is left as it came
    char name[260], path[260];
    name[0] = path[0] = 0;
    if (!hs_D2CMP_SPRITECACHE_FindOrLoad(name, &g) || !name[0]) return 0;
    if (!hs_D2CMP_SPRITECACHE_LoadDC6(name, &g, path) || !(g.dwRenderFlags & 1)) return 0;  // not a DCC
    bool fedHeader = false;
    if (!hs_CelDataFind((D2CelDataHashTableStrc*)gaCelDataHashTable, name)) {
        // The file's header isn't known yet: the file is read in the background (whole,
        // unless it is big), then the game's header loader is handed its first bytes.
        int r = want(path, true, 0, kHeaderBytes);
        if (r == 0) { g_deferred++; return 1; }
        if (r < 0) return 0;
        uint32_t got = 0;
        const uint8_t* bytes = hs_sprite_async_take(path, 0, kHeaderBytes, &got);
        if (!bytes) return 0;
        hs_sprite_header_feed = bytes;
        hs_sprite_header_size = got;
        hs_sprite_header_pos = 0;
        hs_sprite_header_thread = (int)hs_thread_id();
        fedHeader = true;
    }
    char path2[260];
    path2[0] = 0;
    memcpy(&g, pGfxData, sizeof g);
    D2CelFileCacheEntryStrc* hdr = hs_D2CMP_SPRITECACHE_LoadDCC(path2, name, &g);
    if (fedHeader) {
        const uint8_t* bytes = hs_sprite_header_feed;
        hs_sprite_header_feed = nullptr;
        hs_sprite_async_release(bytes);
        g_fedHeaders++;
    }
    if (!hdr || (hdr->dwCacheFlags & 1) || !(hdr->dwCacheFlags & 2) || !hdr->nDirections || hdr->nDirections > 32) return 0;
    int dirIdx = 0;
    uint32_t step = 0;
    if (hs_GfxHashFind(hs_D2CMP_gaGfxHashTable, &g, &dirIdx, &step, hdr)) return 0;  // in the sprite cache (or the game's own load of it)
    if (step != 1) return 0;  // several directions a block (not on a small-RAM target): the game's way
    // The frames SPRITECACHE_LoadCelFileAndCache would read for this request.
    uint32_t first;
    eD2UnitType type = g.eUnitType;
    if ((type == UNIT_COUNT && (g.dwFlags & 2)) || type == UNIT_MISSILE || type == UNIT_MONSTER) {
        first = hs_DirectionFrameTableIndex(g.nDirection, hdr->nDirections);
    } else if (type == UNIT_OBJECT) {
        first = 0;
    } else if (type == UNIT_ITEM) {
        first = (uint32_t)g.nDirection;
    } else {
        first = (uint32_t)dirIdx;
    }
    if (first >= hdr->nDirections) return 0;
    uint32_t at = hdr->adwDirectionOffsets[first], size = hdr->adwDirectionOffsets[first + 1] - at;
    uint32_t fileSize = hdr->adwDirectionOffsets[hdr->nDirections];
    if (!size || size > (192u << 10) || at + size > fileSize) return 0;
    int r = want(path, fileSize <= kWholeMax, at, size);
    if (r == 0) { g_deferred++; return 1; }
    return 0;
}
#else
extern "C" {
const uint8_t* hs_sprite_header_feed;
uint32_t hs_sprite_header_size, hs_sprite_header_pos;
int hs_sprite_header_thread;
int hs_sprite_defer(D2GfxDataStrc*) { return 0; }
void hs_sprite_async_frame(void) {}
void hs_sprite_async_fed(void) {}
const uint8_t* hs_sprite_async_take(const char*, uint32_t, uint32_t, uint32_t*) { return nullptr; }
void hs_sprite_async_release(const uint8_t*) {}
uint32_t hs_sprite_async_trim(void) { return 0; }
}
#endif
