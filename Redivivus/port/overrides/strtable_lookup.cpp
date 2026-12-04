// The string tables' key lookup (STRTABLE_FindStringByKey, static in
// Source/D2Lang/StrTable/strtable.cpp) without misaligned reads. A .tbl file's hash
// nodes are 17 bytes each, so a node's string offset (at +7) and its index (at +1) sit
// at any alignment, and the header's probe limit is at 0x0D. The generated body reads
// them through casts: on a real EE an address error each, done in software
// (backend/ps2/unaligned.cpp), and the console's busiest site by far: 6.9 million while
// a game loaded (PORTING_LOG 2026-12-04). The same probe, the fields read through memcpy.
//
// Static and reached through its section: its first instruction is patched at start-up
// to jump here (as storm_decrypt.cpp does). MIPS only.
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(__mips__)
extern "C" void FlushCache(int operation);
extern "C" void hs_D2Lang_STRTABLE_FindStringByKey(void);  // address only (globalized, cmake/port.cmake)
extern "C" uint32_t hs_STRTABLE_HashString(char*, uint32_t) __asm__("_ZN6D2Lang8StrTable8strtable19STRTABLE_HashStringEPcj");

namespace {
uint16_t rd16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
int32_t rd32(const uint8_t* p) { int32_t v; memcpy(&v, p, 4); return v; }

// D2StringTableTblFileStrc (strtable.h), pack(1), 0x15 bytes: wIndexCount at 2, nNodeCount
// at 4, nHashMaxTries at 0x0D; then the index (wIndexCount words), then the nodes.
uint16_t find_string_by_key(uint16_t** ppHashTable, uint8_t* pbKey, uint16_t** pnTextOut, uint8_t* pTbl) {
    int nIndexBytes = rd16(pTbl + 2) * 2;
    int32_t nNodes = rd32(pTbl + 4);
    uint32_t nMaxTries = (uint32_t)rd32(pTbl + 0x0D);
    uint32_t nHashIdx = hs_STRTABLE_HashString((char*)pbKey, (uint32_t)nNodes);
    if (nMaxTries == 0) return 0xffff;
    uint32_t nProbes = 0;
    do {
        const uint8_t* slot = pTbl + 0x15 + nHashIdx * 0x11 + nIndexBytes;
        nProbes++;
        if (slot[0] == 1 && !strcmp((const char*)pTbl + rd32(slot + 7), (const char*)pbKey)) {
            if (!ppHashTable[nHashIdx]) hs_fatal("string table: key found with no text (as the original's halt at 0x296)");
            *pnTextOut = ppHashTable[nHashIdx];
            return rd16(slot + 1);
        }
        nHashIdx = (int)(nHashIdx + 1) % nNodes;
    } while (nProbes < nMaxTries);
    return 0xffff;
}

__attribute__((constructor)) void patch_find_string_by_key() {
    volatile uint32_t* p = (volatile uint32_t*)(uintptr_t)&hs_D2Lang_STRTABLE_FindStringByKey;
    uint32_t target = (uint32_t)(uintptr_t)&find_string_by_key;
    p[0] = 0x08000000u | ((target >> 2) & 0x03FFFFFFu);  // j find_string_by_key
    p[1] = 0;
    FlushCache(0);
    FlushCache(2);
}
}  // namespace
#endif
