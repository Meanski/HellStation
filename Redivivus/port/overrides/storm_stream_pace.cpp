// Streamed sound fed in small pieces, often, on a small-RAM target.
//
// Storm's I/O thread tops up each playing stream when it wakes: for a request, or
// every 250 ms when idle (SFILE_CdThreadProc's wait), a chunk of 16 KiB at a time
// (gnSSystemWaveBufferSize) until the buffer is full again. On the PS2 a chunk is
// read, unpacked and converted for the SPU2 (9 ms of conversion alone), on a
// thread that runs above the game's (it has to, or sound starves: 2026-11-27).
// So about four times a second the music took 15-25 ms out of one frame: one frame
// in ten over 50 ms, standing still in town (PORTING_LOG, 2026-12-04).
//
// The same work in smaller pieces: the chunk is 4 KiB (one MPQ sector), set before
// the first stream begins, and the idle wait is 40 ms, about a frame: each wake
// then tops up 3.5 KiB of music, some 2 ms, and every frame pays that instead of
// one frame in ten paying all of it.
// A reference wrap (cmake/port.cmake): SFile.cpp's calls to WaitForSingleObject come
// here; of those only the I/O thread's 250 ms wait is changed.
#include <windows.h>
#include <cstdint>

#include "Redivivus/port/platform.h"

extern uint32_t gnSSystemWaveBufferSize;  // Storm's stream chunk (SFile.cpp)

namespace {
bool small_ram() {
    static int s = -1;
    if (s < 0) {
        hs_mem_info mi = {};
        hs_mem_query(&mi);
        s = mi.phys_total && mi.phys_total <= (32u << 20);
    }
    return s != 0;
}
}  // namespace

// Called before a stream begins (overrides/sound_stream_long.cpp).
extern "C" void hs_storm_stream_pace(void) {
    static bool s_done;  // the first stream: nothing has been sized by the old value yet
    if (!s_done && small_ram()) {
        s_done = true;
        gnSSystemWaveBufferSize = 0x1000;
        hs_log("storm: streams fed 4 KiB at a time, the I/O thread's idle wait 40 ms (16 KiB and 250 ms)");
    }
}

// A second caller comes here too: Fog's AsyncData.cpp (the same reference wrap).
// ASYNCDATA_Free, given a read that hasn't finished, cancels it and waits without
// limit for the I/O thread to say so; the I/O thread says so at the top of its
// loop, and nothing wakes it for a cancel, so the wait lasted until its idle wait
// ran out (up to 250 ms; 40 with the above). The sprite cache frees unfinished
// reads whenever it evicts a sprite still loading: two dozen in a frame was 760 ms
// a frame in Act 3's field (PORTING_LOG, 2026-12-04). An unlimited wait now wakes
// the I/O thread first.
extern HANDLE hs_Storm_ioEvent __asm__("hs_Storm_ghAsyncIOEvent");  // SFile.cpp's static, globalized by rename

// The drawing thread waiting without limit (for a sprite read, say) runs the decodes the
// I/O thread has handed it meanwhile (overrides/dcc_timing.cpp): the I/O thread may be
// waiting on exactly that.
extern "C" void hs_sprite_decodes_run(void) __attribute__((weak));
extern "C" volatile int hs_sprite_draw_thread __attribute__((weak));
// Storm paces the reads its I/O thread does for others: Fog sets a budget of 256 KiB/s
// in 16 KiB chunks (AsyncData.cpp: SFileSetAsyncBudget(0x40000), SFileSetDataChunkSize
// (0x4000)), and the thread then leaves 62 ms between one queued read and the next
// (SFILE_CdThreadProc's nThrottleDelay), so a CD-ROM's reads didn't starve the game.
// Here every archive read is one of those, and the thread asking is waiting for it: a
// sprite file's read took 61-66 ms whatever the stick did in 33-42 (2026-12-05). No
// budget on a small-RAM target: set whenever the I/O thread comes here to wait.
extern "C" void hs_SFileSetAsyncBudget(uint32_t) __asm__("_ZN5Storm6Source5SFile19SFileSetAsyncBudgetEj");
extern "C" int hs_storm_budget_kept;  // a file storm-budget beside the ELF (backend/ps2/main.cpp): the game's 256 KiB/s
int hs_storm_budget_kept __attribute__((weak));

extern "C" void hs_bg_thread_mark(void);  // storm_decompress.cpp: the I/O thread's unpacking is rationed by the frame
extern "C" DWORD WINAPI hs_orig_WaitForSingleObject(HANDLE h, DWORD timeout) {
    if (timeout != INFINITE && h == hs_Storm_ioEvent) {
        static bool s_marked;
        if (!s_marked) { s_marked = true; hs_bg_thread_mark(); }
    }
    if (timeout != INFINITE && h == hs_Storm_ioEvent && !hs_storm_budget_kept && small_ram()) {
        static bool s_said;
        if (!s_said) { s_said = true; hs_log("storm: no read budget (the game's: 256 KiB/s, 62 ms between queued reads)"); }
        hs_SFileSetAsyncBudget(0);
    }
    if (timeout == 0xfa && gnSSystemWaveBufferSize == 0x1000) timeout = 40;
    if (timeout == INFINITE && hs_Storm_ioEvent && h != hs_Storm_ioEvent) SetEvent(hs_Storm_ioEvent);
    if (timeout == INFINITE && hs_sprite_decodes_run && &hs_sprite_draw_thread &&
        (int)hs_thread_id() == hs_sprite_draw_thread) {
        // Timed by the game's call site as well (the 2 ms waits below all report this
        // function's address): what the drawing thread waits on, for the frame report.
        void* site = __builtin_return_address(0);
        uint32_t t0 = hs_ticks_ms();
        for (;;) {
            DWORD r = WaitForSingleObject(h, 2);
            if (r != WAIT_TIMEOUT) { hs_block_note_site(site, hs_ticks_ms() - t0); return r; }
            hs_sprite_decodes_run();
        }
    }
    return WaitForSingleObject(h, timeout);
}
