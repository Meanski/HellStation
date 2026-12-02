#!/usr/bin/env bash
# Alignment sweep: every misaligned load or store is an address-error crash on
# a real PS2 (PCSX2 reads wrong data quietly instead), so the Linux UBSan build
# plays the PS2's path and reports each site once in <build>/run/hs.log.
#   tools/port/sanitize-sweep.sh [hunts]       (default 10)
#   PAD=1 tools/port/sanitize-sweep.sh [hunts] plays by pad steps (tools/port/paddrive.py):
#                                              the controller's world, NPC, waypoint and panel paths
#   TOWN=1 tools/port/sanitize-sweep.sh        the stash and two vendors' Trade screens by pad
#   ACTS=1 tools/port/sanitize-sweep.sh [hunts] every act: its town, then a field area by waypoint
#                                              with [hunts] rounds of fighting (drive.py acts)
# Needs build-linux-asan, configured with -DREDIVIVUS_PORT_SANITIZE=ON (AGENTS.md)
# and -g1 (line tables; the full debug link runs out of Docker's memory), and a
# save in build-linux-asan/run/Diablo II/Save/ with a Sorceress as drive.py
# expects (copy it from a PS2 run folder's hsroot, ideally into Save.start: see
# below). Runs at the PS2's 640x480
# (HS_PHYS_MB=32): load the save, Act 1 waypoint to the Black Marsh, fight.
set -euo pipefail
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
cd "$ROOT"
B=build-linux-asan; N=${1:-10}
# The game saves as it goes, and a run that ends in another act leaves a save that
# starts there: a folder "Save.start" beside Save, if there is one, is copied over it
# first, so every run starts from the same place.
if [ -d "$B/run/Diablo II/Save.start" ]; then
  rm -rf "$B/run/Diablo II/Save"; cp -R "$B/run/Diablo II/Save.start" "$B/run/Diablo II/Save"
fi
export HS_FPS=${HS_FPS:-10}  # paddrive.py waits by frames; the UBSan build runs slower than 25
# Cleared here, not only by run-linux.sh in the background: the wait below
# would otherwise find the last run's "step 4" and start driving at the menu.
: > $B/run/hs.log
docker rm -f hs-sweep >/dev/null 2>&1 || true
HS_CONTAINER=hs-sweep HS_PHYS_MB=32 tools/port/run-linux.sh --build $B --seconds 3600 --script tools/port/scripts/load-save-normal.txt \
  > $B/run-linux.out 2>&1 &
game=$!
# The script's last step (index 4) closes the character panel in town.
for _ in $(seq 360); do grep -q 'input script: frame [0-9]* step 4' $B/run/hs.log 2>/dev/null && break; sleep 5; done
grep -q 'step 4' $B/run/hs.log || { echo "the game never reached town; see $B/run/hs.log" >&2; exit 1; }
sleep 20
if [ "${PAD:-}" = 1 ]; then
  HSB=$B python3 tools/port/paddrive.py npc 155 > $B/npc.out 2>&1 || true
  HSB=$B python3 tools/port/paddrive.py wp > $B/wp.out 2>&1
  HSB=$B python3 tools/port/paddrive.py hunt "$N" > $B/hunt.out 2>&1 || true
  HSB=$B python3 tools/port/paddrive.py loot 4 > $B/loot.out 2>&1 || true
  # The panels: inventory + character, hop, page to the skill tree and back, the skill list.
  tools/port/live.sh --build $B "+5 pad select" "+7 pad none" "+40 pad right" "+42 pad none" "+60 pad up" \
    "+62 pad none" "+80 pad r1" "+82 pad none" "+130 pad down" "+132 pad none" "+150 pad circle" "+152 pad none" \
    "+190 pad l1" "+192 pad l1+l2" "+194 pad none" "+240 pad right" "+242 pad none" "+260 pad start" "+262 pad none"
  sleep 40
  echo "pad rounds on a monster: $(grep -c '^held cross' $B/hunt.out || true); panel focus moves: $(grep -c 'pad: panel focus' $B/run/hs.log || true); sanitizer reports: $(grep -c 'runtime error' $B/run/hs.log || true)"
elif [ "${TOWN:-}" = 1 ]; then
  # Town business by pad: the stash, then two vendors' Trade screens (sell, buy, tabs).
  HSB=$B python3 tools/port/paddrive.py stash > $B/stash.out 2>&1 || true
  HSB=$B python3 tools/port/paddrive.py vendor 154 > $B/vendor1.out 2>&1 || true
  HSB=$B python3 tools/port/paddrive.py vendor 148 > $B/vendor2.out 2>&1 || true
  echo "town: stash quick moves $(grep -c 'pad: quick move' $B/stash.out || true); shops opened $(cat $B/vendor1.out $B/vendor2.out | grep -c -- '-> panel' || true); panel focus moves: $(grep -c 'pad: panel focus' $B/run/hs.log || true); sanitizer reports: $(grep -c 'runtime error' $B/run/hs.log || true)"
  tail -2 $B/vendor1.out; tail -2 $B/vendor2.out
elif [ "${ACTS:-}" = 1 ]; then
  HSB=$B python3 tools/port/drive.py acts "$N" > $B/acts.out 2>&1 || true
  echo "acts: $(grep -c 'arrived' $B/acts.out || true) arrivals, $(grep -c '^attacked' $B/acts.out || true) attacks; sanitizer reports: $(grep -c 'runtime error' $B/run/hs.log || true)"
  grep -v '^  ' $B/acts.out | tail -3
else
  HSB=$B python3 tools/port/drive.py wp > $B/wp.out 2>&1
  HSB=$B python3 tools/port/drive.py hunt "$N" > $B/hunt.out 2>&1
  echo "attacks: $(grep -c '^attacked' $B/hunt.out || true); sanitizer reports: $(grep -c 'runtime error' $B/run/hs.log || true)"
fi
grep 'runtime error' $B/run/hs.log || true
# The game runs in the container named above: stop that one only.
docker stop hs-sweep >/dev/null 2>&1 || true
wait $game 2>/dev/null || true
