// An overlay's length, remembered.
//
// When a spell effect, aura or hit flash is put on a unit (GFX_AddOverlayToUnit), the
// client asks how long it lasts: GFXUTIL_GetOverlayFrameDelay loads the overlay's
// sprite through SPRITECACHE_GetOrLoadSprite and returns its frame count << 8. That is
// game logic, not drawing, so the background loader can't put the load off; on the
// console each was a read of the header and then the body on the game's thread, 100-450
// ms at the start of a fight, and again whenever the sprite had been evicted (the 36 KiB
// ice cast effect was read in every 10 s of one fight; PORTING_LOG 2026-12-07).
//
// The frame count is a property of the file. The first answer for an overlay id is
// kept, and later asks are answered from it without touching the sprite: the draw then
// finds the sprite missing and the background loader reads it like any other.
// Port wraps: see docs/port/overrides.md.
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#else
#  define HS_FC __attribute__((__fastcall__))
#endif

struct D2UnitStrc;

extern "C" {
HS_FC int32_t hs_orig_OverlayFrameDelay(D2UnitStrc*, void*)
    __asm__("hs_orig__ZN8D2Client6Engine7GfxUtil28GFXUTIL_GetOverlayFrameDelayEP10D2UnitStrcP17D2GfxUnknown_0xa8");
HS_FC int32_t hs_wrap_OverlayFrameDelay(D2UnitStrc*, void*)
    __asm__("_ZN8D2Client6Engine7GfxUtil28GFXUTIL_GetOverlayFrameDelayEP10D2UnitStrcP17D2GfxUnknown_0xa8");
}

namespace {
constexpr uint32_t kIds = 1024;
int32_t g_delay[kIds];
uint32_t g_known, g_asked;
}  // namespace

HS_FC int32_t hs_wrap_OverlayFrameDelay(D2UnitStrc* pUnit, void* pOverlayEntry) {
    uint32_t id;
    memcpy(&id, (const uint8_t*)pOverlayEntry + 4, sizeof id);  // D2GfxUnknown_0xa8::neOverlayId
    g_asked++;
    if (id < kIds && g_delay[id]) {
        if (++g_known % 200 == 0) hs_log("overlays: %u of %u lengths answered from memory", g_known, g_asked);
        return g_delay[id];
    }
    int32_t r = hs_orig_OverlayFrameDelay(pUnit, pOverlayEntry);
    if (id < kIds && r > 1) g_delay[id] = r;  // 1 is "couldn't load": asked again next time
    return r;
}
