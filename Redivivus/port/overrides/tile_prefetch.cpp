// Ground and wall tiles read before they are drawn, off the drawing thread (PS2).
//
// The game reads a tile's pixels the first time the tile is drawn
// (SPRITECACHE_AllocEntry: open the DT1, seek, read the block, close), on the drawing
// thread. On the console's USB stick that is 47 ms a tile: walking onto new ground
// read 160-180 tiles in a 24-26 s window, 7.4-8.5 s of it (PORTING_LOG, 2026-12-06).
// An area's libraries hold 6-11 MB of pixels and a walk uses about 1.4 MB of them, so
// they can't all be read at the loading screen: which tiles is known only room by room.
//
// A room's tiles are known when the room is tiled (DRLGROOMEX_InitTileData, a room or
// two before it comes into view; the wrap in tile_library_trim.cpp calls
// hs_tile_prefetch_room). Its tiles that aren't in the tile cache are queued here in
// file order; a thread reads each block; and once a frame the drawing thread puts the
// finished ones into the cache by calling the game's own SPRITECACHE_AllocEntry with
// the block handed to its read (hs_file_feed, dcc_timing.cpp). A tile drawn before
// its block arrives is read by the game as before. hs_tile_prefetch_drain waits for
// the queue at a loading screen.
//
// A tile record can go while its block is being read (an act change frees unused
// libraries): every finished block's record is looked up again in the loaded
// libraries before it is touched, and hs_tile_prefetch_forget drops the queue.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include "Source/D2CMP/SRC/TileProjects.h"
#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_TP_FC
#  define HS_TP_SC
#else
#  define HS_TP_FC __attribute__((__fastcall__))
#  define HS_TP_SC __attribute__((__stdcall__))
#endif

#if defined(_EE)
struct D2RoomExStrc;
struct D2MPQFileStrc;
struct _OVERLAPPED;
struct D2StormAsyncCompletionStrc;
extern "C" {
HS_TP_SC int hs_tp_AllocEntry(void* pTile, uint32_t dwFlags, uint32_t dwReserved)
    __asm__("_ZN5D2CMP3SRC11SpriteCache22SPRITECACHE_AllocEntryEP22D2TileLibraryEntryStrcjj");
HS_TP_FC int32_t hs_tp_Open(char*, D2MPQFileStrc**) __asm__("_ZN3Fog6Source5SFile22ARCHIVE_OpenD2FileWrapEPcPP13D2MPQFileStrc");
HS_TP_FC void hs_tp_Close(D2MPQFileStrc*) __asm__("_ZN3Fog6Source5SFile23ERRORMANAGER_FCloseFileEP13D2MPQFileStrc");
HS_TP_FC uint32_t hs_tp_Seek(D2MPQFileStrc*, int32_t, int*, uint32_t)
    __asm__("_ZN3Fog6Source5SFile25SFILE_SetFilePointerThunkEP13D2MPQFileStrciPij");
HS_TP_FC int hs_tp_Read(D2MPQFileStrc*, void*, uint32_t, uint32_t*, _OVERLAPPED*, D2StormAsyncCompletionStrc*, int)
    __asm__("hs_orig__ZN3Fog6Source5SFile22ERRORMANAGER_FReadFileEP13D2MPQFileStrcPvjPjP11_OVERLAPPEDP26D2StormAsyncCompletionStrci");
struct HsTpPoint { int32_t x, y; };
HS_TP_SC void* hs_tp_Player(void) __asm__("_ZN8D2Client4UNIT6Player16GetPlayerUnit_UIEv");
HS_TP_SC void* hs_tp_Room(void* unit) __asm__("_ZN8D2Common5Units13UNITS_GetRoomEP10D2UnitStrc");
HS_TP_SC void hs_tp_Coords(void* unit, HsTpPoint* p) __asm__("_ZN8D2Common5Units9GetCoordsEP10D2UnitStrcP8tagPOINT");
void hs_file_feed(const void* buf, uint32_t size);  // dcc_timing.cpp: the calling thread's next read of `size` bytes is this
int hs_heap_room(size_t* freeBytes, size_t* largest) __attribute__((weak));  // backend/ps2/memory.cpp
int hs_tile_prefetch_off;  // a file tile-wait beside the ELF (backend/ps2/main.cpp): tiles read when drawn, as the game does
}

extern "C" int hs_sprite_urgent(void) __attribute__((weak));  // sprite_async.cpp
namespace {
// A tile record (Source/D2Common/D2TileLibraryEntryStrc.h; packed, 0x60 bytes).
constexpr size_t kTileSize = 0x60, kBlockAt = 0x48, kBlockSize = 0x4C, kSubTiles = 0x50, kPath = 0x58, kNode = 0x5C;
template <class T> T get(const void* p, size_t at) { T v; memcpy(&v, (const char*)p + at, sizeof v); return v; }

enum State : uint8_t { kFree, kQueued, kReading, kDone, kFailed };
struct Job {
    void* tile;
    const char* path;  // the record's own string: only read after the record is known to be alive
    uint32_t offset, size;
    uint8_t* buf;
    State state;
};
constexpr int kJobs = 512;
constexpr uint32_t kMostHeld = 192u << 10;  // blocks read and not yet in the cache
Job g_jobs[kJobs];
hs_mutex* g_lock;
hs_cond* g_wake;
uint32_t g_held, g_queued, g_read, g_readBytes, g_readMs, g_placed, g_late, g_stale, g_failed, g_full, g_noRoom, g_rooms, g_gaveWay;
volatile int g_pending;  // queued or being read
// Tiles from the player: the screen reaches about 5-6 tiles each way, and rooms are 8
// tiles, so this is the rooms on screen and those a step off it. At 14 the town's
// arrival read 2.5 MB into the 2 MB cache (99% full, against 20-29% when only what is
// drawn is read) and the game re-read what had been thrown out.
constexpr int32_t kNear = 6;
int32_t g_playerX, g_playerY;  // the player's tile, each frame
bool g_havePlayer;

// Is this record still one of a loaded library's? (The libraries are freed whole.)
bool alive(const void* tile) {
    using namespace D2CMP::SRC;
    for (D2TileProjectStrc* p = TileProjects::gpTileProjectListHead; p; p = p->pNext) {
        D2TileLibraryHeaderStrc* h = p->pTileLibrary;
        if (!h || !h->pTiles) continue;
        const char* first = (const char*)h->pTiles;
        if ((const char*)tile >= first && (const char*)tile < first + (size_t)h->nTiles * kTileSize) return true;
    }
    return false;
}

bool heap_ok(uint32_t n) {
    size_t freeBytes = 0, largest = 0;
    if (!&hs_heap_room || !hs_heap_room(&freeBytes, &largest)) return true;  // a block is held: megabytes are free
    return freeBytes >= (512u << 10) && largest >= n + (128u << 10);
}

void reader(void*) {
    int s_gaveWay = 0;
    hs_thread_raise(hs_thread_native_self(), 1);  // above the drawing thread, like the sprite loader: it only waits
    hs_mutex_lock(g_lock);
    for (;;) {
        // By file, then by place in it: blocks come off the stick in file order.
        Job* job = nullptr;
        for (Job& j : g_jobs) {
            if (j.state != kQueued) continue;
            if (!job || j.path < job->path || (j.path == job->path && j.offset < job->offset)) job = &j;
        }
        if (!job || g_held + job->size > kMostHeld) {
            hs_cond_wait(g_wake, g_lock, job ? 20 : 1000);
            continue;
        }
        // A sprite on screen is waiting for the stick (it is not drawn until its bytes are
        // in): it goes first. In a big fight on the console a sprite read took 57 ms from
        // asking to having, 30 of it reading and the rest behind tiles and sounds
        // (2026-12-10). For half a second at most: a tile drawn before it comes is read
        // by the game's own thread.
        if (&hs_sprite_urgent && s_gaveWay < 25 && hs_sprite_urgent()) {
            s_gaveWay++;
            g_gaveWay++;
            hs_cond_wait(g_wake, g_lock, 20);
            continue;
        }
        s_gaveWay = 0;
        job->state = kReading;
        char path[260];
        strncpy(path, job->path, sizeof path - 1);
        path[sizeof path - 1] = 0;
        uint32_t offset = job->offset, size = job->size;
        g_held += size;
        hs_mutex_unlock(g_lock);
        uint32_t t0 = hs_ticks_ms(), got = 0;
        uint8_t* buf = heap_ok(size) ? (uint8_t*)malloc(size) : nullptr;
        D2MPQFileStrc* file = nullptr;
        if (buf && hs_tp_Open(path, &file) && file) {
            hs_tp_Seek(file, (int32_t)offset, nullptr, 0);
            hs_tp_Read(file, buf, size, &got, nullptr, nullptr, 0);
            hs_tp_Close(file);
        }
        hs_mutex_lock(g_lock);
        if (!buf) g_noRoom++;
        if (buf && got == size) {
            job->buf = buf;
            job->state = kDone;
            g_read++;
            g_readBytes += size;
        } else {
            free(buf);
            g_held -= size;
            job->state = kFailed;
            if (buf) g_failed++;
        }
        g_readMs += hs_ticks_ms() - t0;
        g_pending--;
    }
}

void start() {
    g_lock = hs_mutex_create();
    g_wake = hs_cond_create();
    hs_thread* t = hs_thread_start(reader, nullptr, 32 * 1024);
    if (t) hs_thread_detach(t);
    hs_log("tiles: a room's tiles are read in the background when the room is tiled; a file tile-wait turns it off");
}

bool on() {
    static int s_on = -1;
    if (s_on < 0) {
        hs_mem_info mi = {};
        hs_mem_query(&mi);
        s_on = !hs_tile_prefetch_off && mi.phys_total && mi.phys_total <= (32u << 20);
        if (s_on) start();
    }
    return s_on;
}

// Queues one tile record's block, if it has one and it isn't cached or queued.
void want(void* tile) {
    if (!tile || get<void*>(tile, kNode) || !get<int32_t>(tile, kSubTiles)) return;
    uint32_t size = (uint32_t)get<int32_t>(tile, kBlockSize);
    const char* path = get<const char*>(tile, kPath);
    if (!size || size > (96u << 10) || !path) return;
    Job* spare = nullptr;
    for (Job& j : g_jobs) {
        if (j.state == kFree) { if (!spare) spare = &j; continue; }
        if (j.tile == tile) return;
    }
    if (!spare) { g_full++; return; }
    *spare = Job{tile, path, (uint32_t)get<int32_t>(tile, kBlockAt), size, nullptr, kQueued};
    g_queued++;
    g_pending++;
}

// Finished blocks into the tile cache, on the drawing thread: at most `most` of them
// (each is the game's open and close of the file as well as the copy).
void place(int most) {
    for (Job& j : g_jobs) {
        if (most <= 0) break;
        if (j.state != kDone && j.state != kFailed) continue;
        uint8_t* buf = j.buf;
        void* tile = j.tile;
        uint32_t size = j.size;
        bool done = j.state == kDone;
        j = Job{};
        if (!done) continue;
        g_held -= size;
        // The game's own load of this tile, its read answered from the block. Outside the
        // lock: the cache may evict, and the read wrap logs.
        hs_mutex_unlock(g_lock);
        if (!alive(tile)) g_stale++;
        else if (get<void*>(tile, kNode)) g_late++;  // drawn before the block came: the game read it itself
        else if ((uint32_t)get<int32_t>(tile, kBlockSize) == size) {
            hs_file_feed(buf, size);
            hs_tp_AllocEntry(tile, 1, 0);
            hs_file_feed(nullptr, 0);
            g_placed++;
            most--;
        }
        free(buf);
        hs_mutex_lock(g_lock);
    }
}
}  // namespace

// From the wrap of DRLGROOMEX_InitTileData (tile_library_trim.cpp), after the game's own:
// the room's wall, floor and roof tile arrays (pRoomEx +0x54 pRoomTiles; in it, packed,
// +0x14 three pointer and count pairs; each element 0x30 bytes with its tile record at +0x18).
extern "C" int hs_tile_prefetch_room(D2RoomExStrc* room) {
    if (!room || !on()) return 0;
    const void* grid = get<const void*>(room, 0x54);
    if (!grid) return 0;  // not made ready to draw yet
    // Only rooms about to be seen: every tiled room's tiles are megabytes (29 rooms on
    // arriving in town: 515 tiles, 4.2 MB, into a 2 MB cache that then threw out what
    // was on screen). A room is taken when it comes within kNear tiles of the player
    // (the room's place and size, in tiles, at +0x34), and looked at again until then.
    if (!g_havePlayer) return 0;
    int32_t rx = get<int32_t>(room, 0x34), ry = get<int32_t>(room, 0x38), rw = get<int32_t>(room, 0x3C), rh = get<int32_t>(room, 0x40);
    if (g_playerX < rx - kNear || g_playerX > rx + rw + kNear || g_playerY < ry - kNear || g_playerY > ry + rh + kNear) return 0;
    static bool s_said;
    if (!s_said) {
        s_said = true;
        hs_log("tiles: the player at tile %d,%d; the first room taken is at %d,%d, %dx%d", (int)g_playerX, (int)g_playerY, (int)rx,
               (int)ry, (int)rw, (int)rh);
    }
    hs_mutex_lock(g_lock);
    uint32_t before = g_queued, seen = 0;
    for (int k = 0; k < 3; k++) {
        const char* tiles = get<const char*>(grid, 0x14 + (size_t)k * 8);
        int32_t n = get<int32_t>(grid, 0x18 + (size_t)k * 8);
        if (!tiles || n <= 0 || n > 4096) continue;
        seen += (uint32_t)n;
        for (int32_t i = 0; i < n; i++) want(get<void*>(tiles + (size_t)i * 0x30, 0x18));
    }
    if (g_queued != before) { g_rooms++; hs_cond_broadcast(g_wake); }
    hs_mutex_unlock(g_lock);
    return seen != 0;
}

extern "C" void hs_tile_prefetch_drain(uint32_t ms);
extern "C" void hs_tile_rooms_scan(void);

// Once a frame, from the drawing thread (hs_sprite_frame_boundary, dcc_timing.cpp).
extern "C" void hs_tile_prefetch_frame(void) {
    // The first frame after a long gap (an area loading): what the arrival's rooms queued
    // is waited for here, while the loading screen is still what the player sees.
    static uint32_t s_lastFrame, s_scan;
    uint32_t now = hs_ticks_ms();
    {
        void* player = hs_tp_Player();
        HsTpPoint at = {0, 0};
        g_havePlayer = player && hs_tp_Room(player);
        if (g_havePlayer) {
            hs_tp_Coords(player, &at);
            g_playerX = at.x / 5;  // subtiles to tiles
            g_playerY = at.y / 5;
        }
    }
    bool afterLoad = s_lastFrame && now - s_lastFrame > 1500;
    if (on() && (afterLoad || ++s_scan % 4 == 0)) hs_tile_rooms_scan();  // tile_library_trim.cpp: rooms made ready since
    if (afterLoad) hs_tile_prefetch_drain(8000);
    s_lastFrame = hs_ticks_ms();
    if (!g_lock) return;
    hs_mutex_lock(g_lock);
    place(8);
    hs_cond_broadcast(g_wake);  // room for more
    static uint32_t s_frames;
    if (++s_frames % 250 == 0 && (g_queued || g_stale)) {
        hs_log("tiles read ahead: %u rooms, %u tiles queued, %u read (%u KiB, %u ms), %u put in the cache, %u drawn before they came, "
               "%u of a library that went, %u failed, %u no memory, %u with the queue full; waited %u x 20 ms for sprites on screen",
               g_rooms, g_queued, g_read, g_readBytes >> 10, g_readMs, g_placed, g_late, g_stale, g_failed, g_noRoom, g_full, g_gaveWay);
        g_rooms = g_queued = g_read = g_readBytes = g_readMs = g_placed = g_late = g_stale = g_failed = g_noRoom = g_full = g_gaveWay = 0;
    }
    hs_mutex_unlock(g_lock);
}

// At a loading screen, on the drawing thread: waits (at most `ms`) for what is queued and
// puts it in the cache, so the first frames of an area don't read its tiles one by one.
extern "C" void hs_tile_prefetch_drain(uint32_t ms) {
    if (!g_lock) return;
    uint32_t t0 = hs_ticks_ms(), n0 = g_placed;
    for (;;) {
        hs_mutex_lock(g_lock);
        place(1 << 20);
        hs_cond_broadcast(g_wake);
        int pending = g_pending;
        hs_mutex_unlock(g_lock);
        if (!pending || hs_ticks_ms() - t0 >= ms) break;
        hs_sleep_ms(5);
    }
    if (g_placed != n0) hs_log("tiles read ahead: %u put in the cache at the loading screen, %u ms", g_placed - n0, hs_ticks_ms() - t0);
}

// Libraries are about to be freed (an act change): nothing queued may be touched again.
extern "C" void hs_tile_prefetch_forget(void) {
    if (!g_lock) return;
    hs_mutex_lock(g_lock);
    // A block being read finishes into its job; place() then finds its record gone (alive()).
    for (Job& j : g_jobs)
        if (j.state == kQueued) { j = Job{}; g_pending--; }
    hs_mutex_unlock(g_lock);
}
#else
extern "C" {
int hs_tile_prefetch_off;
int hs_tile_prefetch_room(struct D2RoomExStrc*) { return 0; }
void hs_tile_prefetch_frame(void) {}
void hs_tile_prefetch_drain(uint32_t) {}
void hs_tile_prefetch_forget(void) {}
}
#endif
