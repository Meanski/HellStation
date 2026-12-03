#!/usr/bin/env python3
"""Drive a running PS2 build from the host with live.sh and the in-game `where` command.

  HSB=build-ps2-os tools/port/drive.py wp        # walk to the Act 1 town waypoint, take it to the Black Marsh
  HSB=build-ps2-os tools/port/drive.py hunt 20   # teleport to the nearest monsters and cast at them, 20 rounds
  HSB=build-ps2-os tools/port/drive.py hop 5      # town to town by waypoint, Act 1 to Act 5
  HSB=build-ps2-os tools/port/drive.py field 3 10 # from Act 3's town (a save that starts there) to its field area, 10 rounds
  HSB=build-ps2-os tools/port/drive.py acts 3     # each act's town, then a field area with 3 rounds of
                                                  # fighting, by waypoint (needs Normal's waypoints)

Start the game first, e.g. tools/port/run-pcsx2.sh --build build-ps2-os --seconds 1200 \
  --script tools/port/scripts/load-save-normal.txt (needs a save with a Sorceress: Teleport on the
right button, an attack on the left). Prints the last memory lines after each round.
"""
import math, os, re, subprocess, sys, time
ROOT = subprocess.run(["git", "-C", os.path.dirname(os.path.abspath(__file__)), "rev-parse", "--show-toplevel"], capture_output=True, text=True).stdout.strip(); B = os.environ.get("HSB", "build-ps2-os"); LOG = ROOT + "/" + B + "/run/hs.log"
def log(): return open(LOG, errors="replace").read()
def send(*steps):
    # Wait until the game has read them: it reads live.txt every so many frames,
    # so at a low frame rate two sends a few seconds apart would land together.
    n = log().count("live input:")
    subprocess.run([ROOT + "/tools/port/live.sh", "--build", B, *steps], check=True, stdout=subprocess.DEVNULL)
    t = time.time()
    while log().count("live input:") <= n and time.time() - t < 120: time.sleep(0.5)
def where(delay=5, timeout=300):  # act loads can take minutes
    n = log().count("where: player"); send(f"+{delay} where"); t = time.time()
    while log().count("where: player") <= n:
        if "HellStation stopped" in log() or "HellStation CRASH" in log(): sys.exit("where: the game has stopped (see hs.log)")
        if time.time() - t > timeout: sys.exit("where: no answer (game stalled?)")
        time.sleep(1)
    time.sleep(1.5)
    block = log().rsplit("where: player", 1)[1]
    units = []
    for m in re.finditer(r"where: (\w+) (\d+) at ([+-]\d+),([+-]\d+) -> click (-?\d+) (-?\d+)", block):
        units.append((m[1], int(m[2]), int(m[3]), int(m[4]), int(m[5]), int(m[6])))
    return units
def toward(sx, sy, r):
    dx, dy = sx - 320, sy - 232; d = math.hypot(dx, dy) or 1
    k = min(1.0, r / d); return int(320 + dx * k), int(232 + dy * k)
def walk_to(kind, cls, button="", r=190, hop=80):
    for _ in range(12):
        u = [x for x in where() if x[0] == kind and x[1] == cls]
        if not u: sys.exit(f"no {kind} {cls} in range")
        _, _, dx, dy, sx, sy = min(u, key=lambda x: abs(x[2]) + abs(x[3]))
        if 40 <= sx <= 600 and 40 <= sy <= 420: return sx, sy
        x, y = toward(sx, sy, r)
        send(f"+5 move {x} {y}", f"+17 click {x} {y}{button}"); time.sleep(hop / 25)
    sys.exit("could not reach it")
def mem(): return [l for l in log().splitlines() if l.startswith(("mem f", "heap:", "sprite cache: gave", "sprite cache: held", "VirtualAlloc"))][-3:]
# Waits are in seconds at 25 FPS; a slower build (the UBSan one) sets HS_FPS.
SLOW = 25 / float(os.environ.get("HS_FPS", "25"))
cmd = sys.argv[1]
if cmd == "wp":
    sx, sy = walk_to("object", 119)
    send(f"+5 move {sx} {sy-4}", f"+17 click {sx} {sy-4}", "+90 move 125 219", "+102 click 125 219")
    time.sleep(12); where(); print("\n".join(mem()))
# The waypoint list at 640x480: act tabs along the top, destinations down the left.
WP_TAB_X = [37, 98, 160, 224, 285]; WP_TAB_Y = 16
def wp_row(k): return 125, 78 + 35 * k
# Town waypoints (objects.txt classes), then whatever waypoint is nearest: one
# taken to a field area leaves the player standing beside it.
TOWN_WP = {1: 119, 2: 156, 3: 237, 4: 398, 5: 429}
def open_wp(cls=None):
    """Click a waypoint: class `cls`, else the nearest object (returns its class)."""
    objs = [x for x in where() if x[0] == "object"]
    if not objs: sys.exit("no objects near")
    if cls is None: cls = min(objs, key=lambda x: abs(x[2]) + abs(x[3]))[1]
    sx, sy = walk_to("object", cls)
    send(f"+5 move {sx} {sy-4}", f"+17 click {sx} {sy-4}"); time.sleep(4 * SLOW)
    return cls
def player_pos():
    where(); m = re.findall(r"where: player at (-?\d+),(-?\d+)", log())
    return (int(m[-1][0]), int(m[-1][1])) if m else None
def take_wp(act, row):
    """Pick act `act`'s destination `row` in the open list; wait until the player is elsewhere."""
    before = player_pos()
    tx, ty = WP_TAB_X[act - 1], WP_TAB_Y; rx, ry = wp_row(row)
    send(f"+5 move {tx} {ty}", f"+17 click {tx} {ty}", f"+45 move {rx} {ry}", f"+57 click {rx} {ry}")
    t = time.time()
    while time.time() - t < 120 * SLOW:
        time.sleep(3 * SLOW); now = player_pos()
        if now and before and abs(now[0] - before[0]) + abs(now[1] - before[1]) > 100: break
    else: sys.exit(f"waypoint to act {act} row {row}: the player didn't move")
    time.sleep(3 * SLOW)  # let the level settle before looking around
def go_back(pos):
    """Teleport back to `pos` (from player_pos): a hunt can leave the waypoint out of where's range."""
    for _ in range(45):
        now = player_pos()
        if not now: sys.exit("go back: no player")
        dx, dy = pos[0] - now[0], pos[1] - now[1]
        if abs(dx) + abs(dy) < 8: return
        x, y = toward(320 + (dx - dy) * 16, 232 + (dx + dy) * 8, 190)
        send(f"+5 move {x} {y}", f"+17 click {x} {y} right"); time.sleep(3 * SLOW)
    sys.exit(f"go back: still {dx},{dy} away")
def hunt(rounds, attacks=None):
    """`rounds` steps of fighting. With `attacks`, go on until that many attacks have landed
    (a step that only closes the distance doesn't count), for at most 3 * attacks + 8 steps:
    the acts route used to spend its two rounds teleporting and never fought."""
    landed = 0; lost = 0
    for i in range(rounds if attacks is None else 3 * attacks + 8):
        if attacks is not None and landed >= attacks: break
        mons = [x for x in where() if x[0] == "monster" and x[1] != 338]
        if not mons:
            if attacks is None or lost >= 4: print("no monsters near"); break
            lost += 1  # look for some: a teleport to the right
            send("+5 move 510 232", "+17 click 510 232 right"); time.sleep(3 * SLOW); print("no monsters near: teleported on")
            continue
        _, cls, dx, dy, sx, sy = min(mons, key=lambda x: abs(x[2]) + abs(x[3]))
        if 40 <= sx <= 600 and 40 <= sy <= 420:
            steps = []
            for k in range(4): steps += [f"+{5+k*30} move {sx+k} {sy-24}", f"+{17+k*30} click {sx+k} {sy-24}"]
            send(*steps); time.sleep(6 * SLOW); print(f"attacked monster {cls} at {sx},{sy}"); landed += 1
        else:
            x, y = toward(sx, sy, 190)
            send(f"+5 move {x} {y}", f"+17 click {x} {y} right"); time.sleep(3 * SLOW); print(f"teleported toward monster {cls} ({dx},{dy})")
        print("  " + "\n  ".join(l[:120] for l in mem()))
if cmd == "hop":
    # Town to town by waypoint, no field area: act 1 -> 2 -> ... -> N.
    last = int(sys.argv[2]) if len(sys.argv) > 2 else 5
    for act in range(1, last):
        open_wp(TOWN_WP[act]); take_wp(act + 1, 0); print(f"act {act + 1} town: arrived")
        print("  " + "\n  ".join(l[:120] for l in mem()))
elif cmd == "hunt":
    hunt(int(sys.argv[2]) if len(sys.argv) > 2 else 3)
elif cmd == "field":
    # From the town of act N (the save starts there): its list's second destination, then fight.
    # The town's waypoint has to be in where's range of the start point: Act 1's is,
    # Act 3's isn't (the docks are 120 tiles south of it).
    act = int(sys.argv[2]); rounds = int(sys.argv[3]) if len(sys.argv) > 3 else 3
    open_wp(TOWN_WP[act]); take_wp(act, 1); print(f"act {act} field: arrived")
    print("  " + "\n  ".join(l[:120] for l in mem()))
    hunt(rounds, attacks=rounds)
elif cmd == "acts":
    # Each act's town, then its list's second destination (Cold Plains, Sewers
    # Level 2, Spider Forest, City of the Damned, Frigid Highlands): fight, walk
    # back to the waypoint arrived at, on to the next act's town.
    rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 3; field_wp = None
    for act in range(1, 6):
        if act > 1:
            go_back(field_pos); open_wp(field_wp); take_wp(act, 0); print(f"act {act} town: arrived")
        open_wp(TOWN_WP[act]); take_wp(act, 1); field_pos = player_pos()
        field_wp = [x for x in where() if x[0] == "object"]
        field_wp = min(field_wp, key=lambda x: abs(x[2]) + abs(x[3]))[1] if field_wp else None
        print(f"act {act} field: arrived (waypoint object {field_wp})")
        print("  " + "\n  ".join(l[:120] for l in mem()))
        hunt(rounds, attacks=rounds)
