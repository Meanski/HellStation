// Storm's sector decompression (SCompDecompress, 3rdparty/Storm/Source/SComp.cpp) on a CPU
// that faults on misaligned words. A file's compressed sectors are read back to back into
// one buffer, so a sector starts wherever the one before it ended; SCompDecompress reads
// its method byte with a 32-bit load (`(uint8_t)*pSrc`, pSrc a uint32_t*), and the codecs
// get the byte after it. On x86 and in PCSX2 that works; the first console boot stopped
// there, reading from d2exp.mpq (PORTING_LOG 2026-12-04). Here the source goes to an
// aligned copy, the same codecs run in the same order (the table walked from its last
// entry: PKWARE 0x08, bzip2 0x02, Huffman 0x01, ADPCM stereo 0x80, ADPCM mono 0x40), each
// into an aligned buffer, and the result is copied to the caller's (which may be anywhere).
//
// It is also where background unpacking is counted. Every archive read, whoever asks, is
// unpacked by Storm's I/O thread (hs_bg_thread_mark), which runs above the drawing
// thread, and there is no time slicing. The time is in the frame report and each long
// frame (hs_bg_unpack_us). With a file `bg-ration` beside the ELF that thread, once it
// has unpacked for kSliceUs since the last frame, sleeps between two sectors until the
// next frame begins (not while the drawing thread is in a read of its own or no frames
// are coming, and never more than 40 ms). Off by default: on the console a 22-monster
// fight's long frames had 2-30 ms of unpacking in 80-200, and rationing it made a sprite
// file's read 123 ms where it was 35-58 (PORTING_LOG 2026-12-06, later).
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#else
#  define HS_FC __attribute__((__fastcall__))
#endif

extern "C" {
typedef HS_FC void (*hs_codec)(void*, uint32_t*, void*, uint32_t, uint32_t);
HS_FC void hs_pkware(void*, uint32_t*, void*, uint32_t, uint32_t) __asm__("_ZN5Storm6Source5SComp22SCOMP_PkwareDecompressEPvPjS2_jj");
HS_FC void hs_bzip2(void*, uint32_t*, void*, uint32_t, uint32_t) __asm__("_ZN5Storm6Source5SComp21SCOMP_Bzip2DecompressEPhPjS2_jj");
HS_FC void hs_huffman(void*, uint32_t*, void*, uint32_t, uint32_t) __asm__("_ZN5Storm6Source5SComp23SCOMP_HuffmanDecompressEPhPiPjjj");
HS_FC void hs_adpcm_stereo(void*, uint32_t*, void*, uint32_t, uint32_t) __asm__("_ZN5Storm6Source5SComp27SCOMP_AdpcmStereoDecompressEPsPjPhij");
HS_FC void hs_adpcm_mono(void*, uint32_t*, void*, uint32_t, uint32_t) __asm__("_ZN5Storm6Source5SComp25SCOMP_AdpcmMonoDecompressEPsPjPhij");
void hs_SErrSetLastError(unsigned long) __asm__("_ZN5Storm6Source4SErr16SErrSetLastErrorEm");
}

namespace {
struct Stage { uint32_t mask; hs_codec fn; };
const Stage kStages[] = {
    {0x08, hs_pkware}, {0x02, hs_bzip2}, {0x01, hs_huffman}, {0x80, hs_adpcm_stereo}, {0x40, hs_adpcm_mono},
};
}  // namespace

namespace {
constexpr uint32_t kSliceUs = 6000;
uint32_t g_bgThreads[4];
volatile uint32_t g_bgUs, g_sliceUs, g_frames, g_frameAt, g_sleeps, g_sleepMs;
bool marked() {
    uint32_t me = hs_thread_id();
    for (uint32_t t : g_bgThreads)
        if (t == me) return true;
    return false;
}
int decompress(uint32_t* pDst, uint32_t* pnDstSize, uint32_t* pSrc, uint32_t nSrcSize, uint32_t dwFlags);
}  // namespace

extern "C" {
extern volatile int hs_main_reading;
int hs_bg_ration;  // set by a file bg-ration (backend/ps2/main.cpp)
void hs_bg_thread_mark(void) {
    for (uint32_t& t : g_bgThreads)
        if (!t) { t = hs_thread_id(); return; }
}
// Once a frame, from the drawing thread.
void hs_bg_frame(void) {
    g_frames = g_frames + 1;
    g_frameAt = hs_ticks_ms();
    g_sliceUs = 0;
}
uint32_t hs_bg_unpack_us(void) { return g_bgUs; }
void hs_bg_stats(uint32_t* sleeps, uint32_t* ms) { *sleeps = g_sleeps; *ms = g_sleepMs; }
volatile int hs_main_reading;  // set while the drawing thread is in a read of its own (dcc_timing.cpp)
}

namespace {
// After a piece of unpacking on a marked thread: count it, and sleep to the next frame
// once the frame's ration is used.
void ration(uint64_t t0) {
    uint32_t us = (uint32_t)((hs_perf_counter() - t0) * 1000000 / hs_perf_frequency());
    g_bgUs = g_bgUs + us;
    g_sliceUs = g_sliceUs + us;
    if (hs_bg_ration && !hs_main_reading && g_sliceUs >= kSliceUs && hs_ticks_ms() - g_frameAt < 100) {
        uint32_t f = g_frames, t = hs_ticks_ms();
        while (g_frames == f && !hs_main_reading && hs_ticks_ms() - t < 40) hs_sleep_ms(2);
        if (g_frames == f) g_sliceUs = 0;
        g_sleeps = g_sleeps + 1;
        g_sleepMs = g_sleepMs + (hs_ticks_ms() - t);
    }
}
}  // namespace

// SFile.cpp's calls to PKWARE explode (imploded files: most sprites and tiles), sent here
// by a reference wrap (cmake/port.cmake).
extern "C" {
uint32_t hs_real_explode(void* read, void* write, void* work, void* param) __asm__("_ZN5Storm9_3rdparty6PKWARE7explode7explodeEPFjPvPjS3_EPFvS3_S4_S3_EP11TDcmpStructS3_");
uint32_t hs_explode_rationed(void* read, void* write, void* work, void* param) __asm__("hs_orig__ZN5Storm9_3rdparty6PKWARE7explode7explodeEPFjPvPjS3_EPFvS3_S4_S3_EP11TDcmpStructS3_");
uint32_t hs_explode_rationed(void* read, void* write, void* work, void* param) {
    if (!marked()) return hs_real_explode(read, write, work, param);
    uint64_t t0 = hs_perf_counter();
    uint32_t r = hs_real_explode(read, write, work, param);
    ration(t0);
    return r;
}
}

namespace Storm::Source::SComp {
int __stdcall SCompDecompress(uint32_t* pDst, uint32_t* pnDstSize, uint32_t* pSrc, uint32_t nSrcSize, uint32_t dwFlags) {
    if (!marked()) return decompress(pDst, pnDstSize, pSrc, nSrcSize, dwFlags);
    uint64_t t0 = hs_perf_counter();
    int r = decompress(pDst, pnDstSize, pSrc, nSrcSize, dwFlags);
    ration(t0);
    return r;
}
}  // namespace Storm::Source::SComp

namespace {
int decompress(uint32_t* pDst, uint32_t* pnDstSize, uint32_t* pSrc, uint32_t nSrcSize, uint32_t dwFlags) {
    uint32_t nDestSize = *pnDstSize;
    if (!nSrcSize || !pDst || !pSrc || nDestSize < nSrcSize) {
        hs_SErrSetLastError(0x57);
        return 0;
    }
    if (nSrcSize == nDestSize) {  // stored whole
        if (pDst != pSrc) memmove(pDst, pSrc, nSrcSize);
        return 1;
    }
    uint8_t mask = *(const uint8_t*)pSrc;
    if (mask & 0x34) return 0;  // methods this Storm can't undo, as the original
    // An aligned copy of the source and two buffers to pass the stages between.
    size_t in = (nSrcSize + 7) & ~7u, out = (nDestSize + 7) & ~7u;
    alignas(8) uint8_t stack[3 * 4096];
    uint8_t* mem = in + 2 * out <= sizeof stack ? stack : (uint8_t*)malloc(in + 2 * out);
    if (!mem) return 0;
    uint8_t* cur = mem;
    memcpy(cur, (const uint8_t*)pSrc + 1, nSrcSize - 1);
    uint32_t size = nSrcSize - 1;
    uint8_t* bufs[2] = {mem + in, mem + in + out};
    int next = 0;
    for (const Stage& s : kStages) {
        if (!(mask & s.mask)) continue;
        uint32_t got = nDestSize;
        s.fn(bufs[next], &got, cur, size, dwFlags);
        cur = bufs[next];
        size = got;
        next ^= 1;
    }
    memcpy(pDst, cur, size);
    *pnDstSize = size;
    if (mem != stack) free(mem);
    return 1;
}
}  // namespace
