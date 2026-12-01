// The controller's in-game side (Redivivus/port/input/game.h, docs/port/controller.md):
// what's around the player for soft targeting, the game's hover unit while the pad
// aims, the skill hotkeys, the belt, the in-game cursor and the hotkey labels.
//
// The pad drives the game through its own paths, never around them:
//   Hover unit   D2Client's SELECT_UpdateSelectedUnit (GAME/Select.cpp 004?, called once a
//                frame from Game.cpp) is wrapped: while the pad aims, the unit the
//                controller picked is made the hover unit with SetSelectedUnit_I, after the
//                same HitTestScreen(unit, 0, 0, null) check SetSelectedUnit_I itself halts on.
//                ClickMap (UNIT/Player.cpp) then reads it through GetSelectedUnit exactly as
//                for a mouse: a left press on it attacks / opens / talks / picks up, a press
//                with no hover unit walks to the cursor. While a button is held the game
//                locks the selection (bCanSelectUnit); the wrap leaves a locked one alone.
//   Candidates   the units in the player's room and the rooms next to it
//                (DRLGROOM_GetAdjacentRoomsList, as SELECT_UpdateSelectedUnit walks them),
//                kept only if HitTestScreen(unit, 0, 0, null) says the game would let the
//                player select them (CanInteractWith, the selectable flag, pets/allies).
//                Monsters: dead ones are corpses (left out), monstats npc (0x0D bit 0) are
//                NPCs, Align 1 (allies, hirelings) are left out; items only on the ground
//                (mode 3). Screen position: GetScreenX/Y minus DRAW_GetWorldOffsetX/Y, the
//                inverse of SELECT_ScreenToWorldCoords.
//   Hotkeys      the 16 skill hotkeys are SpellSel's gSpellSelectionSkillIDs /
//                gSpellSelLeftSkillBindings (the owner GUID) / gSpellSelRightSkillBindings
//                (1 = left hand), globalized by rename (cmake/port.cmake). Using one is
//                SPELLSEL_ActivateSkillSlot (what F1..F8 call); binding the icon under the
//                cursor in the quick-skill popup is SPELLSEL_HandleSkillSelection (what an
//                F-key over the popup calls). Both are saved in the .d2s by the game.
//   Hotkey label SPELLSEL_DrawKeyBindingText (00?, weakened and replaced here) draws the
//                key name ("F1") at the corner of a skill icon. While the pad is in use the
//                slot's button glyph goes there instead (recorded here, drawn by
//                controller_overlay.cpp); otherwise it draws the key name as the game does.
//   Belt         box rects from BeltsTbls::GetInvRectFromBeltsTxt(gnBeltPanelState,
//                nScreenMode, ...) as PANEL_GetBeltBoxAtPoint uses them; an item in a column
//                from INVENTORY_GetItemInBeltSlot.
//   Cursor       Cursor::DrawCursor is wrapped: skipped while the pad aims in the world.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "Redivivus/port/platform.h"
#include "Redivivus/port/input/game.h"

struct HsPoint { int32_t x, y; };

extern "C" {
// Selection (D2Client/GAME/Select.cpp, UNIT/CUnit.cpp)
__stdcall void hs_orig_SELECT_UpdateSelectedUnit(void) __asm__("hs_orig__ZN8D2Client4GAME6Select25SELECT_UpdateSelectedUnitEv");
void hs_cw_set_selected(void* unit) __asm__("_ZN8D2Client4GAME6Select17SetSelectedUnit_IEP10D2UnitStrc");
__fastcall uint32_t hs_cw_hit_test(void* unit, int32_t x, int32_t y, void* objtxt) __asm__("_ZN8D2Client4UNIT5CUnit13HitTestScreenEP10D2UnitStrciiP12D2ObjectsTxt");
__fastcall void* hs_cw_find_unit(int32_t guid, int32_t type) __asm__("_ZN8D2Client4UNIT5CUnit24UNITS_FindClientSideUnitEij");
__fastcall uint32_t hs_cw_owned_pet(void* player, int* unit) __asm__("_ZN8D2Client4UNIT5CUnit22SKILL_IsTargetOwnedPetEP10D2UnitStrcPi");
extern int32_t hs_cw_can_select __asm__("_ZN8D2Client10_Selection14bCanSelectUnitE");
__stdcall uint32_t hs_cw_border(void) __asm__("_ZN8D2Client2UI4Path20DRAW_GetTypeOfBorderEv");
__stdcall int32_t hs_cw_world_x(void) __asm__("_ZN8D2Client2UI4Path20DRAW_GetWorldOffsetXEv");
__stdcall int32_t hs_cw_world_y(void) __asm__("_ZN8D2Client2UI4Path20DRAW_GetWorldOffsetYEv");
__stdcall void* hs_cw_player(void) __asm__("_ZN8D2Client4UNIT6Player16GetPlayerUnit_UIEv");
__stdcall uint32_t hs_cw_player_dead(void) __asm__("_ZN8D2Client4UNIT6Player12IsPlayerDeadEv");
// D2Common
__stdcall void* hs_cw_room(void* unit) __asm__("_ZN8D2Common5Units13UNITS_GetRoomEP10D2UnitStrc");
__stdcall void hs_cw_adjacent(void* room, void*** list, int* n) __asm__("_ZN8D2Common7DUNGEON7Dungeon29DRLGROOM_GetAdjacentRoomsListEP10D2RoomStrcPPS3_Pi");
__stdcall int32_t hs_cw_in_town(void* room) __asm__("_ZN8D2Common7DUNGEON7Dungeon21DRLGROOM_IsRoomInTownEP10D2RoomStrc");
__stdcall int32_t hs_cw_screen_x(void* unit) __asm__("_ZN8D2Common5Units10GetScreenXEP10D2UnitStrc");
__stdcall int32_t hs_cw_screen_y(void* unit) __asm__("_ZN8D2Common5Units10GetScreenYEP10D2UnitStrc");
__stdcall int32_t hs_cw_monster_dead(void* unit) __asm__("_ZN8D2Common8Monsters8MONSTERS20CheckIfMonsterIsDeadEP10D2UnitStrc");
__fastcall void* hs_cw_monstats(int32_t id) __asm__("_ZN8D2Common8DATATBLS11MonsterTbls20TXT_MonStats_GetLineEi");
__fastcall void* hs_cw_skill_by_id(void* unit, int32_t skill, int32_t owner) __asm__("_ZN8D2Common6Skills20GetSkillByIdAndOwnerEP10D2UnitStrcji");
__stdcall void hs_cw_belt_rect(int32_t index, int32_t hires, int32_t* rect, int32_t box) __asm__("_ZN8D2Common8DATATBLS9BeltsTbls22GetInvRectFromBeltsTxtEiiPii");
__stdcall int32_t hs_cw_stat(void* unit, uint32_t stat, uint16_t layer) __asm__("_ZN8D2Common5Stats7StatsEx18SERVER_GetUnitStatEP10D2UnitStrcjt");
__stdcall void* hs_cw_belt_item(void* inventory, uint32_t slot) __asm__("_ZN8D2Common9INVENTORY9Inventory27INVENTORY_GetItemInBeltSlotEP15D2InventoryStrcj");
// Skills (D2Client/UI/SpellSel.cpp, UI/Panel.cpp)
__fastcall void hs_cw_activate_slot(int32_t slot) __asm__("_ZN8D2Client2UI8SpellSel26SPELLSEL_ActivateSkillSlotEi");
__fastcall void hs_cw_bind_hovered(int32_t slot) __asm__("_ZN8D2Client2UI8SpellSel29SPELLSEL_HandleSkillSelectionEi");
__fastcall void hs_cw_draw_skill(void* unit, void* skill, int32_t x, int32_t y, int32_t left) __asm__("_ZN8D2Client2UI5Panel22SPELLSEL_DrawSkillIconEP10D2UnitStrcP11D2SkillStrciii");
__fastcall void hs_cw_send2(uint8_t packet, int32_t a, int32_t b) __asm__("_ZN8D2Client4GAME3Msg28NET_D2GS_CLIENT_Send_INT_INTEhii");
extern int32_t hs_cw_hotkey_skill[16] __asm__("hs_D2Client_gSpellSelectionSkillIDs");
extern int32_t hs_cw_hotkey_owner[16] __asm__("hs_D2Client_gSpellSelLeftSkillBindings");
extern int32_t hs_cw_hotkey_left[16] __asm__("hs_D2Client_gSpellSelRightSkillBindings");
extern int32_t hs_cw_belt_state __asm__("hs_D2Client_gnBeltPanelState");
extern int32_t hs_cw_screen_mode __asm__("_ZN8D2Client2UI3Inv11nScreenModeE");
extern int32_t hs_cw_screen_w __asm__("_ZN8D2Client2UI2ui11ScreenSizeXE");
extern int32_t hs_cw_screen_h __asm__("_ZN8D2Client2UI3Inv11ScreenSizeYE");
// Hotkey labels (SPELLSEL_DrawKeyBindingText's own callees)
__fastcall uint16_t hs_cw_key_for(int32_t cmd, int32_t slot) __asm__("_ZN8D2Client2UI6CmdTbl20CMD_GetKeyForCommandEii");
__fastcall uint16_t* hs_cw_key_desc(int32_t cmd, int32_t slot) __asm__("_ZN8D2Client2UI6CmdTbl24CMD_GetKeyDescForCommandEii");
__fastcall int hs_cw_text_width(uint16_t* text) __asm__("_ZN5D2Win3Src9D2WinFont10DRAW_text0EPt");
__fastcall void hs_cw_text(uint16_t* text, int x, int y, int color, int center) __asm__("_ZN5D2Win3Src9D2WinFont9DRAW_textEPtiiii");
// The cursor (D2Client/Cursor.cpp)
__stdcall void hs_orig_DrawCursor(void) __asm__("hs_orig__ZN8D2Client6Cursor10DrawCursorEv");
}

namespace {
// D2UnitStrc / D2RoomStrc / D2MonStatsTxt (32-bit layouts on every target).
constexpr size_t kUnitType = 0x00, kUnitClass = 0x04, kUnitGuid = 0x0C, kUnitMode = 0x10, kUnitInventory = 0x60,
                 kUnitRoomNext = 0xE8, kRoomUnits = 0x74, kMonFlags = 0x0D, kMonAlign = 0x4C;
constexpr int kUnitPlayer = 0, kUnitMonster = 1, kUnitObject = 2, kUnitItem = 4, kUnitWarp = 5;
constexpr int kItemOnGround = 3;
template <typename T> T field(const void* base, size_t off) {
    T v;
    std::memcpy(&v, (const char*)base + off, sizeof v);
    return v;
}

bool g_padSelect = false;   // the pad aims: the hover unit is the controller's pick
int g_selType = -1, g_selGuid = -1;
bool g_hideCursor = false;
bool g_padGlyphs = false;   // hotkey labels become the pad's buttons

// Hotkey labels drawn this frame (slot, icon corner), for the overlay to turn into glyphs.
hs_hotkey_mark g_marks[HS_HOTKEY_MARKS];
int g_markCount = 0;
}  // namespace

// ---- The world around the player --------------------------------------------------

extern "C" int hs_game_world(hs_world_view* v, hs_world_unit* out, int max) {
    std::memset(v, 0, sizeof *v);
    void* player = hs_cw_player();
    if (!player) return 0;
    void* room = hs_cw_room(player);
    if (!room) return 0;
    int32_t ox = hs_cw_world_x(), oy = hs_cw_world_y();
    v->ok = 1;
    v->dead = hs_cw_player_dead() != 0;
    v->px = hs_cw_screen_x(player) - ox;
    v->py = hs_cw_screen_y(player) - oy;
    v->town = hs_cw_in_town(room) != 0;
    v->screen_w = hs_cw_screen_w;
    v->screen_h = hs_cw_screen_h;
    hs_game_points(&v->stat_points, &v->skill_points);
    void** rooms = nullptr;
    int count = 0;
    hs_cw_adjacent(room, &rooms, &count);
    int n = 0, seen = 0, selectable = 0;
    static int s_logged;
    bool log = s_logged < 3;
    for (int r = 0; r < count && rooms; r++) {
        int guard = 0;
        for (void* u = field<void*>(rooms[r], kRoomUnits); u && guard < 4000; u = field<void*>(u, kUnitRoomNext), guard++) {
            if (u == player) continue;
            int type = field<int32_t>(u, kUnitType);
            int kind = 0;
            if (type == kUnitMonster) {
                if (hs_cw_monster_dead(u)) continue;  // a corpse: corpse skills take the nearest
                const void* ms = hs_cw_monstats(field<int32_t>(u, kUnitClass));
                if (!ms) continue;
                if (field<uint8_t>(ms, kMonFlags) & 1) kind = HS_WK_NPC;
                else if (field<uint8_t>(ms, kMonAlign) == 1) continue;  // allies: hirelings, summons
                else kind = HS_WK_HOSTILE;
                if (hs_cw_owned_pet(player, (int*)u)) continue;
            } else if (type == kUnitObject) {
                kind = HS_WK_OBJECT;
            } else if (type == kUnitItem) {
                if (field<int32_t>(u, kUnitMode) != kItemOnGround) continue;
                kind = HS_WK_ITEM;
            } else if (type == kUnitWarp) {
                kind = HS_WK_WARP;
            } else {
                continue;  // players (single player: none), missiles
            }
            seen++;
            if (!hs_cw_hit_test(u, 0, 0, nullptr)) continue;  // not selectable now
            selectable++;
            int sx = hs_cw_screen_x(u) - ox, sy = hs_cw_screen_y(u) - oy;
            if (log) hs_log("pad: world unit type %d class %d kind %d at %d,%d (player %d,%d)", type,
                            field<int32_t>(u, kUnitClass), kind, sx, sy, v->px, v->py);
            if (sx < -64 || sy < -64 || sx > v->screen_w + 64 || sy > v->screen_h + 64) continue;
            if (n < max) {
                hs_world_unit& o = out[n];
                o.kind = kind;
                o.type = type;
                o.guid = field<int32_t>(u, kUnitGuid);
                o.cls = field<int32_t>(u, kUnitClass);
                o.x = sx;
                o.y = sy;
            }
            n++;
        }
    }
    if (log) {
        hs_log("pad: world: %d rooms, %d candidates, %d selectable, %d kept; screen %dx%d, offset %d,%d",
               count, seen, selectable, n, v->screen_w, v->screen_h, ox, oy);
        s_logged++;
    }
    return n < max ? n : max;
}

// UNITSTAT_statpts (4) and UNITSTAT_newskills (5).
extern "C" void hs_game_points(int* stat, int* skill) {
    void* player = hs_cw_player();
    *stat = player ? hs_cw_stat(player, 4, 0) : 0;
    *skill = player ? hs_cw_stat(player, 5, 0) : 0;
}

extern "C" void hs_game_set_pad_select(int on, int type, int guid) {
    g_padSelect = on != 0;
    g_selType = type;
    g_selGuid = guid;
}

// Makes the pad's pick the hover unit now (before a press), as the wrap does each frame.
static void apply_selection() {
    if (hs_cw_can_select) return;  // the game holds a locked selection (a button is down)
    void* unit = g_selGuid >= 0 ? hs_cw_find_unit(g_selGuid, g_selType) : nullptr;
    if (unit && !hs_cw_hit_test(unit, 0, 0, nullptr)) unit = nullptr;  // SetSelectedUnit_I halts otherwise
    hs_cw_set_selected(unit);
}

// Before a press: the game's own press handlers clear the selection lock first
// (SetCanBeSelectedToFalse in UnderMouse_PrimaryClick / INPUT_HandleRightClick), and a
// lock left behind (closing an NPC's menu leaves one) would keep the pick from landing.
extern "C" void hs_game_select_now(void) {
    if (!g_padSelect || !hs_cw_player() || hs_cw_border() == 3) return;
    hs_cw_can_select = 0;
    apply_selection();
}

extern "C" __stdcall void hs_SELECT_UpdateSelectedUnit(void) __asm__("_ZN8D2Client4GAME6Select25SELECT_UpdateSelectedUnitEv");
extern "C" __stdcall void hs_SELECT_UpdateSelectedUnit(void) {
    // An NPC's scrolling speech (border 3) keeps the game's own handling.
    if (!g_padSelect || hs_cw_border() == 3) {
        hs_orig_SELECT_UpdateSelectedUnit();
        return;
    }
    apply_selection();
}

// ---- The cursor ---------------------------------------------------------------------

extern "C" void hs_game_hide_world_cursor(int hide) { g_hideCursor = hide != 0; }
extern "C" void hs_game_pad_glyphs(int on) { g_padGlyphs = on != 0; }

extern "C" __stdcall void hs_DrawCursor(void) __asm__("_ZN8D2Client6Cursor10DrawCursorEv");
extern "C" __stdcall void hs_DrawCursor(void) {
    if (g_hideCursor && hs_cw_player()) return;
    hs_orig_DrawCursor();
}

// ---- Skill hotkeys ------------------------------------------------------------------

extern "C" int hs_game_hotkey(int slot, int* skill, int* left) {
    if (slot < 0 || slot >= 16 || hs_cw_hotkey_skill[slot] == -1) return 0;
    if (skill) *skill = hs_cw_hotkey_skill[slot];
    if (left) *left = hs_cw_hotkey_left[slot] == 1;
    void* player = hs_cw_player();
    return player && hs_cw_skill_by_id(player, hs_cw_hotkey_skill[slot], hs_cw_hotkey_owner[slot]) != nullptr;
}

extern "C" void hs_game_use_hotkey(int slot) {
    if (slot >= 0 && slot < 16 && hs_cw_player()) hs_cw_activate_slot(slot);
}

extern "C" void hs_game_bind_hovered_skill(int slot) {
    if (slot >= 0 && slot < 16 && hs_cw_player()) hs_cw_bind_hovered(slot);
}

// Binds a skill the player has (owner -1: not from an item) to a hotkey, as
// SPELLSEL_HandleSkillSelection does for the popup's hovered icon: the old binding
// is cleared on the server, the new one sent (packet 0x51), and any other hotkey
// holding the same skill is cleared.
extern "C" void hs_game_bind_skill(int slot, int skill, int left) {
    if (slot < 0 || slot >= 16 || !hs_cw_player()) return;
    if (hs_cw_hotkey_skill[slot] != -1) hs_cw_send2(0x51, (slot << 16) + 0xFFFF, -1);
    hs_cw_hotkey_skill[slot] = skill;
    hs_cw_hotkey_left[slot] = left ? 1 : 0;
    hs_cw_hotkey_owner[slot] = -1;
    hs_cw_send2(0x51, (slot << 16) + (left ? 0x8000 : 0) + skill, -1);
    for (int i = 0; i < 16; i++) {
        if (i == slot || hs_cw_hotkey_skill[i] != skill || hs_cw_hotkey_owner[i] != -1) continue;
        hs_cw_hotkey_skill[i] = -1;
        hs_cw_hotkey_left[i] = -1;
        hs_cw_hotkey_owner[i] = -1;
        hs_cw_send2(0x51, (i << 16) + 0xFFFF, -1);
    }
    hs_log("pad: skill %d bound to hotkey %d (%s hand)", skill, slot, left ? "left" : "right");
}

// Draws a hotkey's skill icon with its bottom-left at (x, y), as the HUD draws its two.
extern "C" int hs_game_draw_hotkey_icon(int slot, int x, int y) {
    void* player = hs_cw_player();
    if (!player || slot < 0 || slot >= 16 || hs_cw_hotkey_skill[slot] == -1) return 0;
    void* skill = hs_cw_skill_by_id(player, hs_cw_hotkey_skill[slot], hs_cw_hotkey_owner[slot]);
    if (!skill) return 0;
    hs_cw_draw_skill(player, skill, x, y, hs_cw_hotkey_left[slot] == 1);
    return 1;
}

// ---- Hotkey labels ------------------------------------------------------------------

extern "C" int hs_game_take_hotkey_marks(hs_hotkey_mark* out, int max) {
    int n = g_markCount < max ? g_markCount : max;
    std::memcpy(out, g_marks, sizeof *out * (size_t)n);
    g_markCount = 0;
    return n;
}

// Commands 0x0E..0x15 are the hotkeys 1..8 (F1..F8), 0x2E..0x35 hotkeys 9..16.
extern "C" __fastcall void hs_DrawKeyBindingText(int32_t cmd, int32_t x, int32_t y, int32_t color)
    __asm__("_ZN8D2Client2UI8SpellSel27SPELLSEL_DrawKeyBindingTextEiiii");
extern "C" __fastcall void hs_DrawKeyBindingText(int32_t cmd, int32_t x, int32_t y, int32_t color) {
    int slot = cmd >= 0x0E && cmd <= 0x15 ? cmd - 0x0E : cmd >= 0x2E && cmd <= 0x35 ? cmd - 0x2E + 8 : -1;
    if (g_padGlyphs && slot >= 0 && slot < HS_PAD_SLOTS) {
        if (g_markCount < HS_HOTKEY_MARKS) g_marks[g_markCount++] = {slot, x, y};
        return;
    }
    // The game's own label: the key's name, cut to 40 pixels, right-aligned at x + 13.
    if (hs_cw_key_for(cmd, 1) == 0xFFFF) return;
    uint16_t* name = hs_cw_key_desc(cmd, 1);
    if (!name) return;
    static uint16_t buf[16];
    int w = hs_cw_text_width(name);
    if (w > 0x28) {
        size_t n = 0;
        for (; n + 1 < 16 && name[n]; n++) buf[n] = name[n];
        buf[n] = 0;
        name = buf;
        while (n > 0 && (w = hs_cw_text_width(buf)) > 0x28) buf[--n] = 0;
    }
    if (w > 0xD) x += 0xD - w;
    hs_cw_text(name, x, y, color, 0);
}

// ---- The belt -----------------------------------------------------------------------

extern "C" int hs_game_belt(int col, int* x, int* y, int* w, int* h) {
    void* player = hs_cw_player();
    if (!player || col < 0 || col > 3) return 0;
    int32_t r[4] = {0, 0, 0, 0};  // left, right, top, bottom
    hs_cw_belt_rect(hs_cw_belt_state, hs_cw_screen_mode, r, col);
    *x = r[0];
    *y = r[2];
    *w = r[1] - r[0];
    *h = r[3] - r[2];
    void* inv = field<void*>(player, kUnitInventory);
    return inv && hs_cw_belt_item(inv, (uint32_t)col) != nullptr;
}

// ---- NPC dialogues --------------------------------------------------------------------

extern "C" {
extern void* hs_cw_dialog __asm__("_ZN8D2Client2UI6Dialog14gpDialogActualE");
__fastcall void hs_cw_dialog_select(void* dialog, int32_t line) __asm__("_ZN8D2Client2UI6Dialog22DIALOG_SetSelectedLineEP12D2DialogStrci");
__stdcall void hs_cw_cursor_timer(void) __asm__("_ZN8D2Client2UI2ui29UI_UpdateCursorAnimationTimerEv");
}

// Selects the open dialogue's last line that can be chosen (an NPC menu's Cancel), as
// a mouse over it would: Esc doesn't close an NPC's menu. D2DialogStrc: nSubCounter at
// 0x50, aStringData[10] at 0x68 (0x110 each, nCallbackParam at +0x10C, nonzero when
// the line can be chosen: DIALOG_SetSelectedLine halts on any other).
extern "C" int hs_game_dialog_select_last(void) {
    void* d = hs_cw_dialog;
    if (!d) return 0;
    int count = field<int32_t>(d, 0x50);
    for (int i = (count < 10 ? count : 10) - 1; i >= 0; i--) {
        if (!field<int32_t>(d, 0x68 + 0x110 * (size_t)i + 0x10C)) continue;
        hs_cw_dialog_select(d, i);
        return 1;
    }
    return 0;
}

// Chooses the open dialogue's selected line (the first one that can be chosen when none
// is), as INPUT_DialogEnterKey (UI/Dialog.cpp) does: the line's fpOnClick (+0x108), then
// UI_UpdateCursorAnimationTimer when it returns 1. Enter can't be sent instead: in an
// NPC's menu (dwExtraParam3 == 0) DIALOG_HandleEnterKeyEvent swallows Enter whenever it
// is bound to the chat command, which it is by default.
extern "C" int hs_game_dialog_choose(void) {
    void* d = hs_cw_dialog;
    if (!d || field<int32_t>(d, 0x54) < 5) return 0;  // nDrawFrameCount: the game waits 5 draws too
    int count = field<int32_t>(d, 0x50), sel = field<int32_t>(d, 0x44);
    if (count > 10) count = 10;
    if (sel < 0 || sel >= count) {
        for (sel = 0; sel < count && !field<int32_t>(d, 0x68 + 0x110 * (size_t)sel + 0x10C); sel++) {}
        if (sel >= count) return 0;
        hs_cw_dialog_select(d, sel);
    }
    typedef int(__stdcall * OnClick)();
    OnClick fn = field<OnClick>(d, 0x68 + 0x110 * (size_t)sel + 0x108);
    if (!fn) return 0;
    hs_log("pad: dialogue line %d chosen", sel);
    if (fn() == 1) hs_cw_cursor_timer();
    return 1;
}

// Any of the game's dialogues is up (a vendor's Buy/Sell confirmation over the shop, an
// NPC's menu): gpDialogActual is set from creation until FreeDialogStrc pops the last.
extern "C" int hs_game_dialog_open(void) { return hs_cw_dialog != nullptr; }
