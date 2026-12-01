// The controller's view of the in-game panels (Redivivus/port/input/game.h,
// docs/port/controller.md, "Panels"): the places the pad's focus can go, in frame
// pixels, read from the game's own layout every frame. Read only: the controller
// acts on them by moving the cursor and clicking, as a mouse would.
//
//   Grids        D2Client::UI::Inv's D2GridScreenCoordinates globals, which the
//                inventory draw and hit tests use: pInventoryGridScreenCoordinated (the
//                bag), pBigBankPageGridScreenCoordinates / pBankPageGridScreenCoordinates
//                (stash, expansion / classic character: CLIENT_CheckExpansion),
//                pTransmogrifyBoxGridScreenCoordinates (cube),
//                pNpcInventoryGridScreenCoordinates (a vendor's goods).
//   Items        the player's inventory list (INVENTORY_GetFirstItem/GetNextItem); an
//                item in mode 0 is stored in a grid, its page
//                (ITEM_GetContainingInventoryPage: 0 bag, 3 cube, 4 stash) says which,
//                its static path the top-left cell (GetCoords), items.txt its size
//                (ITEM_GetItemsTxt_nWidthAndHeight). The hand item: INVENTORY_GetHandItem.
//   Body slots   Inv's gaPlayerBodySlotScreenCoords[11] (left, right, top, bottom per
//                body location), globalized by rename.
//   Skill popup  SpellSel's gSpellSelGridRegion: icon i is 48x48 with its left edge at
//                aSkillGrid[i] and its bottom at aSkillGridRow2[i] (INPUT_SpellSelectClick).
//   Skill tree   the class's skills on the open tab (nSkillTreeActiveTab, globalized), each
//                at SPELLSEL_GetSkillTreeColumnOffset / RowOffset of its skilldesc column and
//                row; the three tab buttons down the right edge (INPUT_SkillTreeLeftClick).
//   Vendor tabs  Inv's gaNpcShopTabs (nHasItems) and CurrentInventoryPage, globalized; the
//                tab strip INPUT_InventoryLeftClick tests (0x50 wide, y H-0x1df..H-0x1c1).
//   Stat buttons ui.cpp's gaStatScreenButtons[4] (globalized), as INPUT_StatScreenMouseDown tests them.
//   Waypoints    nine rows 280x30 at x 17, y 60 + 36 i (gaWaypointRowLayout as
//                WAYPOINT_GetWaypointIndexFromMouse reads it), tabs along the top (y < 30:
//                64 px wide in an expansion game, 80 in classic; WAYPOINT_GetActIndexFromMouse).
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"
#include "Redivivus/port/input/game.h"

struct HsPoint { int32_t x, y; };

extern "C" {
__stdcall void* hs_cp_player(void) __asm__("_ZN8D2Client4UNIT6Player16GetPlayerUnit_UIEv");
__stdcall void* hs_cp_first_item(void* inventory) __asm__("_ZN8D2Common9INVENTORY9Inventory22INVENTORY_GetFirstItemEP15D2InventoryStrc");
__stdcall void* hs_cp_next_item(void* item) __asm__("_ZN8D2Common9INVENTORY9Inventory21INVENTORY_GetNextItemEP10D2UnitStrc");
__stdcall void* hs_cp_hand_item(void* inventory) __asm__("_ZN8D2Common9INVENTORY9Inventory21INVENTORY_GetHandItemEP15D2InventoryStrc");
__stdcall uint8_t hs_cp_item_page(void* item) __asm__("_ZN8D2Common5ITEMS5Items31ITEM_GetContainingInventoryPageEP10D2UnitStrc");
__stdcall void hs_cp_item_size(void* item, char* w, char* h, char* file, int32_t line) __asm__("_ZN8D2Common5ITEMS5Items32ITEM_GetItemsTxt_nWidthAndHeightEP10D2UnitStrcPcS4_S4_i");
__stdcall void hs_cp_coords(void* unit, HsPoint* p) __asm__("_ZN8D2Common5Units9GetCoordsEP10D2UnitStrcP8tagPOINT");
__stdcall int32_t hs_cp_expansion(void) __asm__("_ZN8D2Client4GAME4Game21CLIENT_CheckExpansionEv");
__stdcall int32_t hs_cp_class_skill_count(uint32_t cls) __asm__("_ZN8D2Common6Skills23AmountOfSkillsByClassIdEj");
__stdcall int32_t hs_cp_class_skill(uint32_t cls, int32_t index) __asm__("_ZN8D2Common6Skills27SKILLS_GetClassSkillByIndexEji");
__fastcall void* hs_cp_skill_desc(int32_t skill) __asm__("_ZN8D2Common6Skills19GetSkillDescriptionEj");
extern uint8_t hs_cp_grid_inventory[24] __asm__("_ZN8D2Client2UI3Inv31pInventoryGridScreenCoordinatedE");
extern uint8_t hs_cp_grid_bigbank[24] __asm__("_ZN8D2Client2UI3Inv33pBigBankPageGridScreenCoordinatesE");
extern uint8_t hs_cp_grid_bank[24] __asm__("_ZN8D2Client2UI3Inv30pBankPageGridScreenCoordinatesE");
extern uint8_t hs_cp_grid_cube[24] __asm__("_ZN8D2Client2UI3Inv37pTransmogrifyBoxGridScreenCoordinatesE");
extern uint8_t hs_cp_grid_vendor[24] __asm__("_ZN8D2Client2UI3Inv34pNpcInventoryGridScreenCoordinatesE");
extern uint8_t hs_cp_body_slots[11][20] __asm__("hs_D2Client_gaPlayerBodySlotScreenCoords");
extern int32_t hs_cp_popup[242] __asm__("hs_D2Client_gSpellSelGridRegion");  // + sGridIndex at 0x3C0
extern int32_t hs_cp_tree_tab __asm__("hs_D2Client_nSkillTreeActiveTab");
extern int32_t hs_cp_panel_x __asm__("_ZN8D2Client2UI3Inv14gnPanelOffsetXE");
extern int32_t hs_cp_panel_y __asm__("_ZN8D2Client2UI3Inv14gnPanelOffsetYE");
extern int32_t hs_cp_screen_w __asm__("_ZN8D2Client2UI2ui11ScreenSizeXE");
extern int32_t hs_cp_screen_h __asm__("_ZN8D2Client2UI3Inv11ScreenSizeYE");
extern int32_t hs_cp_ui_flags[HS_PANEL_COUNT] __asm__("_ZN8D2Client2UI4Draw15GFX_bShowUIFlagE");
extern int32_t hs_cp_wp_count __asm__("hs_D2Client_MaximumAmountOfWaypointInSelectedAct");
extern int32_t hs_cp_wp_act __asm__("hs_D2Client_WaypointCurrentSelectedAct");
extern uint8_t hs_cp_shop_tabs[4][0x12] __asm__("hs_D2Client_gaNpcShopTabs");  // D2NpcShopTabStrc, nHasItems at 0x0E
extern uint8_t hs_cp_shop_page __asm__("hs_D2Client_CurrentInventoryPage");
extern uint8_t hs_cp_shop_buttons[4][0x14] __asm__("hs_D2Client_gaNpcShopButtons");  // D2NpcShopButtonStrc
extern int32_t hs_cp_shop_button_count[2] __asm__("hs_D2Client_gaNpcShopButtonTable");
extern int32_t hs_cp_shop_button_x[16] __asm__("hs_D2Client_NPCButtonArray");
extern uint32_t hs_cp_shop_button_set __asm__("hs_D2Client_CurrentNpcButtonSelection");
extern uint8_t hs_cp_stat_buttons[4][14] __asm__("hs_D2Client_gaStatScreenButtons");  // D2StatScreenButtonStrc: nX, nY, bHitTest, nStatId (u16)
__stdcall int32_t hs_cp_stat(void* unit, uint32_t stat, uint16_t layer) __asm__("_ZN8D2Common5Stats7StatsEx18SERVER_GetUnitStatEP10D2UnitStrcjt");
}

namespace {
constexpr size_t kUnitType = 0x00, kUnitClass = 0x04, kUnitMode = 0x10, kUnitInventory = 0x60;
constexpr int kModeStored = 0;
template <typename T> T field(const void* base, size_t off) {
    T v;
    std::memcpy(&v, (const char*)base + off, sizeof v);
    return v;
}

void read_grid(const uint8_t* g, hs_grid* out) {
    out->cols = g[0];
    out->rows = g[1];
    out->x = field<int32_t>(g, 4);
    out->y = field<int32_t>(g, 12);
    out->cw = g[20];
    out->ch = g[21];
    out->ok = out->cols > 0 && out->rows > 0 && out->cw > 0 && out->ch > 0;
}

struct Out {
    hs_panel_target* t;
    int max, n;
    hs_panel_target* add(int kind, int x, int y, int w, int h) {
        if (n >= max) { n++; return nullptr; }
        hs_panel_target& o = t[n++];
        std::memset(&o, 0, sizeof o);
        o.kind = kind;
        o.x = x; o.y = y; o.w = w; o.h = h;
        o.grid = -1;
        return &o;
    }
};

bool open(int panel) { return panel >= 0 && panel < HS_PANEL_COUNT && hs_cp_ui_flags[panel]; }

void item_size(void* item, int* w, int* h) {
    char cw = 1, ch = 1;
    hs_cp_item_size(item, &cw, &ch, (char*)"controller_panels.cpp", __LINE__);
    *w = cw > 0 ? cw : 1;
    *h = ch > 0 ? ch : 1;
}

int grid_of_page(int page) { return page == 0 ? HS_GRID_INVENTORY : page == 3 ? HS_GRID_CUBE : page == 4 ? HS_GRID_STASH : -1; }
}  // namespace

extern "C" int hs_game_panel_targets(hs_panel_view* v, hs_panel_target* out, int max) {
    std::memset(v, 0, sizeof *v);
    Out o{out, max, 0};
    void* player = hs_cp_player();
    if (!player) return 0;
    void* inv = field<void*>(player, kUnitInventory);
    v->screen_w = hs_cp_screen_w;
    v->screen_h = hs_cp_screen_h;

    // Which grids are on screen.
    // The bag shows beside the stash, the cube and a vendor's goods without its own flag.
    bool bag = open(HS_PANEL_INVENTORY) || open(HS_PANEL_STASH) || open(HS_PANEL_CUBE) || open(HS_PANEL_NPCSHOP);
    if (bag) read_grid(hs_cp_grid_inventory, &v->grid[HS_GRID_INVENTORY]);
    if (open(HS_PANEL_STASH)) read_grid(hs_cp_expansion() ? hs_cp_grid_bigbank : hs_cp_grid_bank, &v->grid[HS_GRID_STASH]);
    if (open(HS_PANEL_CUBE)) read_grid(hs_cp_grid_cube, &v->grid[HS_GRID_CUBE]);
    if (open(HS_PANEL_NPCSHOP)) read_grid(hs_cp_grid_vendor, &v->grid[HS_GRID_VENDOR]);

    // The item in the hand, if any.
    void* hand = inv ? hs_cp_hand_item(inv) : nullptr;
    if (hand) {
        v->holding = 1;
        item_size(hand, &v->hold_w, &v->hold_h);
    }

    // Grid cells: every cell, marked when an item covers it (the controller prefers items).
    uint8_t used[HS_GRID_COUNT][16][16];
    std::memset(used, 0, sizeof used);
    if (inv) {
        int guard = 0;
        for (void* it = hs_cp_first_item(inv); it && guard < 400; it = hs_cp_next_item(it), guard++) {
            if (field<int32_t>(it, kUnitType) != 4 || field<int32_t>(it, kUnitMode) != kModeStored) continue;
            int g = grid_of_page(hs_cp_item_page(it));
            if (g < 0 || !v->grid[g].ok) continue;
            HsPoint p;
            hs_cp_coords(it, &p);
            int w, h;
            item_size(it, &w, &h);
            const hs_grid& gr = v->grid[g];
            if (p.x < 0 || p.y < 0 || p.x >= gr.cols || p.y >= gr.rows) continue;
            for (int y = p.y; y < p.y + h && y < 16; y++)
                for (int x = p.x; x < p.x + w && x < 16; x++) used[g][y][x] = 1;
            if (!hand) {
                hs_panel_target* t = o.add(HS_PT_ITEM, gr.x + p.x * gr.cw, gr.y + p.y * gr.ch, w * gr.cw, h * gr.ch);
                if (t) { t->grid = g; t->cx = p.x; t->cy = p.y; t->value = field<int32_t>(it, kUnitClass); }
            }
        }
    }
    for (int g = 0; g < HS_GRID_COUNT; g++) {
        const hs_grid& gr = v->grid[g];
        if (!gr.ok) continue;
        for (int y = 0; y < gr.rows && y < 16; y++)
            for (int x = 0; x < gr.cols && x < 16; x++) {
                if (!hand && used[g][y][x] && g != HS_GRID_VENDOR) continue;  // the item stands for it
                hs_panel_target* t = o.add(HS_PT_CELL, gr.x + x * gr.cw, gr.y + y * gr.ch, gr.cw, gr.ch);
                if (t) { t->grid = g; t->cx = x; t->cy = y; t->value = used[g][y][x]; }
            }
        // Free cells for quick moves, as a bitmap the controller searches.
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) v->used[g][y] |= (uint16_t)(used[g][y][x] << x);
    }

    // Body slots (with the inventory).
    if (bag) {
        for (int i = 1; i < 11; i++) {
            const uint8_t* e = hs_cp_body_slots[i];
            int l = field<int32_t>(e, 0), r = field<int32_t>(e, 4), t = field<int32_t>(e, 8), b = field<int32_t>(e, 12);
            if (r <= l || b <= t) continue;
            hs_panel_target* p = o.add(HS_PT_BODY, l, t, r - l, b - t);
            if (p) p->value = i;
        }
    }

    // The quick-skill popup's icons.
    if (open(HS_PANEL_QUICKSKILL)) {
        int count = ((const uint8_t*)hs_cp_popup)[0x3C0];  // sGridIndex[0]: icons registered this time
        for (int i = 0; i < count && i < 60; i++) {
            int x = hs_cp_popup[i], y = hs_cp_popup[60 + i];
            if (x <= 0 || y <= 0) continue;
            hs_panel_target* p = o.add(HS_PT_ICON, x, y - 48, 48, 48);
            if (p) { p->value = hs_cp_popup[120 + i]; p->cx = i; }  // the skill id
        }
    }

    // The skill tree: the open tab's skills and the three tab buttons.
    if (open(HS_PANEL_SKILL)) {
        int right = hs_cp_screen_w - hs_cp_panel_x, base = hs_cp_panel_y + hs_cp_screen_h;
        static const int kRow[7] = {0, 0x1a2, 0x15e, 0x11a, 0xd6, 0x91, 0x4d};
        static const int kCol[4] = {0, 0x131, 0xec, 0xa7};
        uint32_t cls = (uint32_t)field<int32_t>(player, kUnitClass);
        int count = hs_cp_class_skill_count(cls);
        for (int i = 0; i < count && i < 64; i++) {
            int skill = hs_cp_class_skill(cls, i);
            const uint8_t* d = (const uint8_t*)hs_cp_skill_desc(skill);
            if (!d || (int8_t)d[2] != hs_cp_tree_tab) continue;
            int row = d[3], col = d[4];
            if (row < 1 || row > 6 || col < 1 || col > 3) continue;
            hs_panel_target* p = o.add(HS_PT_NODE, right - kCol[col], base - kRow[row] - 0x30, 0x30, 0x30);
            if (p) { p->value = skill; p->cx = col; p->cy = row; }
        }
        static const int kTabTop[3] = {0x9c, 0x108, 0x174};  // tabs 1, 2, 3 from the bottom up
        static const int kTabBottom[3] = {0x31, 0x9d, 0x109};
        for (int t = 0; t < 3; t++) {
            int top = base - kTabTop[t], bottom = t == 0 ? hs_cp_screen_h - kTabBottom[0] : base - kTabBottom[t];
            hs_panel_target* p = o.add(HS_PT_TAB, right - 0x58, top, 0x58, bottom - top);
            if (p) { p->value = t + 1; p->cx = t + 1 == hs_cp_tree_tab; }
        }
    }

    // The character panel's four "+" buttons, there only with stat points to spend
    // (UNITSTAT_statpts, 4): the rects INPUT_StatScreenMouseDown / MouseUp test, 0x28 wide
    // from gnPanelOffsetX + nX, y from nY + H - 0x1f6 to nY + H - 0x1e0.
    if (open(HS_PANEL_CHARSTAT) && hs_cp_stat(player, 4, 0) > 0) {
        for (int i = 0; i < 4; i++) {
            const uint8_t* e = hs_cp_stat_buttons[i];
            int x = hs_cp_panel_x + field<int32_t>(e, 0), y = hs_cp_panel_y + hs_cp_screen_h + field<int32_t>(e, 4) - 0x1f6;
            hs_panel_target* p = o.add(HS_PT_BUTTON, x + 1, y + 1, 0x27, 0x15);
            if (p) { p->value = HS_PB_STAT + i; p->cx = i; p->cy = field<uint16_t>(e, 12); }
        }
    }

    // The cube's Transmute button: the rect INPUT_CubeLeftClick tests second (Inv.cpp's
    // CheckSomeCoords: x +0x90..+0xb8, y H-0xdf..H-0xb7 from the panel offset), the one
    // drawn under the cube's grid.
    if (open(HS_PANEL_CUBE)) {
        int top = hs_cp_panel_y + hs_cp_screen_h - 0xdf + 1;
        hs_panel_target* p = o.add(HS_PT_BUTTON, hs_cp_panel_x + 0x90 + 1, top, 0x27, 0x27);
        if (p) p->value = HS_PB_TRANSMUTE;
    }

    // A vendor's tabs (Armor, Weapons, Misc...): the strip along the top that
    // INPUT_InventoryLeftClick tests, 0x50 wide from gnPanelOffsetX, y from
    // H - 0x1df to H - 0x1c1; only tabs with goods (nHasItems) take a click.
    if (open(HS_PANEL_NPCSHOP)) {
        int top = hs_cp_panel_y + hs_cp_screen_h - 0x1df, bottom = hs_cp_panel_y + hs_cp_screen_h - 0x1c1;
        for (int t = 0; t < 4; t++) {
            if (!field<int32_t>(hs_cp_shop_tabs[t], 0x0E)) continue;
            hs_panel_target* p = o.add(HS_PT_TAB, hs_cp_panel_x + 0x50 * t, top, 0x50, bottom - top);
            if (p) { p->value = t; p->cx = t == hs_cp_shop_page; p->grid = HS_GRID_VENDOR; }
        }
    }

    // A vendor's buttons under its grid, as INPUT_InventoryLeftClick tests them: x from
    // NPCButtonArray[set * 4 + i], 0x2d wide, y H-0x6d..H-0x41; only active ones
    // (nSelectedState 1). Buy, sell and close (actions 2, 3, 9) are the pad's cross, square
    // and circle already; repair (4) and repair all (1) become focus targets.
    if (open(HS_PANEL_NPCSHOP) && hs_cp_shop_button_set < 4) {
        int top = hs_cp_panel_y + hs_cp_screen_h - 0x6d, bottom = hs_cp_panel_y + hs_cp_screen_h - 0x41;
        for (int b = 0; b < hs_cp_shop_button_count[0] && b < 4; b++) {
            int action = field<int32_t>(hs_cp_shop_buttons[b], 0x0A);
            if (field<int32_t>(hs_cp_shop_buttons[b], 0x00) != 1 || (action != 1 && action != 4)) continue;
            int x = hs_cp_panel_x + hs_cp_shop_button_x[hs_cp_shop_button_set * 4 + b] + 1;
            hs_panel_target* p = o.add(HS_PT_BUTTON, x, top + 1, 0x2c, bottom - top - 1);
            if (p) { p->value = HS_PB_SHOP + b; p->cx = b; p->cy = action; }  // value: identity for the focus
        }
    }

    // The waypoint list.
    if (open(HS_PANEL_WAYPOINT)) {
        for (int i = 0; i < 9 && i < hs_cp_wp_count; i++) {
            hs_panel_target* p = o.add(HS_PT_ROW, 17 + 1, 60 + 36 * i + 1, 280 - 2, 30 - 2);
            if (p) p->value = i;
        }
        int tabs = hs_cp_expansion() ? 5 : 4, tw = tabs == 5 ? 64 : 80;
        for (int t = 0; t < tabs; t++) {
            hs_panel_target* p = o.add(HS_PT_TAB, t * tw, 0, tw, 30);
            if (p) { p->value = t; p->cx = t == hs_cp_wp_act; }
        }
    }
    return o.n < max ? o.n : max;
}
