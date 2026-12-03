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
// here; only the I/O thread's 250 ms wait is changed.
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

extern "C" DWORD WINAPI hs_orig_WaitForSingleObject(HANDLE h, DWORD timeout) {
    if (timeout == 0xfa && gnSSystemWaveBufferSize == 0x1000) timeout = 40;
    return WaitForSingleObject(h, timeout);
}
