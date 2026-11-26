// D2Win's D2WINPAL_LoadPaletteFiles, reading the .pl2 in order into its tables.
//
// The generated function loads the whole .pl2 (432 KiB: the loading screen's,
// DATA\GLOBAL\Palette\Loading\pal.pl2, then the act's) into a temporary block,
// copies slices of it into D2WinPalette.cpp's fixed tables and frees it. It runs
// twice at every act change, when the heap is fullest, and the 433 KiB request
// was the one that failed in Act 4's town and, earlier, going from Act 2 to Act 3
// (PORTING_LOG, 2026-11-26/27). Here the slices are read in file order straight
// into their tables, so the file is never in memory whole. The slices lie back to
// back from offset 0 (checked against the generated copies below), so no seeking
// is needed (Storm can't seek in a compressed file: a seek-and-read version halted
// on its first read).
//
// The generated copy of the last slice starts 3 bytes into an entry and runs
// 3,328 bytes, past the end of the file by a few bytes: it read the 800 bytes
// of slack the game's loader allocates after every file. The last read here is
// cut to the file's size and the rest of that table left zero.
//
// The .dat it also loaded (and freed unread) isn't loaded. The rest is the
// generated body unchanged. An override (cmake/port.cmake): the generated
// definition is weakened, and the file-static tables it fills are globalized by
// rename.
#include <cstdint>
#include <cstring>
#include "Source/D2Hell/D2HellRoot.h"
#include "Source/D2CMP/Draw.h"
#include "Source/D2gfx/D2gfx.public.h"
#include "Source/D2Win/Src/D2WinPalette.h"
#include "Redivivus/port/platform.h"

// D2WinPalette.cpp's tables (statics globalized by rename, or already global).
extern uint8_t hs_D2Win_gnPaletteIndexCounter[39];
extern uint8_t hs_D2Win_gPaletteTransposeBase[3328];
extern uint8_t hs_D2Win_gPaletteMenuInGame[256];
extern uint8_t hs_D2Win_gPaletteAct1Outdoor[32768];
extern uint8_t hs_D2Win_gPaletteAct2[65536];
extern uint8_t hs_D2Win_gPaletteUnits[256];
extern uint8_t hs_D2Win_gPaletteDataMenuInGame[256];
extern PALETTEENTRY hs_D2Win_MostLikelyCurrentPalletePtr[256];
extern uint8_t hs_D2Win_gPaletteDataBase[12544];
extern uint8_t hs_D2Win_gPaletteAct5[65536];
extern uint8_t gPaletteAct1[196608];
extern uint8_t gPaletteActNeutral[65536];

namespace D2Win::Src::D2WinPalette {

BOOL __stdcall D2WINPAL_LoadPaletteFiles(char* szText1, char* szText2) {
    (void)szText1;  // the .dat: loaded and freed unread by the generated function
    D2PoolManagerStrc* m = nullptr;
    D2MPQFileStrc* f = nullptr;
    if (!D2Hell::CheckIfFileExists(m, szText2, &f, 0) || !f) return 0;
    const uint32_t fileSize = D2Hell::D2FILE_GetFileSize(m, f, nullptr);
    uint32_t at = 0;
    // One slice: where it starts in the file (an entry index times 4, plus a byte
    // offset), where it goes, how long. In file order; cut at the end of the file.
    auto slice = [&](uint32_t from, void* dst, uint32_t len) {
        if (from != at) {  // not back to back: the generated copy's layout changed
            hs_log("palette: %s slice at %u, expected %u", szText2, (unsigned)from, (unsigned)at);
            return;
        }
        uint32_t take = at >= fileSize ? 0 : (len < fileSize - at ? len : fileSize - at);
        if (take) D2Hell::D2FILE_ReadFile(m, f, dst, take);
        if (take < len) memset((uint8_t*)dst + take, 0, len - take);
        at += len;
    };
    PALETTEENTRY* const pal = hs_D2Win_MostLikelyCurrentPalletePtr;
    slice(0, pal, 0x100 * 4);
    // gPaletteDataBase gets the file from entry 0x100 for 0x3100 bytes; the generated
    // copies into it from entries 0x900 and 0xd00 land on bytes it already holds.
    slice(0x100 * 4, hs_D2Win_gPaletteDataBase, 0x3100);
    slice(0xd40 * 4, gPaletteAct1, 0x30000);
    slice(0xcd40 * 4, hs_D2Win_gPaletteAct2, 0x10000);
    slice(0x10d40 * 4, hs_D2Win_gPaletteAct5, 0x10000);
    slice(0x14d40 * 4, hs_D2Win_gPaletteAct1Outdoor, 0x8000);
    slice(0x16d40 * 4, gPaletteActNeutral, 0x10000);
    slice(0x1ad40 * 4, hs_D2Win_gPaletteUnits, 0x40 * 4);
    slice(0x1ad80 * 4, hs_D2Win_gnPaletteIndexCounter, 9 * 4 + 3);  // 9 entries, then red/green/blue of a 10th
    slice(0x1ad89 * 4 + 3, hs_D2Win_gPaletteTransposeBase, 0x340 * 4);
    D2Hell::D2FILE_CloseFile(m, f);

    // From here as generated.
    for (uint32_t i = 0; i < 0x400; i += 4) (&pal[0].peFlags)[i] = '\x05';
    uint8_t* pSrcBytes = &pal[0].peBlue;
    for (uint32_t i = 0; i < 0x100; i++, pSrcBytes += 4) {
        uint32_t r = (uint32_t)((PALETTEENTRY*)(pSrcBytes - 2))->peRed * 0xaa / 100;
        uint32_t rr = r < 0x100 ? r : 0xff;
        uint32_t g = (uint32_t)pSrcBytes[-1] * 0xaa / 100;
        uint32_t gg = g < 0x100 ? g : 0xff;
        uint32_t b = (uint32_t)*pSrcBytes * 0xaa / 100;
        if ((int32_t)b > 0xff) b = 0xff;
        hs_D2Win_gPaletteMenuInGame[i] =
            D2CMP::Draw::D2GFX_FindNearestPaletteIndex(pal, 0x100, rr & 0xff, (uint8_t)gg, (uint8_t)b);
        hs_D2Win_gPaletteDataMenuInGame[i] = D2CMP::Draw::D2GFX_FindNearestPaletteIndex(
            pal, 0x100, (uint32_t)((PALETTEENTRY*)(pSrcBytes - 2))->peRed, 0, 0);
    }
    D2WINPALETTE_LoadPalettes();
    D2gfx::D2GFX::D2GFX_SetPalette(pal);
    return 1;
}

}  // namespace D2Win::Src::D2WinPalette
