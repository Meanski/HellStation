// PS2 backend: GS presentation through gsKit, and input (pad as virtual mouse,
// plus the scripted replay from host:input.txt when it exists).
//
// The game's 8-bit frame is uploaded as a PSMT8 texture (1024 wide, the GS
// buffer-width constraint for 8-bit textures, covering the 800-pixel frame)
// with a 256-entry CT32 CLUT, and drawn scaled to the display mode. Palette and
// gamma changes cost only the 1 KiB CLUT upload. Same path as tools/port/ps2-smoke.
//
// Buffers flip at vertical blank from an interrupt handler instead of with
// gsKit_sync_flip, which spins until the next blank: that rounded every frame up
// to whole fields (20 ms on PAL), so 48 ms of work in Harrogath's lower town
// became 60-80 ms frames (PORTING_LOG, 2026-11-19). Now a present draws into the
// back buffer and marks it ready; the handler displays it at the next blank; the
// next present waits only if that blank hasn't come yet.
#include "Redivivus/port/platform.h"
#include "Redivivus/port/backend/ps2/pad.h"
#include "Redivivus/port/input/controller.h"
#include "Redivivus/port/input/input.h"

#include <cstring>
#include <kernel.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <malloc.h>

extern "C" { int hs_gs_renderer; int hs_gs_menus; }  // set at boot (main.cpp: a file "gs-renderer" beside the ELF)

namespace {
constexpr int kTexW = 1024;
int kTexH = 1024;  // the menus are 800x600; 512 when the GS renderer draws those itself (hs_video_open)
GSGLOBAL* g_gs;
GSTEXTURE g_tex;
int g_frameW, g_frameH;
uint32_t g_frameNo;      // presented frames: the clock for scripts and the pad
uint32_t g_padFrame = ~0u;
hs::input::Script g_script;
hs::input::Controller g_controller;
int g_mouseX = 400, g_mouseY = 300;
bool g_keys[256];

volatile bool g_flipPending;  // a drawn buffer waits for the next vertical blank
int g_flipSema = -1;

int on_vblank(int) {
    if (g_flipPending) {
        gsKit_display_buffer(g_gs);  // show the buffer the last present drew
        g_flipPending = false;
        iSignalSema(g_flipSema);
    }
    ExitHandler();
    return 0;
}

// CSM1 CLUT: entries 8-15 and 16-23 of each 32-entry block are swapped.
uint32_t g_palette[256];  // the game's palette as last presented (0x00RRGGBB)
bool g_drawnOnce, g_hwOpen;
int g_hwQuadsBlend = -1;
uint32_t g_hwFrame = 1;
unsigned clut_slot(unsigned i) { return (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1); }
}  // namespace

void hs_prof_start(void);            // profiler.cpp: no-ops without -DHS_PROFILE
void hs_prof_report(unsigned frame);
uint32_t hs_ps2_frame_no(void);

extern "C" {

int hs_video_open(int width, int height, const char*) {
    if (!g_gs) {
        g_gs = gsKit_init_global();
        g_gs->PSM = GS_PSM_CT24;
        // With the GS renderer the frame buffers are 16-bit, dithered: 1.25 MB of GS memory
        // more for textures (a floor tile is 32 KiB and a screen shows 65 of them).
        if (hs_gs_renderer) { g_gs->PSM = GS_PSM_CT16; g_gs->Dithering = GS_SETTING_ON; }
        g_gs->PSMZ = GS_PSMZ_16S;
        g_gs->ZBuffering = GS_SETTING_OFF;
        g_gs->DoubleBuffering = GS_SETTING_ON;
        dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
        dmaKit_chan_init(DMA_CHANNEL_GIF);
        gsKit_init_screen(g_gs);
        gsKit_mode_switch(g_gs, GS_ONESHOT);

        if (hs_gs_menus) kTexH = 512;  // 512 KiB of GS memory more for textures
        std::memset(&g_tex, 0, sizeof g_tex);
        g_tex.Width = kTexW;
        g_tex.Height = kTexH;
        g_tex.PSM = GS_PSM_T8;
        g_tex.ClutPSM = GS_PSM_CT32;
        g_tex.Filter = GS_FILTER_LINEAR;
        g_tex.Mem = (u32*)memalign(128, gsKit_texture_size_ee(kTexW, kTexH, GS_PSM_T8));
        g_tex.Clut = (u32*)memalign(128, gsKit_texture_size_ee(16, 16, GS_PSM_CT32));
        std::memset(g_tex.Mem, 0, gsKit_texture_size_ee(kTexW, kTexH, GS_PSM_T8));
        g_tex.Vram = gsKit_vram_alloc(g_gs, gsKit_texture_size(kTexW, kTexH, GS_PSM_T8), GSKIT_ALLOC_USERBUFFER);
        g_tex.VramClut = gsKit_vram_alloc(g_gs, gsKit_texture_size(16, 16, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
        hs_log("GS: display %dx%d, frame texture %dx%d PSMT8", g_gs->Width, g_gs->Height, kTexW, kTexH);
        ee_sema_t sema = {};
        sema.init_count = 0;
        sema.max_count = 1;
        g_flipSema = CreateSema(&sema);
        gsKit_add_vsync_handler(on_vblank);
        hs_prof_start();
    }
    g_frameW = width;
    g_frameH = height;
    return 0;
}

void hs_video_set_title(const char*) {}

void hs_video_present(const uint8_t* pixels, int width, int height, int pitch, const uint32_t* palette) {
    if (!g_gs || width != g_frameW || height != g_frameH) hs_video_open(width, height, nullptr);
    for (unsigned i = 0; i < 256; i++) g_palette[i] = palette[i];
    if (!g_hwOpen && (width > kTexW || height > kTexH)) return;
    if (g_hwOpen) {  // this frame was drawn on the GS (hs_gs_quad)
        // The software frame on top, its untouched pixels (index 0) transparent: what the
        // GS doesn't draw yet. Not in the GS-drawn menus (everything there is on the GS).
        if (!hs_gs_menus && width <= kTexW && height <= kTexH) {
            uint8_t* dst = (uint8_t*)g_tex.Mem;
            for (int y = 0; y < height; y++) std::memcpy(dst + y * kTexW, pixels + (ptrdiff_t)y * pitch, (size_t)width);
            u32* clut = (u32*)g_tex.Clut;
            for (unsigned i = 0; i < 256; i++) {
                uint32_t c = palette[i];
                clut[clut_slot(i)] = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16) | (i ? 0x80u << 24 : 0);
            }
            gsKit_texture_upload(g_gs, &g_tex);
            g_gs->PrimAlphaEnable = GS_SETTING_ON;
            gsKit_set_primalpha(g_gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
            g_tex.Filter = GS_FILTER_NEAREST;  // linear would blend the transparent colour into edges
            gsKit_prim_sprite_texture(g_gs, &g_tex, 0, 0, 0, 0, g_gs->Width, g_gs->Height, width, height, 1,
                                      GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0));
            g_tex.Filter = GS_FILTER_LINEAR;
            g_hwQuadsBlend = -1;  // the next quad sets its blend again
        }
        gsKit_queue_exec(g_gs);
        g_flipPending = true;
        g_hwOpen = false;
        g_hwFrame++;
    } else {
    // The previous frame must be on screen before its buffer becomes the back buffer.
    while (g_flipPending) WaitSema(g_flipSema);  // a stale signal just loops once more
    if (g_drawnOnce) gsKit_switch_context(g_gs);
    g_drawnOnce = true;
    uint8_t* dst = (uint8_t*)g_tex.Mem;
    for (int y = 0; y < height; y++) std::memcpy(dst + y * kTexW, pixels + (ptrdiff_t)y * pitch, (size_t)width);
    u32* clut = (u32*)g_tex.Clut;
    for (unsigned i = 0; i < 256; i++) {
        uint32_t c = palette[i];  // 0x00RRGGBB -> GS ABGR, alpha 0x80 = opaque
        clut[clut_slot(i)] = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16) | (0x80u << 24);
    }
    gsKit_texture_upload(g_gs, &g_tex);
    gsKit_clear(g_gs, GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));
    gsKit_prim_sprite_texture(g_gs, &g_tex, 0, 0, 0, 0, g_gs->Width, g_gs->Height, width, height, 1,
                              GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0));
    gsKit_queue_exec(g_gs);
    g_flipPending = true;  // on_vblank shows it
    }
    // Frame pacing, logged every 250 presented frames: the longest gap and the slow frames.
    static uint32_t last, worst, slow, windowStart;
    uint32_t now = hs_ticks_ms(), dt = last ? now - last : 0;
    last = now;
    if (dt > worst) worst = dt;
    if (dt > 50) slow++;
    if (++g_frameNo % 250 == 0) {
        uint32_t avg10 = windowStart ? (now - windowStart) * 10 / 250 : 0;  // tenths of a ms
        hs_log("frame %u: avg %u.%u ms, worst gap %u ms, %u frames over 50 ms", (unsigned)g_frameNo,
               (unsigned)(avg10 / 10), (unsigned)(avg10 % 10), (unsigned)worst, (unsigned)slow);
        hs_block_stats b;
        hs_block_stats_take(&b);
        hs_log("  main thread blocked in 250 frames: file reads %u ms (%u reads, %u KiB), waits for other threads %u ms (%u), sleeps %u ms (%u)",
               (unsigned)b.readMs, (unsigned)b.reads, (unsigned)b.readKiB, (unsigned)b.waitMs, (unsigned)b.waits,
               (unsigned)b.sleepMs, (unsigned)b.sleeps);
        hs_log("  file reads by all threads: %u ms (%u reads, %u KiB)", (unsigned)b.allReadMs, (unsigned)b.allReads,
               (unsigned)b.allReadKiB);
        hs_log("  waits by all threads: %u ms (%u); sleeps and yields by all threads: %u ms (%u)", (unsigned)b.allWaitMs,
               (unsigned)b.allWaits, (unsigned)b.allSleepMs, (unsigned)b.allSleeps);
        hs_block_sites_report();
        worst = slow = 0;
        windowStart = now;
    }
    if (g_frameNo % 250 == 0) hs_prof_report(g_frameNo);
}

// Called from the game's message pump. The pad is sampled once per presented
// frame, so cursor speed follows the game's frame rate, not the polling rate.
int hs_input_poll(hs_event* ev) {
    static bool started;
    if (!started) {
        started = true;
        hs_ps2_pad_init();
        g_script.load("host:input.txt");
    }
    // Live input from the host, about once a second (tools/port/live.sh).
    static uint32_t livePolled = ~0u;
    if (g_frameNo / 25 != livePolled) {
        livePolled = g_frameNo / 25;
        g_script.poll_live("host:live.txt", g_frameNo);
    }
    bool got = g_script.next(g_frameNo, ev);
    while (got && g_controller.consume(*ev)) got = g_script.next(g_frameNo, ev);
    if (!got && g_frameW && g_padFrame != g_frameNo) {
        g_padFrame = g_frameNo;
        hs::input::PadState pad;
        hs_ps2_pad_read(&pad);
        g_controller.update(pad, &g_mouseX, &g_mouseY, g_frameW, g_frameH);
    }
    if (!got) got = g_controller.next(ev);
    if (!got) return 0;
    if (ev->type == HS_EV_MOUSE_MOVE || ev->type == HS_EV_MOUSE_BUTTON) { g_mouseX = ev->x; g_mouseY = ev->y; }
    if (ev->type == HS_EV_MOUSE_BUTTON) g_keys[ev->button == HS_BUTTON_LEFT ? 0x01 : ev->button == HS_BUTTON_RIGHT ? 0x02 : 0x04] = ev->down;
    if (ev->type == HS_EV_KEY) g_keys[ev->vk & 0xFF] = ev->down;
    ev->x = g_mouseX;
    ev->y = g_mouseY;
    return 1;
}
int hs_input_key_down(int vk) { return g_keys[vk & 0xFF]; }
void hs_input_mouse_pos(int* x, int* y) { *x = g_mouseX; *y = g_mouseY; }
void hs_input_warp_mouse(int x, int y) { g_mouseX = x; g_mouseY = y; }
void hs_input_show_cursor(int) {}  // D2 draws its own cursor into the frame

}  // extern "C"

uint32_t hs_ps2_frame_no(void) { return g_frameNo; }  // for the profiler's stall watchdog

// ---------------------------------------------------------------------------
// Drawing on the GS (the hardware renderer, overrides/renderer_ps2.cpp).
// Textures are 8-bit with the game's palette as their CLUT; they live in what GS
// memory the frame buffers and the software frame's texture leave, least recently
// drawn first out. A frame that draws any quad here is shown instead of the
// software frame (hs_video_present).
namespace {
struct HwTex {
    const void* key;
    uint32_t key2;
    uint32_t vram, bytes, lastFrame;
    uint16_t tw, th;
};
constexpr int kHwTexMax = 384;
HwTex g_hwTex[kHwTexMax];
int g_hwTexCount;
uint32_t g_hwPoolBase, g_hwPoolEnd, g_hwClutVram, g_hwLumaVram;
u32* g_hwClut;
u32* g_hwLuma;  // the same colours with brightness as alpha: the darken blend multiplies the screen by it
unsigned g_hwUploads, g_hwEvictions, g_hwQuads;

// What an 8-bit texture of tw x th takes in GS memory, and its buffer width. The GS
// stores 8-bit texels in pages of 128x64, 16x16 blocks in Z-order inside a page: a
// texture inside one page takes the square of its longer side (a 32x32 one 1 KiB);
// one that leaves the page in either direction takes whole pages, so a 32x256 strip
// is four of them, not 8 KiB (it drew over its neighbours when sized as w*h).
uint32_t hw_footprint(int tw, int th, uint32_t* tbw) {
    if (tw <= 128 && th <= 64) {
        int side = tw > th ? tw : th;
        *tbw = 2;
        return side >= 128 ? 8192u : (uint32_t)(side * side);
    }
    int w = tw < 128 ? 128 : tw, h = th < 64 ? 64 : th;
    *tbw = (uint32_t)(w / 64);
    return (uint32_t)(w * h);
}
void hw_init() {
    if (g_hwPoolEnd) return;
    g_hwClut = (u32*)memalign(128, gsKit_texture_size_ee(16, 16, GS_PSM_CT32));
    g_hwClutVram = gsKit_vram_alloc(g_gs, gsKit_texture_size(16, 16, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
    g_hwLuma = (u32*)memalign(128, gsKit_texture_size_ee(16, 16, GS_PSM_CT32));
    g_hwLumaVram = gsKit_vram_alloc(g_gs, gsKit_texture_size(16, 16, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
    g_hwPoolBase = g_gs->CurrentPointer;
    g_hwPoolEnd = 4u << 20;
    hs_log("GS: %u KiB of GS memory for textures", (unsigned)((g_hwPoolEnd - g_hwPoolBase) >> 10));
}
// The lowest gap of `bytes` between the textures (kept sorted by address); -1 if none.
int hw_find_gap(uint32_t bytes, uint32_t* at) {
    uint32_t cursor = g_hwPoolBase;
    for (int i = 0; i <= g_hwTexCount; i++) {
        uint32_t next = i < g_hwTexCount ? g_hwTex[i].vram : g_hwPoolEnd;
        if (next - cursor >= bytes) { *at = cursor; return i; }
        if (i < g_hwTexCount) cursor = g_hwTex[i].vram + g_hwTex[i].bytes;
    }
    return -1;
}
void hw_remove(int i) {
    std::memmove(&g_hwTex[i], &g_hwTex[i + 1], sizeof(HwTex) * (size_t)(g_hwTexCount - i - 1));
    g_hwTexCount--;
    g_hwEvictions++;
}
void hw_begin_frame() {
    if (g_hwOpen) return;
    while (g_flipPending) WaitSema(g_flipSema);
    if (g_drawnOnce) gsKit_switch_context(g_gs);
    g_drawnOnce = true;
    g_hwOpen = true;
    // The palette of the last frame presented: index 0 is the sprites' transparent colour.
    for (unsigned i = 0; i < 256; i++) {
        uint32_t c = g_palette[i];
        g_hwClut[clut_slot(i)] = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16) | (i ? 0x80u << 24 : 0);
        // Brightness as alpha, 0x80 for white. The transparent colour gets 0x80 too: the
        // screen times one is the screen (the alpha test isn't what keeps index 0 off the
        // screen in the other modes either: its alpha of 0 blends to nothing).
        uint32_t luma = (((c >> 16) & 0xFF) * 77 + ((c >> 8) & 0xFF) * 150 + (c & 0xFF) * 29) >> 9;
        g_hwLuma[clut_slot(i)] = (g_hwClut[clut_slot(i)] & 0xFFFFFF) | (i ? luma : 0x80u) << 24;
    }
    SyncDCache(g_hwLuma, (u8*)g_hwLuma + 1024);
    gsKit_texture_send(g_hwLuma, 16, 16, g_hwLumaVram, GS_PSM_CT32, 1, GS_CLUT_PALLETE);
    SyncDCache(g_hwClut, (u8*)g_hwClut + 1024);
    gsKit_texture_send(g_hwClut, 16, 16, g_hwClutVram, GS_PSM_CT32, 1, GS_CLUT_PALLETE);
    gsKit_clear(g_gs, GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));
    if (g_hwFrame % 250 == 0) {
        uint32_t used = 0;
        for (int i = 0; i < g_hwTexCount; i++) used += g_hwTex[i].bytes;
        hs_log("GS: %u quads a frame, %u texture uploads and %u evictions in 250 frames, %d textures in %u of %u KiB", g_hwQuads / 250,
               g_hwUploads, g_hwEvictions, g_hwTexCount, (unsigned)(used >> 10), (unsigned)((g_hwPoolEnd - g_hwPoolBase) >> 10));
        g_hwQuads = g_hwUploads = g_hwEvictions = 0;
    }
}
}  // namespace

extern "C" {
int hs_gs_enabled(void) { return hs_gs_renderer; }
int hs_gs_menus_enabled(void) { return hs_gs_menus; }

// A texture for (key, key2), or -1: the caller then gives its pixels to hs_gs_texture_put.
int hs_gs_texture_find(const void* key, uint32_t key2) {
    for (int i = 0; i < g_hwTexCount; i++)
        if (g_hwTex[i].key == key && g_hwTex[i].key2 == key2) return (int)(g_hwTex[i].vram >> 8);
    return -1;
}
// Uploads tw x th 8-bit pixels (powers of two; `pixels` 64-byte aligned). Returns the
// texture's handle, or -1 when GS memory has no room even after evicting.
int hs_gs_texture_put(const void* key, uint32_t key2, const uint8_t* pixels, int tw, int th) {
    if (!g_gs) return -1;
    hw_init();
    hw_begin_frame();
    uint32_t tbw = 2, bytes = hw_footprint(tw, th, &tbw), at = 0;
    int slot = hw_find_gap(bytes, &at);
    while (slot < 0 || g_hwTexCount >= kHwTexMax) {
        // The texture drawn longest ago goes; one drawn this frame only after what is
        // queued has been drawn with it.
        int oldest = -1;
        for (int i = 0; i < g_hwTexCount; i++)
            if (oldest < 0 || g_hwTex[i].lastFrame < g_hwTex[oldest].lastFrame) oldest = i;
        if (oldest < 0) return -1;
        if (g_hwTex[oldest].lastFrame == g_hwFrame) gsKit_queue_exec(g_gs);
        hw_remove(oldest);
        slot = hw_find_gap(bytes, &at);
    }
    std::memmove(&g_hwTex[slot + 1], &g_hwTex[slot], sizeof(HwTex) * (size_t)(g_hwTexCount - slot));
    g_hwTexCount++;
    g_hwTex[slot] = {key, key2, at, bytes, g_hwFrame, (uint16_t)tw, (uint16_t)th};
    SyncDCache((void*)pixels, (u8*)pixels + tw * th);
    gsKit_texture_send((u32*)pixels, tw, th, at, GS_PSM_T8, tbw, GS_CLUT_TEXTURE);
    g_hwUploads++;
    return (int)(at >> 8);
}
// A textured quad in the game's 640x480 coordinates. blend: 0 the texture's own alpha
// times `alpha` (0x80 opaque), 1 additive, 2 darken (the screen times the texture's brightness). rgb: 0x80 a channel leaves the texture as is.
void hs_gs_quad(int handle, int x, int y, int w, int h, int tw, int th, int blend, uint32_t rgb, int alpha) {
    if (!g_gs || handle < 0) return;
    hw_begin_frame();
    uint32_t vram = (uint32_t)handle << 8;
    for (int i = 0; i < g_hwTexCount; i++)
        if (g_hwTex[i].vram == vram) { g_hwTex[i].lastFrame = g_hwFrame; break; }
    GSTEXTURE t;
    std::memset(&t, 0, sizeof t);
    t.Width = tw;
    t.Height = th;
    t.PSM = GS_PSM_T8;
    t.ClutPSM = GS_PSM_CT32;
    uint32_t tbw = 2;
    hw_footprint(tw, th, &tbw);
    t.TBW = tbw;
    t.Vram = vram;
    t.VramClut = blend == 2 ? g_hwLumaVram : g_hwClutVram;
    t.Filter = GS_FILTER_NEAREST;
    if (blend != g_hwQuadsBlend) {
        g_hwQuadsBlend = blend;
        g_gs->PrimAlphaEnable = GS_SETTING_ON;
        // 0: (Cs - Cd) * As + Cd. 1: Cs * As + Cd. 2, darken: Cd * As, the screen times the sprite's brightness.
        gsKit_set_primalpha(g_gs, blend == 1 ? GS_SETREG_ALPHA(0, 2, 0, 1, 0) : blend == 2 ? GS_SETREG_ALPHA(1, 2, 0, 2, 0)
                                                                                           : GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
        gsKit_set_test(g_gs, GS_ATEST_ON);
    }
    float sx = (float)g_gs->Width / (float)(g_frameW ? g_frameW : 640), sy = (float)g_gs->Height / (float)(g_frameH ? g_frameH : 480);
    gsKit_prim_sprite_texture(g_gs, &t, (float)x * sx, (float)y * sy, 0.0f, 0.0f, (float)(x + w) * sx, (float)(y + h) * sy, (float)w,
                              (float)h, 1, GS_SETREG_RGBAQ(rgb & 0xFF, (rgb >> 8) & 0xFF, (rgb >> 16) & 0xFF, alpha, 0));
    g_hwQuads++;
}
}  // extern "C"

