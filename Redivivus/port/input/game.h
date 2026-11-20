// What the controller reads from the game, as plain C (docs/port/controller.md).
//
// Implemented in overrides/controller_game.cpp, which is built with the game's
// headers and flags; the input layer and the backends see only these types.
// Everything here is read on the game thread, at message-pump time.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// D2Client's panel flags (D2UIFlagStrc, one BOOL each), as bit numbers in hs_game_view.panels.
enum hs_game_panel {
    HS_PANEL_GAME = 0, HS_PANEL_INVENTORY = 1, HS_PANEL_CHARSTAT = 2, HS_PANEL_QUICKSKILL = 3,
    HS_PANEL_SKILL = 4, HS_PANEL_CHATINPUT = 5, HS_PANEL_NEWSKILL = 7, HS_PANEL_NPCMENU = 8,
    HS_PANEL_ESCMENU = 9, HS_PANEL_AUTOMAP = 10, HS_PANEL_CONFIGCONTROLS = 11, HS_PANEL_NPCSHOP = 12,
    HS_PANEL_ALTSHOWITEMS = 13, HS_PANEL_CASH = 14, HS_PANEL_QUEST = 15, HS_PANEL_PARTY = 16,
    HS_PANEL_WAYPOINT = 20, HS_PANEL_MINIPANEL = 21, HS_PANEL_PARTYMENU = 22, HS_PANEL_TRADEPROMPT = 23,
    HS_PANEL_MESSAGELOG = 24, HS_PANEL_STASH = 25, HS_PANEL_CUBE = 26, HS_PANEL_FULLBELT = 31,
    HS_PANEL_HELP = 33, HS_PANEL_MERC = 36, HS_PANEL_COUNT = 38
};

typedef struct hs_game_view {
    int in_game;      // the client has a player unit
    int controls;     // D2Win front-end controls in the active list (0 in game)
    int modal;        // the active list is D2Win's modal one (pFormImage), not pFormsList
    uint32_t panels;  // in game: 1 << hs_game_panel for each open panel (bits 0..31)
    uint32_t panels_hi;  // bits 32..37
} hs_game_view;
void hs_game_read_view(hs_game_view* out);
const char* hs_game_panel_name(int panel);  // "inventory", ... or null for an unnamed flag

// A D2Win control of the active front-end list, top-left rect in frame pixels.
typedef struct hs_game_control {
    int type;        // eD2FormType: 1 edit box, 2 image, 3 anim image, 4 text box, 5 scroll bar,
                     // 6 button, 7 list, 8 timer, 9 smack, 10 progress bar, 11 popup,
                     // 12 account list, 13 image ex
    int x, y, w, h;
    int visible;     // dwState bit 0
    int active;      // dwState bit 2: drawn and takes input
    int pressable;   // has its own press callback (fpOnPress, +0x34): clicking it does something
    const void* id;  // the control, for identity across frames only (never dereference)
    int slot;        // character select: the slot (0..7) of a name box holding a character, else -1
    int hotkey;      // buttons: the virtual key that clicks it (nHotkeyVK), 0 for none
    char label[32];  // buttons: the label, Latin-1 ('?' past it), "" for none
} hs_game_control;
// Fills up to max controls in list order; returns how many there are.
int hs_game_read_controls(hs_game_control* out, int max);
const char* hs_game_control_type_name(int type);
// Character select: the list's first visible character, how many there are, the
// slots per screen (two columns) and the selected character (-1 for none).
void hs_game_charsel(int* first, int* total, int* slots, int* selected);

// The "context" script step: logs the view, the controls and, in game, the units near the player.
void hs_game_log_context(const char* context_name);

// The controller's overlay, drawn into the frame at the end of every scene with the
// game's own font and fill routines (overrides/controller_overlay.cpp), so it looks
// the same on every backend. The controller sets it once per frame; it stays until
// replaced.
#define HS_OVERLAY_PROMPTS 6
#define HS_OVERLAY_AVOID 24
typedef struct hs_overlay_prompt {
    uint32_t buttons;  // PadButton bits (input.h); all four D-pad bits draw one D-pad glyph
    char label[24];    // Latin-1
} hs_overlay_prompt;
typedef struct hs_overlay {
    int focus;               // mark the focus at (fx, fy, fw, fh), top-left, frame pixels
    int fx, fy, fw, fh;
    int focus_caption;       // the focus has a caption painted just above it (an edit box)
    int focus_ground;        // as a glow on the ground at its foot (a figure: the class
                             // portraits), not by lighting the whole rect (a button)
    int hide_cursor;         // keep the game's mouse cursor hidden (the pad has the focus)
    int focus_prompts;       // prompts drawn beside the focus frame (what it does)
    hs_overlay_prompt focus_prompt[HS_OVERLAY_PROMPTS];
    int back;                // the screen's prompts sit beside its back button at (bx, by, bw, bh)
    int bx, by, bw, bh;      // (labelled already, so glyphs only), else near the bottom edge
    int prompts;             // the screen's prompts (back); 0 for none
    hs_overlay_prompt prompt[HS_OVERLAY_PROMPTS];
    int avoid;               // rects the bar must not cover (the screen's controls), top-left
    struct { int x, y, w, h; } avoid_rect[HS_OVERLAY_AVOID];
} hs_overlay;
void hs_game_set_overlay(const hs_overlay* overlay);

#ifdef __cplusplus
}
#endif
