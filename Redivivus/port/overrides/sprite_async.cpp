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
#include <cstdio>
#include <cstring>
#include <malloc.h>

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

// A request the look-ahead found in the sprite cache is remembered with the hash bucket
// its entry sits in; while nothing has left that bucket, the next draw of it skips the
// look-ahead (which builds the file's name and path and finds its header before it can
// ask the hash: 5% of a fight's work on the console, on top of the game doing the same
// again, 2026-12-06). The two ways out of the hash are wrapped (cmake/port.cmake).
struct D2PoolManagerStrc;
extern "C" {
HS_FC void hs_orig_GfxUnlink(D2PoolManagerStrc*, void*, D2GfxHashEntryStrc*)
    __asm__("hs_orig__ZN5D2CMP3SRC7GfxHash20GFX_UnlinkCacheEntryEP17D2PoolManagerStrcPvP18D2GfxHashEntryStrc");
HS_FC void hs_orig_GfxHashInit(void*) __asm__("hs_orig__ZN5D2CMP3SRC7GfxHash21GFXHASH_InitHashTableEPv");
HS_FC void hs_wrap_GfxUnlink(D2PoolManagerStrc*, void*, D2GfxHashEntryStrc*)
    __asm__("_ZN5D2CMP3SRC7GfxHash20GFX_UnlinkCacheEntryEP17D2PoolManagerStrcPvP18D2GfxHashEntryStrc");
HS_FC void hs_wrap_GfxHashInit(void*) __asm__("_ZN5D2CMP3SRC7GfxHash21GFXHASH_InitHashTableEPv");
}
namespace {
constexpr uint32_t kBuckets = 4096;
uint16_t g_bucketGen[kBuckets];
uint32_t g_hashEpoch = 1;
}  // namespace
HS_FC void hs_wrap_GfxUnlink(D2PoolManagerStrc* pMemory, void* pHashTable, D2GfxHashEntryStrc* pEntry) {
    if (pEntry) {
        uint32_t key;
        memcpy(&key, pEntry, sizeof key);  // nHashKey, the entry's bucket
        g_bucketGen[key % kBuckets]++;
    }
    hs_orig_GfxUnlink(pMemory, pHashTable, pEntry);
}
HS_FC void hs_wrap_GfxHashInit(void* pHashTable) {
    g_hashEpoch++;
    hs_orig_GfxHashInit(pHashTable);
}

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
void hs_file_span(int64_t arcSize, int64_t start, uint32_t bytes, int each) __attribute__((weak));  // backend/posix/files.cpp
int hs_packs_off, hs_pack_check;  // set by files packs-off and pack-check (backend/ps2/main.cpp)
int hs_pack_open(const char* path) __attribute__((weak));  // backend/posix/files.cpp
int64_t hs_pack_read(int fd, int64_t at, void* buf, uint32_t n) __attribute__((weak));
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
    bool iop;        // the file's bytes are in the IOP's memory (buf is null; got is its size)
    uint32_t sum, at;    // of those bytes; where they are in the IOP's ring
    bool lost;           // written over there
    int pinned;      // being copied from
    bool pre;        // asked for ahead of sight only (hs_sprite_prefetch): read after everything on screen
    char path[88];
};
constexpr int kJobs = 640;  // with the IOP's ring each is one facing of one sprite: a fight has hundreds (320 before a pack
                            // read brought every layer's facing with the one asked for)
constexpr uint32_t kBudget = 512u << 10;    // bytes held
constexpr uint32_t kWholeMax = 64u << 10;   // a file up to this size is read whole
// With the IOP's ring (a USB boot): the same. One facing at a time (4 KiB here) was
// tried: 13-17 ms a read on the console's stick against 31-35 for a whole 13-16 KiB
// file (stick-test, 2026-12-05), and eight times as many fit the ring; but units turn,
// and the bench route that reads 105 whole files read 820 facings (PORTING_LOG).
constexpr uint32_t kIopWholeMax = kWholeMax;
constexpr uint32_t kHeaderBytes = 15 + 32 * 4;  // a DCC's header and its direction table at most
// A finished read nobody has asked about for 60 s is dropped; sooner when room is needed
// (the one longest unasked-for, past 1 s).
constexpr uint32_t kKeepFrames = 1500, kMinKeepFrames = 25;
Job g_jobs[kJobs];
hs_mutex* g_lock;
hs_cond* g_wake;
uint32_t g_seq, g_frame, g_bytes;
bool g_pre;  // the drawing thread is asking ahead of sight (hs_sprite_prefetch)
uint32_t g_prefetched;
// Reads that repeat one made in the last minute (the bytes were let go and wanted again):
// by the request's hash, when it was last queued.
struct Seen { uint32_t key, frame; };
Seen g_seen[2048];
uint32_t g_again, g_againDraw, g_newReads;
void note_queued(uint32_t hash, uint32_t offset, bool whole) {
    uint32_t key = (hash ^ (whole ? 0 : offset * 2654435761u)) | 1;
    Seen& e = g_seen[key % 2048];
    if (e.key == key && g_frame - e.frame < 1500) { g_again++; if (!g_pre) g_againDraw++; }
    else g_newReads++;
    e.key = key; e.frame = g_frame;
}
// counters for the frame log
uint32_t g_msOpen, g_msRead, g_msStore, g_msQueued;
uint32_t g_deferred, g_queued, g_fed, g_fedHeaders, g_dropped, g_full, g_failed, g_readMs, g_readBytes, g_waitFrames, g_heapShort, g_ranges;

uint32_t fnv(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)(*s | 0x20)) * 16777619u;
    return h;
}

// Files in the IOP's spare memory (a USB boot: platform.h hs_l2_files). The retail heap
// is in pieces after a few minutes (2 MB free, no piece over 523 KiB on the console,
// 2026-12-05), so whole files were never held and every facing was its own read of
// ~58 ms, most of it fixed cost: a 1 KiB read and a 13 KiB file both come to about two
// 16 KiB fills from the stick. A file is read whole into a buffer that lives for the
// read, copied to the IOP and brought back when the game loads from it (the copy kept
// until the frame ends: the header and a direction are usually wanted together).
// The IOP's store is a ring, written at its head over whatever is there (iop/l2.c).
// What it does is followed here (iop_placed), so a job knows when its bytes have been
// written over without asking. A file used while the head is coming up on it is put in
// again at the head: the files in use stay, the ones no longer drawn go. (First cut,
// oldest out whatever its use and 128 KiB of margin: on the console's 417 KiB a fight
// read 5.4 MB in 250 frames, the same files again and again, 2026-12-05.)
uint32_t g_iopPool, g_iopHead, g_iopFiles, g_iopBad, g_iopFetches, g_iopFetchMs, g_iopAgain;
struct Temp { uint8_t* buf; Job* job; uint32_t seq, size; int pinned; } g_temp;
hs_mutex* g_iopOrder;  // held across a store and its bookkeeping (taken before g_lock): the two threads' stores stay in one order
uint32_t sum_of(const uint8_t* p, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
void iop_key(const Job& j, uint32_t key[8]) {
    key[0] = j.hash; key[1] = 0x454c4946; key[2] = j.got; key[3] = j.sum;
    key[4] = j.offset;
    key[5] = key[6] = key[7] = 0;
}
bool iop_gone(const Job& j) { return j.lost; }

void free_job(Job& j) {
    if (j.buf) { free(j.buf); g_bytes -= j.size; }
    if (j.iop && j.state == kReady && g_iopFiles) g_iopFiles--;
    j.iop = false;
    j.buf = nullptr;
    j.state = kFree;
    j.pinned = 0;
}

// With the lock held: n bytes were sent to the ring for job j. Where the IOP put them
// (its make_room), and whose bytes they went over.
void iop_placed(Job* j, uint32_t n) {
    uint32_t at = g_iopHead;
    if (at + ((n + 63) & ~63u) > g_iopPool) at = 0;
    for (Job& o : g_jobs)
        if (&o != j && o.iop && o.state == kReady && o.at < at + n && at < o.at + o.got) o.lost = true;
    j->at = at;
    j->lost = false;
    g_iopHead = at + ((n + 63) & ~63u);
}
// How far the ring's head is from writing over j.
uint32_t iop_ahead(const Job& j) { return j.at >= g_iopHead ? j.at - g_iopHead : g_iopPool - g_iopHead + j.at; }

// With the lock held: room for `bytes` more, dropping finished reads longest unasked-for.
bool make_room(uint32_t bytes) {
    while (g_bytes + bytes > kBudget) {
        Job* old = nullptr;
        for (Job& c : g_jobs)
            if (c.state == kReady && c.buf && !c.pinned && g_frame - c.lastWanted > kMinKeepFrames &&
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
        if (j.state == kReady && !j.pinned && !j.iop && (j.whole || !heldOnly)) { free_job(j); g_dropped++; }
    uint32_t freed = before - g_bytes;
    if (g_temp.buf && !g_temp.pinned) {
        free(g_temp.buf);
        g_temp.buf = nullptr;
        freed += g_temp.size;
    }
    return freed;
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

Job* find(const char* path, uint32_t hash, bool whole, uint32_t offset, uint32_t size);

// Sprite packs (tools/port/make-packs.py; docs/port/packs.md). A monster's animation is
// four to ten files, one a layer and armour variant, and the game reads one facing of
// each: from the archive that is a read a file, 12 ms on the console's stick before a
// byte comes, and for a file up to 64 KiB all eight facings with it (30 ms for 11 KiB;
// a big fight asked for 5 MB a minute and the stick was busy 80% of the time,
// 2026-12-10). In hellstation.pak beside the archives an animation's files are cut by
// facing and laid side by side: one read brings one facing of every layer, an eighth
// of the bytes. Each file's part goes into the IOP's ring as the facing job it would
// have been, so the rest of this file sees nothing new. A file the pack hasn't got is
// read from the archive as before. A file packs-off beside the ELF turns it off;
// pack-check compares what the pack gave with the archive's bytes.
struct PackGroup { uint32_t key, at, size; };
struct PackHead { uint32_t key, used, size; uint8_t* data; };  // an animation's head as it is in the pack
constexpr int kPackHeads = 12;
constexpr uint32_t kPackFile = 164;  // a file in a head: name[16], size, its first 144 bytes
int g_packFd = -1;
PackGroup* g_packGroups;
uint32_t g_packCount, g_packClock;
PackHead g_packHeads[kPackHeads];  // the loader thread's alone
uint32_t g_packRuns, g_packRunBytes, g_packMs, g_packWith, g_packHeadReads, g_packHeaders, g_packChecked, g_packWrong;
uint32_t word_at(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

// data\global\monsters\FA\TR\FATRLITNUHTH.dcc: the key of its animation ("fanuhth") and
// where the file's name starts. 0: not a monster's layer file.
uint32_t pack_key(const char* path, const char** base) {
    const char* b = strrchr(path, '\\');
    if (!b || b - path < 15 || strlen(b + 1) != 16) return 0;
    b++;
    if (strcasecmp(b + 12, ".dcc") || b[-4] != '\\' || b[-7] != '\\' || strncasecmp(b - 15, "monsters", 8) ||
        strncasecmp(b, b - 6, 2) || strncasecmp(b + 2, b - 3, 2))
        return 0;
    uint32_t h = 2166136261u;
    static const uint8_t kAt[7] = {0, 1, 7, 8, 9, 10, 11};  // token, mode, weapon class
    for (uint8_t i : kAt) h = (h ^ (uint8_t)(b[i] | 0x20)) * 16777619u;
    if (base) *base = b;
    return h;
}
const PackGroup* pack_find(uint32_t key) {
    uint32_t lo = 0, hi = g_packCount;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (g_packGroups[mid].key < key) lo = mid + 1;
        else hi = mid;
    }
    return lo < g_packCount && g_packGroups[lo].key == key ? &g_packGroups[lo] : nullptr;
}
bool pack_has(const char* path) {
    if (g_packFd < 0) return false;
    uint32_t key = pack_key(path, nullptr);
    return key && pack_find(key);
}
void pack_start() {
    if (hs_packs_off || !g_iopPool || !&hs_pack_open || !&hs_pack_read) return;
    char path[160];
    snprintf(path, sizeof path, "%s/hellstation.pak", hs_data_dir());
    int fd = hs_pack_open(path);
    if (fd < 0) return;
    uint32_t h[4] = {};
    PackGroup* groups = nullptr;
    if (hs_pack_read(fd, 0, h, 16) == 16 && h[0] == 0x4b505348 && h[1] == 1 && h[2] && h[2] <= 16384 &&
        (groups = (PackGroup*)malloc(h[2] * sizeof(PackGroup))) &&
        hs_pack_read(fd, 16, groups, h[2] * sizeof(PackGroup)) == (int64_t)(h[2] * sizeof(PackGroup))) {
        g_packGroups = groups;
        g_packCount = h[2];
        g_packFd = fd;
        hs_log("sprite pack: %s, %u animations (%u KiB of index); a file packs-off turns it off", path, (unsigned)h[2],
               (unsigned)(h[2] * sizeof(PackGroup) >> 10));
    } else {
        hs_log("sprite pack: %s is not a pack this build reads", path);
        free(groups);
    }
}
PackHead* pack_head(const PackGroup& g) {
    PackHead* lru = &g_packHeads[0];
    for (PackHead& h : g_packHeads) {
        if (h.data && h.key == g.key) { h.used = ++g_packClock; return &h; }
        if (!h.data || (lru->data && h.used < lru->used)) lru = &h;
    }
    uint32_t n = (g.size + 511) & ~511u;
    if (g.size < 16 || g.size > (16u << 10) || !small_ok(n)) return nullptr;
    uint8_t* d = (uint8_t*)memalign(64, n);
    if (!d) return nullptr;
    bool ok = hs_pack_read(g_packFd, g.at, d, n) >= (int64_t)g.size;
    uint32_t files = ok ? word_at(d) : 0, dirs = ok ? word_at(d + 4) : 0, cof = ok ? word_at(d + 8) : 0;
    if (!ok || !files || files > 64 || !dirs || dirs > 32 || 16 + 8 * dirs + kPackFile * files + cof != g.size) {
        free(d);
        return nullptr;
    }
    g_packHeadReads++;
    free(lru->data);
    *lru = {g.key, ++g_packClock, g.size, d};
    return lru;
}
// What the pack gave against the archive's own bytes (pack-check).
void pack_verify(const char* path, uint32_t offset, const uint8_t* bytes, uint32_t n) {
    D2MPQFileStrc* file = nullptr;
    hs_OpenD2File((char*)path, &file);
    uint8_t* b = file ? (uint8_t*)malloc(n) : nullptr;
    uint32_t got = 0;
    if (b) {
        if (offset) hs_SeekD2File(file, (int32_t)offset, nullptr, 0);
        hs_orig_ReadD2File(file, b, n, &got, nullptr, nullptr, 0);
    }
    if (file) hs_CloseD2File(file);
    g_packChecked++;
    if (!b || got != n || memcmp(b, bytes, n)) {
        if (g_packWrong++ < 16) hs_log("sprite pack: %s at %u, %u bytes: NOT what the archive has", path, (unsigned)offset, (unsigned)n);
    }
    free(b);
}
uint32_t g_packCofs, g_packCofMs;
}  // namespace
// A monster's COF (DATA\GLOBAL\MONSTERS\FA\COF\FANUHTH.COF) out of its animation's head,
// for the game's own load of it (fog_exact_alloc.cpp), which is on the game's thread
// when the monster comes into range: from the archive 67-220 ms each on the console
// (found, read through the windows, unpacked on Storm's thread); here one read of a KiB
// or two. The caller frees it. Null: the archive.
extern "C" uint8_t* hs_pack_cof(const char* path, uint32_t* size) {
    if (g_packFd < 0) return nullptr;
    const char* b = strrchr(path, '\\');
    if (!b || b - path < 16 || strlen(b + 1) != 11) return nullptr;
    b++;
    if (strcasecmp(b + 7, ".cof") || strncasecmp(b - 4, "cof\\", 4) || b[-5] != '\\' || b[-8] != '\\' ||
        strncasecmp(b - 16, "monsters", 8) || strncasecmp(b, b - 7, 2))
        return nullptr;
    uint32_t key = 2166136261u;
    for (int i = 0; i < 7; i++) key = (key ^ (uint8_t)(b[i] | 0x20)) * 16777619u;
    const PackGroup* g = pack_find(key);
    uint32_t n = g ? (g->size + 511) & ~511u : 0;
    if (!g || g->size < 16 || g->size > (16u << 10) || !small_ok(n)) return nullptr;
    uint32_t t0 = hs_ticks_ms();
    uint8_t* d = (uint8_t*)memalign(64, n);
    if (!d) return nullptr;
    bool ok = hs_pack_read(g_packFd, g->at, d, n) >= (int64_t)g->size;
    uint32_t files = ok ? word_at(d) : 0, dirs = ok ? word_at(d + 4) : 0, cof = ok ? word_at(d + 8) : 0;
    if (!ok || !cof || files > 64 || dirs > 32 || 16 + 8 * dirs + kPackFile * files + cof != g->size) {
        free(d);
        return nullptr;
    }
    memmove(d, d + 16 + 8 * dirs + kPackFile * files, cof);
    *size = cof;
    g_packCofs++;
    g_packCofMs += hs_ticks_ms() - t0;
    return d;
}
namespace {
// The loader's job answered from the pack; the lock not held. False: read it from the archive.
bool pack_load(Job* job) {
    const char* base = nullptr;
    uint32_t key = pack_key(job->path, &base);
    const PackGroup* g = key ? pack_find(key) : nullptr;
    if (!g) return false;
    uint32_t t0 = hs_ticks_ms();
    PackHead* h = pack_head(*g);
    if (!h) return false;
    const uint32_t files = word_at(h->data), dirs = word_at(h->data + 4);
    const uint8_t* entries = h->data + 16 + 8 * dirs;
    int mine = -1;
    for (uint32_t i = 0; i < files && mine < 0; i++) {
        const char* name = (const char*)entries + kPackFile * i;
        if (!strncasecmp(name, base, 12) && !name[12]) mine = (int)i;
    }
    if (mine < 0) return false;
    const uint8_t* me = entries + kPackFile * mine;
    const uint32_t fileSize = word_at(me + 16);
    if (job->whole) {  // its header: held here, as a big file's is; its facings are asked for one by one
        uint32_t n = fileSize < kHeaderBytes ? fileSize : kHeaderBytes;
        hs_mutex_lock(g_lock);
        bool room = make_room(n) && small_ok(n);
        if (room) g_bytes += n;
        hs_mutex_unlock(g_lock);
        uint8_t* buf = room ? (uint8_t*)malloc(n) : nullptr;
        if (buf) memcpy(buf, me + 20, n);
        if (buf && hs_pack_check) pack_verify(job->path, 0, buf, n);
        hs_mutex_lock(g_lock);
        if (!buf) {
            if (room) g_bytes -= n;
            free_job(*job);  // no room just now: it is asked for again
            g_full++;
        } else {
            job->buf = buf; job->size = n; job->got = n; job->full = n == fileSize;
            job->state = kReady;
            g_packHeaders++;
        }
        g_packMs += hs_ticks_ms() - t0;
        hs_mutex_unlock(g_lock);
        return true;
    }
    auto facing = [&](const uint8_t* e, uint32_t d, uint32_t* at, uint32_t* len) {
        uint32_t size = word_at(e + 16), a = word_at(e + 20 + 15 + 4 * d), end = d + 1 < dirs ? word_at(e + 20 + 15 + 4 * (d + 1)) : size;
        *at = a;
        *len = end > a && end <= size ? end - a : 0;
    };
    uint32_t d = 0, at = 0, len = 0;
    for (; d < dirs; d++) {
        facing(me, d, &at, &len);
        if (at == job->offset && len == job->size) break;
    }
    if (d == dirs) return false;
    const uint32_t runAt = word_at(h->data + 16 + 8 * d), runLen = word_at(h->data + 20 + 8 * d), n = (runLen + 511) & ~511u;
    size_t freeBytes = 0, largest = 0;
    if (!runLen || runLen > (256u << 10) || !&hs_heap_room || (hs_heap_room(&freeBytes, &largest) && largest < n + (192u << 10)))
        return false;
    uint8_t* buf = (uint8_t*)memalign(64, n);
    if (!buf) return false;
    if (hs_pack_read(g_packFd, runAt, buf, n) < (int64_t)runLen) { free(buf); return false; }
    bool done = false;
    uint32_t pos = 0, with = 0;
    for (uint32_t i = 0; i < files; i++) {
        const uint8_t* e = entries + kPackFile * i;
        facing(e, d, &at, &len);
        if (!len || pos + len > runLen) break;  // not the pack this build reads
        const uint8_t* seg = buf + pos;
        pos += len;
        char p[sizeof job->path];
        strcpy(p, job->path);
        char* b = p + (base - job->path);
        memcpy(b, e, 12);
        b[-3] = (char)e[2];
        b[-2] = (char)e[3];
        Job k = {};
        k.hash = fnv(p); k.got = len; k.sum = sum_of(seg, len); k.offset = at;
        uint32_t ik[8];
        iop_key(k, ik);
        hs_mutex_lock(g_iopOrder);
        hs_mutex_lock(g_lock);
        Job* t = (int)i == mine ? job : find(p, k.hash, false, at, len);
        if (t && t != job) {
            if (t->state == kReady && t->iop && t->lost && !t->pinned && !(g_temp.buf && g_temp.job == t)) { free_job(*t); g_dropped++; }
            else if (t->state != kQueued) { hs_mutex_unlock(g_lock); hs_mutex_unlock(g_iopOrder); continue; }  // there already
        }
        if (!t || t->state == kFree) {
            if (!t)
                for (Job& c : g_jobs)
                    if (c.state == kFree) { t = &c; break; }
            if (!t) { hs_mutex_unlock(g_lock); hs_mutex_unlock(g_iopOrder); continue; }  // every slot taken: read when it is asked for
            t->hash = k.hash; t->whole = false; t->offset = at; t->size = len; t->full = false; t->iop = false;
            t->seq = g_seq++; t->lastWanted = g_frame; t->buf = nullptr; t->pinned = 0; t->pre = true;
            strcpy(t->path, p);
            with++;
        }
        t->state = kLoading;  // the slot is this file's while its bytes go to the IOP
        hs_mutex_unlock(g_lock);
        bool ok = hs_l2_file_store(ik, seg, len) != 0;
        if (ok && hs_pack_check && t == job) pack_verify(p, at, seg, len);
        hs_mutex_lock(g_lock);
        t->got = len;
        iop_placed(t, len);  // the ring moved on whether or not all of it arrived
        if (ok) {
            t->iop = true; t->sum = k.sum; t->state = kReady;
            g_iopFiles++;
        } else if (t == job) {
            t->state = kFailed;
            g_failed++;
        } else {
            free_job(*t);
        }
        if (t == job) done = true;
        hs_mutex_unlock(g_lock);
        hs_mutex_unlock(g_iopOrder);
    }
    free(buf);
    hs_mutex_lock(g_lock);
    if (!done) { job->state = kFailed; g_failed++; }  // the game's own load deals with it
    g_packRuns++;
    g_packRunBytes += runLen;
    g_packWith += with;
    g_packMs += hs_ticks_ms() - t0;
    hs_mutex_unlock(g_lock);
    return true;
}

void loader(void*) {
    hs_thread_raise(hs_thread_native_self(), 1);  // above the drawing thread, like Storm's I/O thread: it only waits
    hs_mutex_lock(g_lock);
    for (;;) {
        Job* job = nullptr;
        for (Job& j : g_jobs)
            if (j.state == kQueued && (!job || (job->pre && !j.pre) || (job->pre == j.pre && (int32_t)(j.seq - job->seq) < 0))) job = &j;
        if (!job) {
            hs_cond_wait(g_wake, g_lock, 1000);
            continue;
        }
        job->state = kLoading;
        hs_mutex_unlock(g_lock);
        if (g_packFd >= 0 && pack_load(job)) {
            hs_mutex_lock(g_lock);
            continue;
        }
        uint32_t t0 = hs_ticks_ms(), got = 0, size = job->size;
        uint8_t* buf = nullptr;
        bool room = true, heapShort = false, full = false, toIop = false;
        D2MPQFileStrc* file = nullptr;
        hs_OpenD2File(job->path, &file);
        uint32_t tOpen = hs_ticks_ms(), tRead = tOpen;
        if (file) {
            if (job->whole) {
                size = hs_SizeD2File(file, nullptr);
                full = size <= (g_iopPool ? kIopWholeMax : kWholeMax);
                if (!full) size = kHeaderBytes;  // too big to hold: its header only; directions are asked for one by one
            }
            hs_mutex_lock(g_lock);
            toIop = g_iopPool && (full || (!job->whole && job->offset));  // whole small files and facings; a big file's header stays here
            room = size && (toIop || make_room(size));
            // The heap has to have it to spare: if it hasn't (it had when this was
            // queued), the game loads this sprite its old way.
            if (room && !(full && !toIop ? roomy() : small_ok(size))) {
                heapShort = true;
                room = false;
            }
            if (room && !toIop) g_bytes += size;
            hs_mutex_unlock(g_lock);
            if (room) buf = (uint8_t*)malloc(size);
            if (buf) {
                // A whole file: where it lies in its archive, so the stick is asked for it
                // in one transfer (hs_file_span, backend/posix/files.cpp). Storm's open
                // file record (D2MPQFileStrc: +0x114 its archive, +0x118 its block entry;
                // D2ArchiveStrc: +0x130 the archive's offset in its file, +0x134 its size;
                // the block entry: position, stored size, size).
                // A part of a file: exactly its bytes when the file is stored as it is
                // (no sector table: the part's place is the file's place plus its offset);
                // of a packed file, each of Storm's reads as it asks (the table, then the
                // sectors), not a 16 KiB window around it.
                bool span = false;
                if (&hs_file_span) {
                    uint32_t arc = 0, blk = 0, w[4] = {}, arcAt = 0, arcSize = 0;
                    memcpy(&arc, (uint8_t*)file + 0x114, 4);
                    memcpy(&blk, (uint8_t*)file + 0x118, 4);
                    if (arc && blk) {
                        memcpy(w, (void*)(uintptr_t)blk, 16);
                        memcpy(&arcAt, (uint8_t*)(uintptr_t)arc + 0x130, 4);
                        memcpy(&arcSize, (uint8_t*)(uintptr_t)arc + 0x134, 4);
                        bool packed = (w[3] & 0xff00) != 0;
                        if (full) {
                            if (w[2] == size && w[1] && w[1] <= kWholeMax + (8u << 10)) {
                                hs_file_span(arcSize, (int64_t)arcAt + w[0], w[1], 0);
                                span = true;
                            }
                        } else if (g_iopPool && w[1] && job->offset + size <= w[2]) {
                            // Storm reads whole 4 KiB sectors of the file: the span is those.
                            uint32_t from = job->offset & ~4095u, to = (job->offset + size + 4095) & ~4095u;
                            if (to > w[2]) to = w[2];
                            if (!packed && w[1] == w[2]) hs_file_span(arcSize, (int64_t)arcAt + w[0] + from, to - from, 0);
                            else hs_file_span(arcSize, (int64_t)arcAt + w[0], w[1], 1);
                            span = true;
                        }
                    }
                }
                if (job->offset) hs_SeekD2File(file, (int32_t)job->offset, nullptr, 0);
                hs_orig_ReadD2File(file, buf, size, &got, nullptr, nullptr, 0);
                if (span) hs_file_span(0, 0, 0, 0);
                tRead = hs_ticks_ms();
            }
            hs_CloseD2File(file);
        }
        uint32_t sum = 0;
        bool inIop = false, sent = false;
        if (toIop && buf && got == size) {
            Job k = {};
            k.hash = job->hash; k.got = got; k.sum = sum = sum_of(buf, got); k.offset = job->offset;
            uint32_t key[8];
            iop_key(k, key);
            hs_mutex_lock(g_iopOrder);
            inIop = hs_l2_file_store(key, buf, got) != 0;
            sent = true;
        }
        if (toIop && buf) { free(buf); buf = nullptr; }
        hs_mutex_lock(g_lock);
        g_msOpen += tOpen - t0;
        g_msRead += tRead > tOpen ? tRead - tOpen : 0;
        g_msStore += tRead > tOpen ? hs_ticks_ms() - tRead : 0;
        if (sent) {  // the ring moved on whether or not all of it arrived
            job->got = got;
            iop_placed(job, got);
            hs_mutex_unlock(g_iopOrder);
        }
        if (inIop) {
            job->buf = nullptr; job->got = got; job->iop = true;
            if (job->whole) { job->size = 0; job->full = true; }  // a facing keeps its size: it is the job's key
            job->sum = sum;
            job->state = kReady;
            g_iopFiles++;
            g_readMs += hs_ticks_ms() - t0;
            g_readBytes += got;
            continue;
        }
        if (toIop && file && room) {  // read short, or the IOP refused it: the game's own load
            job->state = kFailed;
            g_failed++;
            g_readMs += hs_ticks_ms() - t0;
            continue;
        }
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
    g_iopPool = hs_l2_files();
    g_iopOrder = hs_mutex_create();
    pack_start();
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
    if (j && j->state == kReady && j->iop && iop_gone(*j) && !(g_temp.buf && g_temp.job == j && g_temp.pinned)) {
        free_job(*j);  // written over in the IOP: read again
        g_dropped++;
        j = nullptr;
    }
    if (j) {
        j->lastWanted = g_frame;
        if (!g_pre) j->pre = false;  // on screen now: ahead of the rest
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
        } else if (whole && g_iopPool && small_ok(kIopWholeMax)) {
            slot->hash = hash; slot->whole = true; slot->offset = 0; slot->size = 0;
            slot->got = 0; slot->full = false; slot->iop = false; slot->seq = g_seq++; slot->lastWanted = g_frame;
            slot->buf = nullptr; slot->pinned = 0; slot->pre = g_pre;
            strcpy(slot->path, path);
            slot->state = kQueued;
            g_queued++;
            note_queued(slot->hash, slot->offset, slot->whole);
            hs_cond_broadcast(g_wake);
        } else if (!(whole = whole && !g_iopPool && roomy()) && ((g_iopPool ? 0 : trim_locked(true)), !small_ok(size))) {
            g_heapShort++;
            r = -1;  // the heap has nothing to spare even for this: the game's own load, as before
        } else {
            if (!whole) g_ranges++;
            slot->hash = hash; slot->whole = whole; slot->offset = whole ? 0 : offset; slot->size = whole ? 0 : size;
            slot->got = 0; slot->full = false; slot->iop = false; slot->seq = g_seq++; slot->lastWanted = g_frame; slot->buf = nullptr; slot->pinned = 0; slot->pre = g_pre;
            strcpy(slot->path, path);
            slot->state = kQueued;
            g_queued++;
            note_queued(slot->hash, slot->offset, slot->whole);
            hs_cond_broadcast(g_wake);
        }
    }
    hs_mutex_unlock(g_lock);
    return r;
}

// On the drawing thread, the lock not held: the job's file brought back from the IOP
// into g_temp. Null when it can't be (no memory, written over, or not what went in).
const uint8_t* iop_bring(Job* j, uint32_t seq, uint32_t n, const uint32_t key[8], uint32_t sum) {
    uint8_t* buf = (uint8_t*)malloc(n);  // may reach the heap's last resort, which trims here: no lock held
    if (!buf) return nullptr;
    uint32_t t0 = hs_ticks_ms();
    bool ok = hs_l2_file_fetch(key, buf, n) && sum_of(buf, n) == sum;
    g_iopFetchMs += hs_ticks_ms() - t0;
    g_iopFetches++;
    hs_mutex_lock(g_lock);
    if (ok && !g_temp.buf && j->state == kReady && j->iop && j->seq == seq) {
        g_temp = {buf, j, seq, n, 0};
    } else {
        free(buf);
        buf = nullptr;
        if (!ok) {
            g_iopBad++;
            if (j->state == kReady && j->iop && j->seq == seq && !j->pinned) free_job(*j);
        }
    }
    hs_mutex_unlock(g_lock);
    return buf;
}
}  // namespace

// The bytes of a finished read, for the game's own read of the same range (dcc_timing.cpp);
// hs_sprite_async_release when that read is over. Null when there are none.
extern "C" const uint8_t* hs_sprite_async_take(const char* path, uint32_t offset, uint32_t size, uint32_t* got) {
    if (!g_lock || !path) return nullptr;
    const uint8_t* r = nullptr;
    hs_mutex_lock(g_lock);
    Job* j = job_for(path, fnv(path), offset, size);
    if (j && j->state == kReady && j->iop) {
        if (!j->whole) offset = 0;  // a facing: the job is exactly these bytes
        if (!(offset < j->got && (got || offset + size <= j->got))) { hs_mutex_unlock(g_lock); return nullptr; }
        if (!(g_temp.buf && g_temp.job == j && g_temp.seq == j->seq)) {
            if (g_temp.buf && g_temp.pinned) { hs_mutex_unlock(g_lock); return nullptr; }
            if (g_temp.buf) { free(g_temp.buf); g_temp.buf = nullptr; }
            uint32_t key[8], seq = j->seq, n = j->got, sum = j->sum;
            iop_key(*j, key);
            hs_mutex_unlock(g_lock);
            if (!iop_bring(j, seq, n, key, sum)) return nullptr;
            hs_mutex_lock(g_lock);
            if (!(g_temp.buf && g_temp.job == j && g_temp.seq == seq)) { hs_mutex_unlock(g_lock); return nullptr; }
        }
        g_temp.pinned++;
        j->lastWanted = g_frame;
        if (got) *got = g_temp.size - offset;
        r = g_temp.buf + offset;
        // In use and next to be written over: in again at the head (g_temp is pinned).
        bool again = !j->lost && iop_ahead(*j) < g_iopPool / 3;
        uint32_t key[8], n = g_temp.size, seq = j->seq;
        iop_key(*j, key);
        hs_mutex_unlock(g_lock);
        if (again) {
            hs_mutex_lock(g_iopOrder);
            bool ok = hs_l2_file_store(key, r - offset, n) != 0;
            hs_mutex_lock(g_lock);
            if (j->state == kReady && j->iop && j->seq == seq) {
                iop_placed(j, n);
                if (!ok) j->lost = true;
            } else {  // the job went meanwhile: the ring moved on all the same
                Job gone = {};
                iop_placed(&gone, n);
            }
            g_iopAgain++;
            hs_mutex_unlock(g_lock);
            hs_mutex_unlock(g_iopOrder);
        }
        return r;
    }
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
    if (g_temp.buf && buf >= g_temp.buf && buf < g_temp.buf + g_temp.size) {
        if (g_temp.pinned > 0) g_temp.pinned--;
        hs_mutex_unlock(g_lock);
        return;
    }
    for (Job& j : g_jobs)
        if (j.state == kReady && j.buf && buf >= j.buf && buf < j.buf + j.size) {
            if (j.pinned > 0) j.pinned--;
            if (!j.whole && !j.pinned) free_job(j);  // one direction of a big file: used once
        }
    hs_mutex_unlock(g_lock);
}

// A sprite on screen is waiting for its bytes (queued or being read): the tile read-ahead
// lets it have the stick first (tile_prefetch.cpp).
extern "C" int hs_sprite_urgent(void) {
    if (!g_lock) return 0;
    int n = 0;
    hs_mutex_lock(g_lock);
    for (const Job& j : g_jobs)
        if ((j.state == kQueued || j.state == kLoading) && !j.pre && g_frame - j.lastWanted < 3) { n = 1; break; }
    hs_mutex_unlock(g_lock);
    return n;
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

namespace {
struct Memo { uint32_t k1, k2, epoch; uint16_t bucket, gen; };
constexpr uint32_t kMemo = 2048;
Memo g_memo[kMemo];
uint32_t g_memoHits;
}  // namespace

namespace {
// Why a request not in the cache went on to the game's own load (which reads the stick
// on this thread unless the bytes are in): counted by exit, with the last name at each.
uint32_t g_why[9];
char g_whyName[9][40];
int why(int i, const char* name) {
    if (g_pre) return 0;
    static unsigned saidItem;
    if (i != 8 && !strncasecmp(name, "flp", 3) && saidItem++ < 12) hs_log("item picture %s: not put off, reason %d", name, i);
    g_why[i]++;
    size_t n = strlen(name);
    snprintf(g_whyName[i], sizeof g_whyName[i], "%s", n > 38 ? name + n - 38 : name);
    return 0;
}
}  // namespace

// Once a frame, from the drawing thread (hs_sprite_frame_boundary, dcc_timing.cpp).
extern "C" void hs_sprite_async_frame(void) {
    if (!g_lock) return;
    hs_mutex_lock(g_lock);
    g_frame++;
    if (g_temp.buf && !g_temp.pinned) { free(g_temp.buf); g_temp.buf = nullptr; }
    int held = 0;
    for (Job& j : g_jobs) {
        if (!j.pinned && ((j.state == kReady && !j.iop && g_frame - j.lastWanted > kKeepFrames) ||
                          (j.state == kFailed && g_frame - j.lastWanted > kMinKeepFrames))) {
            free_job(j);
            g_dropped++;
        }
        if (j.state == kReady) held++;
    }
    if (g_frame % 250 == 0) {
        static const char* const kWhy[9] = {"no name", "not a DCC or a dropped item", "header can't be read here", "header bytes gone", "header odd",
                                            "several facings a block", "facing out of range", "facing too big", "bytes in"};
        for (int i = 0; i < 9; i++)
            if (g_why[i]) { hs_log("sprite look-ahead: %u not put off, %s (last %s)", g_why[i], kWhy[i], g_whyName[i]); g_why[i] = 0; }
    }
    if (g_frame % 250 == 0 && g_prefetched) {
        hs_log("sprite look-ahead: %u files asked for when their monster came into range", g_prefetched);
        g_prefetched = 0;
    }
    if (g_frame % 250 == 0 && (g_again || g_newReads)) {
        hs_log("sprite reads: %u asked for again within a minute of the last time (%u of them by the draw), %u new", g_again, g_againDraw, g_newReads);
        g_again = g_againDraw = g_newReads = 0;
    }
    if (g_frame % 250 == 0 && (g_packRuns || g_packHeaders || g_packChecked)) {
        hs_log("sprite pack: %u facings read (%u KiB), %u other layers' facings came with them, %u headers, %u heads read, %u ms in all; "
               "checked against the archive %u, wrong %u",
               g_packRuns, g_packRunBytes >> 10, g_packWith, g_packHeaders, g_packHeadReads, g_packMs, g_packChecked, g_packWrong);
        g_packRuns = g_packRunBytes = g_packWith = g_packHeaders = g_packHeadReads = g_packMs = 0;
    }
    if (g_frame % 250 == 0 && g_packCofs) {
        hs_log("sprite pack: %u COFs for the game's thread, %u ms", g_packCofs, g_packCofMs);
        g_packCofs = g_packCofMs = 0;
    }
    if (g_frame % 250 == 0 && g_memoHits) {
        hs_log("sprite look-ahead: %u requests known to be in the cache, skipped", g_memoHits);
        g_memoHits = 0;
    }
    if (g_frame % 250 == 0 && (g_deferred || g_queued || g_fed || g_heapShort)) {
        hs_log("sprite loads in the background: %u requests put off (%u frames waited), %u reads (%u KiB, %u ms), %u loads fed "
               "(%u headers), %u dropped for room or age, %u failed, %u times no room, %u loaded the old way (heap short); "
               "%u of the reads not whole files; %d files, %u KiB held; in the IOP %u files, %u brought back (%u ms in all), %u put in again, %u bad; loader ms: open %u, read %u, close and store %u",
               g_deferred, g_waitFrames, g_queued, g_readBytes >> 10, g_readMs, g_fed, g_fedHeaders, g_dropped, g_failed, g_full,
               g_heapShort, g_ranges, held, g_bytes >> 10, g_iopFiles, g_iopFetches, g_iopFetchMs, g_iopAgain,
               g_iopBad, g_msOpen, g_msRead, g_msStore);
        g_msOpen = g_msRead = g_msStore = 0;
        g_iopFetches = g_iopFetchMs = g_iopBad = g_iopAgain = 0;
        g_deferred = g_queued = g_fed = g_fedHeaders = g_dropped = g_failed = g_full = g_readMs = g_readBytes = g_waitFrames = 0;
        g_heapShort = g_ranges = 0;
    }
    hs_mutex_unlock(g_lock);
}
extern "C" void hs_sprite_async_fed(void) { g_fed++; }

// 1: the sprite isn't in memory and its read is under way: answer "not loaded" this
// frame. 0: go on with the game's load (it is cached, or its bytes are in, or this
// isn't a request that can be put off).
static int defer(D2GfxDataStrc* pGfxData, bool pre);
extern "C" int hs_sprite_defer(D2GfxDataStrc* pGfxData) { return defer(pGfxData, false); }
// A sprite a unit will want soon (a monster come into range, sprite_precache_off.cpp):
// its file is asked of the loader, behind everything on screen, and nothing is loaded
// or decoded here. A big file's facings can't be asked for until its header is in.
extern "C" int hs_sprite_prefetching;
int hs_sprite_prefetching;
extern "C" void hs_sprite_prefetch(D2GfxDataStrc* pGfxData) {
    uint32_t before = g_deferred;
    g_pre = true;
    defer(pGfxData, true);
    g_pre = false;
    g_prefetched += g_deferred - before;
    g_deferred = before;
}
static int defer(D2GfxDataStrc* pGfxData, bool pre) {
    if (hs_sprite_async_off || (!pre && !hs_world_draw_depth) || hs_sprite_draw_thread < 0 ||
        (int)hs_thread_id() != hs_sprite_draw_thread)
        return 0;
    if (!g_lock) start();
    // Found in the cache before, and nothing has left its bucket since: still there.
    uint32_t k1 = 2166136261u, k2 = 5381;
    {
        const uint8_t* p = (const uint8_t*)pGfxData;
        for (uint32_t i = 0; i < 0x30; i++) { k1 = (k1 ^ p[i]) * 16777619u; k2 = k2 * 33 + p[i]; }
        for (uint32_t i = 0x40; i < 0x44; i++) { k1 = (k1 ^ p[i]) * 16777619u; k2 = k2 * 33 + p[i]; }
    }
    Memo& memo = g_memo[k1 % kMemo];
    if (memo.k1 == k1 && memo.k2 == k2 && memo.epoch == g_hashEpoch && memo.gen == g_bucketGen[memo.bucket]) {
        g_memoHits++;
        return 0;
    }
    D2GfxDataStrc g;
    memcpy(&g, pGfxData, sizeof g);  // the look-ahead works on a copy: the game's request is left as it came
    char name[260], path[260];
    name[0] = path[0] = 0;
    if (!hs_D2CMP_SPRITECACHE_FindOrLoad(name, &g) || !name[0]) return why(0, name);
    if (!hs_D2CMP_SPRITECACHE_LoadDC6(name, &g, path)) return why(1, name);
    // A DCC, or an item lying on the ground (items\flp*.dc6, a few KiB each: read on
    // this thread they were 30-115 ms a drop on the console). Other DC6s: the game's way.
    const bool dcc = (g.dwRenderFlags & 1) != 0;
    if (!dcc && !strstr(path, "\\items\\")) return why(1, name);
    bool fedHeader = false;
    if (!hs_CelDataFind((D2CelDataHashTableStrc*)gaCelDataHashTable, name)) {
        // The file's header isn't known yet: the file is read in the background (whole,
        // unless it is big), then the game's header loader is handed its first bytes.
        int r = want(path, true, 0, kHeaderBytes);
        if (r == 0) { g_deferred++; return 1; }
        if (r < 0) return why(2, name);
        uint32_t got = 0;
        const uint8_t* bytes = hs_sprite_async_take(path, 0, kHeaderBytes, &got);
        if (!bytes) return why(3, name);
        if (!dcc) {
            // SPRITECACHE_LoadDCC reads a DC6's 24 bytes, then a pointer for each frame:
            // all of it has to be here, or its second read would start at the file's top.
            uint32_t dirs = 0, frames = 0;
            if (got >= 24) { memcpy(&dirs, bytes + 16, 4); memcpy(&frames, bytes + 20, 4); }
            if (got < 24 || !dirs || dirs > 32 || !frames || frames > 256 || 24 + dirs * frames * 4 > got) {
                hs_sprite_async_release(bytes);
                return why(4, name);
            }
        }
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
    if (!hdr || (hdr->dwCacheFlags & 1) || dcc != ((hdr->dwCacheFlags & 2) != 0) || !hdr->nDirections || hdr->nDirections > 32)
        return why(4, name);
    int dirIdx = 0;
    uint32_t step = 0;
    if (D2GfxHashEntryStrc* in = hs_GfxHashFind(hs_D2CMP_gaGfxHashTable, &g, &dirIdx, &step, hdr)) {
        // In the sprite cache (or the game's own load of it): remembered by its bucket.
        uint32_t key;
        memcpy(&key, in, sizeof key);
        memo.k1 = k1; memo.k2 = k2; memo.epoch = g_hashEpoch;
        memo.bucket = (uint16_t)(key % kBuckets);
        memo.gen = g_bucketGen[memo.bucket];
        return 0;
    }
    if (dcc && step != 1) return why(5, name);  // several directions a block (not on a small-RAM target): the game's way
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
    if (first >= hdr->nDirections) return why(6, name);
    uint32_t at = hdr->adwDirectionOffsets[first], size = hdr->adwDirectionOffsets[first + 1] - at;
    uint32_t fileSize = hdr->adwDirectionOffsets[hdr->nDirections];
    if (!size || size > (192u << 10) || at + size > fileSize) return why(7, name);
    // A file in a pack is asked for a facing at a time, whatever its size: the pack brings
    // that facing of the animation's other layers with it.
    int r = want(path, fileSize <= (g_iopPool ? kIopWholeMax : kWholeMax) && !pack_has(path), at, size);
    if (r == 0) { g_deferred++; return 1; }
    return why(8, name);  // its bytes are in: the game loads it now from memory
}
#else
extern "C" {
const uint8_t* hs_sprite_header_feed;
uint32_t hs_sprite_header_size, hs_sprite_header_pos;
int hs_sprite_header_thread;
int hs_sprite_defer(D2GfxDataStrc*) { return 0; }
int hs_sprite_prefetching;
void hs_sprite_prefetch(D2GfxDataStrc*) {}
void hs_sprite_async_frame(void) {}
void hs_sprite_async_fed(void) {}
const uint8_t* hs_sprite_async_take(const char*, uint32_t, uint32_t, uint32_t*) { return nullptr; }
void hs_sprite_async_release(const uint8_t*) {}
uint32_t hs_sprite_async_trim(void) { return 0; }
uint8_t* hs_pack_cof(const char*, uint32_t*) { return nullptr; }
}
#endif
