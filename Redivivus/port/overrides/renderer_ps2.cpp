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
#include "Source/D2CMP/D2CMP.h"
#include "Source/D2Client/D2GfxDataStrc.h"
#include "Source/D2Glide/glBlocks.h"
#include "Source/D2Common/D2TileLibraryEntryStrc.h"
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

// ---- Stage 2: images on the GS (PS2 only; the hooks are null elsewhere) ----------
// Used for frames with no map in them (the menus), when the boot switch is set: the
// in-game kinds aren't on the GS yet, and a frame is one or the other.
extern "C" {
int hs_gs_enabled(void) __attribute__((weak));
int hs_gs_menus_enabled(void) __attribute__((weak));
int hs_gs_texture_find(const void* key, uint32_t key2) __attribute__((weak));
int hs_gs_texture_put(const void* key, uint32_t key2, const uint8_t* pixels, int tw, int th) __attribute__((weak));
void hs_gs_quad(int handle, int x, int y, int w, int h, int tw, int th, int blend, uint32_t rgb, int alpha) __attribute__((weak));
void hs_gs_tile(int handle, int x, int y, const uint8_t light[4]) __attribute__((weak));
extern int hs_drawing_ui __asm__("hs_drawing_ui");  // overrides/panel_art_lazy.cpp: nonzero while DRAW_UI draws
}
bool g_hwFrame;          // this frame's images go to the GS
uint32_t g_mapDraws;     // ground and wall tiles drawn this frame
BYTE* g_paletteTables[0x48];  // SetPaletteTable's 0x48 tables, copied as the renderers do: [0x45] is the text colours, three bytes each
alignas(64) uint8_t g_raster[256 * 256];

int pow2(int n) { int p = 16; while (p < n) p <<= 1; return p; }
// The sprite's frame as a GS texture and a quad, as the Direct3D renderer places it
// (RENDERER_DIRECT3D_UploadTextureToCache and DrawPalettedQuad). False: not drawn
// here (too big, no memory), and the caller falls back to nothing this frame.
bool hw_image(D2GfxDataStrc* pData, int x, int y, int mode, BYTE* pPalette, uint32_t rgb) {
    namespace Cel = D2CMP::SRC::CelCmp;
    if (!D2CMP::SRC::SpriteCache::SPRITECACHE_GetOrLoadSprite(pData, 0, 1) || !pData->pDC6Block) return false;
    DC6Block* b = pData->pDC6Block;
    int w = Cel::GetDC6Width(b), h = Cel::GetDC6Height(b), ox = Cel::GetDC6OffsetX(b), oy = Cel::GetDC6OffsetY(b);
    if (w <= 0 || h <= 0 || w > 256 || h > 256) return false;
    int tw = pow2(w), th = pow2(h);
    // The block's address can be reused by another sprite: its size and offsets ride in the key.
    uint32_t key2 = (uint32_t)w | (uint32_t)h << 9 | ((uint32_t)(ox & 0x3f) << 18) | ((uint32_t)(oy & 0x3f) << 24) ^
                    (uint32_t)(uintptr_t)pPalette * 2654435761u;
    int tex = hs_gs_texture_find(b, key2);
    if (tex < 0) {
        memset(g_raster, 0, (size_t)tw * th);
        Cel::CELCMP_DrawCelFrame(pData, -ox, th - oy - 1, 0, 0, g_raster, th, tw, nullptr, nullptr, pPalette);
        tex = hs_gs_texture_put(b, key2, g_raster, tw, th);
        if (tex < 0) return false;
    }
    // Draw modes as the Direct3D renderer maps them (SetDrawModeAndGetAlpha): 5 and 7
    // solid, 3 additive, 0-2 a quarter, a half and three quarters, 4 darken: the screen
    // times the sprite, which the GS does by brightness (one factor for all three
    // channels: the engraved text on the menu's buttons is drawn this way).
    int blend = mode == 3 ? 1 : mode == 4 ? 2 : 0;
    int alpha = mode == 0 ? 0x20 : mode == 1 ? 0x40 : mode == 2 ? 0x60 : 0x80;
    hs_gs_quad(tex, x + ox, y + oy - th, tw, th, tw, th, blend, mode == 4 ? 0x808080 : rgb, alpha);
    return true;
}
uint32_t tint_of(int table) {  // a text colour: gpPaletteTable[0x45], three bytes an entry
    if (table <= 0 || table > 20 || !g_paletteTables[0x45]) return 0x808080;
    const uint8_t* c = g_paletteTables[0x45] + table * 3;
    return (uint32_t)(c[0] >> 1) | (uint32_t)(c[1] >> 1) << 8 | (uint32_t)(c[2] >> 1) << 16;
}
void __fastcall SetPaletteTable(BYTE** ppTables) {
    memcpy(g_paletteTables, ppTables, sizeof g_paletteTables);
    g_soft.nfpSetPaletteTable(ppTables);
}

// ---- Stage 3: ground tiles on the GS, under the software frame --------------------
// With the boot switch (gs-renderer): a floor tile is a 256x128 texture (rasterised as
// the Glide renderer does) and one quad, lit by the mean of its four corner lights;
// the software frame, cleared at each BeginScene and without its ground, is shown on
// top with its untouched pixels transparent (video.cpp), so sprites, walls, the
// panels and the controller overlay stay as they are.
bool g_hwMap;
alignas(64) uint8_t g_tileRaster[0x8000];
bool hw_ground(D2TileLibraryEntryStrc* pTile, D2GfxLightExStrc* pLight, int x, int y, int panels) {
    // The tile's pixels in main memory are only wanted to make the texture: a tile
    // that is on the GS is not touched there, and ages out of the tile cache.
    uint32_t key2 = 0x71e00000u | ((uint32_t)pTile->nSubTiles & 0xfffff);  // the 0x71e marks a floor tile for the pool (video.cpp)
    int tex = hs_gs_texture_find(pTile, key2);
    if (tex < 0) {
        if (!D2CMP::SRC::SpriteCache::SPRITECACHE_AllocEntry(pTile, 1, 0)) return true;  // as the software draw: nothing
        D2Glide::glBlocks::GLBLOCKS_RenderTileSubBlocks(pTile, g_tileRaster);
        tex = hs_gs_texture_put(pTile, key2, g_tileRaster, 256, 128);
        if (tex < 0) return false;
    }
    // The tile's four corners in its light table, as the software renderer reads it
    // (D2gfx fpDrawGroundTile): entries of 12 bytes, the intensity first, eight to a row,
    // the tile's 6x6 points starting at row 1, column 1. Top, right, bottom, left.
    uint8_t light[4] = {0x80, 0x80, 0x80, 0x80};
    if (pLight) {
        static const int kCorner[4] = {1 + 1 * 8, 6 + 1 * 8, 6 + 6 * 8, 1 + 6 * 8};
        const uint8_t* l = (const uint8_t*)pLight;
        for (int i = 0; i < 4; i++) light[i] = (uint8_t)(l[kCorner[i] * 12] >> 1);
    }
    x -= 0x50;
    if (panels == 1) x -= 640 / 4;
    if (panels == 2) x += 640 / 4;
    hs_gs_tile(tex, x, y, light);
    return true;
}
BOOL __fastcall BeginScene(BOOL bClear, BYTE r, BYTE g, BYTE b) {
    g_hwMap = hs_gs_enabled && hs_gs_enabled() && hs_gs_quad;
    return g_soft.nfpBeginScene(g_hwMap ? 1 : bClear, r, g, b);
}

BOOL __fastcall EndScene1() {
    // Next frame's images go to the GS when this one drew no map.
    g_hwFrame = hs_gs_menus_enabled && hs_gs_menus_enabled() && !g_mapDraws;
    g_mapDraws = 0;
    end_frame();
    return g_soft.fpEndScene1();
}
void __fastcall DrawGroundTile(D2TileLibraryEntryStrc* a, D2GfxLightExStrc* b, int c, int d, int e, int f, BYTE g, int h, void* i) {
    g_n.calls[kGround]++;
    g_mapDraws++;
    if (g_hwMap && hw_ground(a, b, c, d, h)) return;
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
    if (g_hwFrame && hw_image(pData, x, y, mode, pPalette, 0x808080)) return 1;
    // On the map: the sprites that blend with what is under them (modes 0-3) go to the
    // GS, where the ground is. They are then under every software sprite, until those
    // move too; in the software frame they blended against nothing (a black halo).
    // Not the in-game UI's (hs_drawing_ui, set around DRAW_UI): those belong over the map,
    // and the hireling portrait (mode 1) went under the HUD with the ground through it.
    if (g_hwMap && g_mapDraws && !hs_drawing_ui && mode >= 0 && mode <= 3 && hw_image(pData, x, y, mode, pPalette, 0x808080)) return 1;
    return g_soft.nfpDrawImage(pData, x, y, gamma, mode, pPalette);
}
void __fastcall DrawShiftedImage(D2GfxDataStrc* pData, int x, int y, DWORD gamma, DRAWMODE mode, GLOBALPALLETE table) {
    g_n.calls[kShifted]++;
    g_n.mode[(int)mode & 15]++;
    note_table((const void*)(uintptr_t)(0x10000u + (unsigned)table));  // a table number, kept apart from pointers
    if (g_hwFrame && hw_image(pData, x, y, (int)mode, nullptr, tint_of((int)table))) return;
    if (g_hwMap && g_mapDraws && !hs_drawing_ui && (int)mode >= 0 && (int)mode <= 3 && !table && hw_image(pData, x, y, (int)mode, nullptr, 0x808080)) return;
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
        hs_renderer_table.nfpBeginScene = BeginScene;
        hs_renderer_table.nfpSetPaletteTable = SetPaletteTable;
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
