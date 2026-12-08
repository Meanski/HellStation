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

void hs_unaligned_report(void);  // unaligned.cpp
extern "C" void hs_file_windows_report(void);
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
void hw_lend(bool lend);
uint32_t g_palette[256];  // the game's palette as last presented (0x00RRGGBB)
bool g_drawnOnce, g_hwOpen;
int g_hwQuadsBlend = -1;
uint32_t g_hwFrame = 1;
unsigned clut_slot(unsigned i) { return (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1); }
}  // namespace

void hs_prof_start(void);            // profiler.cpp: no-ops without -DHS_PROFILE
void hs_prof_report(unsigned frame);
uint32_t hs_ps2_frame_no(void);
void hs_block_wait_hist_report(void);  // win32/blockstats.cpp
void hs_block_held_report(void);
extern "C" void hs_main_reads_report(void) __attribute__((weak));  // overrides/dcc_timing.cpp

extern "C" {

// How long the EE had nothing to run, measured by a thread below every other that
// only reads the cycle counter: a step of under 2,000 cycles between two readings
// is time it ran, anything longer is time something else did. For the frame report
// and each long frame: time not idle and not in a counted wait is work on the EE
// (the main thread's or another's); idle time is someone waiting for the IOP.
namespace {
volatile uint64_t g_idleCycles;
uint8_t g_idleStack[4096] __attribute__((aligned(16)));
void idle_counter(void*) {
    uint32_t last;
    __asm__ volatile("mfc0 %0, $9" : "=r"(last));
    for (;;) {
        uint32_t now;
        __asm__ volatile("mfc0 %0, $9" : "=r"(now));
        uint32_t d = now - last;
        if (d < 2000) g_idleCycles = g_idleCycles + d;
        last = now;
    }
}
void idle_counter_start() {
    static bool started;
    if (started) return;
    started = true;
    ee_thread_t t = {};
    t.func = (void*)idle_counter;
    t.stack = g_idleStack;
    t.stack_size = sizeof g_idleStack;
    t.gp_reg = &_gp;
    t.initial_priority = 126;
    int id = CreateThread(&t);
    if (id >= 0) StartThread(id, nullptr);
}
uint32_t idle_ms() { return (uint32_t)(g_idleCycles / 294912); }  // the EE's 294.912 MHz
}  // namespace

extern "C" { int hs_frame_copy; }  // a file frame-copy beside the ELF (main.cpp): the frame copied into the texture, as before

int hs_video_open(int width, int height, const char*) {
    idle_counter_start();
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
        // With the GS renderer the software frame's texture sits at the top of GS memory:
        // its lower half (rows 512 and up, used only by the 800x600 menus) is lent to the
        // texture pool while frames are 512 rows or fewer (hw_begin_frame, hs_video_present).
        if (hs_gs_renderer && !hs_gs_menus) g_tex.Vram = (4u << 20) - (u32)(kTexW * kTexH);
        else g_tex.Vram = gsKit_vram_alloc(g_gs, gsKit_texture_size(kTexW, kTexH, GS_PSM_T8), GSKIT_ALLOC_USERBUFFER);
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

extern "C" void hs_sound_loops_pump(void) __attribute__((weak));  // overrides/sound_stream_long.cpp
extern "C" void hs_sprite_frame_boundary(void) __attribute__((weak));  // overrides/dcc_timing.cpp
extern "C" void hs_dcc_totals(uint32_t* decodes, uint32_t* decodeUs, uint32_t* cacheUs) __attribute__((weak));  // overrides/dcc_timing.cpp
extern "C" uint32_t hs_audio_main_append_us(void);  // audio.cpp
extern "C" { int hs_live_input_off; }  // set on a console boot (main.cpp): no once-a-second read of host:live.txt
extern "C" uint32_t hs_bg_unpack_us(void);  // overrides/storm_decompress.cpp
extern "C" void hs_bg_stats(uint32_t* sleeps, uint32_t* ms);
extern "C" uint32_t hs_sound_replay_us(void) __attribute__((weak));  // overrides/sound_spu_cache.cpp
// A texture sent to GS memory by reference. gsKit_texture_send sends only whole blocks of
// 32,767 quadwords (512 KiB) that way: anything under that, and the tail of anything
// over, it copies into a packet it allocates for the call. For the 640x480 frame that
// was a 300 KiB memalign and copy every frame, and in a fight with the heap in pieces
// the memalign failed and gsKit stored through the null (the console's freeze of
// 2026-12-07: failure 1, 307,344 bytes, 2,970 KiB free, largest piece 261). Here the
// packet is a fixed one of a few tags and the pixels go from where they lie. They must
// be 16-byte aligned and a whole number of quadwords; false if they are not.
bool send_by_reference(const void* mem, int width, int height, u32 tbp, u32 psm, u32 tbw) {
    u32 bytes = gsKit_texture_size_ee(width, height, psm);
    if (((uintptr_t)mem & 15) || (bytes & 15) || !bytes || bytes > 4u * 0x7FFF * 16) return false;
    static u64 packet[2 * (6 + 3 * 4 + 3)] __attribute__((aligned(64)));
    u64* p = packet;
    *p++ = DMA_TAG(5, 0, DMA_CNT, 0, 0, 0); *p++ = 0;
    *p++ = GIF_TAG(4, 0, 0, 0, 0, 1); *p++ = GIF_AD;
    *p++ = GS_SETREG_BITBLTBUF(0, 0, 0, tbp / 256, tbw, psm); *p++ = GS_BITBLTBUF;
    *p++ = GS_SETREG_TRXPOS(0, 0, 0, 0, 0); *p++ = GS_TRXPOS;
    *p++ = GS_SETREG_TRXREG(width, height); *p++ = GS_TRXREG;
    *p++ = GS_SETREG_TRXDIR(0); *p++ = GS_TRXDIR;
    u32 at = (u32)(uintptr_t)mem, left = bytes / 16;
    while (left) {
        u32 n = left > 0x7FFF ? 0x7FFF : left;
        *p++ = DMA_TAG(1, 0, DMA_CNT, 0, 0, 0); *p++ = 0;
        *p++ = GIF_TAG(n, 0, 0, 0, 2, 0); *p++ = 0;
        *p++ = DMA_TAG(n, 0, DMA_REF, 0, at, 0); *p++ = 0;
        at += n * 16;
        left -= n;
    }
    *p++ = DMA_TAG(2, 0, DMA_END, 0, 0, 0); *p++ = 0;
    *p++ = GIF_TAG(1, 1, 0, 0, 0, 1); *p++ = GIF_AD;
    *p++ = 0; *p++ = GS_TEXFLUSH;
    FlushCache(0);  // the pixels and the packet out of the data cache, as gsKit does
    dmaKit_send_chain(DMA_CHANNEL_GIF, packet, (u32)(p - packet) / 2);
    dmaKit_wait_fast();
    return true;
}

void hs_video_present(const uint8_t* pixels, int width, int height, int pitch, const uint32_t* palette) {
    if (hs_sound_loops_pump) hs_sound_loops_pump();
    if (hs_sprite_frame_boundary) hs_sprite_frame_boundary();  // background sprite loads' decodes
    if (!g_gs || width != g_frameW || height != g_frameH) hs_video_open(width, height, nullptr);
    for (unsigned i = 0; i < 256; i++) g_palette[i] = palette[i];
    if (height > 512) hw_lend(false);  // a tall frame (a menu) needs its texture whole
    if (!g_hwOpen && (width > kTexW || height > kTexH)) return;
    if (g_hwOpen) {  // this frame was drawn on the GS (hs_gs_quad)
        // The software frame on top, its untouched pixels (index 0) transparent: what the
        // GS doesn't draw yet. Not in the GS-drawn menus (everything there is on the GS).
        if (!hs_gs_menus && width <= kTexW && height <= kTexH) {
            // The game's own buffer is sent as it lies when it can be (rows packed, a
            // width the GS takes as a buffer width, 64-byte aligned): 300 KiB a frame.
            // Copied into the 1024-wide texture first it was a 307 KiB memcpy and a
            // 512 KiB send, every frame (the console's fight: memcpy 11% of the EE's
            // work, 2026-12-06).
            bool direct = pitch == width && width % 64 == 0 && !((uintptr_t)pixels & 63) && !hs_frame_copy;
            GSTEXTURE view = g_tex;
            if (direct) {
                view.Mem = (u32*)(uintptr_t)pixels;
                view.Width = (u32)width;
                view.Height = (u32)height;
            } else {
                uint8_t* dst = (uint8_t*)g_tex.Mem;
                for (int y = 0; y < height; y++) std::memcpy(dst + y * kTexW, pixels + (ptrdiff_t)y * pitch, (size_t)width);
                // Only the frame's own rows: from row 512 down the texture's memory is on loan (hw_lend).
                if (height <= 512) view.Height = 512;
            }
            u32* clut = (u32*)g_tex.Clut;
            for (unsigned i = 0; i < 256; i++) {
                uint32_t c = palette[i];
                clut[clut_slot(i)] = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16) | (i ? 0x80u << 24 : 0);
            }
            gsKit_setup_tbw(&view);
            if (!hs_frame_copy && send_by_reference(view.Mem, view.Width, view.Height, view.Vram, view.PSM, view.TBW))
                gsKit_texture_send(view.Clut, 16, 16, view.VramClut, view.ClutPSM, 1, GS_CLUT_PALLETE);
            else
                gsKit_texture_upload(g_gs, &view);
            g_gs->PrimAlphaEnable = GS_SETTING_ON;
            gsKit_set_primalpha(g_gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
            view.Filter = GS_FILTER_NEAREST;  // linear would blend the transparent colour into edges
            gsKit_prim_sprite_texture(g_gs, &view, 0, 0, 0, 0, g_gs->Width, g_gs->Height, width, height, 1,
                                      GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0));
            static bool s_said;
            if (!s_said) { s_said = true; hs_log("frame upload: %s (%dx%d, pitch %d)", direct ? "the game's buffer as it lies" : "copied into the texture", width, height, pitch); }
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
    {   // only the frame's own rows when the rest of the texture's memory is on loan (hw_lend):
        // a whole upload wrote the last menu's lower rows over the floor tiles kept there
        int whole = g_tex.Height;
        if (hs_gs_renderer && !hs_gs_menus && height <= 512) g_tex.Height = 512;
        gsKit_texture_upload(g_gs, &g_tex);
        g_tex.Height = whole;
    }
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
    // A long frame, with what was in it: decodes, the second sprite cache, the main
    // thread's waits on other threads and its own file reads, sound it converted
    // itself. What is left over is the game's own work and drawing.
    {
        static uint32_t pDec, pDecUs, pCacheUs, pAudioUs, pHeldUs, pIdle, pBgUs, hitches;
        static hs_block_stats pb;
        static uint32_t pFrame;
        uint32_t dec = 0, decUs = 0, cacheUs = 0, audioUs = hs_audio_main_append_us() + (hs_sound_replay_us ? hs_sound_replay_us() : 0);
        if (hs_dcc_totals) hs_dcc_totals(&dec, &decUs, &cacheUs);
        hs_block_stats b;
        hs_block_stats_peek(&b);
        if (g_frameNo % 250 == 0 || b.waitMs < pb.waitMs) pb = hs_block_stats();  // the counters start over each report
        if (dt >= 80 && dt < 60000 && hitches < 600 && pFrame) {
            hitches++;
            uint32_t d = (decUs - pDecUs) / 1000, c = (cacheUs - pCacheUs) / 1000, w = b.waitMs - pb.waitMs, r = b.readMs - pb.readMs,
                     a = (audioUs - pAudioUs) / 1000, known = d + c + w + r + a;
            // Held at locks, critical sections and IOP calls: overlaps the figures before it
            // (a decode or a sound write is partly an IOP call), so it isn't taken off the rest.
            hs_log("long frame %u: %u ms: %u decodes %u ms, sprite store %u ms, waits %u ms (%u), reads %u ms (%u KiB), sound %u ms, the rest %u ms; held at locks and IOP calls %u ms; the EE idle %u ms; background unpacking %u ms",
                   (unsigned)g_frameNo, (unsigned)dt, (unsigned)(dec - pDec), (unsigned)d, (unsigned)c, (unsigned)w,
                   (unsigned)(b.waits - pb.waits), (unsigned)r, (unsigned)(b.readKiB - pb.readKiB), (unsigned)a,
                   (unsigned)(dt > known ? dt - known : 0), (unsigned)((hs_block_held_us() - pHeldUs) / 1000),
                   (unsigned)(idle_ms() - pIdle), (unsigned)((hs_bg_unpack_us() - pBgUs) / 1000));
        }
        pBgUs = hs_bg_unpack_us();
        pDec = dec; pDecUs = decUs; pCacheUs = cacheUs; pAudioUs = audioUs; pHeldUs = hs_block_held_us(); pIdle = idle_ms(); pb = b; pFrame = g_frameNo + 1;
    }
    if (++g_frameNo % 250 == 0) {
        uint32_t avg10 = windowStart ? (now - windowStart) * 10 / 250 : 0;  // tenths of a ms
        hs_log("frame %u: avg %u.%u ms, worst gap %u ms, %u frames over 50 ms", (unsigned)g_frameNo,
               (unsigned)(avg10 / 10), (unsigned)(avg10 % 10), (unsigned)worst, (unsigned)slow);
        hs_unaligned_report();  // unaligned.cpp: accesses done in software, and new sites
        hs_file_windows_report();  // posix/files.cpp: read windows' hits and fills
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
        {
            static uint32_t wUs, wSleeps, wMs;
            uint32_t us = hs_bg_unpack_us(), sl = 0, ms = 0;
            hs_bg_stats(&sl, &ms);
            hs_log("  background readers' unpacking: %u ms; put off to the next frame %u times (%u ms asleep)",
                   (unsigned)((us - wUs) / 1000), (unsigned)(sl - wSleeps), (unsigned)(ms - wMs));
            wUs = us; wSleeps = sl; wMs = ms;
        }
        hs_block_wait_hist_report();
        hs_block_held_report();
        if (hs_main_reads_report) hs_main_reads_report();
        {
            static uint32_t s_idle, s_at;
            hs_log("  the EE idle %u ms of %u", (unsigned)(idle_ms() - s_idle), (unsigned)(now - s_at));
            s_idle = idle_ms();
            s_at = now;
        }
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
    if (!hs_live_input_off && g_frameNo / 25 != livePolled) {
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
    bool ground;  // a floor tile (renderer_ps2.cpp's key2 for them); else a blended sprite's frame or a menu image
};
// Floor tiles and blended sprites share the pool, least recently drawn first out. A
// share of its own for sprites was tried (448 KiB, 2026-12-08): a fight's steady set of
// blended sprites is a little more than that, and it turned over 3 textures a frame for
// ever. The uploads are counted by kind instead.
constexpr int kHwTexMax = 384;
HwTex g_hwTex[kHwTexMax];
int g_hwTexCount;
uint32_t g_hwPoolBase, g_hwPoolEnd, g_hwClutVram, g_hwLumaVram;
u32* g_hwClut;
u32* g_hwLuma;  // the same colours with brightness as alpha: the darken blend multiplies the screen by it
unsigned g_hwUploads, g_hwEvictions, g_hwQuads, g_hwGroundUploads;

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
    g_hwPoolEnd = hs_gs_menus ? 4u << 20 : g_tex.Vram;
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
// The software frame texture's rows from 512 down, lent to the pool or taken back.
void hw_lend(bool lend) {
    if (hs_gs_menus || !g_hwPoolEnd) return;
    // The frame's texture is sent whole every frame, so it can move: at the very top as
    // 1024x512 while lending, 512 KiB lower as 1024x1024 for a tall frame. The pool ends
    // where it starts. (A first cut lent the half the frame itself was using.)
    uint32_t end = (4u << 20) - (u32)(kTexW * (lend ? 512 : kTexH));
    if (end == g_hwPoolEnd) return;
    if (!lend)
        while (g_hwTexCount && g_hwTex[g_hwTexCount - 1].vram + g_hwTex[g_hwTexCount - 1].bytes > end) g_hwTexCount--;
    g_hwPoolEnd = end;
    g_tex.Vram = end;
}
void hw_begin_frame() {
    if (g_hwOpen) return;
    hw_lend(g_frameH <= 512);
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
        uint32_t used = 0, floorBytes = 0;
        int floors = 0;
        for (int i = 0; i < g_hwTexCount; i++) {
            used += g_hwTex[i].bytes;
            if (g_hwTex[i].ground) { floors++; floorBytes += g_hwTex[i].bytes; }
        }
        hs_log("GS: %u quads a frame, %u texture uploads (%u of floor tiles) and %u evictions in 250 frames, %d textures in %u of %u KiB "
               "(%d floor tiles in %u KiB)", g_hwQuads / 250, g_hwUploads, g_hwGroundUploads, g_hwEvictions, g_hwTexCount,
               (unsigned)(used >> 10), (unsigned)((g_hwPoolEnd - g_hwPoolBase) >> 10), floors, (unsigned)(floorBytes >> 10));
        g_hwQuads = g_hwUploads = g_hwEvictions = g_hwGroundUploads = 0;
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
    const bool ground = (key2 >> 20) == 0x71e;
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
    g_hwTex[slot] = {key, key2, at, bytes, g_hwFrame, (uint16_t)tw, (uint16_t)th, ground};
    if (ground) g_hwGroundUploads++;
    SyncDCache((void*)pixels, (u8*)pixels + tw * th);
    if (!send_by_reference(pixels, tw, th, at, GS_PSM_T8, tbw)) gsKit_texture_send((u32*)pixels, tw, th, at, GS_PSM_T8, tbw, GS_CLUT_TEXTURE);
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

extern "C" {
// A floor tile: the 160x80 diamond in a 256x128 texture, lit at its four corners
// (top, right, bottom, left; 0x80 is the texture as it is). Drawn as four triangles
// round the centre over the tile's whole rectangle, so neighbours overlap exactly as
// rectangles do; the rectangle's corners take the light the diamond's corners imply.
void hs_gs_tile(int handle, int x, int y, const uint8_t light[4]) {
    if (!g_gs || handle < 0) return;
    hw_begin_frame();
    uint32_t vram = (uint32_t)handle << 8;
    for (int i = 0; i < g_hwTexCount; i++)
        if (g_hwTex[i].vram == vram) { g_hwTex[i].lastFrame = g_hwFrame; break; }
    GSTEXTURE t;
    std::memset(&t, 0, sizeof t);
    t.Width = 256;
    t.Height = 128;
    t.PSM = GS_PSM_T8;
    t.ClutPSM = GS_PSM_CT32;
    t.TBW = 4;
    t.Vram = vram;
    t.VramClut = g_hwClutVram;
    t.Filter = GS_FILTER_NEAREST;
    if (g_hwQuadsBlend != 0) {
        g_hwQuadsBlend = 0;
        g_gs->PrimAlphaEnable = GS_SETTING_ON;
        gsKit_set_primalpha(g_gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
        gsKit_set_test(g_gs, GS_ATEST_ON);
    }
    int T = light[0], R = light[1], B = light[2], L = light[3], C = (T + R + B + L) / 4;
    auto clamp = [](int v) { return v < 0 ? 0 : v > 255 ? 255 : v; };
    auto grey = [](int v) { return GS_SETREG_RGBAQ(v, v, v, 0x80, 0); };
    int tl = clamp(T + L - C), tr = clamp(T + R - C), br = clamp(B + R - C), bl = clamp(B + L - C);
    float sx = (float)g_gs->Width / (float)(g_frameW ? g_frameW : 640), sy = (float)g_gs->Height / (float)(g_frameH ? g_frameH : 480);
    float x0 = (float)x * sx, y0 = (float)y * sy, x1 = (float)(x + 160) * sx, y1 = (float)(y + 80) * sy;
    float xc = (float)(x + 80) * sx, yc = (float)(y + 40) * sy;
    gsKit_prim_triangle_goraud_texture(g_gs, &t, x0, y0, 0.0f, 0.0f, x1, y0, 160.0f, 0.0f, xc, yc, 80.0f, 40.0f, 1, grey(tl), grey(tr), grey(C));
    gsKit_prim_triangle_goraud_texture(g_gs, &t, x1, y0, 160.0f, 0.0f, x1, y1, 160.0f, 80.0f, xc, yc, 80.0f, 40.0f, 1, grey(tr), grey(br), grey(C));
    gsKit_prim_triangle_goraud_texture(g_gs, &t, x1, y1, 160.0f, 80.0f, x0, y1, 0.0f, 80.0f, xc, yc, 80.0f, 40.0f, 1, grey(br), grey(bl), grey(C));
    gsKit_prim_triangle_goraud_texture(g_gs, &t, x0, y1, 0.0f, 80.0f, x0, y0, 0.0f, 0.0f, xc, yc, 80.0f, 40.0f, 1, grey(bl), grey(tl), grey(C));
    g_hwQuads++;
}
}  // extern "C"

