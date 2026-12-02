#!/usr/bin/env bash
# Alignment sweep over the classes (six of seven; see the Assassin's note below): on the Linux UBSan build at the PS2's
# size, a new character of each class is made by script (character create's own
# paths), enters the Rogue Encampment, opens the skill tree, the character panel,
# the inventory and the quest log (each class has its own skill tree layout and
# portrait art), walks and right-clicks once. One line a class: the class byte the
# save ended up with (so a missed portrait click shows), frames reached, reports.
#   tools/port/class-sweep.sh [class ...]     (0 Amazon 1 Sorceress 2 Necromancer
#                                              3 Paladin 4 Barbarian 5 Druid 6 Assassin)
# Needs build-linux-asan (see sanitize-sweep.sh). About seven minutes a class.
# The save folder is put aside and comes back from Save.start (or as it was) after.
set -euo pipefail
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
cd "$ROOT"
B=build-linux-asan; D="$B/run/Diablo II"
# Portraits on the character-create screen, in the scripts' 800x600 coordinates.
X=(100 626 290 521 400 720 314); Y=(330 340 330 330 300 350 330)
NAMES=(Amazon Sorceress Necromancer Paladin Barbarian Druid Assassin)
# The Assassin isn't in the default list: no point tried selects her (her portrait
# overlaps the Necromancer's, whose hit box is tested first; x 231-345 at y 250-358
# gave the Necromancer or nothing). Find her spot before adding 6.
[ $# -gt 0 ] || set -- 0 1 2 3 4 5
rm -rf "$D/Save.aside"; [ -d "$D/Save" ] && mv "$D/Save" "$D/Save.aside"
restore() {
  rm -rf "$D/Save"
  if [ -d "$D/Save.start" ]; then cp -R "$D/Save.start" "$D/Save"; rm -rf "$D/Save.aside"
  elif [ -d "$D/Save.aside" ]; then mv "$D/Save.aside" "$D/Save"; fi
  docker stop hs-sweep >/dev/null 2>&1 || true
}
trap restore EXIT
for c in "$@"; do
  rm -rf "$D/Save"; mkdir -p "$D/Save"
  S=$B/class-$c.txt
  cat > "$S" <<STEPS
700  click 400 308
1500 click ${X[$c]} ${Y[$c]}
2300 text Sweep${NAMES[$c]:0:3}
2500 click 700 555
3300 key 0x54
3400 key 0x54
3450 key 0x43
3550 key 0x43
3600 key 0x49
3700 key 0x49
3750 key 0x51
3850 key 0x51
3900 click 250 300
4000 click 520 220 right
4100 where
STEPS
  : > $B/run/hs.log
  docker rm -f hs-sweep >/dev/null 2>&1 || true
  HS_CONTAINER=hs-sweep HS_PHYS_MB=32 tools/port/run-linux.sh --build $B --seconds 3600 --script "$S" > $B/run-linux.out 2>&1 &
  game=$!
  for _ in $(seq 240); do grep -q 'input script: frame [0-9]* step 14' $B/run/hs.log 2>/dev/null && break; sleep 5; done
  sleep 15
  cp $B/run/hs.log $B/class-$c.log
  docker stop hs-sweep >/dev/null 2>&1 || true
  wait $game 2>/dev/null || true
  made=$(python3 - "$D/Save" <<'PY'
import glob, sys
f = glob.glob(sys.argv[1] + "/*.d2s")
print(open(f[0], "rb").read()[40] if f else "none")
PY
)
  echo "class $c (${NAMES[$c]}): save's class byte $made; last script step $(grep -o 'input script: frame [0-9]* step [0-9]*' $B/class-$c.log | tail -1 | awk '{print $NF}'); in town: $(grep -c 'where: player at' $B/class-$c.log); sanitizer reports: $(grep -c 'runtime error' $B/class-$c.log || true); halts: $(grep -c 'HellStation stopped\|HellStation CRASH\|fatal signal' $B/class-$c.log || true)"
  grep 'runtime error' $B/class-$c.log | sort -u | head -20 || true
done
