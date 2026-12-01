// The controller's overlay (Redivivus/port/input/game.h, docs/port/controller.md):
// a frame around the focused control and a bar of button prompts along the bottom.
//
// Drawn into the game's 8-bit back buffer at the end of every scene, after the
// game's cursor, by a wrap on D2GFX_EndScene (004f6190; every caller is outside
// D2GFX.cpp: D2WinMain's front-end loop, D2Client's game and loading screens).
// Shapes are written straight into gpRenderBackBufferBits (pitch
// RENDERER_nWindowWidth, as Windowed.cpp's own fills use it) in the palette entries
// nearest to fixed colours, looked up in the renderer's current palette
// (prgbq_00989c40, set by Windowed SetPalette), so they hold up across the act
// palettes. The labels are D2Win's own Font16 (DRAW_text after
// SetAndReturnLastFont, restored afterwards): the front end is drawn at 800x600
// and the PS2 scales it to a TV picture, where the smaller button font blurs.
// The cursor is hidden through D2WINMAIN_SetCursorVisible; D2Win shows it again
// at every mouse move (D2WIN_HandleMouseMove), so it's re-hidden every frame
// for as long as the controller asks.
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"
#include "Redivivus/port/input/game.h"
#include "Redivivus/port/input/input.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#  define HS_SC
#else
#  define HS_FC __attribute__((__fastcall__))
#  define HS_SC __attribute__((__stdcall__))
#endif

extern "C" {
HS_SC int hs_orig_EndScene(void) __asm__("hs_orig__ZN5D2gfx5D2GFX14D2GFX_EndSceneEv");
HS_FC void hs_ov_text(uint16_t* text, int x, int y, int color, int center) __asm__("_ZN5D2Win3Src9D2WinFont9DRAW_textEPtiiii");
HS_FC int hs_ov_text_width(uint16_t* text) __asm__("_ZN5D2Win3Src9D2WinFont10DRAW_text0EPt");
HS_FC int hs_ov_font(int font) __asm__("_ZN5D2Win3Src9D2WinFont20SetAndReturnLastFontEi");
HS_SC void hs_ov_cursor_visible(int on) __asm__("_ZN5D2Win3Src9D2WinMain26D2WINMAIN_SetCursorVisibleEi");
// The box behind a tooltip: D2WinFont.cpp's calls to D2GFX_DrawSolidRectEx come here
// (a wrap on the reference, cmake/port.cmake), are noted, and go on to the renderer.
HS_SC void hs_ov_rect(int x0, int y0, int x1, int y1, uint32_t colour, int mode) __asm__("_ZN5D2gfx5D2GFX21D2GFX_DrawSolidRectExEiiiimj");
HS_SC void hs_ov_rect_noted(int x0, int y0, int x1, int y1, uint32_t colour, int mode) __asm__("hs_orig__ZN5D2gfx5D2GFX21D2GFX_DrawSolidRectExEiiiimj");
extern uint8_t* hs_ov_bits __asm__("gpRenderBackBufferBits");
extern int hs_ov_w __asm__("RENDERER_nWindowWidth");
extern int hs_ov_h __asm__("RENDERER_nWindowHeight");
extern uint8_t hs_ov_palette[256][4] __asm__("prgbq_00989c40");  // RGBQUAD: blue, green, red, 0
}

namespace {
using namespace hs::input;

hs_overlay g_overlay;
bool g_cursorHidden;
// The last tooltip box the game drew this frame (an item's description, a button's name).
struct { int x0, y0, x1, y1; bool seen; } g_tip;

constexpr int kFont16 = 1;  // D2Win's aFontNames[1], the tooltip and item text: readable mixed case once scaled to a TV
constexpr int kTextGold = 4;        // GLOBALPALLETE: the game's unique-item gold
constexpr int kTextShadow = 6;      // PALETTE_LIGHTBLACK


// Palette entries nearest to the colours used, looked up once per frame.
enum Colour { kGold, kGoldDark, kDisc, kRim, kBlue, kRed, kGreen, kPink, kWhite, kFire, kBlack, kColourCount };
constexpr uint32_t kRgb[kColourCount] = {0xE8C060, 0x806020, 0x141210, 0x707070, 0x80B0FF, 0xFF6060,
                                         0x40E0A0, 0xF090D0, 0xF0F0F0, 0xFF7818, 0x000000};
uint8_t g_pal[kColourCount];
// Per-pixel tables, rebuilt when the palette changes: each maps a palette entry to the
// entry nearest a lighter or tinted version of it.
enum Lut { kLighten, kGlow1, kGlow2, kGlow3, kShade1, kShade2, kEmber1, kEmber2, kEmber3, kGold1, kGold2, kGold3, kLutCount };
uint8_t g_lut[kLutCount][256];
uint32_t g_paletteSum = 0xFFFFFFFFu;

uint8_t nearest(int r, int g, int b) {
    long best = -1;
    uint8_t pick = 0;
    for (int i = 1; i < 256; i++) {  // 0 is the transparent key in the game's art
        int dr = hs_ov_palette[i][2] - r, dg = hs_ov_palette[i][1] - g, db = hs_ov_palette[i][0] - b;
        long d = 3L * dr * dr + 4L * dg * dg + 2L * db * db;
        if (best < 0 || d < best) { best = d; pick = (uint8_t)i; }
    }
    return pick;
}

void pick_colours() {
    uint32_t sum = 2166136261u;
    for (int i = 0; i < 256; i++)
        for (int k = 0; k < 3; k++) sum = (sum ^ hs_ov_palette[i][k]) * 16777619u;
    if (sum == g_paletteSum) return;
    g_paletteSum = sum;
    for (int c = 0; c < kColourCount; c++)
        g_pal[c] = nearest((int)(kRgb[c] >> 16), (int)(kRgb[c] >> 8 & 0xFF), (int)(kRgb[c] & 0xFF));
    const int fr = 0xFF, fg = 0x70, fb = 0x18;            // the glow's fire colour
    const int glow[3] = {130, 70, 28};                     // its strength per step, of 256
    for (int i = 0; i < 256; i++) {
        int r = hs_ov_palette[i][2], g = hs_ov_palette[i][1], b = hs_ov_palette[i][0];
        // Lit: brighter and a little warmer, as torchlight would make it.
        int lr = r * 5 / 4 + 28, lg = g * 9 / 8 + 18, lb = b + 6;
        g_lut[kLighten][i] = nearest(lr > 255 ? 255 : lr, lg > 255 ? 255 : lg, lb > 255 ? 255 : lb);
        for (int k = 0; k < 3; k++) {
            int a = glow[k];
            g_lut[kGlow1 + k][i] = nearest(r + ((fr - r) * a >> 8), g + ((fg - g) * a >> 8), b + ((fb - b) * a >> 8));
        }
        // The ground glows: ember red under a monster, warm gold under something to use.
        const int er = 0xFF, eg = 0x30, eb = 0x10, gr = 0xFF, gg = 0xC8, gb = 0x60;
        for (int k = 0; k < 3; k++) {
            int a = glow[k] + (k == 0 ? 30 : 10);
            g_lut[kEmber1 + k][i] = nearest(r + ((er - r) * a >> 8), g + ((eg - g) * a >> 8), b + ((eb - b) * a >> 8));
            g_lut[kGold1 + k][i] = nearest(r + ((gr - r) * a >> 8), g + ((gg - g) * a >> 8), b + ((gb - b) * a >> 8));
        }
        g_lut[kShade1][i] = nearest(r * 3 / 4, g * 3 / 4, b * 3 / 4);
        g_lut[kShade2][i] = nearest(r / 2, g / 2, b / 2);
    }
}

// Every pixel of [x0, x1) x [y0, y1) through a table.
void remap(int x0, int y0, int x1, int y1, Lut t) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > hs_ov_w) x1 = hs_ov_w;
    if (y1 > hs_ov_h) y1 = hs_ov_h;
    for (int y = y0; y < y1; y++) {
        uint8_t* row = hs_ov_bits + (ptrdiff_t)y * hs_ov_w;
        for (int x = x0; x < x1; x++) row[x] = g_lut[t][row[x]];
    }
}
void remap_ring(int x0, int y0, int x1, int y1, int t, Lut lut) {  // a frame t thick
    remap(x0, y0, x1, y0 + t, lut);
    remap(x0, y1 - t, x1, y1, lut);
    remap(x0, y0 + t, x0 + t, y1 - t, lut);
    remap(x1 - t, y0 + t, x1, y1 - t, lut);
}

inline void px(int x, int y, Colour c) {
    if (x >= 0 && y >= 0 && x < hs_ov_w && y < hs_ov_h) hs_ov_bits[(ptrdiff_t)y * hs_ov_w + x] = g_pal[c];
}
void fill(int x0, int y0, int x1, int y1, Colour c) {  // [x0, x1) x [y0, y1)
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) px(x, y, c);
}
void frame(int x, int y, int w, int h, int t, Colour c) {
    fill(x, y, x + w, y + t, c);
    fill(x, y + h - t, x + w, y + h, c);
    fill(x, y, x + t, y + h, c);
    fill(x + w - t, y, x + w, y + h, c);
}
// Points within a ring of radius r0..r1 (squared distances, half-pixel centres).
void disc(int cx, int cy, int r0, int r1, Colour c) {
    for (int y = -r1; y <= r1; y++)
        for (int x = -r1; x <= r1; x++) {
            int d = x * x + y * y;
            if (d <= r1 * r1 + r1 && d >= r0 * r0 - r0) px(cx + x, cy + y, c);
        }
}
void line(int x0, int y0, int x1, int y1, int t, Colour c) {  // t x t pen
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    for (;;) {
        fill(x0 - t / 2, y0 - t / 2, x0 - t / 2 + t, y0 - t / 2 + t, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

constexpr int kGlyphR = 12;  // a face button: a dark disc with a grey rim, the symbol in its colour
constexpr uint32_t kDpad = kPadUp | kPadDown | kPadLeft | kPadRight;

void widen(const char* in, uint16_t* out, size_t n);
constexpr int kFont8 = 0;  // D2Win's small font, for a shoulder button's name inside its gem

// A shoulder or system button's name ("R1"), or null for a face button / the D-pad.
const char* button_name(uint32_t b) {
    if (b & kPadL1) return "L1";
    if (b & kPadR1) return "R1";
    if (b & kPadL2) return "L2";
    if (b & kPadR2) return "R2";
    if (b & kPadL3) return "L3";
    if (b & kPadR3) return "R3";
    if (b & kPadStart) return "START";
    if (b & kPadSelect) return "SELECT";
    return nullptr;
}

// Draws a button glyph of radius r centred on (cx, cy); returns its width.
int glyph(uint32_t buttons, int cx, int cy, int r = kGlyphR) {
    uint32_t dir = buttons & kDpad;
    if (dir && !(buttons & ~kDpad) && !(dir & (dir - 1))) {
        // One D-pad direction: a dark gem in gold with a gold arrow pointing that way.
        disc(cx, cy, 0, r, kDisc);
        disc(cx, cy, r - 1, r, kGoldDark);
        disc(cx, cy, r - 2, r - 2, kGold);
        int a = r * 6 / 10;
        for (int i = 0; i <= a; i++) {  // a filled triangle, tip at distance a from the centre
            int half = i * 2 / 3 + (i ? 0 : 0);
            for (int j = -half; j <= half; j++) {
                int along = -a + i + a / 3, across = j;  // tip first
                int x = dir == kPadLeft ? along : dir == kPadRight ? -along : across;
                int y = dir == kPadUp ? along : dir == kPadDown ? -along : across;
                px(cx + x, cy + y, kGold);
            }
        }
        return 2 * r + 1;
    }
    if (buttons && !(buttons & ~kDpad)) {
        // A D-pad cross; the arms named are lit.
        const int a = r / 3, l = r;
        Colour on = kWhite, off = kRim;
        fill(cx - a - 1, cy - l - 1, cx + a + 2, cy + l + 2, kDisc);
        fill(cx - l - 1, cy - a - 1, cx + l + 2, cy + a + 2, kDisc);
        fill(cx - a, cy - l, cx + a + 1, cy - a, (buttons & kPadUp) ? on : off);
        fill(cx - a, cy + a + 1, cx + a + 1, cy + l + 1, (buttons & kPadDown) ? on : off);
        fill(cx - l, cy - a, cx - a, cy + a + 1, (buttons & kPadLeft) ? on : off);
        fill(cx + a + 1, cy - a, cx + l + 1, cy + a + 1, (buttons & kPadRight) ? on : off);
        fill(cx - a, cy - a, cx + a + 1, cy + a + 1, off);
        return 2 * r + 2;
    }
    // A shoulder or system button: a dark gold-rimmed pill with its name in it.
    if (const char* name = button_name(buttons)) {
        uint16_t text[8];
        widen(name, text, 8);
        int prev = hs_ov_font(kFont8);
        int tw = hs_ov_text_width(text), half = tw / 2 + r / 2 + 1;
        if (half < r) half = r;
        for (int dx = -half + r; dx <= half - r; dx++) disc(cx + dx, cy, 0, r, kDisc);
        for (int dx = -half + r; dx <= half - r; dx++) {
            px(cx + dx, cy - r, kGoldDark);
            px(cx + dx, cy + r, kGoldDark);
            px(cx + dx, cy - r + 1, kGold);
            px(cx + dx, cy + r - 1, kGold);
        }
        disc(cx - half + r, cy, r - 1, r, kGoldDark);
        disc(cx + half - r, cy, r - 1, r, kGoldDark);
        for (int dx = -half + r; dx <= half - r; dx++) disc(cx + dx, cy, 0, r - 2, kDisc);
        hs_ov_text(text, cx - tw / 2, cy + 4, kTextGold, 0);
        hs_ov_font(prev);
        return 2 * half + 1;
    }
    // A dark gem set in gold, like the gems at the ends of the game's buttons.
    disc(cx, cy, 0, r, kDisc);
    disc(cx, cy, r - 1, r, kGoldDark);
    disc(cx, cy, r - 2, r - 2, kGold);
    const int s = r * 5 / 12;  // the symbol's half size
    if (buttons & kPadCross) {
        line(cx - s, cy - s, cx + s, cy + s, 3, kBlue);
        line(cx - s, cy + s, cx + s, cy - s, 3, kBlue);
    } else if (buttons & kPadCircle) {
        disc(cx, cy, s - 2, s, kRed);
    } else if (buttons & kPadTriangle) {
        line(cx, cy - s - 1, cx - s - 1, cy + s - 1, 2, kGreen);
        line(cx, cy - s - 1, cx + s + 1, cy + s - 1, 2, kGreen);
        line(cx - s - 1, cy + s - 1, cx + s + 1, cy + s - 1, 2, kGreen);
    } else if (buttons & kPadSquare) {
        frame(cx - s, cy - s, 2 * s + 1, 2 * s + 1, 2, kPink);
    }
    return 2 * r + 1;
}

void widen(const char* in, uint16_t* out, size_t n) {
    size_t i = 0;
    for (; in[i] && i + 1 < n; i++) out[i] = (uint8_t)in[i];
    out[i] = 0;
}

// A glow on the ground centred on (cx, cy): an ellipse (radii rx, ry, the isometric
// 2:1 or flatter) strongest in the middle, fading out in three steps. The same mark
// the world's soft targeting will put under its target (docs/port/controller.md).
void ground_glow(int cx, int cy, int rx, int ry, Lut strong = kGlow1) {
    if (rx <= 0 || ry <= 0) return;
    for (int y = -ry; y <= ry; y++) {
        int py = cy + y;
        if (py < 0 || py >= hs_ov_h) continue;
        uint8_t* row = hs_ov_bits + (ptrdiff_t)py * hs_ov_w;
        for (int x = -rx; x <= rx; x++) {
            int px = cx + x;
            if (px < 0 || px >= hs_ov_w) continue;
            // Distance from the centre in 1/256ths of the radius, squared.
            long d = (long)x * x * 65536 / ((long)rx * rx) + (long)y * y * 65536 / ((long)ry * ry);
            if (d > 65536) continue;
            // Strength falls off with the squared distance (a bright middle, a soft rim;
            // no square root per pixel on the EE); between the three tables an ordered
            // 4x4 dither blends the steps so no band edges show.
            static const uint8_t kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
            int level = (int)((65536 - d) >> 6);          // 0..1024: 0 none .. 1024 full
            int step = level >> 8, frac = (level & 255) >> 4;
            if (frac > kBayer[(py & 3) * 4 + (px & 3)]) step++;
            if (step <= 0) continue;
            Lut t = (Lut)(strong + (step >= 3 ? 0 : step == 2 ? 1 : 2));
            row[px] = g_lut[t][row[px]];
        }
    }
}

constexpr int kStripH = 32, kStripPad = 10, kGap = 7, kSpacing = 22;

// A glyph's width at radius r (a named button's pill is as wide as its name).
int glyph_width(uint32_t buttons, int r) {
    if (buttons && !(buttons & ~kDpad)) return 2 * r + 2;
    if (const char* name = button_name(buttons)) {
        uint16_t text[8];
        widen(name, text, 8);
        int prev = hs_ov_font(kFont8);
        int tw = hs_ov_text_width(text), half = tw / 2 + r / 2 + 1;
        hs_ov_font(prev);
        if (half < r) half = r;
        return 2 * half + 1;
    }
    return 2 * r + 1;
}

// A strip of prompts: measured, then drawn at (x, y0), top-left of its text area.
// small: the in-game size (a 640x480 frame), else the front end's (800x600).
struct Strip {
    uint16_t text[HS_OVERLAY_PROMPTS][24];
    int widths[HS_OVERLAY_PROMPTS], gw[HS_OVERLAY_PROMPTS];
    int n = 0, total = 0;
    int r = kGlyphR, h = kStripH, gap = kGap, spacing = kSpacing;
    explicit Strip(bool small = false) {
        if (small) { r = 9; h = 24; gap = 5; spacing = 14; }
    }
    void measure(const hs_overlay_prompt* p, int count) {
        n = count > HS_OVERLAY_PROMPTS ? HS_OVERLAY_PROMPTS : count;
        total = 0;
        for (int i = 0; i < n; i++) {
            widen(p[i].label, text[i], 24);
            widths[i] = p[i].label[0] ? hs_ov_text_width(text[i]) : 0;
            gw[i] = glyph_width(p[i].buttons, r);
            total += gw[i] + (widths[i] ? gap + widths[i] : 0) + (i ? spacing : 0);
        }
    }
    void draw(const hs_overlay_prompt* p, int x, int y0, bool shade = true) {
        // No panel: a soft shadow that fades out at the ends, so the words read on any art.
        int pad = h * 10 / 32;
        int x0 = x - pad, x1 = x + total + pad, y1 = y0 + h;
        if (shade) {
            remap(x0 + 12, y0 + 4, x1 - 12, y1 - 4, kShade2);
            remap(x0 + 4, y0 + 6, x0 + 12, y1 - 6, kShade1);
            remap(x1 - 12, y0 + 6, x1 - 4, y1 - 6, kShade1);
        }
        int cy = y0 + h / 2;
        for (int i = 0; i < n; i++) {
            if (i) x += spacing;
            glyph(p[i].buttons, x + gw[i] / 2, cy, r);
            x += gw[i];
            if (!widths[i]) continue;  // a glyph alone, beside a button that names the action
            x += gap;
            hs_ov_text(text[i], x + 1, cy + 8, kTextShadow, 0);  // y is the text's baseline
            hs_ov_text(text[i], x, cy + 7, kTextGold, 0);
            x += widths[i];
        }
    }
};

// Whether a strip of width w at (x, y0) stays on screen and off every control but `skip`.
bool clear_at(const hs_overlay& o, int x, int y0, int w, int skipX, int skipY) {
    if (x - kStripPad < 0 || x + w + kStripPad > hs_ov_w || y0 < 0 || y0 + kStripH > hs_ov_h) return false;
    for (int a = 0; a < o.avoid; a++) {
        const auto& r = o.avoid_rect[a];
        if (r.x == skipX && r.y == skipY) continue;
        if (!(x + w + kStripPad <= r.x || x - kStripPad >= r.x + r.w || y0 + kStripH <= r.y || y0 >= r.y + r.h))
            return false;
    }
    return true;
}

// A strip beside the rect (x, y, w, h): right, else left, below, above; the first place
// on screen and clear of the other controls (else the right, pulled onto the screen).
// A figure's strip goes below past its ground glow; a captioned box's above its caption.
void place_beside(const hs_overlay& o, int x, int y, int w, int h, int ground, int caption, Strip& s,
                  const hs_overlay_prompt* p) {
    const int off = 8 + kStripPad;
    int midY = y + h / 2 - kStripH / 2;
    int below = ground ? y + h + 70 : y + h + 8;
    int top = y - 8 - kStripH - (caption ? 18 : 0);
    int cx = x + w / 2 - s.total / 2;
    int cands[7][2] = {{x + w + off, midY}, {x - off - s.total, midY}, {cx, below}, {cx, top},
                       {cx, top - 20},       {cx, top - 40},             {cx, top - 60}};
    int pick = -1;
    for (int c = 0; c < 7 && pick < 0; c++)
        if (clear_at(o, cands[c][0], cands[c][1], s.total, x, y)) pick = c;
    int sx = pick < 0 ? cands[0][0] : cands[pick][0], sy = pick < 0 ? cands[0][1] : cands[pick][1];
    if (sx + s.total + kStripPad > hs_ov_w) sx = hs_ov_w - s.total - kStripPad;
    if (sx - kStripPad < 0) sx = kStripPad;
    s.draw(p, sx, sy);
}

// In game: the focus's prompts as the last line of the game's own tooltip, on the side
// away from the focus (the tooltip sits against the item it describes), in a box as dark
// as the tooltip's. False when there is no tooltip or no room there.
bool place_on_tooltip(const hs_overlay& o, Strip& s, const hs_overlay_prompt* p) {
    if (!g_tip.seen) return false;
    int x0 = g_tip.x0, x1 = g_tip.x1;
    if (s.total + 12 > x1 - x0) {  // wider than the tooltip: grow evenly, kept on screen
        int mid = (x0 + x1) / 2;
        x0 = mid - (s.total + 12) / 2;
        x1 = x0 + s.total + 12;
        if (x1 > hs_ov_w) { x0 -= x1 - hs_ov_w; x1 = hs_ov_w; }
        if (x0 < 0) { x1 -= x0; x0 = 0; }
    }
    bool above = (g_tip.y0 + g_tip.y1) / 2 < o.fy + o.fh / 2;
    int sy = above ? g_tip.y0 - s.h : g_tip.y1;
    if (sy < 0 || sy + s.h > hs_ov_h - 48) {  // off the top, or onto the control panel
        sy = above ? g_tip.y1 : g_tip.y0 - s.h;
        if (sy < 0 || sy + s.h > hs_ov_h - 48) return false;
        // The other side is the focus's: only if the strip stays off it.
        if (!(sy + s.h <= o.fy || sy >= o.fy + o.fh || x1 <= o.fx || x0 >= o.fx + o.fw)) return false;
    }
    remap(x0, sy, x1, sy + s.h, kShade2);
    remap(x0, sy, x1, sy + s.h, kShade2);
    s.draw(p, (x0 + x1) / 2 - s.total / 2, sy, false);
    return true;
}

// In game: a strip below the rect (x, y, w, h), else above it, kept on screen.
void place_below(int x, int y, int w, int h, Strip& s, const hs_overlay_prompt* p) {
    int sx = x + w / 2 - s.total / 2, sy = y + h + 4;
    if (sy + s.h > hs_ov_h - 2) sy = y - 4 - s.h;
    if (sx + s.total + 8 > hs_ov_w) sx = hs_ov_w - s.total - 8;
    if (sx < 8) sx = 8;
    if (sy < 2) sy = 2;
    s.draw(p, sx, sy);
}

// The in-game marks: the target's ground glow, the skill tray, the hotkey glyphs on
// skill icons, and glyphs or labelled strips at fixed points (belt, panel tabs).
void draw_game(const hs_overlay& o) {
    if (o.ground) ground_glow(o.gx, o.gy, o.grx, o.gry, o.ground_hostile ? kEmber1 : kGold1);
    // The tray: the game's own skill icons, 48 pixels each, right-aligned at (tx, ty).
    for (int i = 0; i < o.tray && i < 5; i++) {
        int x = o.tx - (o.tray - i) * 50;
        // A soft shade under each so the icons read over the scene.
        remap(x - 1, o.ty - 49, x + 49, o.ty + 1, kShade1);
        hs_game_draw_hotkey_icon(o.tray_slot[i], x, o.ty);
    }
    // Hotkey labels the game drew this frame (the HUD's skill icons, the popup, the
    // tray) become the button that uses the slot.
    hs_hotkey_mark m[HS_HOTKEY_MARKS];
    int nm = hs_game_take_hotkey_marks(m, HS_HOTKEY_MARKS);
    if (o.hotkey_glyphs) {
        for (int i = 0; i < nm; i++) {
            if (m[i].slot < 0 || m[i].slot >= HS_PAD_SLOTS || !o.slot_buttons[m[i].slot]) continue;
            uint32_t b = o.slot_buttons[m[i].slot];
            int w = glyph_width(b & ~(uint32_t)kPadL1, 8);
            int cx = m[i].x + 13 - w / 2, cy = m[i].y - 5;  // the label's right edge was x + 13
            if (b & kPadL1) {  // the second set: a small L1 pill beside the button
                int lw = glyph_width(kPadL1, 7);
                glyph(kPadL1, cx - w / 2 - lw / 2 + 1, cy, 7);
            }
            glyph(b & ~(uint32_t)kPadL1, cx, cy, 8);
        }
    }
    for (int i = 0; i < o.marks && i < HS_OVERLAY_MARKS; i++) {
        const auto& k = o.mark[i];
        int r = k.small ? 8 : kGlyphR;
        if (k.label[0]) {
            Strip s(true);
            hs_overlay_prompt p;
            p.buttons = k.buttons;
            std::memcpy(p.label, k.label, sizeof p.label);
            s.measure(&p, 1);
            int x = k.center == 2 ? k.x - s.total : k.center ? k.x - s.total / 2 : k.x;
            s.draw(&p, x, k.y - s.h / 2);
            continue;
        }
        int w = glyph_width(k.buttons, r);
        glyph(k.buttons, k.x, k.y, r);
        if (k.dim) remap(k.x - w / 2 - 1, k.y - r - 1, k.x + w / 2 + 2, k.y + r + 2, kShade2);
    }
}

void draw() {
    if (!hs_ov_bits || hs_ov_w <= 0 || hs_ov_h <= 0) return;
    const hs_overlay& o = g_overlay;
    if (!o.focus && !o.prompts && !o.focus_prompts && !o.ground && !o.marks && !o.tray && !o.hotkey_glyphs) {
        hs_hotkey_mark m[HS_HOTKEY_MARKS];
        hs_game_take_hotkey_marks(m, HS_HOTKEY_MARKS);
        return;
    }
    pick_colours();
    int prev = hs_ov_font(kFont16);
    if (o.small) {
        // In game: the panels' focus is lit like a menu button, its prompts below it.
        draw_game(o);
        if (o.focus) {
            remap(o.fx, o.fy, o.fx + o.fw, o.fy + o.fh, kLighten);
            for (int r = 0; r < 3; r++) {
                int d = 2 * r;
                remap_ring(o.fx - d - 2, o.fy - d - 2, o.fx + o.fw + d + 2, o.fy + o.fh + d + 2, 2, (Lut)(kGlow1 + r));
            }
            if (o.focus_prompts > 0) {
                Strip s(true);
                s.measure(o.focus_prompt, o.focus_prompts);
                if (!place_on_tooltip(o, s, o.focus_prompt)) place_below(o.fx, o.fy, o.fw, o.fh, s, o.focus_prompt);
            }
        }
        if (o.prompts > 0) {
            // The screen's prompts: beside its back button if given, else bottom centre.
            Strip s(true);
            s.measure(o.prompt, o.prompts);
            if (o.back) place_below(o.bx, o.by, o.bw, o.bh, s, o.prompt);
            else s.draw(o.prompt, (hs_ov_w - s.total) / 2, hs_ov_h - 48 - s.h - 6);
        }
        hs_ov_font(prev);
        return;
    }

    if (o.focus) {
        // The control lights up as if a torch were held to it, and a fire-coloured glow
        // fades out around it in three rings.
        if (o.focus_ground) {
            // Character create's class rects stop at the knees: the feet are ~40 lower.
            ground_glow(o.fx + o.fw / 2, o.fy + o.fh + 40, o.fw * 2 / 3, 14);
        } else {
            remap(o.fx, o.fy, o.fx + o.fw, o.fy + o.fh, kLighten);
            for (int r = 0; r < 3; r++) {
                int d = 2 * r;
                remap_ring(o.fx - d - 2, o.fy - d - 2, o.fx + o.fw + d + 2, o.fy + o.fh + d + 2, 2, (Lut)(kGlow1 + r));
            }
        }
    }

    // What the focused control does, beside it.
    if (o.focus && o.focus_prompts > 0) {
        Strip s;
        s.measure(o.focus_prompt, o.focus_prompts);
        place_beside(o, o.fx, o.fy, o.fw, o.fh, o.focus_ground, o.focus_caption, s, o.focus_prompt);
    }

    // The screen's own prompts (back), near the bottom edge inside a TV's overscan:
    // right-aligned, else centred, else left-aligned, at the lowest height clear of
    // the controls, rising 10 pixels at a time; where nothing is clear, the bottom right.
    if (o.prompts > 0 && o.back) {
        Strip s;
        s.measure(o.prompt, o.prompts);
        place_beside(o, o.bx, o.by, o.bw, o.bh, 0, 0, s, o.prompt);
    } else if (o.prompts > 0) {
        Strip s;
        s.measure(o.prompt, o.prompts);
        const int margin = 24;
        int x = hs_ov_w - margin - s.total, y0 = hs_ov_h - kStripH - 14;
        bool placed = false;
        for (int yi = 0; yi <= 24 && !placed; yi++) {
            int ty = hs_ov_h - kStripH - 14 - 10 * yi;
            for (int xi = 0; xi < 3 && !placed; xi++) {
                int tx = xi == 0 ? hs_ov_w - margin - s.total : xi == 1 ? (hs_ov_w - s.total) / 2 : margin;
                if (clear_at(o, tx, ty, s.total, -1 << 30, -1 << 30)) { x = tx; y0 = ty; placed = true; }
            }
        }
        s.draw(o.prompt, x, y0);
    }
    hs_ov_font(prev);
}
}  // namespace

extern "C" HS_SC void hs_ov_rect_noted(int x0, int y0, int x1, int y1, uint32_t colour, int mode) {
    if (x1 - x0 >= 24 && y1 - y0 >= 12) g_tip = {x0, y0, x1, y1, true};
    hs_ov_rect(x0, y0, x1, y1, colour, mode);
}

extern "C" void hs_game_set_overlay(const hs_overlay* overlay) {
    g_overlay = *overlay;
    if (g_overlay.prompts > HS_OVERLAY_PROMPTS) g_overlay.prompts = HS_OVERLAY_PROMPTS;
    if (g_overlay.focus_prompts > HS_OVERLAY_PROMPTS) g_overlay.focus_prompts = HS_OVERLAY_PROMPTS;
    for (int i = 0; i < g_overlay.prompts; i++) g_overlay.prompt[i].label[sizeof g_overlay.prompt[i].label - 1] = 0;
    for (int i = 0; i < g_overlay.focus_prompts; i++)
        g_overlay.focus_prompt[i].label[sizeof g_overlay.focus_prompt[i].label - 1] = 0;
    // D2Win shows its cursor again at every mouse move, so this holds it hidden each frame.
    if (g_overlay.hide_cursor) {
        hs_ov_cursor_visible(0);
        g_cursorHidden = true;
    } else if (g_cursorHidden) {
        hs_ov_cursor_visible(1);
        g_cursorHidden = false;
    }
}

// The wrap: the overlay goes on top of the finished scene, then the game presents it.
extern "C" HS_SC int hs_EndScene(void) __asm__("_ZN5D2gfx5D2GFX14D2GFX_EndSceneEv");
extern "C" void hs_tile_cache_give_way(void);  // d2cmp.cpp: between frames is when tiles can go
extern "C" HS_SC int hs_EndScene(void) {
    draw();
    g_tip.seen = false;
    hs_tile_cache_give_way();
    return hs_orig_EndScene();
}
