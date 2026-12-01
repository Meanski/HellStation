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
    int npc_talk;     // in game: an NPC's speech scrolls (DRAW_GetTypeOfBorder() == 3)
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
#define HS_OVERLAY_MARKS 16
#define HS_PAD_SLOTS 10      // skill hotkeys on the pad: five buttons, twice (L1)
#define HS_HOTKEY_MARKS 24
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
    // In game (docs/port/controller.md, "In-game design").
    int small;               // the in-game frame: smaller glyphs, prompts below the focus
    int ground;              // a glow on the ground at (gx, gy), radii (grx, gry): the target
    int gx, gy, grx, gry;
    int ground_hostile;      // ember red (a monster) rather than gold (something to use)
    int marks;               // glyphs drawn at points: belt arrows, panel tab names, ...
    struct {
        uint32_t buttons;    // PadButton bits
        int x, y;            // the glyph's centre, or the strip's left edge (label)
        int small;           // the HUD size (in-game frame), not the front end's
        int dim;             // drawn darker: nothing to use there now
        int center;          // a labelled strip centred on x rather than starting there
        char label[24];      // Latin-1, "" for a glyph alone
    } mark[HS_OVERLAY_MARKS];
    int tray;                // skill tray: draw hotkeys tray_slot[0..tray-1], right-aligned at (tx, ty)
    int tray_slot[5];
    int tx, ty;              // the tray's right edge and bottom
    int hotkey_glyphs;       // hotkey labels on skill icons become pad glyphs
    uint32_t slot_buttons[HS_PAD_SLOTS];  // the buttons that use each hotkey slot
} hs_overlay;
void hs_game_set_overlay(const hs_overlay* overlay);
// Unspent stat and skill points (0 outside a game).
void hs_game_points(int* stat, int* skill);

// ---- In game: the world (overrides/controller_world.cpp) ----------------------------------
enum hs_world_kind { HS_WK_HOSTILE = 1, HS_WK_NPC, HS_WK_OBJECT, HS_WK_ITEM, HS_WK_WARP };
typedef struct hs_world_unit {
    int kind;        // hs_world_kind
    int type, guid;  // the unit's type and GUID (identity across frames)
    int cls;         // its class (monstats / objects / items row)
    int x, y;        // where it stands, in frame pixels
} hs_world_unit;
typedef struct hs_world_view {
    int ok;          // in a game with a player in a room
    int dead;
    int px, py;      // the player's feet, frame pixels
    int town;
    int screen_w, screen_h;
    int stat_points, skill_points;  // unspent, from a level gained
} hs_world_view;
// The units the player could select now, near enough to be on screen; returns how many.
int hs_game_world(hs_world_view* view, hs_world_unit* out, int max);
// on: the pad aims, and (type, guid) is the hover unit (guid -1: none, so a press walks).
void hs_game_set_pad_select(int on, int type, int guid);
void hs_game_select_now(void);       // apply it at once, before a press
void hs_game_hide_world_cursor(int hide);
void hs_game_pad_glyphs(int on);     // hotkey labels on skill icons become pad buttons
// Skill hotkeys (the game's 16; the pad uses the first HS_PAD_SLOTS).
int hs_game_hotkey(int slot, int* skill, int* left);  // 1 if bound to a skill the player has
void hs_game_use_hotkey(int slot);                    // as its F-key: that skill to its hand
void hs_game_bind_hovered_skill(int slot);            // quick-skill popup: the icon under the cursor
void hs_game_bind_skill(int slot, int skill, int left);
int hs_game_draw_hotkey_icon(int slot, int x, int y); // icon, bottom-left at (x, y)
typedef struct hs_hotkey_mark { int slot, x, y; } hs_hotkey_mark;
int hs_game_take_hotkey_marks(hs_hotkey_mark* out, int max);  // labels the game drew this frame
int hs_game_dialog_select_last(void);  // the open dialogue's last choosable line (Cancel)
int hs_game_dialog_choose(void);       // choose the selected line, as Enter would (0: no dialogue)
int hs_game_dialog_open(void);         // a dialogue is up (an NPC's menu, a vendor's confirmation)
// Belt column col (0..3): its first box's rect; returns whether it holds an item.
int hs_game_belt(int col, int* x, int* y, int* w, int* h);

// ---- In game: panels (overrides/controller_panels.cpp) -------------------------------------
enum hs_grid_id { HS_GRID_INVENTORY = 0, HS_GRID_STASH, HS_GRID_CUBE, HS_GRID_VENDOR, HS_GRID_COUNT };
typedef struct hs_grid { int ok, cols, rows, x, y, cw, ch; } hs_grid;
enum hs_target_kind {
    HS_PT_CELL = 1,  // a grid cell (value: an item covers it)
    HS_PT_ITEM,      // an item in a grid (cx, cy its top-left cell; value its class)
    HS_PT_BODY,      // a body slot (value: its body location)
    HS_PT_ICON,      // the quick-skill popup's icon (value: skill id)
    HS_PT_NODE,      // a skill tree node (value: skill id)
    HS_PT_TAB,       // a tab (value: its index; cx: it's the open one)
    HS_PT_ROW,       // a list row (the waypoints; value: its index)
    HS_PT_BUTTON,    // a panel's button (value: hs_panel_button)
};
// HS_PB_SHOP + i: a vendor button, cy its action (1 repair all, 4 repair).
// HS_PB_STAT + i: the character panel's "+" buttons, cy the stat (0 strength, 1 energy, 2 dexterity, 3 vitality).
enum hs_panel_button { HS_PB_TRANSMUTE = 1, HS_PB_SHOP = 2, HS_PB_STAT = 16 };
typedef struct hs_panel_target {
    int kind, x, y, w, h;  // top-left rect, frame pixels
    int grid, cx, cy, value;
} hs_panel_target;
typedef struct hs_panel_view {
    int screen_w, screen_h;
    int holding, hold_w, hold_h;  // an item in the hand, its size in cells
    hs_grid grid[HS_GRID_COUNT];  // ok when that grid is on screen
    uint16_t used[HS_GRID_COUNT][16];  // cells covered by items, a bit per column
} hs_panel_view;
int hs_game_panel_targets(hs_panel_view* view, hs_panel_target* out, int max);

#ifdef __cplusplus
}
#endif
