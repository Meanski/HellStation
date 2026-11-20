// The controller's context, bindings and actions (controller.h, docs/port/controller.md).
#include "Redivivus/port/input/controller.h"

#include <cstdio>
#include <cstring>

#include "Redivivus/port/input/game.h"

namespace hs::input {

const char* context_name(Context c) {
    switch (c) {
    case Context::None: return "none";
    case Context::FrontEnd: return "frontend";
    case Context::World: return "world";
    case Context::Panel: return "panel";
    case Context::NpcDialog: return "npcdialog";
    case Context::GameMenu: return "gamemenu";
    case Context::TextEntry: return "textentry";
    }
    return "?";
}

const char* action_name(Action a) {
    static const char* const kNames[kActCount] = {
        "none", "up", "down", "left", "right", "confirm", "back", "tabprev", "tabnext", "quickmove", "details",
        "closeall", "interact", "skill1", "skill2", "skill3", "skill4", "skill5", "skill6", "skill7", "skill8",
        "rightskill", "swapweapons", "belt1", "belt2", "belt3", "belt4", "belt5", "belt6", "belt7", "belt8",
        "togglerun", "showitems", "gamemenu", "panelwheel"};
    return a < kActCount ? kNames[a] : "?";
}

// ---- Bindings -------------------------------------------------------------------

Bindings::Group Bindings::group_of(Context c) {
    switch (c) {
    case Context::World: return kWorld;
    case Context::Panel: return kPanel;
    default: return kFrontEnd;  // front end, NPC dialogue, game menu: lists of choices
    }
}

void Bindings::bind(Group g, uint32_t button, Action a, bool layer2) {
    if (count_[g] < kMax) entries_[g][count_[g]++] = {button, layer2, a};
}

Bindings::Bindings() {
    // Front end and menus: move the focus, choose, go back.
    bind(kFrontEnd, kPadUp, kActUp);
    bind(kFrontEnd, kPadDown, kActDown);
    bind(kFrontEnd, kPadLeft, kActLeft);
    bind(kFrontEnd, kPadRight, kActRight);
    bind(kFrontEnd, kPadCross, kActConfirm);
    bind(kFrontEnd, kPadCircle, kActBack);
    bind(kFrontEnd, kPadStart, kActBack);

    // World: face buttons and R1 are skill slots, L1 held gives a second set.
    modifier_[kWorld] = kPadL1;
    bind(kWorld, kPadCross, kActInteract);
    const uint32_t slots[4] = {kPadSquare, kPadCircle, kPadTriangle, kPadR1};
    for (int i = 0; i < 4; i++) {
        bind(kWorld, slots[i], (Action)(kActSkill1 + i));
        bind(kWorld, slots[i], (Action)(kActSkill5 + i), true);
    }
    bind(kWorld, kPadR2, kActRightSkill);
    bind(kWorld, kPadL2, kActSwapWeapons);
    const uint32_t belt[4] = {kPadUp, kPadRight, kPadDown, kPadLeft};
    for (int i = 0; i < 4; i++) {
        bind(kWorld, belt[i], (Action)(kActBelt1 + i));
        bind(kWorld, belt[i], (Action)(kActBelt5 + i), true);
    }
    bind(kWorld, kPadL3, kActToggleRun);
    bind(kWorld, kPadR3, kActShowItems);
    bind(kWorld, kPadStart, kActGameMenu);
    bind(kWorld, kPadSelect, kActPanelWheel);

    // Panels: hop cells, act on them, switch tabs, close.
    bind(kPanel, kPadUp, kActUp);
    bind(kPanel, kPadDown, kActDown);
    bind(kPanel, kPadLeft, kActLeft);
    bind(kPanel, kPadRight, kActRight);
    bind(kPanel, kPadCross, kActConfirm);
    bind(kPanel, kPadCircle, kActBack);
    bind(kPanel, kPadSquare, kActQuickMove);
    bind(kPanel, kPadTriangle, kActDetails);
    bind(kPanel, kPadL1, kActTabPrev);
    bind(kPanel, kPadR1, kActTabNext);
    bind(kPanel, kPadStart, kActCloseAll);
}

uint64_t Bindings::actions(Group g, uint32_t buttons) const {
    bool layer2 = modifier_[g] && (buttons & modifier_[g]);
    uint64_t out = 0;
    for (unsigned i = 0; i < count_[g]; i++) {
        const Entry& e = entries_[g][i];
        if (e.layer2 == layer2 && (buttons & e.button)) out |= 1ull << e.action;
    }
    return out;
}

// ---- Controller -----------------------------------------------------------------

bool Controller::consume(const hs_event& ev) {
    if (ev.type == HS_EV_PAD) {
        set_scripted(ev);
        return true;
    }
    if (ev.type == HS_EV_DEBUG_CONTEXT) {
        hs_game_log_context(context_name(detect()));
        return true;
    }
    return false;
}

void Controller::set_scripted(const hs_event& ev) {
    scripted_.connected = true;
    scripted_.buttons = ev.pad_buttons;
    scripted_.lx = ev.pad_axes[0];
    scripted_.ly = ev.pad_axes[1];
    scripted_.rx = ev.pad_axes[2];
    scripted_.ry = ev.pad_axes[3];
    haveScripted_ = true;
}

Context Controller::detect() const {
    hs_game_view v;
    hs_game_read_view(&v);
    if (!v.in_game) return v.controls ? Context::FrontEnd : Context::None;
    auto open = [&](int p) { return p < 32 ? (v.panels >> p) & 1 : (v.panels_hi >> (p - 32)) & 1; };
    if (open(HS_PANEL_ESCMENU)) return Context::GameMenu;
    if (open(HS_PANEL_CHATINPUT)) return Context::TextEntry;
    static const int kPanels[] = {HS_PANEL_INVENTORY, HS_PANEL_CHARSTAT, HS_PANEL_QUICKSKILL, HS_PANEL_SKILL,
                                  HS_PANEL_NPCSHOP, HS_PANEL_QUEST, HS_PANEL_PARTY, HS_PANEL_WAYPOINT,
                                  HS_PANEL_PARTYMENU, HS_PANEL_STASH, HS_PANEL_CUBE, HS_PANEL_HELP, HS_PANEL_MERC};
    for (int p : kPanels) if (open(p)) return Context::Panel;
    if (open(HS_PANEL_NPCMENU)) return Context::NpcDialog;
    return Context::World;
}

void Controller::update(const PadState& hardware, int* x, int* y, int frameW, int frameH) {
    PadState pad = hardware;
    if (haveScripted_) {
        pad.connected = true;
        pad.buttons |= scripted_.buttons;
        if (scripted_.lx || scripted_.ly) { pad.lx = scripted_.lx; pad.ly = scripted_.ly; }
        if (scripted_.rx || scripted_.ry) { pad.rx = scripted_.rx; pad.ry = scripted_.ry; }
    }

    Context ctx = detect();
    if (ctx != context_) {
        hs_log("pad: context %s -> %s", context_name(context_), context_name(ctx));
        context_ = ctx;
    }

    // In lists and panels the left stick is a second D-pad (its dominant axis, past half way).
    uint32_t buttons = pad.connected ? pad.buttons : 0;
    Bindings::Group group = Bindings::group_of(ctx);
    if (pad.connected && group != Bindings::kWorld) {
        constexpr int kNav = 64;
        int ax = pad.lx < 0 ? -pad.lx : pad.lx, ay = pad.ly < 0 ? -pad.ly : pad.ly;
        if (ax >= kNav || ay >= kNav) buttons |= ax > ay ? (pad.lx < 0 ? kPadLeft : kPadRight)
                                                          : (pad.ly < 0 ? kPadUp : kPadDown);
    }
    // A button still held across a change of group (the press that opened a panel) is
    // not a new press in the new group: only buttons pressed since count.
    uint64_t held = bindings_.actions(group, buttons);
    uint32_t fresh = buttons & ~prevButtons_;
    bool regrouped = group != group_;
    actions_.pressed = regrouped ? bindings_.actions(group, fresh) & held : held & ~actions_.held;
    actions_.released = actions_.held & ~held;
    actions_.held = held;
    group_ = group;
    prevButtons_ = buttons;
    if (actions_.pressed) {
        char list[256] = "";
        size_t used = 0;
        for (int a = 1; a < kActCount; a++) {
            if (!actions_.hit((Action)a)) continue;
            int w = std::snprintf(list + used, sizeof list - used, " %s", action_name((Action)a));
            if (w > 0 && used + (size_t)w < sizeof list) used += (size_t)w;
        }
        hs_log("pad: %s:%s", context_name(ctx), list);
    }

    // No context handles its actions yet: the virtual mouse drives every screen.
    mouse_.update(pad, x, y, frameW, frameH);
}

bool Controller::next(hs_event* ev) { return mouse_.next(ev); }

}  // namespace hs::input
