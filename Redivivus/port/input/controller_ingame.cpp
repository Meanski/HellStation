// The controller in game (docs/port/controller.md, "In-game design"): the world, the
// panels and the game's lists. Everything is done the way a mouse and keyboard do it,
// through the game's own handlers: the cursor goes where the pad points, the buttons
// press, the game's keys are sent. The game side (overrides/controller_world.cpp,
// controller_panels.cpp) supplies what is where, and makes the pad's pick the game's
// hover unit so names, health bars and clicks behave exactly as with a mouse.
#include "Redivivus/port/input/controller.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "Redivivus/port/input/game.h"

namespace hs::input {
namespace {

constexpr int kVkTab = 0x09, kVkReturn = 0x0D, kVkShift = 0x10, kVkAlt = 0x12, kVkEscape = 0x1B;
constexpr int kItemCube = 549;  // items.txt row of the Horadric Cube ("box")
constexpr int kVkLeft = 0x25, kVkUp = 0x26, kVkRight = 0x27, kVkDown = 0x28;
enum StepKind { kStepClick = 1, kStepRightClick, kStepKey, kStepMove };

// How strongly each kind of target is wanted, as a factor on its distance: monsters
// first, then what's to be used.
float kind_weight(int kind) {
    switch (kind) {
    case HS_WK_HOSTILE: return 1.0f;
    case HS_WK_ITEM: return 1.2f;
    case HS_WK_NPC: return 1.15f;
    case HS_WK_OBJECT: return 1.35f;
    case HS_WK_WARP: return 1.5f;
    default: return 3.f;
    }
}

// The glow's radii by kind (an isometric ellipse, 2:1 or flatter).
void glow_size(int kind, int* rx, int* ry) {
    switch (kind) {
    case HS_WK_HOSTILE: *rx = 24; *ry = 10; break;
    case HS_WK_ITEM: *rx = 16; *ry = 7; break;
    case HS_WK_WARP: *rx = 30; *ry = 13; break;
    default: *rx = 22; *ry = 9; break;
    }
}

bool panel_open(const hs_game_view& v, int p) {
    return p < 32 ? (v.panels >> p) & 1 : (v.panels_hi >> (p - 32)) & 1;
}

}  // namespace

// ---- Helpers ------------------------------------------------------------------------

void Controller::key_down(int vk, bool down) {
    hs_event e{};
    e.type = HS_EV_KEY;
    e.vk = vk;
    e.scancode = set1_from_vk(vk);
    e.down = down;
    push(e);
}

void Controller::button(int which, bool down, int x, int y) {
    hs_event e{};
    e.type = HS_EV_MOUSE_BUTTON;
    e.x = x;
    e.y = y;
    e.button = which;
    e.down = down;
    push(e);
}

void Controller::mark(uint32_t buttons, int x, int y, const char* label, int align, bool dim) {
    if (overlay_.marks >= HS_OVERLAY_MARKS) return;
    auto& m = overlay_.mark[overlay_.marks++];
    m.buttons = buttons;
    m.x = x;
    m.y = y;
    m.small = 1;
    m.dim = dim;
    m.center = align == 1;
    std::snprintf(m.label, sizeof m.label, "%s", label ? label : "");
    if (align == 2 && label && label[0]) m.center = 2;  // right-aligned: the overlay measures it
}

void Controller::later(int frames, int kind, int x, int y, int vk) {
    if (stepCount_ >= kSteps) return;
    steps_[stepCount_++] = {frames, kind, x, y, vk};
}

void Controller::run_steps(int* x, int* y) {
    unsigned keep = 0;
    for (unsigned i = 0; i < stepCount_; i++) {
        Step s = steps_[i];
        if (s.frames-- > 0) { steps_[keep++] = s; continue; }
        switch (s.kind) {
        case kStepClick:
        case kStepRightClick:
            move_to(s.x, s.y, x, y);
            button(s.kind == kStepClick ? HS_BUTTON_LEFT : HS_BUTTON_RIGHT, true, s.x, s.y);
            button(s.kind == kStepClick ? HS_BUTTON_LEFT : HS_BUTTON_RIGHT, false, s.x, s.y);
            break;
        case kStepKey: key(s.vk); break;
        case kStepMove: move_to(s.x, s.y, x, y); break;
        }
    }
    stepCount_ = keep;
}

void Controller::world_release() {
    if (walking_ || leftHeld_) button(HS_BUTTON_LEFT, false, targetX_, targetY_);
    if (rightHeld_) button(HS_BUTTON_RIGHT, false, targetX_, targetY_);
    if (altDown_) key_down(kVkAlt, false);
    walking_ = leftHeld_ = rightHeld_ = altDown_ = false;
    holdAction_ = kActNone;
    pendingSlot_ = -1;
    pendingInteract_ = false;
}

// ---- The world ----------------------------------------------------------------------

void Controller::world(const PadState& pad, int* x, int* y) {
    static hs_world_unit units[96];
    hs_world_view v;
    int n = hs_game_world(&v, units, 96);
    overlay_.small = 1;
    overlay_.hotkey_glyphs = 1;
    for (int i = 0; i < HS_PAD_SLOTS; i++) overlay_.slot_buttons[i] = kSlotButtons[i % 5] | (i >= 5 ? (uint32_t)kPadL1 : 0u);
    if (!v.ok) {
        world_release();
        return;
    }
    hs_game_hide_world_cursor(1);
    run_steps(x, y);
    const int W = v.screen_w > 0 ? v.screen_w : frameW_, H = v.screen_h > 0 ? v.screen_h : frameH_;
    const int playH = H - 50;  // above the control panel

    // The sticks: radial dead zone.
    float lx = pad.lx / 127.f, ly = pad.ly / 127.f, lmag = std::sqrt(lx * lx + ly * ly);
    float rx = pad.rx / 127.f, ry = pad.ry / 127.f, rmag = std::sqrt(rx * rx + ry * ry);
    bool moving = lmag > 0.3f && !v.dead;
    bool aiming = rmag > 0.3f;
    if (moving) { faceX_ = lx / lmag; faceY_ = ly / lmag; }
    if (lmag > 1.f) { lx /= lmag; ly /= lmag; lmag = 1.f; }
    if (rmag > 1.f) { rx /= rmag; ry /= rmag; rmag = 1.f; }
    int aimX = v.px + (int)(rx * 260.f), aimY = v.py + (int)(ry * 190.f);

    // Soft targeting: the best unit in a cone along the stick (or the facing), or near
    // the right stick's point; sticky, so it doesn't flicker between two.
    bool r3 = (pad.buttons & kPadR3) != 0;
    // A fight: a monster in reach along the facing. Then only monsters are targets: a
    // waypoint, chest or NPC beside the player never takes cross from the fight.
    bool fight = false;
    for (int i = 0; i < n && !fight && !aiming && !altDown_; i++) {
        const hs_world_unit& u = units[i];
        if (u.kind != HS_WK_HOSTILE || u.x < 8 || u.x > W - 8 || u.y < 16 || u.y > playH) continue;
        float dx = (float)(u.x - v.px), dy = (float)(u.y - v.py);
        float d = std::sqrt(dx * dx + 4.f * dy * dy);
        float c = d > 1.f ? (dx * faceX_ + 2.f * dy * faceY_) / d : 1.f;
        fight = d < 300.f && (c >= 0.55f || d <= 70.f);
    }
    int best = -1, cur = -1;
    float bestScore = 1e9f, curScore = 1e9f;
    for (int i = 0; i < n; i++) {
        const hs_world_unit& u = units[i];
        if (altDown_ && u.kind != HS_WK_ITEM) continue;  // showing items: items only
        if (u.x < 8 || u.x > W - 8 || u.y < 16 || u.y > playH) continue;  // only what's on screen
        float dx = (float)(u.x - v.px), dy = (float)(u.y - v.py);
        float d = std::sqrt(dx * dx + 4.f * dy * dy);  // the screen is isometric: y counts double
        float score;
        if (aiming) {
            float ax = (float)(u.x - aimX), ay = (float)(u.y - aimY);
            float e = std::sqrt(ax * ax + 4.f * ay * ay);
            if (e > 90.f) continue;
            score = e * kind_weight(u.kind);
        } else {
            float range = u.kind == HS_WK_HOSTILE ? 380.f : 260.f;
            if (d > range) continue;
            float c = d > 1.f ? (dx * faceX_ + 2.f * dy * faceY_) / d : 1.f;
            // Outside the cone and not right beside: skipped, except while items are shown
            // (then the nearest item anywhere, and the D-pad steps between them).
            if (c < 0.55f && d > 70.f && !altDown_) continue;
            score = d * kind_weight(u.kind) * (1.f + 1.5f * (1.f - c));
            if (fight && u.kind != HS_WK_HOSTILE) continue;  // monsters first, strictly (the right stick aims past them)
        }
        if (u.type == targetType_ && u.guid == targetGuid_) { cur = i; curScore = score; }
        if (score < bestScore) { bestScore = score; best = i; }
    }
    // Held: keep what the button is acting on. Otherwise stay unless clearly beaten.
    // Pointing the stick re-picks readily; standing still holds on.
    if (cur >= 0 && (holdAction_ != kActNone || curScore < bestScore * (moving || aiming ? 1.05f : 1.35f))) best = cur;
    if (holdAction_ != kActNone && cur < 0 && targetGuid_ >= 0) best = -1;
    // While items are shown, the D-pad steps from item to item.
    if (altDown_) {
        Action d = kActNone;
        for (Action a : {kActBelt1, kActBelt2, kActBelt3, kActBelt4})
            if (actions_.hit(a)) d = a;
        if (d != kActNone && cur >= 0) {
            int dx = d == kActBelt1 ? -1 : d == kActBelt3 ? 1 : 0, dy = d == kActBelt2 ? -1 : d == kActBelt4 ? 1 : 0;
            int pick = -1;
            long pickScore = 0;
            for (int i = 0; i < n; i++) {
                if (i == cur || units[i].kind != HS_WK_ITEM) continue;
                long vx = units[i].x - units[cur].x, vy = units[i].y - units[cur].y;
                long along = vx * dx + vy * dy, across = vx * dy - vy * dx;
                if (across < 0) across = -across;
                if (along <= 0 || across > 3 * along) continue;
                long score = along + 2 * across;
                if (pick < 0 || score < pickScore) { pick = i; pickScore = score; }
            }
            if (pick >= 0) best = pick;
        }
        actions_.pressed &= ~((1ull << kActBelt1) | (1ull << kActBelt2) | (1ull << kActBelt3) | (1ull << kActBelt4));
    }
    if (frame_ % 25 == 0)
        hs_log("pad: world state: %d units, best %d, cur %d, hold %d, walking %d, left %d, right %d, face %.2f,%.2f",
               n, best, cur, (int)holdAction_, walking_, leftHeld_, rightHeld_, faceX_, faceY_);
    if (best >= 0) {
        const hs_world_unit& u = units[best];
        if (u.type != targetType_ || u.guid != targetGuid_) hs_log("pad: target %s %d (guid %d) at %d,%d",
            u.kind == HS_WK_HOSTILE ? "monster" : u.kind == HS_WK_NPC ? "npc" : u.kind == HS_WK_OBJECT ? "object" :
            u.kind == HS_WK_ITEM ? "item" : "exit", u.cls, u.guid, u.x, u.y);
        targetType_ = u.type; targetGuid_ = u.guid; targetKind_ = u.kind;
        targetX_ = u.x; targetY_ = u.y;
        overlay_.ground = 1;
        overlay_.gx = u.x; overlay_.gy = u.y;
        glow_size(u.kind, &overlay_.grx, &overlay_.gry);
        overlay_.ground_hostile = u.kind == HS_WK_HOSTILE;
    } else {
        targetType_ = targetGuid_ = -1;
        targetKind_ = 0;
        if (aiming) {  // the right stick's point on the ground: a small glow
            overlay_.ground = 1;
            overlay_.gx = aimX; overlay_.gy = aimY;
            overlay_.grx = 12; overlay_.gry = 5;
        }
    }
    // Where a press acts: the target, the right stick's point, or ahead of the player.
    int px = targetGuid_ >= 0 ? targetX_ : aiming ? aimX : v.px + (int)(faceX_ * 110.f);
    int py = targetGuid_ >= 0 ? targetY_ - 12 : aiming ? aimY : v.py + (int)(faceY_ * 80.f);
    if (py > playH - 2) py = playH - 2;
    if (py < 2) py = 2;
    if (px < 1) px = 1;
    if (px > W - 2) px = W - 2;

    // The hover unit: the target while standing (its name and life show, as under a
    // mouse); none while walking, so the held button keeps walking.
    hs_game_set_pad_select(1, walking_ ? -1 : targetType_, walking_ ? -1 : targetGuid_);

    // A press that waited a frame for the walk's button to come up.
    if (pendingInteract_ || pendingSlot_ >= 0) {
        bool interact = pendingInteract_;
        int slot = pendingSlot_;
        pendingInteract_ = false;
        pendingSlot_ = -1;
        hs_game_set_pad_select(1, targetType_, targetGuid_);
        hs_game_select_now();
        if (interact && targetGuid_ >= 0) {
            move_to(px, py, x, y);
            button(HS_BUTTON_LEFT, true, px, py);
            leftHeld_ = true;
            holdAction_ = kActInteract;
        } else if (slot >= 0) {
            int skill = 0, left = 0;
            if (hs_game_hotkey(slot, &skill, &left)) {
                hs_game_use_hotkey(slot);
                move_to(px, py, x, y);
                button(left ? HS_BUTTON_LEFT : HS_BUTTON_RIGHT, true, px, py);
                (left ? leftHeld_ : rightHeld_) = true;
                holdAction_ = (Action)(kActSkill1 + slot);
            }
        }
    }

    // Cross: use the target (attack, open, talk, pick up, take the exit).
    if (actions_.hit(kActInteract) && holdAction_ == kActNone) {
        if (targetGuid_ >= 0) {
            if (walking_) {
                button(HS_BUTTON_LEFT, false, px, py);
                walking_ = false;
                pendingInteract_ = true;
            } else {
                hs_game_set_pad_select(1, targetType_, targetGuid_);
                hs_game_select_now();
                move_to(px, py, x, y);
                button(HS_BUTTON_LEFT, true, px, py);
                leftHeld_ = true;
                holdAction_ = kActInteract;
            }
        }
    }
    // Skill slots: the hotkey's skill to its hand, then that hand's button on the target.
    for (int s = 0; s < HS_PAD_SLOTS; s++) {
        Action a = (Action)(kActSkill1 + s);
        if (!actions_.hit(a) || holdAction_ != kActNone) continue;
        int skill = 0, left = 0;
        trayFrames_ = 50;
        if (!hs_game_hotkey(s, &skill, &left)) {
            hs_log("pad: slot %d has no skill (L1+L2 opens the skill list to assign one)", s + 1);
            continue;
        }
        if (walking_ && left) {
            button(HS_BUTTON_LEFT, false, px, py);
            walking_ = false;
            pendingSlot_ = s;
            continue;
        }
        hs_game_use_hotkey(s);
        hs_game_set_pad_select(1, targetType_, targetGuid_);
        hs_game_select_now();
        move_to(px, py, x, y);
        button(left ? HS_BUTTON_LEFT : HS_BUTTON_RIGHT, true, px, py);
        (left ? leftHeld_ : rightHeld_) = true;
        holdAction_ = a;
        hs_log("pad: slot %d: skill %d (%s hand)", s + 1, skill, left ? "left" : "right");
    }
    // While held, the button follows its target; on release it comes up.
    if (holdAction_ != kActNone) {
        if (actions_.down(holdAction_) || (holdAction_ >= kActSkill1 && holdAction_ <= kActSkill10 &&
                                           (pad.buttons & kSlotButtons[(holdAction_ - kActSkill1) % 5]))) {
            if (targetGuid_ >= 0 || aiming) move_to(px, py, x, y);
        } else {
            if (leftHeld_) button(HS_BUTTON_LEFT, false, px, py);
            if (rightHeld_) button(HS_BUTTON_RIGHT, false, px, py);
            leftHeld_ = rightHeld_ = false;
            holdAction_ = kActNone;
        }
    }

    // Walking: the left button held on a point ahead along the stick.
    if (moving && holdAction_ == kActNone && !pendingInteract_ && pendingSlot_ < 0) {
        int wx = v.px + (int)(lx * 120.f), wy = v.py + (int)(ly * 90.f);
        if (wy > playH - 4) wy = playH - 4;
        if (wy < 4) wy = 4;
        move_to(wx, wy, x, y);
        if (!walking_) {
            hs_game_set_pad_select(1, -1, -1);
            hs_game_select_now();
            button(HS_BUTTON_LEFT, true, wx, wy);
            walking_ = true;
        }
    } else if (walking_ && !moving) {
        button(HS_BUTTON_LEFT, false, *x, *y);
        walking_ = false;
    }

    // The belt, the mercenary's potions, and the game's own keys.
    for (int i = 0; i < 4; i++) {
        if (actions_.hit((Action)(kActBelt1 + i))) key('1' + i);
        if (actions_.hit((Action)(kActFeed1 + i))) {  // Shift+n: the mercenary drinks it
            key_down(kVkShift, true);
            key('1' + i);
            key_down(kVkShift, false);
        }
    }
    if (actions_.hit(kActSwapWeapons)) key('W');
    if (actions_.hit(kActToggleRun)) key('R');
    if (actions_.hit(kActGameMenu)) key(kVkEscape);
    // Select: the inventory and character panels; with only skill points to spend, the skill tree.
    if (actions_.hit(kActPanels)) {
        if (v.skill_points > 0 && v.stat_points <= 0) key('T');
        else { key('I'); key('C'); }
    }
    if (actions_.hit(kActAssign)) {
        // The game's skill list for the right hand: a click on its skill icon.
        int ix = W - 0xA5 + 24, iy = H - 24;
        later(0, kStepClick, ix, iy);
    }
    // R3: tap for the automap, hold to show the items on the ground (Alt).
    if (r3) {
        if (++r3Frames_ == 10 && !altDown_) { key_down(kVkAlt, true); altDown_ = true; }
    } else {
        if (r3Frames_ > 0 && r3Frames_ < 10) key(kVkTab);
        if (altDown_) { key_down(kVkAlt, false); altDown_ = false; }
        r3Frames_ = 0;
    }

    // What's drawn: the belt's buttons over its boxes, cross on the left skill, and the
    // skill tray while L1 is held or just after a slot was used.
    static const uint32_t kBeltButtons[4] = {kPadLeft, kPadUp, kPadRight, kPadDown};
    for (int i = 0; i < 4; i++) {
        int bx, by, bw, bh;
        int has = hs_game_belt(i, &bx, &by, &bw, &bh);
        if (bw > 0 && bh > 0) mark(kBeltButtons[i], bx + bw / 2, by + 1, "", 0, !has);
    }
    mark(kPadCross, 0x75 + 41, H - 41, "");
    // Points to spend: Select beside the game's own level-up buttons (640x480: the stat
    // button at x 0x29..0x49, the skill button at W-0x49..W-0x28, y H-0x8b..H-0x66;
    // UI_IsMouseOnStatButton / UI_IsMouseOnSkillButton).
    if (W < 800) {
        if (v.stat_points > 0) mark(kPadSelect, 0x49 + 26, H - 0x79, "");
        else if (v.skill_points > 0) mark(kPadSelect, W - 0x49 - 26, H - 0x79, "");
    }
    bool l1 = (pad.buttons & kPadL1) != 0;
    if (trayFrames_ > 0) trayFrames_--;
    if (l1 || trayFrames_ > 0) {
        int base = l1 ? 5 : 0;
        overlay_.tx = W - 0xA5 + 48;
        overlay_.ty = H - 52;
        for (int i = 0; i < 5; i++)
            if (hs_game_hotkey(base + i, nullptr, nullptr)) overlay_.tray_slot[overlay_.tray++] = base + i;
        if (l1) mark(kPadL2, overlay_.tx - 2, overlay_.ty - (overlay_.tray ? 60 : 10), "Assign", 2);
    }
}

// ---- The game's lists: the Esc menu and an NPC's menu --------------------------------

void Controller::lists(Context ctx) {
    overlay_.small = 1;
    hs_game_hide_world_cursor(0);
    hs_game_view gv;
    hs_game_read_view(&gv);
    if (ctx == Context::NpcDialog && gv.npc_talk && !panel_open(gv, HS_PANEL_NPCMENU)) {
        // An NPC speaking: cross or circle skips it, as Esc does.
        if (actions_.hit(kActConfirm) || actions_.hit(kActBack)) key(kVkEscape);
        prompt(kPadCross, "Skip");
        return;
    }
    if (actions_.hit(kActUp)) key(kVkUp);
    if (actions_.hit(kActDown)) key(kVkDown);
    if (actions_.hit(kActLeft)) key(kVkLeft);
    if (actions_.hit(kActRight)) key(kVkRight);
    // An NPC's menu ignores Enter (it's the chat key): its lines are chosen directly.
    if (actions_.hit(kActConfirm) && !(ctx == Context::NpcDialog && hs_game_dialog_choose())) key(kVkReturn);
    if (actions_.hit(kActBack)) {
        // The game menu closes on Esc; an NPC's menu only by choosing its Cancel line.
        if (!(ctx == Context::NpcDialog && hs_game_dialog_select_last() && hs_game_dialog_choose())) key(kVkEscape);
    }
    prompt(kPadCross, ctx == Context::GameMenu ? "Select" : "Choose");
    prompt(kPadCircle, ctx == Context::GameMenu ? "Back to game" : "Back");
}

// ---- Panels -------------------------------------------------------------------------

void Controller::panels(const PadState& pad, int* x, int* y) {
    static hs_panel_target t[256];
    hs_panel_view v;
    int n = hs_game_panel_targets(&v, t, 256);
    hs_game_view gv;
    hs_game_read_view(&gv);
    overlay_.small = 1;
    overlay_.hotkey_glyphs = 1;
    for (int i = 0; i < HS_PAD_SLOTS; i++) overlay_.slot_buttons[i] = kSlotButtons[i % 5] | (i >= 5 ? (uint32_t)kPadL1 : 0u);
    hs_game_hide_world_cursor(0);
    hs_game_set_pad_select(0, -1, -1);
    run_steps(x, y);
    const int W = v.screen_w > 0 ? v.screen_w : frameW_, H = v.screen_h > 0 ? v.screen_h : frameH_;
    bool popup = panel_open(gv, HS_PANEL_QUICKSKILL);
    bool waypoint = panel_open(gv, HS_PANEL_WAYPOINT);
    bool shop = panel_open(gv, HS_PANEL_NPCSHOP), stash = panel_open(gv, HS_PANEL_STASH),
         cube = panel_open(gv, HS_PANEL_CUBE);

    // A dialogue over the panel (a vendor's "Buy ... Yes / No"): its lines, as in an NPC's menu.
    if (hs_game_dialog_open()) {
        if (actions_.hit(kActUp) || actions_.hit(kActLeft)) key(kVkUp);
        if (actions_.hit(kActDown) || actions_.hit(kActRight)) key(kVkDown);
        if (actions_.hit(kActConfirm)) hs_game_dialog_choose();
        if (actions_.hit(kActBack) && hs_game_dialog_select_last()) hs_game_dialog_choose();
        prompt(kPadCross, "Choose");
        prompt(kPadCircle, "Back");
        return;
    }

    // The right stick takes the cursor off the focus (anything the focus can't reach).
    constexpr int kFree = 40;
    if (pad.rx > kFree || pad.rx < -kFree || pad.ry > kFree || pad.ry < -kFree) {
        if (!panelFree_) hs_log("pad: panel cursor free");
        panelFree_ = true;
        PadState rs = pad;
        rs.buttons = 0;
        rs.lx = rs.ly = 0;
        mouse_.update(rs, x, y, W, H);
    }

    // The focus, found again by what it is.
    int f = -1;
    for (int i = 0; i < n && f < 0; i++) {
        const hs_panel_target& c = t[i];
        if (c.kind != pfKind_) continue;
        bool same = (c.kind == HS_PT_ITEM || c.kind == HS_PT_CELL) ? c.grid == pfGrid_ && c.cx == pfCx_ && c.cy == pfCy_
                                                                   : c.value == pfValue_ && c.grid == pfGrid_;
        if (same) f = i;
    }
    // An item picked up leaves its cells: stay on the cell where it was.
    if (f < 0 && pfKind_ == HS_PT_ITEM) {
        for (int i = 0; i < n && f < 0; i++)
            if (t[i].kind == HS_PT_CELL && t[i].grid == pfGrid_ && t[i].cx == pfCx_ && t[i].cy == pfCy_) f = i;
    }
    // After a quick move (once the item has landed): the nearest item left in that grid, so
    // the next square moves the next item.
    if (movedFrom_ >= 0 && stepCount_ == 0 && !v.holding && f >= 0 && t[f].kind == HS_PT_CELL && t[f].grid == movedFrom_) {
        long fx = t[f].x + t[f].w / 2, fy = t[f].y + t[f].h / 2, bestD = -1;
        for (int i = 0; i < n; i++) {
            if (t[i].kind != HS_PT_ITEM || t[i].grid != movedFrom_) continue;
            long dx = t[i].x + t[i].w / 2 - fx, dy = t[i].y + t[i].h / 2 - fy, d = dx * dx + dy * dy;
            if (bestD < 0 || d < bestD) { bestD = d; f = i; }
        }
        movedFrom_ = -1;
    } else if (movedFrom_ >= 0 && stepCount_ == 0 && !v.holding) {
        movedFrom_ = -1;
    }
    if (f < 0 && n > 0) {
        // Default: the popup's first icon, the first waypoint, the first skill, the bag's first item.
        // With stat points to spend, the character panel's first "+" button.
        for (int i = 0; i < n && f < 0; i++)
            if (t[i].kind == HS_PT_BUTTON && t[i].value == HS_PB_STAT) f = i;
        int want[] = {popup ? HS_PT_ICON : 0, waypoint ? HS_PT_ROW : 0, HS_PT_ITEM, HS_PT_NODE, HS_PT_CELL, HS_PT_BODY, HS_PT_TAB};
        for (int k : want) {
            if (!k || f >= 0) continue;
            for (int i = 0; i < n; i++) {
                if (t[i].kind != k) continue;
                if (k == HS_PT_ITEM && t[i].grid != HS_GRID_INVENTORY && f >= 0) continue;
                if (f < 0 || (t[i].kind == HS_PT_ITEM && t[f].grid != HS_GRID_INVENTORY && t[i].grid == HS_GRID_INVENTORY)) f = i;
            }
            if (f >= 0) break;
        }
        if (f >= 0) panelFree_ = false;
    }

    // Directions repeat while held: after 10 frames, every 3.
    Action dir = kActNone;
    for (Action a : {kActUp, kActDown, kActLeft, kActRight}) {
        if (actions_.hit(a)) { dir = a; repeatDir_ = a; repeatFrames_ = 0; }
    }
    if (dir == kActNone && repeatDir_ != kActNone) {
        if (!actions_.down(repeatDir_)) repeatDir_ = kActNone;
        else if (++repeatFrames_ >= 10 && (repeatFrames_ - 10) % 3 == 0) dir = repeatDir_;
    }
    if (dir != kActNone && f >= 0) {
        panelFree_ = false;
        int dx = dir == kActLeft ? -1 : dir == kActRight ? 1 : 0, dy = dir == kActUp ? -1 : dir == kActDown ? 1 : 0;
        long fx = t[f].x + t[f].w / 2, fy = t[f].y + t[f].h / 2;
        int pick = -1;
        long pickScore = 0;
        // The D-pad hops from thing to thing (items, slots, buttons) and takes an empty
        // cell only when nothing else lies that way; the left stick, or a hand holding
        // an item, goes cell by cell.
        bool things = !stickNav_ && !v.holding;
        bool pickCell = false;
        for (int i = 0; i < n; i++) {
            if (i == f) continue;
            const hs_panel_target& c = t[i];
            if (popup && c.kind != HS_PT_ICON) continue;
            // Up and down stay in the focus's panel (left or right half); only left and
            // right cross between the two.
            if (!popup && dy && ((c.x + c.w / 2 < W / 2) != (fx < W / 2))) continue;
            long vx = c.x + c.w / 2 - fx, vy = c.y + c.h / 2 - fy;
            long along = vx * dx + vy * dy, across = vx * dy - vy * dx;
            if (across < 0) across = -across;
            if (along <= 0 || across > 3 * along) continue;
            long score = along + 2 * across;
            bool cell = c.kind == HS_PT_CELL && !(c.grid == HS_GRID_VENDOR && c.value);  // a vendor's goods are things
            if (things && cell && pick >= 0 && !pickCell) continue;
            if (c.kind == HS_PT_TAB) score += 60;
            if (pick < 0 || score < pickScore || (things && pickCell && !cell)) { pick = i; pickScore = score; pickCell = cell; }
        }
        if (pick >= 0) f = pick;
    }
    if (f < 0) {
        if (actions_.hit(kActBack) || actions_.hit(kActCloseAll)) key(kVkEscape);
        return;
    }
    hs_panel_target& c = t[f];
    if (c.kind != pfKind_ || c.grid != pfGrid_ || c.cx != pfCx_ || c.cy != pfCy_ || c.value != pfValue_) {
        hs_log("pad: panel focus kind %d grid %d cell %d,%d value %d at %d,%d", c.kind, c.grid, c.cx, c.cy, c.value, c.x, c.y);
    }
    pfKind_ = c.kind; pfGrid_ = c.grid; pfCx_ = c.cx; pfCy_ = c.cy; pfValue_ = c.value;

    // The focus rect: a held item covers its size from the focused cell.
    int fx = c.x, fy = c.y, fw = c.w, fh = c.h;
    if (v.holding && c.kind == HS_PT_CELL && c.grid >= 0) {
        const hs_grid& g = v.grid[c.grid];
        int ax = c.cx + v.hold_w > g.cols ? g.cols - v.hold_w : c.cx;
        int ay = c.cy + v.hold_h > g.rows ? g.rows - v.hold_h : c.cy;
        if (ax < 0) ax = 0;
        if (ay < 0) ay = 0;
        fx = g.x + ax * g.cw; fy = g.y + ay * g.ch;
        fw = v.hold_w * g.cw; fh = v.hold_h * g.ch;
    }
    int cx = fx + fw / 2, cy = fy + fh / 2;
    if (!panelFree_) {
        if (*x != cx || *y != cy) move_to(cx, cy, x, y);
        overlay_.focus = 1;
        overlay_.fx = fx; overlay_.fy = fy; overlay_.fw = fw; overlay_.fh = fh;
    }
    int ax = panelFree_ ? *x : cx, ay = panelFree_ ? *y : cy;

    // The quick-skill popup: a slot button puts the focused skill on that slot.
    if (popup) {
        uint32_t fresh = pad.buttons & ~prevPanelButtons_;
        bool l1 = (pad.buttons & kPadL1) != 0;
        for (int i = 0; i < 5; i++) {
            if (!(fresh & kSlotButtons[i])) continue;
            hs_game_bind_hovered_skill(i + (l1 ? 5 : 0));
            hs_log("pad: hotkey %d bound from the skill list", i + (l1 ? 5 : 0));
        }
        prevPanelButtons_ = pad.buttons;
        if (actions_.hit(kActConfirm)) later(0, kStepClick, ax, ay);
        if (actions_.hit(kActCloseAll)) key(kVkEscape);
        prompt(kPadCross, "Use", true);
        for (int i = 0; i < 4; i++) prompt(kSlotButtons[i], "", true);
        prompt(kSlotButtons[4], "Assign", true);
        prompt(kPadStart, "Close");
        return;
    }
    prevPanelButtons_ = pad.buttons;

    // What the buttons do on the focus.
    int dest = -1;  // where a quick move goes
    if (c.kind == HS_PT_ITEM) {
        if (c.grid == HS_GRID_INVENTORY) dest = stash ? HS_GRID_STASH : cube ? HS_GRID_CUBE : shop ? HS_GRID_VENDOR : -1;
        if (dest == HS_GRID_CUBE && c.value == kItemCube) dest = -1;  // the cube can't go into itself
        else if (c.grid == HS_GRID_STASH || c.grid == HS_GRID_CUBE) dest = HS_GRID_INVENTORY;
    }
    bool leftOpen = stash || cube || shop || waypoint || panel_open(gv, HS_PANEL_CHARSTAT) ||
                    panel_open(gv, HS_PANEL_QUEST) || panel_open(gv, HS_PANEL_MERC);
    bool rightOpen = panel_open(gv, HS_PANEL_INVENTORY) || panel_open(gv, HS_PANEL_SKILL) || stash || cube || shop;
    bool canDrop = c.kind == HS_PT_ITEM && (!leftOpen || !rightOpen);
    bool vendorItem = c.kind == HS_PT_CELL && c.grid == HS_GRID_VENDOR && c.value && !v.holding;

    if (actions_.hit(kActConfirm)) {
        if (vendorItem) later(0, kStepRightClick, ax, ay);  // buy
        else later(0, kStepClick, ax, ay);
    }
    if (actions_.hit(kActDetails) && (c.kind == HS_PT_ITEM || vendorItem)) later(0, kStepRightClick, ax, ay);
    if (actions_.hit(kActQuickMove) && dest >= 0 && !v.holding) {
        // Pick it up, then put it down in the first place it fits on the other side.
        const hs_grid& g = v.grid[dest];
        int iw = c.w / (v.grid[c.grid].cw ? v.grid[c.grid].cw : 1), ih = c.h / (v.grid[c.grid].ch ? v.grid[c.grid].ch : 1);
        int px = -1, py = -1;
        if (dest == HS_GRID_VENDOR) {
            px = g.x + g.cols * g.cw / 2;
            py = g.y + g.rows * g.ch / 2;
        } else {
            for (int yy = 0; yy + ih <= g.rows && px < 0; yy++)
                for (int xx = 0; xx + iw <= g.cols && px < 0; xx++) {
                    bool fits = true;
                    for (int j = 0; j < ih && fits; j++)
                        for (int k = 0; k < iw && fits; k++)
                            if ((v.used[dest][yy + j] >> (xx + k)) & 1) fits = false;
                    if (fits) {
                        px = g.x + xx * g.cw + iw * g.cw / 2;
                        py = g.y + yy * g.ch + ih * g.ch / 2;
                    }
                }
        }
        if (px >= 0) {
            later(0, kStepClick, ax, ay);
            later(4, kStepClick, px, py);
            // Stash and cube: on to the next item. Never after a sale: a second square
            // would sell the next item with no confirmation.
            if (dest != HS_GRID_VENDOR) movedFrom_ = c.grid;
            hs_log("pad: quick move to grid %d at %d,%d", dest, px, py);
        } else {
            hs_log("pad: quick move: no room in grid %d", dest);
        }
    }
    if (actions_.hit(kActDrop) && canDrop && !v.holding) {
        int px = !leftOpen ? W / 4 : 3 * W / 4, py = H / 2;
        later(0, kStepClick, ax, ay);
        later(4, kStepClick, px, py);
    }
    if (actions_.hit(kActBack) || actions_.hit(kActCloseAll)) key(kVkEscape);

    // L1/R1: the waypoint list's acts, else the panels as tabs.
    static const char* const kViewNames[4] = {"Inventory", "Skills", "Quests", "Mercenary"};
    bool fixed = stash || cube || shop;  // an object's or NPC's panel: no tabs
    if (waypoint) {
        int open = -1, tabs = 0, tx[8] = {}, ty[8] = {};
        for (int i = 0; i < n; i++)
            if (t[i].kind == HS_PT_TAB && t[i].value < 8) {
                tx[t[i].value] = t[i].x + t[i].w / 2; ty[t[i].value] = t[i].y + t[i].h / 2;
                if (t[i].cx) open = t[i].value;
                tabs = t[i].value + 1 > tabs ? t[i].value + 1 : tabs;
            }
        if (open >= 0 && tabs > 0) {
            int to = actions_.hit(kActTabPrev) ? open - 1 : actions_.hit(kActTabNext) ? open + 1 : open;
            if (to != open && to >= 0 && to < tabs) {
                later(0, kStepClick, tx[to], ty[to]);
                pfKind_ = 0;  // back to the first row of the new act
            }
            if (open > 0) mark(kPadL1, 8, 44, "Previous act");
            if (open + 1 < tabs) mark(kPadR1, 312, 44, "Next act", 2);
        }
    } else if (shop) {
        // The vendor's tabs: L1/R1 step to the previous / next tab with goods.
        int open = -1, cnt = 0, val[4] = {}, tx[4] = {}, ty[4] = {};
        for (int i = 0; i < n; i++)
            if (t[i].kind == HS_PT_TAB && t[i].grid == HS_GRID_VENDOR && cnt < 4) {
                if (t[i].cx) open = cnt;
                val[cnt] = t[i].value; tx[cnt] = t[i].x + t[i].w / 2; ty[cnt] = t[i].y + t[i].h / 2; cnt++;
            }
        if (open >= 0 && cnt > 1) {
            int to = actions_.hit(kActTabPrev) ? open - 1 : actions_.hit(kActTabNext) ? open + 1 : open;
            if (to != open && to >= 0 && to < cnt) {
                later(0, kStepClick, tx[to], ty[to]);  // the focus keeps its cell
                hs_log("pad: vendor tab %d -> %d", val[open], val[to]);
            }
            if (open > 0) mark(kPadL1, tx[open - 1] - 34, ty[open - 1] + 18, "");
            if (open + 1 < cnt) mark(kPadR1, tx[open + 1] + 34, ty[open + 1] + 18, "");
        }
    } else if (!fixed) {
        int view = panel_open(gv, HS_PANEL_SKILL) ? 1 : panel_open(gv, HS_PANEL_QUEST) ? 2 : panel_open(gv, HS_PANEL_MERC) ? 3 : 0;
        int to = actions_.hit(kActTabPrev) ? (view + 3) % 4 : actions_.hit(kActTabNext) ? (view + 1) % 4 : view;
        if (to != view) {
            key(kVkEscape);
            static const char kKeys[4][3] = {"IC", "T", "Q", "OI"};
            for (int k = 0; kKeys[to][k]; k++) later(2 + k, kStepKey, 0, 0, kKeys[to][k]);
            pfKind_ = 0;
            hs_log("pad: panels: %s -> %s", kViewNames[view], kViewNames[to]);
        }
        // The character panel's top row is the hero's name and class: its L1 goes bottom left.
        if (view == 0 && panel_open(gv, HS_PANEL_CHARSTAT)) mark(kPadL1, 8, H - 0x68, kViewNames[(view + 3) % 4]);
        else mark(kPadL1, 10, 14, kViewNames[(view + 3) % 4]);
        mark(kPadR1, W - 10, 14, kViewNames[(view + 1) % 4], 2);
    }

    // Prompts beside the focus: only what applies.
    if (!panelFree_) {
        if (v.holding) {
            if (c.kind == HS_PT_CELL) prompt(kPadCross, c.grid == HS_GRID_VENDOR ? "Sell" : "Place", true);
            else if (c.kind == HS_PT_BODY) prompt(kPadCross, "Equip", true);
        } else if (c.kind == HS_PT_ITEM) {
            prompt(kPadCross, "Pick up", true);
            if (dest >= 0) prompt(kPadSquare, dest == HS_GRID_VENDOR ? "Sell" : dest == HS_GRID_STASH ? "To stash" :
                                              dest == HS_GRID_CUBE ? "To cube" : "To bag", true);
            prompt(kPadTriangle, "Use", true);
            if (canDrop) prompt(kPadR3, "Drop", true);
        } else if (vendorItem) {
            prompt(kPadCross, "Buy", true);
        } else if (c.kind == HS_PT_BODY) {
            prompt(kPadCross, "Take off", true);
        } else if (c.kind == HS_PT_NODE) {
            prompt(kPadCross, "Learn", true);
        } else if (c.kind == HS_PT_ROW) {
            prompt(kPadCross, "Travel", true);
        } else if (c.kind == HS_PT_TAB && !c.cx) {
            prompt(kPadCross, "Open", true);
        } else if (c.kind == HS_PT_BUTTON && c.value == HS_PB_TRANSMUTE) {
            prompt(kPadCross, "Transmute", true);
        } else if (c.kind == HS_PT_BUTTON && c.value >= HS_PB_STAT) {
            prompt(kPadCross, "Add", true);
        } else if (c.kind == HS_PT_BUTTON && c.value >= HS_PB_SHOP) {
            prompt(kPadCross, c.cy == 1 ? "Repair all" : "Repair", true);
        }
    }
    // Circle beside the panel's own close button where there is one in reach (the button
    // names the action): the character panel's (x +0x80..+0xa0, y H-0x5c..H-0x3c,
    // INPUT_StatScreenMouseDown); else "Close" along the bottom.
    if (panel_open(gv, HS_PANEL_CHARSTAT)) mark(kPadCircle, 0xa0 + 13, H - 0x4c, "");
    else prompt(kPadCircle, "Close");
}

}  // namespace hs::input
