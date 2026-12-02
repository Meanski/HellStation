// The port's own renderer table: the first stage of a hardware renderer for the PS2.
//
// Diablo II draws everything through one table of functions, D2RendererFunctionsStrc
// (Source/D2gfx/D2GFX.h): the game shipped four implementations (GDI, DirectDraw,
// Glide, Direct3D) and D2GFX_Initialize picks one. The ports use the GDI one, a
// software renderer into an 8-bit frame that the backend uploads whole. The plan
// (docs/port/NEXT.md, "A hardware renderer") is a fifth implementation that draws
// tiles and sprites as GS textures, as Blizzard's Direct3D renderer does on a PC
// (Source/D2Direct3D, the worked example), so that drawing leaves the CPU and the
// tile and sprite caches leave main RAM for the GS's 4 MB.
//
// Stage 1, here: the table the game selects is this file's copy of the GDI table
// (cmake/port.cmake renames D2gfx's reference to it), and each drawing entry counts
// its calls before passing them on. Nothing on screen changes. Every 250 frames one
// line says what a frame is made of: draws by kind, sprites by blend mode, and how
// many different palettes they asked for. Later stages replace entries one at a time.
#include <cstdint>
#include <cstring>

#include "Source/D2gfx/D2GFX.h"
#include "Redivivus/port/platform.h"

namespace D2Gdi::Renderer::Windowed { extern D2RendererFunctionsStrc WindowedFunctionTable; }

extern "C" {
D2RendererFunctionsStrc hs_renderer_table;  // what D2GFX_Initialize selects for the GDI mode
}

namespace {
D2RendererFunctionsStrc g_soft;  // the software renderer's own entries

enum Kind { kImage, kShifted, kCrop, kClipped, kFast, kPerspective, kShadow, kGround, kWall, kTransWall, kShadowTile, kRect, kLine, kLight, kKinds };
const char* const kKindName[kKinds] = {"image", "shifted", "crop", "clipped", "fast", "perspective", "shadow", "ground", "wall",
                                       "transwall", "shadowtile", "rect", "line", "light"};
struct Counts {
    uint32_t calls[kKinds];
    uint32_t mode[16];         // DrawImage and DrawShiftedImage, by draw mode
    uint32_t palettes;         // the most different palette tables asked for in one frame
    uint32_t frames;
} g_n;
// The palette tables asked for this frame (DrawImage's pPalette, the shifted draw's
// table number), for the count of different ones.
const void* g_frameTables[64];
unsigned g_frameTableCount;

void note_table(const void* p) {
    if (!p) return;
    for (unsigned i = 0; i < g_frameTableCount; i++)
        if (g_frameTables[i] == p) return;
    if (g_frameTableCount < 64) g_frameTables[g_frameTableCount++] = p;
}
void end_frame() {
    if (g_frameTableCount > g_n.palettes) g_n.palettes = g_frameTableCount;
    g_frameTableCount = 0;
    if (++g_n.frames < 250) return;
    char line[400];
    int len = 0;
    for (int k = 0; k < kKinds && len < (int)sizeof line - 24; k++)
        if (g_n.calls[k]) len += snprintf(line + len, sizeof line - len, " %s %u", kKindName[k], (unsigned)(g_n.calls[k] / g_n.frames));
    hs_log("draws a frame:%s", len ? line : " none");
    len = 0;
    for (int m = 0; m < 16 && len < (int)sizeof line - 24; m++)
        if (g_n.mode[m]) len += snprintf(line + len, sizeof line - len, " mode%d %u", m, (unsigned)(g_n.mode[m] / g_n.frames));
    hs_log("  sprite draws by mode, a frame:%s; most palette tables in one frame %u", len ? line : " none", (unsigned)g_n.palettes);
    memset(&g_n, 0, sizeof g_n);
}

BOOL __fastcall EndScene1() {
    end_frame();
    return g_soft.fpEndScene1();
}
void __fastcall DrawGroundTile(D2TileLibraryEntryStrc* a, D2GfxLightExStrc* b, int c, int d, int e, int f, BYTE g, int h, void* i) {
    g_n.calls[kGround]++;
    g_soft.nfpDrawGroundTile(a, b, c, d, e, f, g, h, i);
}
void __fastcall DrawPerspectiveImage(D2GfxDataStrc* a, int b, int c, DWORD d, int e, int f, BYTE* g) {
    g_n.calls[kPerspective]++;
    g_soft.nfpDrawPerspectiveImage(a, b, c, d, e, f, g);
}
BOOL __fastcall DrawImage(D2GfxDataStrc* pData, int x, int y, DWORD gamma, int mode, BYTE* pPalette) {
    g_n.calls[kImage]++;
    g_n.mode[mode & 15]++;
    note_table(pPalette);
    return g_soft.nfpDrawImage(pData, x, y, gamma, mode, pPalette);
}
void __fastcall DrawShiftedImage(D2GfxDataStrc* pData, int x, int y, DWORD gamma, DRAWMODE mode, GLOBALPALLETE table) {
    g_n.calls[kShifted]++;
    g_n.mode[(int)mode & 15]++;
    note_table((const void*)(uintptr_t)(0x10000u + (unsigned)table));  // a table number, kept apart from pointers
    g_soft.nfpDrawShiftedImage(pData, x, y, gamma, mode, table);
}
void __fastcall DrawVerticalCropImage(D2GfxDataStrc* a, int b, int c, int d, int e, int f) {
    g_n.calls[kCrop]++;
    g_soft.nfpDrawVerticalCropImage(a, b, c, d, e, f);
}
void __fastcall DrawShadow(D2GfxDataStrc* a, int b, int c) {
    g_n.calls[kShadow]++;
    g_soft.nfpDrawShadow(a, b, c);
}
void __fastcall DrawImageFast(D2GfxDataStrc* a, int b, int c, BYTE d) {
    g_n.calls[kFast]++;
    g_soft.nfpDrawImageFast(a, b, c, d);
}
void __fastcall DrawClippedImage(D2GfxDataStrc* a, int b, int c, void* d, int e) {
    g_n.calls[kClipped]++;
    g_soft.nfpDrawClippedImage(a, b, c, d, e);
}
BOOL __fastcall DrawWallTile(D2TileLibraryEntryStrc* a, int b, int c, D2GfxLightStrc* d, int e) {
    g_n.calls[kWall]++;
    return g_soft.nfpDrawWallTile(a, b, c, d, e);
}
BOOL __fastcall DrawTransWallTile(D2TileLibraryEntryStrc* a, int b, int c, D2GfxLightStrc* d, int e, BYTE f) {
    g_n.calls[kTransWall]++;
    return g_soft.nfpDrawTransWallTile(a, b, c, d, e, f);
}
BOOL __fastcall DrawShadowTile(D2TileLibraryEntryStrc* a, int b, int c, int d, int e) {
    g_n.calls[kShadowTile]++;
    return g_soft.nfpDrawShadowTile(a, b, c, d, e);
}
void __fastcall DrawSolidRectEx(int a, int b, int c, int d, DWORD e, DRAWMODE f) {
    g_n.calls[kRect]++;
    g_soft.nfpDrawSolidRectEx(a, b, c, d, e, f);
}
void __fastcall DrawSolidRectAlpha(int a, int b, int c, int d, DWORD e, BYTE f) {
    g_n.calls[kRect]++;
    g_soft.nfpDrawSolidRectAlpha(a, b, c, d, e, f);
}
void __fastcall DrawLine(int a, int b, int c, int d, DWORD e, BYTE f) {
    g_n.calls[kLine]++;
    g_soft.nfpDrawLine(a, b, c, d, e, f);
}
void __fastcall DrawLight(DWORD* a, DWORD* b, int c, int d) {
    g_n.calls[kLight]++;
    g_soft.nfpDrawLight(a, b, c, d);
}

// Before main: the GDI table is constant data, so the copy is whole by the time
// D2GFX_Initialize reads this one.
struct Install {
    Install() {
        g_soft = D2Gdi::Renderer::Windowed::WindowedFunctionTable;
        hs_renderer_table = g_soft;
        hs_renderer_table.fpEndScene1 = EndScene1;
        hs_renderer_table.nfpDrawGroundTile = DrawGroundTile;
        hs_renderer_table.nfpDrawPerspectiveImage = DrawPerspectiveImage;
        hs_renderer_table.nfpDrawImage = DrawImage;
        hs_renderer_table.nfpDrawShiftedImage = DrawShiftedImage;
        hs_renderer_table.nfpDrawVerticalCropImage = DrawVerticalCropImage;
        hs_renderer_table.nfpDrawShadow = DrawShadow;
        hs_renderer_table.nfpDrawImageFast = DrawImageFast;
        hs_renderer_table.nfpDrawClippedImage = DrawClippedImage;
        hs_renderer_table.nfpDrawWallTile = DrawWallTile;
        hs_renderer_table.nfpDrawTransWallTile = DrawTransWallTile;
        hs_renderer_table.nfpDrawShadowTile = DrawShadowTile;
        hs_renderer_table.nfpDrawSolidRectEx = DrawSolidRectEx;
        hs_renderer_table.nfpDrawSolidRectAlpha = DrawSolidRectAlpha;
        hs_renderer_table.nfpDrawLine = DrawLine;
        hs_renderer_table.nfpDrawLight = DrawLight;
    }
} g_install;
}  // namespace
