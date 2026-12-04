// Storm's MPQ block decryption (SFILE_Decrypt, static in 3rdparty/Storm/Source/SFile.cpp)
// works a 32-bit word at a time through a uint32_t*, and SFILE_InternalReadAligned hands it
// the read buffer plus each sector's offset, which needn't be a multiple of 4. On x86 and
// in PCSX2 that works; a real EE raises an address error (the first console boot stopped
// there, reading from d2exp.mpq: PORTING_LOG 2026-12-04). The words here go through
// memcpy, so any address is fine, with the same seed and key schedule.
//
// The function is static and its callers reach it through its section
// (-ffunction-sections), so no link-time redirect is possible; as storm_align.cpp does
// for SMemCalculateAllocationLayout, its first instruction is patched at start-up to
// jump here. MIPS only: x86 doesn't care.
#include <cstdint>
#include <cstring>

#if defined(__mips__)
extern "C" void FlushCache(int operation);  // ps2sdk kernel.h can't sit beside the Win32 headers
extern "C" void hs_Storm_SFILE_Decrypt(void);        // address only (globalized, cmake/port.cmake)
extern "C" uint32_t* hs_Storm_CryptTable;            // g_pStormMpqCryptTable, globalized

namespace {
void decrypt_any(uint32_t nSeed, uint32_t* pData, uint32_t nByteLen) {
    uint8_t* p = (uint8_t*)pData;
    uint32_t nKey = 0xEEEEEEEEu;  // -0x11111112
    for (uint32_t n = nByteLen >> 2; n; n--, p += 4) {
        uint32_t t = hs_Storm_CryptTable[(nSeed & 0xff) + 0x400];
        uint32_t w;
        memcpy(&w, p, 4);
        w ^= nKey + t + nSeed;
        memcpy(p, &w, 4);
        nSeed = (nSeed >> 0xb) | ((~nSeed << 0x15) + 0x11111111u);
        nKey = (nKey + t) * 0x21 + 3 + w;
    }
}

__attribute__((constructor)) void patch_decrypt() {
    volatile uint32_t* p = (volatile uint32_t*)(uintptr_t)&hs_Storm_SFILE_Decrypt;
    uint32_t target = (uint32_t)(uintptr_t)&decrypt_any;
    p[0] = 0x08000000u | ((target >> 2) & 0x03FFFFFFu);  // j decrypt_any
    p[1] = 0;                                             // nop (delay slot)
    FlushCache(0);  // write back the data cache
    FlushCache(2);  // invalidate the instruction cache
}
}  // namespace
#endif
