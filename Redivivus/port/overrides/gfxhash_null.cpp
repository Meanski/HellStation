// D2CMP's GFXHASH_CalcDirectionIndex, with a null sprite entry read as "no data".
//
// SPRITECACHE_LoadDCC returns null when a sprite can't be loaded, and its
// callers pass that straight to GFXHASH_FindEntryByGfxData, which reads
// through it here (pCelEntry->dwCacheFlags). Entering a game on the PS2 does
// that a few times (PORTING_LOG, 2026-11-20): PCSX2 lets the null read through,
// real hardware would fault. Here a null entry reads as an entry whose
// "no data" flag (dwCacheFlags bit 0) is set, a case the function already
// handles, and the first ones are logged with the unit asking. The rest is the
// generated function otherwise unchanged. An override (cmake/port.cmake): the
// generated definition is weakened.
//
// One direction a block on a small-RAM target. The divisor this function hands
// back is how many directions of a sprite file go into one cache block, and so
// into one decode: 4 for a monster with 8 directions, 8 for a player. A monster
// facing one way then costs its group of 4, and SPRITECACHE_LoadSpriteWithConversion
// loads the other group of 4 straight after it ("nFrameStep > 1"): all 8 directions
// decoded and cached for one drawn. A Wendigo's death was two decodes of 172 ms
// and 770 KiB of a 2.5 MB cache (PORTING_LOG, 2026-12-04). With a divisor of 1,
// which the game already uses for monsters with 16 or 32 directions and for a
// dead player, a block is one direction: the decode and the memory are for what
// is drawn, and the second-group load doesn't happen.
#include "Source/D2CMP/SRC/GfxHash.h"
#include "Source/D2CMP/SRC/CelCmp.h"
#include "Source/D2Client/D2GfxDataStrc.h"
#include "Redivivus/port/platform.h"

namespace {
// 1 on a target with 32 MB or less (asked once: it doesn't change).
uint32_t group_of(uint32_t n) {
    static int s_small = -1;
    if (s_small < 0) {
        hs_mem_info mi = {};
        hs_mem_query(&mi);
        s_small = mi.phys_total && mi.phys_total <= (32u << 20);
        if (s_small) hs_log("sprite cache: one direction a block (the game groups 4 for monsters, 8 for players)");
    }
    return s_small ? 1 : n;
}
}  // namespace

namespace D2CMP::SRC::GfxHash {

uint32_t __fastcall GFXHASH_CalcDirectionIndex(D2GfxDataStrc * pGfxData, uint32_t * pnDirectionDivisor, D2CelFileCacheEntryStrc * pCelEntry) {
    // HellStation: a sprite that failed to load (SPRITECACHE_LoadDCC returned
    // null) arrives here as a null entry; read it as an entry with no data.
    static D2CelFileCacheEntryStrc s_noData = [] { D2CelFileCacheEntryStrc e = {}; e.dwCacheFlags = 1; return e; }();
    if (!pCelEntry) {
        static unsigned s_logged;
        if (++s_logged <= 16)
            hs_log("gfxhash: no sprite for unit type %d class %d mode %d (direction index read as empty)",
                   (int)pGfxData->eUnitType, (int)pGfxData->nClassId, (int)pGfxData->nMode);
        pCelEntry = &s_noData;
    }
    uint32_t dwDirectionMask;
    int nDirFrameTable;
    uint32_t nDirFrameIdx = 0;
    *pnDirectionDivisor = 0;
    if (pGfxData->eUnitType != UNIT_PLAYER) {
      eD2UnitType nType;
      if (pGfxData->eUnitType != UNIT_MONSTER) {
        *pnDirectionDivisor = 1;
        nType = pGfxData->eUnitType;
        if (nType == UNIT_OBJECT) {
          return nDirFrameIdx / *pnDirectionDivisor;
        }
        if (nType != UNIT_COUNT || !(pGfxData->dwFlags & 2)) {
          if (nType == UNIT_ITEM) {
            return (uint32_t)pGfxData->nDirection / *pnDirectionDivisor;
          }
          if (nType != UNIT_MISSILE) {
            return nDirFrameIdx / *pnDirectionDivisor;
          }
        }
        if (nType == UNIT_ITEM) {
          return (uint32_t)pGfxData->nDirection / *pnDirectionDivisor;
        }
        if (pCelEntry->dwCacheFlags & 1) {
          return nDirFrameIdx / *pnDirectionDivisor;
        }

        dwDirectionMask = pCelEntry->nDirections;
        nDirFrameTable = pGfxData->nDirection;
      } else {
        if (pCelEntry->dwCacheFlags & 1) {
          return 0;
        }

        *pnDirectionDivisor = pCelEntry->nDirections != 8 ? 1 : group_of(4);
        dwDirectionMask = pCelEntry->nDirections;
        nDirFrameTable = pGfxData->nDirection;
      }

      nDirFrameIdx = CelCmp::CELCMP_GetDirectionFrameTableIndex(nDirFrameTable, dwDirectionMask);
    } else {
      *pnDirectionDivisor = group_of(8);
      if (!pGfxData->nMode || pGfxData->nMode == 0x11 || pGfxData->dwRenderFlags & 2) {
        *pnDirectionDivisor = 1;
      }
      if (!(pCelEntry->dwCacheFlags & 1)) {
        dwDirectionMask = pCelEntry->nDirections;
        nDirFrameTable = pGfxData->nDirection;
        nDirFrameIdx = CelCmp::CELCMP_GetDirectionFrameTableIndex(nDirFrameTable, dwDirectionMask);
      }
    }
    if (*pnDirectionDivisor) {
      return nDirFrameIdx / *pnDirectionDivisor;
    }

    return 0;
}

}  // namespace D2CMP::SRC::GfxHash
