// An act change that clears out the act being left, on a small-RAM target.
//
// D2Client's CLIENT_AllocAct loads the new act's tile libraries (DT1 headers,
// D2CMP TileProjects) and then frees the old act. The libraries of every act
// visited stay until the game ends (TileProjects::Free, at shutdown), and the
// tile cache (2 MB) stays full of the old act's floors and walls. With the
// retail heap that is room the next act doesn't have: town-to-town hops ran out
// of memory going from Act 2 to Act 3 (PORTING_LOG, 2026-11-26).
//
// The wrap (CLIENT_AllocAct is called from SCmd.cpp, outside Game.cpp): when an
// act is loaded already, free it first, then
// empty the tile cache (its tiles are the old act's floors and walls), free the
// tile libraries no room uses (see below), and let the generated function load the
// new act's tiles. Then the sprite cache is
// emptied the way the game empties it at shutdown (cancel unfinished loads,
// evict least recently used first), and the PS2 heap holds up to 3 MB at its top for
// the new act's big sprite files. Nothing draws meanwhile:
// this runs from the packet handler, before the loading screen.
//
// The same flush runs when the player is moved a long way in one step, a waypoint or
// a town portal (CLIENT_TeleportUnitToPosition, wrapped below): the caches are full
// of the place just left, and emptied together they leave the heap in one piece for
// the place being loaded. The act and its libraries stay.
// Port wraps: see docs/port/overrides.md.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "Redivivus/port/platform.h"

struct D2DrlgActStrc;
struct D2PoolManagerStrc;

#if defined(HS_FAKE_I386)
#  define HS_FC
#  define HS_SC
#else
#  define HS_FC __attribute__((__fastcall__))
#  define HS_SC __attribute__((__stdcall__))
#endif

extern "C" HS_FC void hs_orig_CLIENT_AllocAct(uint8_t nActNo, int32_t nMapSeed, int32_t nAutomap, uint32_t eLevel)
    __asm__("hs_orig__ZN8D2Client4GAME4Game15CLIENT_AllocActEhiij");
extern D2DrlgActStrc* hs_sgpDrlgAct __asm__("_ZN8D2Client4GAME4Game10sgpDrlgActE");
extern "C" HS_SC void hs_FreeAct(D2DrlgActStrc*) __asm__("_ZN8D2Common7DUNGEON7Dungeon7FreeActEP13D2DrlgActStrc");
extern "C" HS_SC void hs_GFX_InitLRUCache(D2PoolManagerStrc*, uint32_t)
    __asm__("_ZN5D2CMP3SRC11SpriteCache16GFX_InitLRUCacheEP17D2PoolManagerStrcj");
// The sprite cache: its control block (a static of SpriteCache.cpp, globalized
// by rename; nCounter, the number of cached entries, is at +0x24), and the
// game's own pending-load cancel and eviction.
struct D2GfxMemoryStrc;
struct D2SpriteCacheEntryStrc;
extern uint8_t hs_D2CMP_GfxMemory[0x50];
extern "C" HS_SC void hs_SPRITECACHE_CancelPendingLoads() __asm__("_ZN5D2CMP3SRC11SpriteCache30SPRITECACHE_CancelPendingLoadsEv");
extern "C" HS_FC D2SpriteCacheEntryStrc* hs_SPRITECACHE_EvictEntry(D2GfxMemoryStrc*, D2SpriteCacheEntryStrc*, uint32_t)
    __asm__("_ZN5D2CMP3SRC11SpriteCache22SPRITECACHE_EvictEntryEP15D2GfxMemoryStrcP22D2SpriteCacheEntryStrcj");
extern "C" void hs_sprite_cap_reset(void);
extern "C" void hs_tile_cache_empty(void);  // d2cmp.cpp: every cached tile freed, and the cache's node table
extern "C" unsigned hs_tile_libraries_trim(int bFree);  // tile_library_trim.cpp
extern "C" void hs_panel_art_flush(void);  // panel_art_lazy.cpp
extern D2PoolManagerStrc* hs_tile_lru_pool;
// The PS2 heap's hold (backend/ps2/memory.cpp); absent elsewhere.
extern "C" void hs_heap_hold_big(size_t n, uint32_t ms) __attribute__((weak));
extern uint32_t hs_tile_lru_bytes;

namespace {
bool small_ram() {
    hs_mem_info mi = {};
    hs_mem_query(&mi);
    return mi.phys_total && mi.phys_total <= (32u << 20);
}
size_t in_use() {
    hs_mem_info mi = {};
    hs_mem_query(&mi);
    return mi.heap_in_use;
}
}  // namespace

extern "C" size_t hs_fog_sprite_arena_used(void);  // fog_exact_alloc.cpp
namespace { uint32_t g_flushedAt; }
// The tile cache, the tile libraries no room uses and the sprite cache, emptied: at
// an act change, and when the player is moved a long way at once (warp_flush.cpp).
extern "C" void hs_caches_flush(const char* what, size_t before) {
    // The tile cache is emptied, and the tile libraries no room uses are freed
    // (tile_library_trim.cpp). Freeing every library (SPRITECACHE_Init(1), as this
    // did until 2026-12-02) pulled them out from under the game server, which runs
    // in this process, built the new act's levels before this packet arrived, and
    // whose rooms hold pointers to the libraries (pRoomEx->apTiles) and to their
    // tiles: the all-acts sweep faulted in FINDTILE_Lookup under
    // GAME_OnClientRoomChange on arriving in Act 3 (PORTING_LOG, 2026-12-02); on
    // the PS2 the same lookups read freed memory that usually still held the old
    // contents.
    // Then the cache is set up again as the game first did: emptying it alone
    // (LRUCACHE_FreeAll, no fresh node table) halted at the next tile drawn
    // (LRUCache.cpp line 0x9f, no free node) on the first act change it was tried
    // on; why isn't known. The old node table is freed, which the generated
    // re-init leaked (80 KiB an act change).
    hs_tile_cache_empty();
    hs_tile_libraries_trim(1);
    hs_GFX_InitLRUCache(hs_tile_lru_pool, hs_tile_lru_bytes);
    hs_panel_art_flush();
    size_t afterTiles = in_use();
    // Sprites: as SPRITECACHE_ReleaseMemory does at shutdown, evict
    // least recently used first until the cache is empty or an entry is
    // busy (EvictEntry returns null), after cancelling unfinished loads.
    hs_SPRITECACHE_CancelPendingLoads();
    unsigned evicted = 0;
    while (evicted < 0x1400 && hs_SPRITECACHE_EvictEntry((D2GfxMemoryStrc*)hs_D2CMP_GfxMemory, nullptr, 1)) evicted++;
    hs_sprite_cap_reset();  // d2cmp.cpp: a cap raised during a fight goes back now the cache is empty
    uint32_t held, entries;
    memcpy(&held, hs_D2CMP_GfxMemory + 8, 4);      // nUsedMemory
    memcpy(&entries, hs_D2CMP_GfxMemory + 0x0c, 4);  // nCounter
    hs_log("%s, heap in use %u -> %u KiB; %u sprites evicted -> %u KiB (the cache still holds %u KiB in %u entries, the arena %u KiB)",
           what, (unsigned)(before >> 10), (unsigned)(afterTiles >> 10), evicted, (unsigned)(in_use() >> 10), (unsigned)(held >> 10),
           (unsigned)entries, (unsigned)(hs_fog_sprite_arena_used() >> 10));
    g_flushedAt = hs_ticks_ms();
}

namespace D2Client::GAME::Game {
HS_FC void CLIENT_AllocAct(uint8_t nActNo, int32_t nMapSeed, int32_t nAutomap, uint32_t eLevel) {
    if (hs_sgpDrlgAct && hs_tile_lru_bytes && small_ram()) {
        size_t before = in_use();
        hs_FreeAct(hs_sgpDrlgAct);
        hs_sgpDrlgAct = nullptr;
        hs_caches_flush("act change: the old act and its tiles freed", before);
        // The heap is least broken up now: keep up to 3 MB of it whole for the new
        // act's big sprite files (Act 4's Tyrael: 789 and 825 KiB, 1.6 MB together).
        if (hs_heap_hold_big) hs_heap_hold_big(3u << 20, 15000);
    }
    hs_orig_CLIENT_AllocAct(nActNo, nMapSeed, nAutomap, eLevel);
}
}  // namespace D2Client::GAME::Game

// A long warp of the player (the server's SCMD 0x15, a waypoint or portal within the
// act; the Sorceress's Teleport moves a screen at most and is left alone).
struct D2UnitStrc;
struct HsWarpPoint { int32_t x, y; };
extern "C" {
HS_FC void hs_orig_TeleportUnit(D2UnitStrc* pUnit, int32_t nX, int32_t nY, int32_t bWarpFade)
    __asm__("hs_orig__ZN8D2Client4UNIT5CUnit29CLIENT_TeleportUnitToPositionEP10D2UnitStrciii");
HS_SC D2UnitStrc* hs_warp_player(void) __asm__("_ZN8D2Client4UNIT6Player16GetPlayerUnit_UIEv");
HS_SC void hs_warp_coords(D2UnitStrc* unit, HsWarpPoint* p) __asm__("_ZN8D2Common5Units9GetCoordsEP10D2UnitStrcP8tagPOINT");
}
namespace D2Client::UNIT::CUnit {
HS_FC void CLIENT_TeleportUnitToPosition(D2UnitStrc* pUnit, int32_t nX, int32_t nY, int32_t bWarpFade) {
    constexpr int kLongWarp = 150;  // subtiles, x and y together
    if (pUnit && hs_tile_lru_bytes && pUnit == hs_warp_player() && small_ram()) {
        HsWarpPoint at = {};
        hs_warp_coords(pUnit, &at);
        // Not within ten seconds of the last flush: arriving in a new act is a long warp
        // too, and flushing again there threw out the town's sprites as they loaded
        // (Act 4: Tyrael's files, which then found no room the second time).
        bool justFlushed = g_flushedAt && (uint32_t)(hs_ticks_ms() - g_flushedAt) < 10000;
        if (!justFlushed && abs(at.x - nX) + abs(at.y - nY) >= kLongWarp) hs_caches_flush("long warp: the caches emptied", in_use());
    }
    hs_orig_TeleportUnit(pUnit, nX, nY, bWarpFade);
}
}  // namespace D2Client::UNIT::CUnit

