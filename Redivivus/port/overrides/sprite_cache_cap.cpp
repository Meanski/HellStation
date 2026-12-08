// On a small-RAM target (the PS2 reports a retail 32 MB) the sprite cache and the
// tile LRU get fixed caps. The game sizes the sprite cache as a third of free RAM clamped to 24-64 MB
// (D2Client UI/Draw.cpp), sized for a PC with a swap file; in the Rogue
// Encampment it held 5.2 MB. Smaller means more re-decoding of sprites, so the
// cap is set by measurement (PORTING_LOG). A port wrap: see docs/port/overrides.md.
#include <cstdint>
#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_D2CMP_CC
#else
#  define HS_D2CMP_CC __attribute__((__stdcall__))
#endif

struct D2PoolManagerStrc;
extern "C" HS_D2CMP_CC void hs_orig_GFX_InitCelDataCache(D2PoolManagerStrc* pMemory, uint32_t dwCacheBytes,
                                                         uint32_t dwUnitCacheBytes, uint32_t dwAvailMemOverride)
    __asm__("hs_orig__ZN5D2CMP3SRC11SpriteCache20GFX_InitCelDataCacheEP17D2PoolManagerStrcjjj");
extern "C" HS_D2CMP_CC void hs_orig_GFX_InitLRUCache(D2PoolManagerStrc* pMemory, uint32_t dwBytes)
    __asm__("hs_orig__ZN5D2CMP3SRC11SpriteCache16GFX_InitLRUCacheEP17D2PoolManagerStrcj");
#if defined(HS_FAKE_I386)
#  define HS_FASTCALL
#else
#  define HS_FASTCALL __attribute__((__fastcall__))
#endif
extern "C" HS_FASTCALL void hs_orig_SOUNDHDR_SetGlobal4(uint32_t nMaxBytes)
    __asm__("hs_orig__ZN8D2Client5Sound8SoundHdr19SOUNDHDR_SetGlobal4Ej");

namespace {
// 2.5 MB, in an arena of its own (fog_exact_alloc.cpp): in the shared heap
// 2.5 MB broke it up (a fight session, 2026-11-20; Act 4's town, 2026-11-28).
// 19% off the fight benchmark against 2 MB (PORTING_LOG, 2026-11-28).
#ifndef HS_SPRITE_CACHE_KIB  // overridable for measuring (compile definition)
#  define HS_SPRITE_CACHE_KIB 2816  // with the arena (fog_exact_alloc.cpp)
#endif
constexpr uint32_t kSmallRamSpriteCache = HS_SPRITE_CACHE_KIB << 10;
// The game gives the LRU a flat 6 MB (D2Client UI/Draw.cpp). It fills as the
// player explores: 1.2-1.3 MB standing in a town, and walking Harrogath's lower
// town took it past the retail heap. Capped, that walk drops to 15 FPS: the cap
// costs speed (PORTING_LOG, 2026-11-19).
#ifndef HS_TILE_LRU_KIB
#  define HS_TILE_LRU_KIB 2048
#endif
constexpr uint32_t kSmallRamTileLru = HS_TILE_LRU_KIB << 10;
// The client's sound sample cache (whole WAVs in main RAM; D2Client
// Sound/SoundHdr.cpp, least recently used first out): the game gives it 10% of
// RAM above 11 MB, at least 3 MB. Full, it evicts or skips loading a sound.
// With sounds replayed from SPU2 (sound_spu_cache.cpp), played sounds count
// nothing here, so it holds sounds loaded and not yet played, and looping ones.
#ifndef HS_SOUND_CACHE_KIB
#  define HS_SOUND_CACHE_KIB 256
#endif
constexpr uint32_t kSmallRamSoundCache = HS_SOUND_CACHE_KIB << 10;
// With the ground drawn by the GS (backend/ps2/video.cpp, the gs-renderer switch) the
// tile cache holds only wall tiles and floors on their way to GS memory: 1,280 KiB of
// its 2,048 go to the sprite cache (and its arena, fog_exact_alloc.cpp).
extern "C" int hs_gs_enabled(void) __attribute__((weak));
// 0 for now: with 1,280 KiB moved the benchmark fight ran in 114.7 s for 121.5, but two
// runs of fights through the acts stormed in Act 3 (670-830 ms frames) and halted in
// Act 4 with the heap in pieces (PORTING_LOG, 2026-12-03).
#ifndef HS_GS_TILE_MEMORY_TO_SPRITES_KIB
#  define HS_GS_TILE_MEMORY_TO_SPRITES_KIB 0
#endif
constexpr uint32_t kGsMoved = (uint32_t)HS_GS_TILE_MEMORY_TO_SPRITES_KIB << 10;
bool gs_ground() { return hs_gs_enabled && hs_gs_enabled(); }
uint32_t sprite_cap() { return kSmallRamSpriteCache + (gs_ground() ? kGsMoved : 0); }
uint32_t tile_cap() { return kSmallRamTileLru - (gs_ground() ? kGsMoved : 0); }
bool small_ram() {
    hs_mem_info mi = {};
    hs_mem_query(&mi);
    return mi.phys_total && mi.phys_total <= (32u << 20);
}
}

namespace D2CMP::SRC::SpriteCache {
void __stdcall GFX_InitCelDataCache(D2PoolManagerStrc* pMemory, uint32_t dwCacheBytes, uint32_t dwUnitCacheBytes,
                                    uint32_t dwAvailMemOverride) {
#if defined(HS_GAME_CACHES_UNCAPPED)
    if (false) {
#else
    if (small_ram() && dwCacheBytes > sprite_cap()) {
#endif
        hs_log("sprite cache: %u KiB asked, capped at %u KiB", (unsigned)(dwCacheBytes >> 10), (unsigned)(sprite_cap() >> 10));
        dwCacheBytes = sprite_cap();
    }
    hs_orig_GFX_InitCelDataCache(pMemory, dwCacheBytes, dwUnitCacheBytes, dwAvailMemOverride);
}
}  // namespace D2CMP::SRC::SpriteCache
// What the game first asked of GFX_InitLRUCache, for setting the tile cache up
// again after an act change empties it (overrides/act_change_flush.cpp).
D2PoolManagerStrc* hs_tile_lru_pool;
uint32_t hs_tile_lru_bytes;
namespace D2CMP::SRC::SpriteCache {
void __stdcall GFX_InitLRUCache(D2PoolManagerStrc* pMemory, uint32_t dwBytes) {
    if (!hs_tile_lru_bytes) hs_tile_lru_pool = pMemory, hs_tile_lru_bytes = dwBytes;
#if defined(HS_GAME_CACHES_UNCAPPED)  // debugging only: the game's own sizes (needs Extended RAM)
    if (false) {
#else
    if (small_ram() && dwBytes > tile_cap()) {
#endif
        hs_log("tile LRU: %u KiB asked, capped at %u KiB", (unsigned)(dwBytes >> 10), (unsigned)(tile_cap() >> 10));
        dwBytes = tile_cap();
    }
    hs_orig_GFX_InitLRUCache(pMemory, dwBytes);
}
}  // namespace D2CMP::SRC::SpriteCache

namespace D2Client::Sound::SoundHdr {
HS_FASTCALL void SOUNDHDR_SetGlobal4(uint32_t nMaxBytes) {
    if (small_ram() && nMaxBytes > kSmallRamSoundCache) {
        hs_log("sound cache: %u KiB asked, capped at %u KiB", (unsigned)(nMaxBytes >> 10), (unsigned)(kSmallRamSoundCache >> 10));
        nMaxBytes = kSmallRamSoundCache;
    }
    hs_orig_SOUNDHDR_SetGlobal4(nMaxBytes);
}
}  // namespace D2Client::Sound::SoundHdr
