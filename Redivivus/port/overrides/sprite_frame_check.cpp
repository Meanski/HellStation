// D2CMP's SPRITECACHE_GetOrLoadSprite, with its frame block checked: if the
// sprite the block points into was freed before the call returned, load again.
//
// The all-acts sweep (Linux UBSan build at the PS2's 32 MB) crashed twice in
// GetDC6OffsetY (CelCmp.cpp), reading through the pDC6Block that
// GFXUTIL_CalcMaxSpriteHeight had just got from this call, at an address no
// longer mapped. The suspicion: after finding the frame, the call goes on to
// load a converted copy of the sprite (LoadSpriteWithConversion ->
// LoadCelAndCache / LoadDCCAndCache), whose cache allocation evicts least
// recently used sprites until the new one fits (SPRITECACHE_AllocEntry2), and
// with the small-RAM 2 MB cap that can be the sprite the block points into. On
// Linux glibc unmaps a large freed block, so the read faults; on the PS2 the
// heap unmaps nothing, so the game would read, and draw, whatever was put there
// next, and a pointer read from it can go anywhere.
//
// While the call runs the exact-size allocator notes what it frees and
// allocates (overrides/fog_exact_alloc.cpp; decoded sprites are all exact-size
// blocks). A block in memory freed and not handed out again: logged, and the
// call made again, which finds the sprite gone from the cache and loads it
// afresh. Still stale: "not loaded", which every caller handles by skipping the
// layer. If the watch lost count (a load with over 256 frees and allocations)
// it can't tell: that is counted in the log and left alone.
// A port wrap: see docs/port/overrides.md.
#include <cstdint>
#include "Source/D2Client/D2GfxDataStrc.h"
#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_D2CMP_CC
#else
#  define HS_D2CMP_CC __attribute__((__stdcall__))
#endif

extern "C" HS_D2CMP_CC int hs_orig_SPRITECACHE_GetOrLoadSprite(D2GfxDataStrc* pGfxData, int32_t bCheckOnly,
                                                               int32_t bLoadAsCel)
    __asm__("hs_orig__ZN5D2CMP3SRC11SpriteCache27SPRITECACHE_GetOrLoadSpriteEP13D2GfxDataStrcii");
extern "C" void hs_fog_watch_frees(int on);
extern "C" int hs_fog_freed_while_watched(const void* p);

// Which thread draws (the first to ask for a sprite), and how deep it is inside the
// sprite cache now: a decode finishing on another thread meanwhile changes the cache
// under it (overrides/dcc_timing.cpp counts those).
extern "C" { volatile int hs_sprite_main_thread, hs_sprite_main_depth; }

namespace {
int load_watched(D2GfxDataStrc* g, int32_t bCheckOnly, int32_t bLoadAsCel, int* stale) {
    if (!hs_sprite_main_thread) hs_sprite_main_thread = (int)hs_thread_id();
    bool mine = hs_sprite_main_thread == (int)hs_thread_id();
    hs_fog_watch_frees(1);
    if (mine) hs_sprite_main_depth = hs_sprite_main_depth + 1;
    int r = hs_orig_SPRITECACHE_GetOrLoadSprite(g, bCheckOnly, bLoadAsCel);
    if (mine) hs_sprite_main_depth = hs_sprite_main_depth - 1;
    hs_fog_watch_frees(0);
    *stale = r && g && g->pDC6Block ? hs_fog_freed_while_watched(g->pDC6Block) : 0;
    return r;
}
}  // namespace

// overrides/sprite_async.cpp: while the world is drawn, a sprite that isn't in memory
// is read in the background and this request answers "not loaded" until it is.
extern "C" int hs_sprite_defer(D2GfxDataStrc* pGfxData);
// A monster come into range (sprite_precache_off.cpp): its sprites' files are asked of
// the background loader, and the client's preload is told each is there.
extern "C" int hs_sprite_prefetching;
extern "C" void hs_sprite_prefetch(D2GfxDataStrc* pGfxData);

namespace D2CMP::SRC::SpriteCache {
int __stdcall SPRITECACHE_GetOrLoadSprite(D2GfxDataStrc* pGfxData, int32_t bCheckOnly, int32_t bLoadAsCel) {
    if (hs_sprite_prefetching && pGfxData && !pGfxData->pDC6) {
        hs_sprite_prefetch(pGfxData);
        pGfxData->pDC6Block = nullptr;
        return 1;
    }
    if (pGfxData && !bCheckOnly && !pGfxData->pDC6 && hs_sprite_defer(pGfxData)) {
        pGfxData->pDC6Block = nullptr;
        return 0;
    }
    int stale;
    int r = load_watched(pGfxData, bCheckOnly, bLoadAsCel, &stale);
    if (stale < 0) {
        static unsigned s_lost;
        if (!(++s_lost & (s_lost - 1))) hs_log("sprite frame check: %u loads too busy to check", s_lost);
        return r;
    }
    if (!stale) return r;
    static unsigned s_count;
    s_count++;
    if (s_count <= 16 || !(s_count & (s_count - 1)))
        hs_log("sprite frame check: %u times a frame block was freed during its load (unit type %d class %d "
               "mode %d component %d frame %d, as cel %d)",
               s_count, (int)pGfxData->eUnitType,
               pGfxData->nClassId, pGfxData->nMode, (int)pGfxData->nComponentType, pGfxData->nFrameNumber,
               (int)bLoadAsCel);
    r = load_watched(pGfxData, bCheckOnly, bLoadAsCel, &stale);
    if (stale <= 0) return r;
    hs_log("sprite frame check: stale again; the layer is skipped");
    pGfxData->pDC6Block = nullptr;
    return 0;
}
}  // namespace D2CMP::SRC::SpriteCache
