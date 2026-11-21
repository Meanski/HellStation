// The controller's view of the game (Redivivus/port/input/game.h).
//
// Read, never written, from the game's own globals (addresses are of the 1.14d
// Windows build, from the generated .map files):
//   D2Win  pFormsList / pFormImage   the front end's control list and the modal list that
//                                    replaces it; INPUT_FormMouseHandler (004fa860) walks
//                                    pFormImage ?: pFormsList and hit-tests each control's
//                                    rect x in [dwPosX, dwPosX + dwSizeX), y in
//                                    [dwPosY - dwSizeY, dwPosY): dwPosY is the bottom edge.
//                                    dwState bit 0 is visible (D2WINMAIN_SetControlVisible
//                                    004f96f0), bit 2 active (D2WINMAIN_SetControlActive 004f9740).
//   D2Win  D2WinButton               a control of type 6 (D2WinButton.h): nHotkeyVK at 0x50 (a key
//                                    with that wParam clicks it, D2WINBUTTON_HandleHotkey 005011f0),
//                                    wszLabel[256] at 0x64.
//   D2Launch character select       each slot is a name box (gaCharSelScreenSlotControls[i]) and a
//                                    class-icon box, both with CHARSEL_HandleCharListClick (0043a9d0)
//                                    as callback; slot i shows character g_nCharSelNavigationIndex + i
//                                    of TotalCurrentChars. The scroll strip beside them calls
//                                    MAINMENU_CharSelScrollbarCallback (00439df0). The statics are
//                                    globalized in cmake/port.cmake.
//   D2Client GFX_bShowUIFlag         one BOOL per panel (D2UIFlagStrc, globals.h); read by DRAW_UI
//                                    (00456ee0) to decide what to draw.
//   D2Client GetPlayerUnit_UI        00463dd0: the client's player unit, null outside a game.
// Not a hook: nothing here changes what the game does.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "Redivivus/port/platform.h"
#include "Redivivus/port/input/game.h"

#if defined(HS_FAKE_I386)
#  define HS_CC
#else
#  define HS_CC __attribute__((__stdcall__))
#endif

extern "C" {
HS_CC void* hs_cg_player(void) __asm__("_ZN8D2Client4UNIT6Player16GetPlayerUnit_UIEv");
extern void* hs_cg_forms __asm__("_ZN5D2Win3Src9D2WinMain10pFormsListE");
extern void* hs_cg_modal __asm__("_ZN5D2Win3Src9D2WinMain10pFormImageE");
extern int32_t hs_cg_ui_flags[HS_PANEL_COUNT] __asm__("_ZN8D2Client2UI4Draw15GFX_bShowUIFlagE");
void hs_debug_where(void);  // overrides/debug_where.cpp
HS_CC uint32_t hs_cg_border(void) __asm__("_ZN8D2Client2UI4Path20DRAW_GetTypeOfBorderEv");
HS_CC int hs_cg_charlist_click(void*) __asm__("_ZN8D2Launch7CharSel27CHARSEL_HandleCharListClickEP12D2ControlMsg");
HS_CC int hs_cg_charsel_scroll(void*) __asm__("_ZN8D2Launch7CharSel33MAINMENU_CharSelScrollbarCallbackEP13D2ControlStrc");
extern void* hs_cg_charsel_slots[8] __asm__("hs_D2Launch_gaCharSelScreenSlotControls");
extern int32_t hs_cg_charsel_first __asm__("hs_D2Launch_g_nCharSelNavigationIndex");
extern int32_t hs_cg_charsel_slot_count __asm__("hs_D2Launch_gnCharSelScreenSlotCount");
extern int32_t hs_cg_charsel_total __asm__("_ZN8D2Launch7CharSel17TotalCurrentCharsE");
extern int32_t hs_cg_charsel_selected __asm__("_ZN8D2Launch7CharSel18nSelectedCharIndexE");
}

namespace {
// D2ControlStrc (Source/D2Client/D2ControlStrc.h, packed; every field used here is
// at a multiple of 4 from a 4-aligned allocation, so word loads are safe).
constexpr size_t kType = 0x00, kState = 0x08, kPush = 0x34, kPosX = 0x0C, kPosY = 0x10, kSizeX = 0x14, kSizeY = 0x18,
                 kNext = 0x3C;
constexpr size_t kButtonHotkey = 0x50, kButtonLabel = 0x64;
constexpr int kFormButton = 6;
template <typename T> T field(const void* base, size_t off) {
    T v;
    std::memcpy(&v, (const char*)base + off, sizeof v);
    return v;
}

const void* active_list() { return hs_cg_modal ? hs_cg_modal : hs_cg_forms; }
}  // namespace

extern "C" void hs_game_read_view(hs_game_view* out) {
    std::memset(out, 0, sizeof *out);
    out->in_game = hs_cg_player() != nullptr;
    out->modal = hs_cg_modal != nullptr;
    int n = 0;
    for (const void* c = active_list(); c && n < 1000; c = field<const void*>(c, kNext)) n++;
    out->controls = n;
    if (out->in_game) {
        out->npc_talk = hs_cg_border() == 3;
        for (int i = 0; i < HS_PANEL_COUNT; i++) {
            if (!hs_cg_ui_flags[i]) continue;
            if (i < 32) out->panels |= 1u << i;
            else out->panels_hi |= 1u << (i - 32);
        }
    }
}

extern "C" const char* hs_game_panel_name(int panel) {
    switch (panel) {
    case HS_PANEL_GAME: return "game";
    case HS_PANEL_INVENTORY: return "inventory";
    case HS_PANEL_CHARSTAT: return "charstat";
    case HS_PANEL_QUICKSKILL: return "quickskill";
    case HS_PANEL_SKILL: return "skilltree";
    case HS_PANEL_CHATINPUT: return "chatinput";
    case 6: return "equipment";
    case HS_PANEL_NEWSKILL: return "newskill";
    case HS_PANEL_NPCMENU: return "npcmenu";
    case HS_PANEL_ESCMENU: return "escmenu";
    case HS_PANEL_AUTOMAP: return "automap";
    case HS_PANEL_CONFIGCONTROLS: return "configcontrols";
    case HS_PANEL_NPCSHOP: return "npcshop";
    case HS_PANEL_ALTSHOWITEMS: return "altshowitems";
    case HS_PANEL_CASH: return "cash";
    case HS_PANEL_QUEST: return "quest";
    case HS_PANEL_PARTY: return "party";
    case 17: return "questlogbutton";
    case 18: return "statusarea";
    case 19: return "partyicons";
    case HS_PANEL_WAYPOINT: return "waypoint";
    case HS_PANEL_MINIPANEL: return "minipanel";
    case HS_PANEL_PARTYMENU: return "partymenu";
    case HS_PANEL_TRADEPROMPT: return "tradeprompt";
    case HS_PANEL_MESSAGELOG: return "messagelog";
    case HS_PANEL_STASH: return "stash";
    case HS_PANEL_CUBE: return "cube";
    case 27: return "steegstone";
    case 28: return "guildvault";
    case HS_PANEL_FULLBELT: return "fullbelt";
    case HS_PANEL_HELP: return "help";
    case 34: return "helpredbutton";
    case 35: return "hireicons";
    case HS_PANEL_MERC: return "merc";
    default: return nullptr;
    }
}

extern "C" const char* hs_game_control_type_name(int type) {
    static const char* const kNames[] = {"?", "editbox", "image", "animimage", "textbox", "scrollbar", "button",
                                         "list", "timer", "smack", "progressbar", "popup", "accountlist", "imageex"};
    return type >= 0 && type < (int)(sizeof kNames / sizeof *kNames) ? kNames[type] : "?";
}

extern "C" int hs_game_read_controls(hs_game_control* out, int max) {
    int n = 0;
    for (const void* c = active_list(); c && n < 1000; c = field<const void*>(c, kNext), n++) {
        if (n >= max) continue;
        hs_game_control& o = out[n];
        int32_t state = field<int32_t>(c, kState), posY = field<int32_t>(c, kPosY);
        o.type = field<int32_t>(c, kType);
        o.w = field<int32_t>(c, kSizeX);
        o.h = field<int32_t>(c, kSizeY);
        o.x = field<int32_t>(c, kPosX);
        o.y = posY - o.h;
        o.visible = (state & 1) != 0;
        o.active = (state & 4) != 0;
        const void* callback = field<const void*>(c, kPush);
        o.pressable = callback != nullptr;
        o.slot = -1;
        if (callback == (const void*)&hs_cg_charsel_scroll) o.pressable = 0;
        if (callback == (const void*)&hs_cg_charlist_click) {
            o.pressable = 0;  // a class icon or an empty slot, unless it's a filled name box
            for (int i = 0; i < 8 && i < hs_cg_charsel_slot_count; i++) {
                if (hs_cg_charsel_slots[i] == c && hs_cg_charsel_first + i < hs_cg_charsel_total) {
                    o.slot = i;
                    o.pressable = 1;
                }
            }
        }
        o.id = c;
        o.hotkey = 0;
        o.label[0] = 0;
        if (o.type == kFormButton) {
            o.hotkey = field<int32_t>(c, kButtonHotkey);
            size_t i = 0;
            for (; i + 1 < sizeof o.label; i++) {
                uint16_t ch = field<uint16_t>(c, kButtonLabel + 2 * i);
                if (!ch) break;
                o.label[i] = ch < 0x100 ? (char)ch : '?';
            }
            o.label[i] = 0;
        }
    }
    return n;
}

extern "C" void hs_game_charsel(int* first, int* total, int* slots, int* selected) {
    *first = hs_cg_charsel_first;
    *total = hs_cg_charsel_total;
    *slots = hs_cg_charsel_slot_count;
    *selected = hs_cg_charsel_selected;
}

extern "C" void hs_game_log_context(const char* context_name) {
    hs_game_view v;
    hs_game_read_view(&v);
    char panels[256] = "";
    size_t used = 0;
    for (int i = 0; i < HS_PANEL_COUNT; i++) {
        bool open = i < 32 ? (v.panels >> i) & 1 : (v.panels_hi >> (i - 32)) & 1;
        if (!open || i == HS_PANEL_GAME) continue;
        const char* name = hs_game_panel_name(i);
        int w = name ? std::snprintf(panels + used, sizeof panels - used, " %s", name)
                     : std::snprintf(panels + used, sizeof panels - used, " #%d", i);
        if (w > 0 && used + (size_t)w < sizeof panels) used += (size_t)w;
    }
    hs_log("context: %s (in game %d, %d controls%s, panels:%s)", context_name, v.in_game, v.controls,
           v.modal ? " modal" : "", used ? panels : " none");
    hs_game_control controls[64];
    int n = hs_game_read_controls(controls, 64);
    for (int i = 0; i < n && i < 64; i++) {
        const hs_game_control& c = controls[i];
        hs_log("context: control %d %s at %d,%d size %dx%d%s%s%s slot %d hotkey 0x%x \"%s\"", i,
               hs_game_control_type_name(c.type), c.x, c.y, c.w, c.h, c.visible ? " visible" : "",
               c.active ? " active" : "", c.pressable ? " pressable" : "", c.slot, c.hotkey, c.label);
    }
    bool charsel = false;
    for (int i = 0; i < n && i < 64; i++) charsel = charsel || controls[i].slot >= 0;
    if (charsel) {
        hs_log("context: character select: %d characters, first shown %d, selected %d", (int)hs_cg_charsel_total,
               (int)hs_cg_charsel_first, (int)hs_cg_charsel_selected);
    }
    if (v.in_game) hs_debug_where();
}
