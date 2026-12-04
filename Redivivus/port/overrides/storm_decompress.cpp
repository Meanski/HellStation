// Storm's sector decompression (SCompDecompress, 3rdparty/Storm/Source/SComp.cpp) on a CPU
// that faults on misaligned words. A file's compressed sectors are read back to back into
// one buffer, so a sector starts wherever the one before it ended; SCompDecompress reads
// its method byte with a 32-bit load (`(uint8_t)*pSrc`, pSrc a uint32_t*), and the codecs
// get the byte after it. On x86 and in PCSX2 that works; the first console boot stopped
// there, reading from d2exp.mpq (PORTING_LOG 2026-12-04). Here the source goes to an
// aligned copy, the same codecs run in the same order (the table walked from its last
// entry: PKWARE 0x08, bzip2 0x02, Huffman 0x01, ADPCM stereo 0x80, ADPCM mono 0x40), each
// into an aligned buffer, and the result is copied to the caller's (which may be anywhere).
#include <cstdint>
#include <cstdlib>
#include <cstring>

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

namespace Storm::Source::SComp {
int __stdcall SCompDecompress(uint32_t* pDst, uint32_t* pnDstSize, uint32_t* pSrc, uint32_t nSrcSize, uint32_t dwFlags) {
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
}  // namespace Storm::Source::SComp
