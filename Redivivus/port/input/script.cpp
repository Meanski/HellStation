// Scripted input replay (format in input.h). Used by headless smoke runs on
// every backend: SDL reads HS_INPUT_SCRIPT, the PS2 reads host:input.txt.
#include "Redivivus/port/input/input.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace hs::input {

int set1_from_vk(int vk) {
    static const char* const kRow = "QWERTYUIOP";
    for (int i = 0; kRow[i]; i++) if (vk == kRow[i]) return 0x10 + i;
    static const char* const kRow2 = "ASDFGHJKL";
    for (int i = 0; kRow2[i]; i++) if (vk == kRow2[i]) return 0x1E + i;
    static const char* const kRow3 = "ZXCVBNM";
    for (int i = 0; kRow3[i]; i++) if (vk == kRow3[i]) return 0x2C + i;
    if (vk >= '1' && vk <= '9') return 0x02 + (vk - '1');
    if (vk == '0') return 0x0B;
    if (vk >= 0x70 && vk <= 0x79) return 0x3B + (vk - 0x70);
    switch (vk) {
    case 0x1B: return 0x01; case 0x0D: return 0x1C; case 0x20: return 0x39; case 0x09: return 0x0F;
    case 0x08: return 0x0E; case 0x10: return 0x2A; case 0x11: return 0x1D; case 0x12: return 0x38;
    default: return 0;
    }
}

// "cross+l1" -> PadButton bits; "none" is 0. False for an unknown name.
static bool parse_buttons(const char* text, uint32_t* out) {
    static const struct { const char* name; uint32_t bit; } kNames[] = {
        {"up", kPadUp}, {"down", kPadDown}, {"left", kPadLeft}, {"right", kPadRight},
        {"cross", kPadCross}, {"circle", kPadCircle}, {"square", kPadSquare}, {"triangle", kPadTriangle},
        {"l1", kPadL1}, {"r1", kPadR1}, {"l2", kPadL2}, {"r2", kPadR2}, {"l3", kPadL3}, {"r3", kPadR3},
        {"start", kPadStart}, {"select", kPadSelect}, {"none", 0},
    };
    *out = 0;
    char buf[128];
    std::snprintf(buf, sizeof buf, "%s", text);
    for (char* tok = std::strtok(buf, "+"); tok; tok = std::strtok(nullptr, "+")) {
        bool found = false;
        for (const auto& n : kNames) {
            if (!std::strcmp(tok, n.name)) { *out |= n.bit; found = true; break; }
        }
        if (!found) return false;
    }
    return true;
}

struct Script::Step {
    uint32_t frame;
    std::vector<hs_event> events;
};
struct Script::Steps {
    std::vector<Step> list;
};

// One line into a step; false for a blank line, a comment or an unknown command.
bool Script::parse(const char* text, uint32_t now, Step* out) {
    char line[512];
    std::snprintf(line, sizeof line, "%s", text);
    if (char* hash = std::strchr(line, '#')) *hash = 0;
    const char* p = line;
    while (*p == ' ' || *p == '\t') p++;
    bool relative = *p == '+';
    if (relative) p++;
    unsigned frame;
    char cmd[16];
    int used = 0;
    if (std::sscanf(p, "%u %15s %n", &frame, cmd, &used) < 2) return false;
    const char* rest = p + used;
    Step step{relative ? now + frame : frame, {}};
    hs_event e{};
    if (!std::strcmp(cmd, "move") || !std::strcmp(cmd, "click")) {
        char which[16] = "";
        int x = 0, y = 0;
        std::sscanf(rest, "%d %d %15s", &x, &y, which);
        e.type = HS_EV_MOUSE_MOVE; e.x = x; e.y = y;
        step.events.push_back(e);
        if (!std::strcmp(cmd, "click")) {
            e.type = HS_EV_MOUSE_BUTTON;
            e.button = !std::strcmp(which, "right") ? HS_BUTTON_RIGHT : HS_BUTTON_LEFT;
            e.down = 1; step.events.push_back(e);
            e.down = 0; step.events.push_back(e);
        }
    } else if (!std::strcmp(cmd, "key")) {
        e.type = HS_EV_KEY;
        e.vk = (int)std::strtol(rest, nullptr, 0);
        e.scancode = set1_from_vk(e.vk);
        e.down = 1; step.events.push_back(e);
        e.down = 0; step.events.push_back(e);
    } else if (!std::strcmp(cmd, "text")) {
        for (const char* c = rest; *c && *c != '\n' && *c != '\r'; ++c) {
            hs_event ch{};
            ch.type = HS_EV_CHAR; ch.ch = (unsigned char)*c;
            step.events.push_back(ch);
        }
    } else if (!std::strcmp(cmd, "pad")) {
        char names[128] = "";
        int axes[4] = {0, 0, 0, 0};
        std::sscanf(rest, "%127s %d %d %d %d", names, &axes[0], &axes[1], &axes[2], &axes[3]);
        uint32_t buttons;
        if (!parse_buttons(names, &buttons)) {
            hs_log("input script: bad pad buttons '%s'", names);
            return false;
        }
        e.type = HS_EV_PAD;
        e.pad_buttons = buttons;
        for (int i = 0; i < 4; i++) e.pad_axes[i] = axes[i] < -128 ? -128 : axes[i] > 127 ? 127 : axes[i];
        step.events.push_back(e);
    } else if (!std::strcmp(cmd, "context")) {
        e.type = HS_EV_DEBUG_CONTEXT; step.events.push_back(e);
    } else if (!std::strcmp(cmd, "where")) {
        e.type = HS_EV_DEBUG_WHERE; step.events.push_back(e);
    } else if (!std::strcmp(cmd, "quit")) {
        e.type = HS_EV_QUIT; step.events.push_back(e);
    } else {
        hs_log("input script: unknown command '%s'", cmd);
        return false;
    }
    *out = std::move(step);
    return true;
}

// Keeps the steps not yet started in frame order.
void Script::add(Step&& step) {
    if (!steps_) steps_ = new Steps;
    std::vector<Step>& v = steps_->list;
    size_t at = v.size();
    while (at > nextStep_ && v[at - 1].frame > step.frame) at--;
    v.insert(v.begin() + (ptrdiff_t)at, std::move(step));
}

void Script::load(const char* path) {
    if (!path) return;
    FILE* f = std::fopen(path, "r");
    if (!f) { hs_log("input script %s: none", path); return; }
    char line[512];
    unsigned n = 0;
    while (std::fgets(line, sizeof line, f)) {
        Step step;
        if (parse(line, 0, &step)) { add(std::move(step)); n++; }
    }
    std::fclose(f);
    hs_log("input script %s: %u steps", path, n);
}

void Script::poll_live(const char* path, uint32_t frame) {
    FILE* f = std::fopen(path, "r");
    if (!f) return;
    std::fseek(f, liveOffset_, SEEK_SET);
    char line[512];
    unsigned n = 0;
    while (std::fgets(line, sizeof line, f)) {
        size_t len = std::strlen(line);
        if (!len || line[len - 1] != '\n') break;  // a line still being written: next time
        liveOffset_ += (long)len;
        Step step;
        if (parse(line, frame, &step)) {
            // The step as a script line with its absolute frame, so a live
            // session can be replayed (`input record:` lines -> a script).
            const char* rest = line;
            while (*rest == ' ' || *rest == '\t' || *rest == '+') rest++;
            while (*rest >= '0' && *rest <= '9') rest++;
            while (*rest == ' ' || *rest == '\t') rest++;
            char text[480];
            std::snprintf(text, sizeof text, "%s", rest);
            if (char* nl = std::strchr(text, '\n')) *nl = 0;
            hs_log("input record: %u %s", (unsigned)step.frame, text);
            add(std::move(step));
            n++;
        }
    }
    std::fclose(f);
    if (n) hs_log("live input: %u steps at frame %u", n, (unsigned)frame);
}

bool Script::next(uint32_t frame, hs_event* ev) {
    std::vector<Step>* v = steps_ ? &steps_->list : nullptr;
    if (!pending_ && v && nextStep_ < v->size() && frame >= (*v)[nextStep_].frame) {
        hs_log("input script: frame %u step %u", (unsigned)frame, nextStep_);
        pendingStep_ = nextStep_++;
        pendingEvent_ = 0;
        pending_ = true;
    }
    if (!pending_) return false;
    const Step& s = (*v)[pendingStep_];
    *ev = s.events[pendingEvent_++];
    if (pendingEvent_ >= s.events.size()) pending_ = false;
    return true;
}

}  // namespace hs::input
