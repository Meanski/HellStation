#!/usr/bin/env python3
"""Play a running build with pad steps only (the controller's in-game check, docs/port/controller.md
step 3): walk with the left stick, act with cross. The game's `where` step says where things are;
the controller's own log ("pad: target ...") says what the soft target picked.

  HSB=build-ps2-os tools/port/paddrive.py wp         # stick to the Act 1 town waypoint, cross, Black Marsh by D-pad
  HSB=build-ps2-os tools/port/paddrive.py hunt 10    # 10 rounds: stick toward the nearest monster, hold cross
  HSB=build-ps2-os tools/port/paddrive.py loot       # pick up what the soft target finds on the ground
  HSB=build-ps2-os tools/port/paddrive.py npc 150    # walk to a monstats NPC class (150 Kashya, 155 Warriv), talk, leave
  HSB=build-ps2-os tools/port/paddrive.py stash      # open the town stash (object 267), square the focused item across and back
  HSB=build-ps2-os tools/port/paddrive.py vendor 154 # talk to a vendor (154 Charsi, 148 Akara), Trade: sell, buy, page tabs, leave

Start the game first (run-pcsx2.sh or run-linux.sh with --script pad-town.txt / load-save-normal.txt).
"""
import math, os, re, subprocess, sys, time
ROOT = subprocess.run(["git", "-C", os.path.dirname(os.path.abspath(__file__)), "rev-parse", "--show-toplevel"],
                      capture_output=True, text=True).stdout.strip()
B = os.environ.get("HSB", "build-ps2-os")
LOG = ROOT + "/" + B + "/run/hs.log"
FPS = float(os.environ.get("HS_FPS", "25"))  # rough frames per second, for waits


def log(): return open(LOG, errors="replace").read()
def send(*steps): subprocess.run([ROOT + "/tools/port/live.sh", "--build", B, *steps], check=True, stdout=subprocess.DEVNULL)
def wait_frames(n): time.sleep(n / FPS + 1.2)  # live.txt is read about once a second


def where(timeout=150):
    n = log().count("where: player"); send("+3 where"); t = time.time()
    while log().count("where: player") <= n:
        if time.time() - t > timeout: sys.exit("where: no answer (game stalled?)")
        time.sleep(1)
    time.sleep(1.5)
    block = log().rsplit("where: player", 1)[1]
    return [(m[1], int(m[2]), int(m[3]), int(m[4]))
            for m in re.finditer(r"where: (\w+) (\d+) at ([+-]\d+),([+-]\d+)", block)]


def stick(dx, dy, mag=110):
    """The stick deflection toward a map offset (subtiles): the screen is isometric."""
    sx, sy = dx - dy, (dx + dy) / 2
    d = math.hypot(sx, sy) or 1
    return int(sx / d * mag), int(sy / d * mag)


def last_target():
    m = re.findall(r"pad: target (\w+) (\d+) \(guid (\d+)\)", log())
    return m[-1] if m else None


def press(button, hold=2, at=5):
    send(f"+{at} pad {button}", f"+{at + hold} pad none")


def walk_to(kind, cls, near=5, hops=25):
    for _ in range(hops):
        u = [x for x in where() if x[0] == kind and x[1] == cls]
        if not u: sys.exit(f"no {kind} {cls} in range")
        _, _, dx, dy = min(u, key=lambda x: abs(x[2]) + abs(x[3]))
        dist = math.hypot(dx, dy)
        if dist <= near: return dx, dy
        frames = max(6, min(40, int((dist - near / 2) * 1.2)))
        lx, ly = stick(dx, dy)
        send(f"+5 pad none {lx} {ly}", f"+{5 + frames} pad none")
        wait_frames(frames + 10)
    sys.exit(f"could not reach {kind} {cls}")


def face(dx, dy):
    """Point the stick at an offset for a moment (the cone looks that way), then let go."""
    lx, ly = stick(dx, dy, 60)
    send(f"+5 pad none {lx} {ly}", "+7 pad none")
    wait_frames(10)


cmd = sys.argv[1] if len(sys.argv) > 1 else ""
if cmd == "wp":
    dx, dy = walk_to("object", 119, near=12)
    face(dx, dy)
    t = last_target(); print("target:", t)
    if not t or t[:2] != ("object", "119"): sys.exit("the waypoint isn't the target")
    press("cross"); wait_frames(150)  # the game walks there and opens it
    if "context world -> panel" not in log().rsplit("pad: target", 1)[-1]: print("waypoint list did not open?")
    send(*[f"+{5 + 6 * i} pad down" if j == 0 else f"+{7 + 6 * i} pad none" for i in range(4) for j in (0, 1)])
    wait_frames(40)
    press("cross"); wait_frames(300)
    print([x for x in where() if x[0] == "monster"][:8])
elif cmd == "hunt":
    # Classes the soft target never takes as a monster (the mercenary, critters, NPCs) are
    # learnt as the hunt goes: faced from near and not picked, they're skipped.
    skip = {338}
    kills = 0
    for i in range(int(sys.argv[2]) if len(sys.argv) > 2 else 3):
        mons = [x for x in where() if x[0] == "monster" and x[1] not in skip]
        if not mons: print("no monsters near"); break
        _, cls, dx, dy = min(mons, key=lambda x: math.hypot(x[2], x[3]))
        if math.hypot(dx, dy) > 12:
            lx, ly = stick(dx, dy); f = max(6, min(30, int(math.hypot(dx, dy) - 8)))
            send(f"+5 pad none {lx} {ly}", f"+{5 + f} pad none"); wait_frames(f + 10)
            print(f"walked toward monster {cls} ({dx},{dy})"); continue
        face(dx, dy)
        t = last_target()
        if not t or t[0] != "monster":
            print(f"monster {cls} at ({dx},{dy}) isn't the target ({t}): skipping its class"); skip.add(cls); continue
        send("+5 pad cross", "+80 pad none"); wait_frames(90)
        kills += 1
        print(f"held cross on monster {cls} at ({dx},{dy}); target {t}")
    print("rounds with a monster targeted:", kills)
elif cmd == "loot":
    for i in range(int(sys.argv[2]) if len(sys.argv) > 2 else 3):
        send("+5 pad r3", "+30 pad none"); wait_frames(35)  # hold R3: items only
        t = last_target(); print("target:", t)
        if not t or t[0] != "item": print("no item targeted"); break
        n = log().count("pad: target")
        send("+5 pad r3", "+16 pad r3+cross", "+19 pad r3", "+90 pad none"); wait_frames(95)
elif cmd == "npc":
    cls = int(sys.argv[2])
    dx, dy = walk_to("monster", cls, near=12)
    face(dx, dy); print("target:", last_target())
    press("cross"); wait_frames(120)
    press("cross"); wait_frames(40)    # skip the speech, if any
    # Leave: circle chooses Cancel, once per menu level (an NPC already met has no
    # speech to skip, so the second cross opened his topics: two levels to back out of).
    for _ in range(3):
        ctx = [l for l in log().splitlines() if l.startswith("pad: context")]
        if not ctx or not ctx[-1].endswith("-> npcdialog"): break
        press("circle"); wait_frames(40)
    print("\n".join(l for l in log().splitlines()[-400:] if l.startswith("pad: context")))
elif cmd == "vendor":
    # Talk to a vendor (Act 1: Charsi 154, Akara 148, Gheed 147), open Trade (the menu's
    # focus starts there), sell the bag's focused item, cross to the vendor's grid and
    # buy what is under the focus, page its tabs, buy again, leave.
    cls = int(sys.argv[2])
    dx, dy = walk_to("monster", cls, near=12)
    face(dx, dy); print("target:", last_target())
    def ctx():
        c = [l for l in log().splitlines() if l.startswith("pad: context")]
        return c[-1].rsplit("-> ", 1)[-1] if c else ""
    for _ in range(4):                      # speech, if any, then the menu, then Trade
        if ctx().startswith("panel"): break
        press("cross"); wait_frames(90)
    if not ctx().startswith("panel"): sys.exit(f"the shop didn't open (context {ctx()})")
    press("square"); wait_frames(40)        # sell from the bag
    for _ in range(11): press("left"); wait_frames(12)   # over the edge to the vendor's grid
    press("cross"); wait_frames(50)         # buy
    for _ in range(3):
        press("r1"); wait_frames(30)        # next tab
        press("down"); wait_frames(12)
    press("cross"); wait_frames(50)         # buy from that tab
    press("l1"); wait_frames(30)
    for _ in range(3):
        if not ctx().startswith(("panel", "npcdialog")): break
        press("circle"); wait_frames(40)
    print("\n".join(l for l in log().splitlines()[-600:] if l.startswith(("pad: context", "pad: quick move", "pad: panel focus")))[-1500:])
elif cmd == "stash":
    dx, dy = walk_to("object", 267, near=12)
    face(dx, dy); t = last_target(); print("target:", t)
    if not t or t[:2] != ("object", "267"): sys.exit("the stash isn't the target")
    press("cross"); wait_frames(120)
    moves = log().count("pad: quick move")
    press("square"); wait_frames(40)       # the bag's focused item to the stash
    press("square"); wait_frames(40)       # the focus stays on that cell; whatever is there goes back
    print("\n".join(l for l in log().splitlines()[-300:] if l.startswith(("pad: quick move", "pad: panel focus")))[-1200:])
else:
    sys.exit(__doc__)
