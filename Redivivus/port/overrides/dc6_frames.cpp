// The sprite cache's DC6 frame finder (SPRITECACHE_FindFrameBlock, static in
// Source/D2CMP/SRC/SpriteCache.cpp) without its word read at a frame's start. A DC6's
// frames follow each other at any byte offset, and the generated body tests each
// frame's first field with `*(int*)(pFrameData + off)`: on a real EE an address error
// every time, done in software (backend/ps2/unaligned.cpp) at the busiest site the
// console logged, 45,000 in the menus alone (PORTING_LOG 2026-12-04). The same walk
// with the fields read through memcpy.
//
// The function is static and reached through its section, so its first instruction
// is patched at start-up to jump here (as storm_decrypt.cpp does). MIPS only.
#include <cstdint>
#include <cstring>

#if defined(__mips__)
extern "C" void FlushCache(int operation);
extern "C" void hs_D2CMP_SPRITECACHE_FindFrameBlock(void);  // address only (globalized, cmake/port.cmake)
extern "C" uint32_t hs_GetDirectionFrameTableIndex(int, uint32_t)
    __asm__("_ZN5D2CMP3SRC6CelCmp34CELCMP_GetDirectionFrameTableIndexEij");

namespace {
// A DC6Block's fields at their offsets: flip 0, width 4, height 8, alloc size 0x14, length 0x1c.
int32_t rd32(const uint8_t* p) { int32_t v; memcpy(&v, p, 4); return v; }
}  // namespace

#include "Source/D2CMP/D2CMP.h"
#include "Source/D2Client/D2GfxDataStrc.h"

namespace {
uint8_t* find_frame_block(D2GfxDataStrc* pGfxData, uint8_t* pFrameData, D2CelDecodeStateStrc* pDecode) {
    if (!pFrameData || !pDecode || (uint32_t)pGfxData->nFrameNumber >= (uint32_t)pDecode->nFramesPerDir) return nullptr;
    uint32_t nDirIdx;
    int nFrameOffset = 0;
    eD2UnitType eUnitType = pGfxData->eUnitType;
    if (!(eUnitType == UNIT_COUNT && (pGfxData->dwFlags & 2)) && eUnitType == UNIT_OBJECT) {
        nDirIdx = 0;
    } else if (!(eUnitType == UNIT_COUNT && (pGfxData->dwFlags & 2)) && eUnitType == UNIT_ITEM) {
        nDirIdx = pGfxData->nDirection;
    } else {
        nDirIdx = hs_GetDirectionFrameTableIndex(pGfxData->nDirection, pDecode->nDirectionsPlus1 - 1);
    }
    if ((int)nDirIdx >= (int)(pDecode->nDirectionsPlus1 - 1)) return nullptr;
    nFrameOffset = pDecode->aDirOffsets[nDirIdx];
    if (nFrameOffset < 0) return nullptr;
    uint8_t* pBlock = pFrameData;
    for (int i = 0; i <= pGfxData->nFrameNumber; i++) {
        pBlock = pFrameData + nFrameOffset;
        if (rd32(pBlock)) return nullptr;                       // flip
        if (0x100 < (uint32_t)rd32(pBlock + 4)) return nullptr; // width
        if (0x100 < (uint32_t)rd32(pBlock + 8)) return nullptr; // height
        nFrameOffset = nFrameOffset + 0x23 + rd32(pBlock + 0x1c) + rd32(pBlock + 0x14);  // length, alloc size
        if (nFrameOffset < 0) return nullptr;
    }
    return pBlock;
}

__attribute__((constructor)) void patch_find_frame_block() {
    volatile uint32_t* p = (volatile uint32_t*)(uintptr_t)&hs_D2CMP_SPRITECACHE_FindFrameBlock;
    uint32_t target = (uint32_t)(uintptr_t)&find_frame_block;
    p[0] = 0x08000000u | ((target >> 2) & 0x03FFFFFFu);  // j find_frame_block
    p[1] = 0;
    FlushCache(0);
    FlushCache(2);
}
}  // namespace
#endif
