// The controller's context, bindings and actions (controller.h, docs/port/controller.md).
#include "Redivivus/port/input/controller.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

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
        "skill9", "skill10", "swapweapons", "assign", "belt1", "belt2", "belt3", "belt4", "feed1", "feed2",
        "feed3", "feed4", "togglerun", "mapitems", "gamemenu", "panels", "drop"};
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

    // World: cross interacts, the other face buttons and R1/R2 are skill slots 1-5,
    // L1 held gives slots 6-10; the D-pad is the belt's columns (left to right), with
    // L1 a potion for the mercenary.
    modifier_[kWorld] = kPadL1;
    for (bool l2 : {false, true}) {
        bind(kWorld, kPadCross, kActInteract, l2);
        for (int i = 0; i < 5; i++) bind(kWorld, kSlotButtons[i], (Action)((l2 ? kActSkill6 : kActSkill1) + i), l2);
        const uint32_t belt[4] = {kPadLeft, kPadUp, kPadRight, kPadDown};
        for (int i = 0; i < 4; i++) bind(kWorld, belt[i], (Action)((l2 ? kActFeed1 : kActBelt1) + i), l2);
        bind(kWorld, kPadL2, l2 ? kActAssign : kActSwapWeapons, l2);
        bind(kWorld, kPadL3, kActToggleRun, l2);
        bind(kWorld, kPadR3, kActMapItems, l2);
        bind(kWorld, kPadStart, kActGameMenu, l2);
        bind(kWorld, kPadSelect, kActPanels, l2);
    }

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
    bind(kPanel, kPadR3, kActDrop);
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
    // Mouse or keyboard input hands the game back to them until the pad moves again.
    if ((ev.type == HS_EV_MOUSE_MOVE || ev.type == HS_EV_MOUSE_BUTTON || ev.type == HS_EV_KEY) && padActive_) {
        padActive_ = false;
        hs_log("pad: mouse/keyboard in use");
    }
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
    if (open(HS_PANEL_NPCMENU) || v.npc_talk) return Context::NpcDialog;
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
        uint32_t dir = ax >= kNav || ay >= kNav ? (ax > ay ? (pad.lx < 0 ? kPadLeft : kPadRight)
                                                             : (pad.ly < 0 ? kPadUp : kPadDown)) : 0u;
        stickNav_ = dir && !(buttons & dir);  // the stick alone: panels hop cell by cell
        buttons |= dir;
    } else {
        stickNav_ = false;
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

    overlay_ = hs_overlay{};
    if (ctx != Context::FrontEnd) {
        focus_ = nullptr;
        cursorFree_ = false;
        if (mouse_.text_mode() && ctx != Context::None) mouse_.set_text_mode(false);
    }
    frameW_ = frameW;
    frameH_ = frameH;
    frame_++;
    if (ctx != Context::World) {
        if (walking_ || leftHeld_ || rightHeld_ || altDown_) world_release();
        hs_game_set_pad_select(0, -1, -1);
        hs_game_hide_world_cursor(0);
    }
    if (ctx != Context::Panel) { pfKind_ = 0; panelFree_ = false; movedFrom_ = -1; }
    // Start+Select hands the game to the virtual mouse (and back), for anything the
    // scheme doesn't cover yet.
    constexpr uint32_t kBoth = kPadStart | kPadSelect;
    if (ctx != Context::FrontEnd && ctx != Context::None && (buttons & kBoth) == kBoth &&
        ((buttons & ~prevRaw_) & kBoth)) {
        freeMouse_ = !freeMouse_;
        hs_log("pad: %s", freeMouse_ ? "virtual mouse" : "controller scheme");
        world_release();
        actions_.pressed = 0;
    }
    if (pad.connected && !padActive_ &&
        (buttons || pad.lx > 40 || pad.lx < -40 || pad.ly > 40 || pad.ly < -40 || pad.rx > 40 || pad.rx < -40 ||
         pad.ry > 40 || pad.ry < -40)) {
        padActive_ = true;
        hs_log("pad: pad in use");
    }
    prevRaw_ = buttons;
    bool glyphs = ctx != Context::FrontEnd && !freeMouse_ && pad.connected && padActive_;
    hs_game_pad_glyphs(glyphs);
    if (glyphs) {
        overlay_.hotkey_glyphs = 1;
        for (int i = 0; i < HS_PAD_SLOTS; i++) overlay_.slot_buttons[i] = kSlotButtons[i % 5] | (i >= 5 ? (uint32_t)kPadL1 : 0u);
    }
    if (ctx == Context::FrontEnd) {
        front_end(pad, x, y, frameW, frameH);
    } else if (!padActive_ && pad.connected && ctx != Context::None) {
        // The mouse and keyboard have it: the game's own hover and cursor.
        if (walking_ || leftHeld_ || rightHeld_ || altDown_) world_release();
        hs_game_set_pad_select(0, -1, -1);
        hs_game_hide_world_cursor(0);
    } else if (freeMouse_ || !pad.connected) {
        hs_game_set_pad_select(0, -1, -1);
        hs_game_hide_world_cursor(0);
        mouse_.update(pad, x, y, frameW, frameH);
    } else if (ctx == Context::World) {
        world(pad, x, y);
    } else if (ctx == Context::Panel) {
        panels(pad, x, y);
    } else if (ctx == Context::GameMenu || ctx == Context::NpcDialog) {
        lists(ctx);
    } else {
        // The chat line and loading screens: the virtual mouse (it types too).
        mouse_.update(pad, x, y, frameW, frameH);
    }
    hs_game_set_overlay(&overlay_);
}

// ---- Front end ----------------------------------------------------------------------

void Controller::push(const hs_event& e) {
    if (tail_ - head_ >= kQueue) return;
    queue_[tail_++ % kQueue] = e;
}

void Controller::key(int vk) {
    hs_event e{};
    e.type = HS_EV_KEY;
    e.vk = vk;
    e.scancode = set1_from_vk(vk);
    e.down = 1;
    push(e);
    e.down = 0;
    push(e);
}

void log_focus(const hs_game_control& c) {
    hs_log("pad: focus %s \"%s\" at %d,%d size %dx%d", hs_game_control_type_name(c.type), c.label, c.x, c.y, c.w, c.h);
}

void Controller::move_to(int x, int y, int* cx, int* cy) {
    *cx = x;
    *cy = y;
    hs_event e{};
    e.type = HS_EV_MOUSE_MOVE;
    e.x = x;
    e.y = y;
    push(e);
}

void Controller::click(int x, int y) {
    hs_event e{};
    e.type = HS_EV_MOUSE_BUTTON;
    e.x = x;
    e.y = y;
    e.button = HS_BUTTON_LEFT;
    e.down = 1;
    push(e);
    e.down = 0;
    push(e);
}

namespace {
constexpr int kFormEditBox = 1;
constexpr int kVkReturn = 0x0D, kVkEscape = 0x1B, kVkLeft = 0x25, kVkUp = 0x26, kVkRight = 0x27, kVkDown = 0x28;
constexpr int kFormButton = 6, kFormImage = 2, kFormAnimImage = 3, kFormTextBox = 4;
// What the prompt bar must not cover: visible buttons and edit boxes (active or
// greyed out) and anything the focus can reach, but not a full-screen backdrop.
// Buttons count even when hidden: character create's OK is drawn greyed out with its
// visible bit clear until the name is long enough. Small text boxes are labels
// ("Character Name"); big ones are panels the hints may sit on.
bool avoid_it(const hs_game_control& c, int frameW, int frameH) {
    if (c.w <= 0 || c.h <= 0 || (c.w >= frameW && c.h >= frameH)) return false;
    if (c.type == kFormButton || c.type == kFormEditBox) return c.x < frameW && c.y < frameH;
    if (!c.visible) return false;
    return (c.type == kFormTextBox && c.h <= 24) || (c.active && c.pressable);
}
int cx_of(const hs_game_control& c) { return c.x + c.w / 2; }
int cy_of(const hs_game_control& c) { return c.y + c.h / 2; }
}  // namespace

// D2Win builds every front-end screen from one list of controls, so one rule
// serves them all: the focus is a control that is visible, active and has its own
// press callback; the D-pad moves it to the nearest such control in that
// direction (or, with none there, sends the arrow key, which character select
// uses to scroll); on character select the selection follows the focus and
// cross plays (Enter); elsewhere cross clicks it; circle is Esc, which the game sends to the
// screen's back button. Edit boxes take the focus too (they have no callback).
// The cursor sits on the focus. Text entry (an edit box
// confirmed, or L3+R3) hands the D-pad to the virtual mouse until cross.
void Controller::front_end(const PadState& pad, int* x, int* y, int frameW, int frameH) {
    frameW_ = frameW;
    frameH_ = frameH;
    // The virtual mouse keeps the right stick (a free cursor) and L3+R3; in text
    // entry it also takes the D-pad, Start and the left stick, as before.
    PadState rest = pad;
    if (mouse_.text_mode()) {
        rest.buttons &= ~(uint32_t)kPadCross;
    } else {
        rest.buttons &= kPadL3 | kPadR3;
        rest.lx = rest.ly = 0;
    }
    if (mouse_.text_mode() && actions_.hit(kActConfirm)) {
        mouse_.set_text_mode(false);
        actions_.pressed &= ~(1ull << kActConfirm);
    }
    constexpr int kStickFree = 24;
    if (rest.rx > kStickFree || rest.rx < -kStickFree || rest.ry > kStickFree || rest.ry < -kStickFree) {
        if (!cursorFree_ && focus_) hs_log("pad: cursor free");
        cursorFree_ = true;
    }
    mouse_.update(rest, x, y, frameW, frameH);

    static hs_game_control controls[64];
    int n = mouse_.text_mode() ? 0 : hs_game_read_controls(controls, 64);
    if (n > 64) n = 64;
    int focus = -1, best = -1;
    for (int i = 0; i < n; i++) {
        hs_game_control& c = controls[i];
        bool usable = c.visible && c.active && (c.pressable || c.type == kFormEditBox) && c.w > 0 && c.h > 0 && !(c.w >= frameW && c.h >= frameH);
        usable_[i] = usable;
        if (!usable) continue;
        if (c.id == focus_) focus = i;
        // Default focus: the topmost, then leftmost (SINGLE PLAYER, the first character).
        if (best < 0 || c.y < controls[best].y || (c.y == controls[best].y && c.x < controls[best].x)) best = i;
    }
    // Focusing a control: the cursor goes there, and on character select the
    // selection follows the focus (a click on the slot selects it).
    // The focus wears a frame drawn by the overlay; the cursor stays hidden (D2Win shows
    // it at every mouse move, so it only moves for clicks) until the right stick takes it.
    auto focus_on = [&](const hs_game_control& c) {
        focus_ = c.id;
        cursorFree_ = false;
        log_focus(c);
        // Not when it's selected already: a second click within 500 ms would play it.
        if (c.slot >= 0) {
            int first = 0, total = 0, slots = 0, selected = -1;
            hs_game_charsel(&first, &total, &slots, &selected);
            if (first + c.slot != selected) {
                move_to(cx_of(c), cy_of(c), x, y);
                click(cx_of(c), cy_of(c));
            }
        }
    };
    // Text entry keeps the frame on the edit box it started from.
    if (mouse_.text_mode()) {
        static hs_game_control all[64];
        int m = hs_game_read_controls(all, 64);
        if (m > 64) m = 64;
        for (int i = 0; i < m; i++) {
            const hs_game_control& c = all[i];
            if (avoid_it(c, frameW, frameH) && overlay_.avoid < HS_OVERLAY_AVOID)
                overlay_.avoid_rect[overlay_.avoid++] = {c.x, c.y, c.w, c.h};
            if (c.id != focus_) continue;
            overlay_.focus = 1;
            overlay_.fx = c.x; overlay_.fy = c.y; overlay_.fw = c.w; overlay_.fh = c.h;
            overlay_.focus_caption = c.type == kFormEditBox;
        }
        overlay_.hide_cursor = !cursorFree_;
        prompt(kPadUp | kPadDown, "Letter", true);
        prompt(kPadRight, "Next", true);
        prompt(kPadLeft, "Delete", true);
        prompt(kPadCross, "Done", true);
        return;
    }
    if (focus < 0 && best >= 0) {
        focus = best;
        focus_on(controls[best]);
    }
    if (focus < 0) return;
    const hs_game_control& f = controls[focus];
    front_end_prompts(controls, n, &f);

    // Directions repeat while held: after 12 frames, every 4.
    Action dir = kActNone;
    for (Action a : {kActUp, kActDown, kActLeft, kActRight}) {
        if (actions_.hit(a)) { dir = a; repeatDir_ = a; repeatFrames_ = 0; }
    }
    if (dir == kActNone && repeatDir_ != kActNone) {
        if (!actions_.down(repeatDir_)) repeatDir_ = kActNone;
        else if (++repeatFrames_ >= 12 && (repeatFrames_ - 12) % 4 == 0) dir = repeatDir_;
    }
    if (dir != kActNone && f.slot >= 0 && (dir == kActUp || dir == kActDown)) {
        // Past the visible rows of character select, the game's arrow keys scroll the list.
        int first = 0, total = 0, slots = 0, selected = -1;
        hs_game_charsel(&first, &total, &slots, &selected);
        bool scroll = dir == kActDown ? f.slot + 2 >= slots && first + f.slot + 2 < total : f.slot < 2 && first > 0;
        if (scroll) {
            key(dir == kActDown ? kVkDown : kVkUp);
            return;
        }
    }
    if (dir != kActNone) {
        int dx = dir == kActLeft ? -1 : dir == kActRight ? 1 : 0, dy = dir == kActUp ? -1 : dir == kActDown ? 1 : 0;
        int pick = -1;
        long pickScore = 0;
        for (int i = 0; i < n; i++) {
            if (i == focus || !usable_[i]) continue;
            long vx = cx_of(controls[i]) - cx_of(f), vy = cy_of(controls[i]) - cy_of(f);
            long along = vx * dx + vy * dy, across = vx * dy - vy * dx;
            if (across < 0) across = -across;
            if (along <= 0 || across > 3 * along) continue;  // behind, or too far to the side
            long score = along + 2 * across;
            if (pick < 0 || score < pickScore) { pick = i; pickScore = score; }
        }
        if (pick >= 0) {
            focus_on(controls[pick]);
            front_end_prompts(controls, n, &controls[pick]);
        } else {
            key(dir == kActLeft ? kVkLeft : dir == kActRight ? kVkRight : dir == kActUp ? kVkUp : kVkDown);
        }
        return;
    }

    if (actions_.hit(kActConfirm)) {
        const hs_game_control& c = controls[focus];
        if (c.slot >= 0) {
            key(kVkReturn);  // a character slot (already selected by focusing it): play it, as OK does
        } else {
            move_to(cx_of(c), cy_of(c), x, y);
            click(cx_of(c), cy_of(c));
            if (c.type == kFormEditBox) mouse_.set_text_mode(true);
        }
    } else if (actions_.hit(kActBack)) {
        key(kVkEscape);
    }
}

void Controller::prompt(uint32_t buttons, const char* label, bool beside) {
    int& count = beside ? overlay_.focus_prompts : overlay_.prompts;
    if (count >= HS_OVERLAY_PROMPTS) return;
    hs_overlay_prompt& p = (beside ? overlay_.focus_prompt : overlay_.prompt)[count++];
    p.buttons = buttons;
    std::snprintf(p.label, sizeof p.label, "%s", label);
}

// What the buttons do on this screen, for the focused control.
void Controller::front_end_prompts(const hs_game_control* controls, int n, const hs_game_control* f) {
    overlay_ = hs_overlay{};
    overlay_.hide_cursor = !cursorFree_;
    if (!cursorFree_) {
        overlay_.focus = 1;
        overlay_.fx = f->x; overlay_.fy = f->y; overlay_.fw = f->w; overlay_.fh = f->h;
        // Images that take clicks are figures standing in the scene (character create's
        // classes): lighting their rect would light a box of background around them.
        overlay_.focus_ground = f->type == kFormImage || f->type == kFormAnimImage;
        overlay_.focus_caption = f->type == kFormEditBox;  // "Character Name" is painted above it
        // A character slot is its name box and the class-icon box just right of it.
        for (int i = 0; f->slot >= 0 && i < n; i++) {
            const hs_game_control& c = controls[i];
            int dy = c.y - f->y;
            if (c.visible && c.x == f->x + f->w && dy >= -2 && dy <= 2 && c.h >= f->h - 2 && c.h <= f->h + 2) {
                overlay_.fw = c.x + c.w - f->x;
                break;
            }
        }
    }
    const hs_game_control* escape = nullptr;
    for (int i = 0; i < n; i++) {
        // The bar keeps clear of the screen's buttons and boxes, greyed-out ones too.
        const hs_game_control& c = controls[i];
        if ((usable_[i] || avoid_it(c, 1 << 20, 1 << 20)) && overlay_.avoid < HS_OVERLAY_AVOID)
            overlay_.avoid_rect[overlay_.avoid++] = {c.x, c.y, c.w, c.h};
        // Esc goes to the screen's back button; a button with Esc as its hotkey names it.
        if (controls[i].hotkey == kVkEscape && controls[i].visible && !escape) escape = &controls[i];
    }
    // What cross does goes beside the focus; the D-pad needs no prompt.
    prompt(kPadCross, f->slot >= 0 ? "Play" : f->type == kFormEditBox ? "Type" : "Select", true);
    if (escape) {
        // Beside the screen's own back button when it's on screen with a label (the
        // button names the action; the ○ goes next to it); else "○ Back" near the bottom.
        if (escape->label[0] && escape->x >= 0 && escape->y >= 0 && escape->x + escape->w <= frameW_ &&
            escape->y + escape->h <= frameH_) {
            overlay_.back = 1;
            overlay_.bx = escape->x; overlay_.by = escape->y; overlay_.bw = escape->w; overlay_.bh = escape->h;
            prompt(kPadCircle, "");
        } else {
            prompt(kPadCircle, "Back");
        }
    }
}

bool Controller::next(hs_event* ev) {
    if (head_ != tail_) {
        *ev = queue_[head_++ % kQueue];
        return true;
    }
    return mouse_.next(ev);
}

}  // namespace hs::input
