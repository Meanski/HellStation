// The controller (docs/port/controller.md): pad state -> bindings -> actions,
// handled by whichever context the game is in.
//
// Fed once per presented frame by a backend with its hardware pad (or a
// disconnected one) plus whatever "pad" script steps said; drained like the
// virtual mouse. Contexts without a handler yet fall back to the virtual mouse,
// so every screen stays usable while the scheme grows.
#pragma once

#include <cstdint>

#include "Redivivus/port/input/game.h"
#include "Redivivus/port/input/input.h"

namespace hs::input {

enum class Context : uint8_t {
    None,       // between screens: loading, cinematics
    FrontEnd,   // D2Win's control screens: main menu, character select/create, difficulty
    World,      // in game, no panel needing the pad
    Panel,      // in game, a panel open (inventory, stash, skill tree, waypoints, ...)
    NpcDialog,  // in game, an NPC's menu
    GameMenu,   // in game, the Esc menu
    TextEntry,  // in game, the chat line
};
const char* context_name(Context c);

// What a button means; which button means what depends on the context (Bindings).
enum Action : uint8_t {
    kActNone = 0,
    // navigation (front end, panels, menus)
    kActUp, kActDown, kActLeft, kActRight, kActConfirm, kActBack, kActTabPrev, kActTabNext,
    kActQuickMove, kActDetails, kActCloseAll,
    // world
    kActInteract, kActSkill1, kActSkill2, kActSkill3, kActSkill4, kActSkill5, kActSkill6, kActSkill7,
    kActSkill8, kActSkill9, kActSkill10, kActSwapWeapons, kActAssign, kActBelt1, kActBelt2, kActBelt3,
    kActBelt4, kActFeed1, kActFeed2, kActFeed3, kActFeed4, kActToggleRun, kActMapItems, kActGameMenu,
    kActPanels, kActDrop,
    kActCount
};
const char* action_name(Action a);
static_assert(kActCount <= 64, "actions are a 64-bit set");

// The buttons that use skill slots 1-5 (and 6-10 with L1), in order.
constexpr uint32_t kSlotButtons[5] = {kPadSquare, kPadCircle, kPadTriangle, kPadR1, kPadR2};

// Which actions are held, and which changed this frame.
struct ActionSet {
    uint64_t held = 0, pressed = 0, released = 0;
    bool down(Action a) const { return (held >> a) & 1; }
    bool hit(Action a) const { return (pressed >> a) & 1; }
    bool up(Action a) const { return (released >> a) & 1; }
};

// Button -> action per context group; a modifier button (L1) selects a second layer.
// Defaults are the table in controller.md; input.ini rebinding comes later.
class Bindings {
public:
    enum Group : uint8_t { kFrontEnd, kWorld, kPanel, kGroupCount };
    static Group group_of(Context c);
    Bindings();  // the defaults
    // Actions for the buttons held now, in a group.
    uint64_t actions(Group g, uint32_t buttons) const;

private:
    struct Entry { uint32_t button; bool layer2; Action action; };
    static constexpr unsigned kMax = 32;
    Entry entries_[kGroupCount][kMax];
    unsigned count_[kGroupCount] = {};
    uint32_t modifier_[kGroupCount] = {};  // the button that selects layer 2, or 0
    void bind(Group g, uint32_t button, Action a, bool layer2 = false);
};

class Controller {
public:
    // Takes the script events that are the controller's own ("pad", "context");
    // true if ev was one of them, so the backend doesn't pass it on.
    bool consume(const hs_event& ev);
    // A scripted "pad" step: held until the next one. ORed with the hardware pad.
    void set_scripted(const hs_event& padStep);
    // Once per presented frame. (x, y) is the cursor in frame coordinates, moved in place.
    void update(const PadState& hardware, int* x, int* y, int frameW, int frameH);
    bool next(hs_event* ev);
    Context context() const { return context_; }

private:
    Context detect() const;
    // Front end: focus hops between the screen's clickable controls (controller.md).
    void front_end(const PadState& pad, int* x, int* y, int frameW, int frameH);
    // In game (docs/port/controller.md, "In-game design"): the world and the panels.
    void world(const PadState& pad, int* x, int* y);
    void world_release();              // let go of held mouse buttons and keys
    void panels(const PadState& pad, int* x, int* y);
    void lists(Context ctx);           // the Esc menu and NPC dialogue: the game's own keys
    void key_down(int vk, bool down);
    void button(int which, bool down, int x, int y);
    void mark(uint32_t buttons, int x, int y, const char* label, int align = 0, bool dim = false);
    // Steps queued for later frames (a pick-up, then a drop somewhere else).
    struct Step { int frames; int kind; int x, y, vk; };
    void later(int frames, int kind, int x, int y, int vk = 0);
    void run_steps(int* x, int* y);
    static constexpr unsigned kSteps = 8;
    Step steps_[kSteps] = {};
    unsigned stepCount_ = 0;
    // World state.
    float faceX_ = 0.f, faceY_ = 1.f;  // the facing the cone looks along when the stick is idle
    int targetType_ = -1, targetGuid_ = -1;
    int targetKind_ = 0, targetX_ = 0, targetY_ = 0;
    bool walking_ = false;             // the left button is held on the ground
    bool leftHeld_ = false, rightHeld_ = false;
    Action holdAction_ = kActNone;     // the button holding a mouse button down
    int pendingSlot_ = -1;             // a skill press waiting a frame for the walk to let go
    bool pendingInteract_ = false;
    unsigned trayFrames_ = 0;          // show the skill tray this many more frames
    unsigned r3Frames_ = 0;
    bool altDown_ = false;
    bool freeMouse_ = false;           // Start+Select: the virtual mouse drives the world
    uint32_t frame_ = 0;
    // Panel state.
    int pfKind_ = 0, pfGrid_ = -1, pfCx_ = -1, pfCy_ = -1, pfValue_ = 0;  // the focus, by identity
    bool panelFree_ = false;           // the right stick moved the cursor off the focus
    int movedFrom_ = -1;               // a quick move emptied this grid's focused cell: hop to its nearest item
    uint32_t prevPanelButtons_ = 0;
    bool stickNav_ = false;            // this frame's direction is the left stick's, not the D-pad's
    // The front end's prompt bar for the focused control.
    void front_end_prompts(const hs_game_control* controls, int n, const hs_game_control* focus);
    void prompt(uint32_t buttons, const char* label, bool beside = false);  // beside: next to the focus
    void push(const hs_event& e);
    void key(int vk);
    void click(int x, int y);
    void move_to(int x, int y, int* cx, int* cy);
    const void* focus_ = nullptr;    // the focused control (identity only)
    bool cursorFree_ = false;        // the right stick moved the cursor: show it, drop the frame
    hs_overlay overlay_ = {};        // built each frame, handed to the game's draw
    bool usable_[64] = {};
    int frameW_ = 0, frameH_ = 0;    // the frame the controls were read in           // front end: which of this frame's controls can take the focus
    Action repeatDir_ = kActNone;    // the held direction and how long it's been held
    unsigned repeatFrames_ = 0;
    static constexpr unsigned kQueue = 32;
    hs_event queue_[kQueue] = {};
    unsigned head_ = 0, tail_ = 0;
    PadState scripted_;
    bool haveScripted_ = false;
    Context context_ = Context::None;
    Bindings bindings_;
    ActionSet actions_;
    Bindings::Group group_ = Bindings::kFrontEnd;
    uint32_t prevButtons_ = 0;
    uint32_t prevRaw_ = 0;
    bool padActive_ = true;          // the pad was used last (mouse or keyboard input clears it)
    VirtualMouse mouse_;  // fallback for contexts without a handler
};

}  // namespace hs::input
