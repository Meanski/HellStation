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
//
// The first ask of a session still loaded the sprite (65-120 ms for the header and as
// much again for the body, on the console, 2026-12-08). So the answers are kept in a
// file in the save folder (overlay-lengths.bin, 4 KiB): read at the first ask, written
// by a thread of its own a few seconds after a new answer.
// Port wraps: see docs/port/overrides.md.
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <sys/types.h>
// read, write and close by hand: <unistd.h> declares gethostname, and the Linux build's
// forced includes have Winsock's.
extern "C" {
ssize_t read(int, void*, size_t);
ssize_t write(int, const void*, size_t);
int close(int);
}
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#else
#  define HS_FC __attribute__((__fastcall__))
#endif

struct D2UnitStrc;
extern "C" const char* hs_default_root_dir(void);  // per backend

extern "C" {
HS_FC int32_t hs_orig_OverlayFrameDelay(D2UnitStrc*, void*)
    __asm__("hs_orig__ZN8D2Client6Engine7GfxUtil28GFXUTIL_GetOverlayFrameDelayEP10D2UnitStrcP17D2GfxUnknown_0xa8");
HS_FC int32_t hs_wrap_OverlayFrameDelay(D2UnitStrc*, void*)
    __asm__("_ZN8D2Client6Engine7GfxUtil28GFXUTIL_GetOverlayFrameDelayEP10D2UnitStrcP17D2GfxUnknown_0xa8");
}

namespace {
constexpr uint32_t kIds = 1024;
constexpr uint32_t kMagic = 0x314c564f;  // "OVL1"
int32_t g_delay[kIds];
uint32_t g_known, g_asked, g_loaded;
volatile int g_dirty, g_saving;

void file_name(char* out, size_t n) { snprintf(out, n, "%s/overlay-lengths.bin", hs_default_root_dir()); }

void load() {
    char name[160];
    file_name(name, sizeof name);
    int fd = open(name, O_RDONLY);
    if (fd < 0) { hs_log("overlays: no lengths from earlier sessions (%s)", name); return; }
    static int32_t in[kIds + 1];
    int got = (int)read(fd, in, sizeof in);
    close(fd);
    if (got == (int)sizeof in && (uint32_t)in[0] == kMagic)
        for (uint32_t i = 0; i < kIds; i++)
            if (in[i + 1] > 1 && in[i + 1] < (1 << 20) && !(in[i + 1] & 0xff)) { g_delay[i] = in[i + 1]; g_loaded++; }
    hs_log("overlays: %u lengths known from earlier sessions", g_loaded);
}

// Its own thread: a write to the save folder is 50 ms and more on the console.
void saver(void*) {
    while (g_dirty) {
        hs_sleep_ms(5000);  // a fight's new effects come in a bunch: one write for them
        g_dirty = 0;
        static int32_t out[kIds + 1];
        out[0] = (int32_t)kMagic;
        memcpy(out + 1, g_delay, sizeof g_delay);
        char name[160];
        file_name(name, sizeof name);
        // Always the same size, so nothing to cut short (the memory card refuses O_TRUNC).
        int fd = open(name, O_WRONLY | O_CREAT, 0644);
        if (fd >= 0) {
            if (write(fd, out, sizeof out) != (int)sizeof out) hs_log("overlays: lengths not saved (short write)");
            close(fd);
        }
    }
    g_saving = 0;
}
}  // namespace

HS_FC int32_t hs_wrap_OverlayFrameDelay(D2UnitStrc* pUnit, void* pOverlayEntry) {
    static bool s_loaded;
    if (!s_loaded) { s_loaded = true; load(); }
    uint32_t id;
    memcpy(&id, (const uint8_t*)pOverlayEntry + 4, sizeof id);  // D2GfxUnknown_0xa8::neOverlayId
    g_asked++;
    if (id < kIds && g_delay[id]) {
        if (++g_known % 200 == 0) hs_log("overlays: %u of %u lengths answered from memory", g_known, g_asked);
        return g_delay[id];
    }
    uint32_t t0 = hs_ticks_ms();
    int32_t r = hs_orig_OverlayFrameDelay(pUnit, pOverlayEntry);
    uint32_t ms = hs_ticks_ms() - t0;
    if (ms >= 20) hs_log("overlays: %u's length found by loading it, %u ms", (unsigned)id, (unsigned)ms);
    if (id < kIds && r > 1) {  // 1 is "couldn't load": asked again next time
        g_delay[id] = r;
        g_dirty = 1;
        if (!g_saving) { g_saving = 1; hs_thread_detach(hs_thread_start(saver, nullptr, 16 * 1024)); }
    }
    return r;
}
