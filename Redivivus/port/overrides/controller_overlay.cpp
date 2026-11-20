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
extern uint8_t* hs_ov_bits __asm__("gpRenderBackBufferBits");
extern int hs_ov_w __asm__("RENDERER_nWindowWidth");
extern int hs_ov_h __asm__("RENDERER_nWindowHeight");
extern uint8_t hs_ov_palette[256][4] __asm__("prgbq_00989c40");  // RGBQUAD: blue, green, red, 0
}

namespace {
using namespace hs::input;

hs_overlay g_overlay;
bool g_cursorHidden;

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
enum Lut { kLighten, kGlow1, kGlow2, kGlow3, kShade1, kShade2, kLutCount };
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

// Draws a button glyph centred on (cx, cy); returns its width.
int glyph(uint32_t buttons, int cx, int cy) {
    const int r = kGlyphR;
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
    // A dark gem set in gold, like the gems at the ends of the game's buttons.
    disc(cx, cy, 0, r, kDisc);
    disc(cx, cy, r - 1, r, kGoldDark);
    disc(cx, cy, r - 2, r - 2, kGold);
    const int s = 5;  // the symbol's half size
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
    } else {
        // Shoulder and system buttons: a pill with the button's name in the label instead.
        disc(cx, cy, 0, 3, kWhite);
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
void ground_glow(int cx, int cy, int rx, int ry) {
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
            Lut t = step >= 3 ? kGlow1 : step == 2 ? kGlow2 : kGlow3;
            row[px] = g_lut[t][row[px]];
        }
    }
}

constexpr int kStripH = 32, kStripPad = 10, kGap = 7, kSpacing = 22;

// A strip of prompts: measured, then drawn at (x, y0), top-left of its text area.
struct Strip {
    uint16_t text[HS_OVERLAY_PROMPTS][24];
    int widths[HS_OVERLAY_PROMPTS];
    int n = 0, total = 0;
    void measure(const hs_overlay_prompt* p, int count) {
        n = count > HS_OVERLAY_PROMPTS ? HS_OVERLAY_PROMPTS : count;
        total = 0;
        for (int i = 0; i < n; i++) {
            widen(p[i].label, text[i], 24);
            widths[i] = hs_ov_text_width(text[i]);
            total += 2 * kGlyphR + 2 + (widths[i] ? kGap + widths[i] : 0) + (i ? kSpacing : 0);
        }
    }
    void draw(const hs_overlay_prompt* p, int x, int y0) {
        // No panel: a soft shadow that fades out at the ends, so the words read on any art.
        int x0 = x - kStripPad, x1 = x + total + kStripPad, y1 = y0 + kStripH;
        remap(x0 + 12, y0 + 4, x1 - 12, y1 - 4, kShade2);
        remap(x0 + 4, y0 + 6, x0 + 12, y1 - 6, kShade1);
        remap(x1 - 12, y0 + 6, x1 - 4, y1 - 6, kShade1);
        int cy = y0 + kStripH / 2;
        for (int i = 0; i < n; i++) {
            if (i) x += kSpacing;
            x += glyph(p[i].buttons, x + kGlyphR, cy);
            if (!widths[i]) continue;  // a glyph alone, beside a button that names the action
            x += kGap;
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

void draw() {
    if (!hs_ov_bits || hs_ov_w <= 0 || hs_ov_h <= 0) return;
    const hs_overlay& o = g_overlay;
    if (!o.focus && !o.prompts && !o.focus_prompts) return;
    pick_colours();
    int prev = hs_ov_font(kFont16);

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
extern "C" HS_SC int hs_EndScene(void) {
    draw();
    return hs_orig_EndScene();
}
