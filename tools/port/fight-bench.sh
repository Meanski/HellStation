#!/usr/bin/env bash
# The fight benchmark: replays tools/port/scripts/fight-bench.txt in a seeded game
# (the same map and monsters every run) and reports the fight's time.
#   tools/port/fight-bench.sh [--build build-ps2-os] [--runs 2]
# Needs the owner's save in <build>/run/hsroot. A run takes about 6 minutes. The
# fight section is frames 1,000-3,750: its time is the sum of the frame report's
# windows there. Two runs of one build were 7% apart (PORTING_LOG, 2026-11-28):
# compare builds on two or more runs each.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD=build-ps2-os; RUNS=2
while [ $# -gt 0 ]; do
  case $1 in --build) BUILD=$2; shift 2 ;; --runs) RUNS=$2; shift 2 ;; *) echo "unknown: $1"; exit 2 ;; esac
done
cd "$ROOT"
SCRIPT=tools/port/scripts/fight-bench.txt
LAST=$(grep -cv '^#' $SCRIPT); LAST=$((LAST - 1))
echo "-seed 1234567" > $BUILD/run/hs_args.txt
for r in $(seq "$RUNS"); do
  : > $BUILD/run/hs.log
  tools/port/run-pcsx2.sh --build $BUILD --seconds 900 --script $SCRIPT > /dev/null 2>&1 &
  for i in $(seq 300); do grep -q "input script: frame [0-9]* step $LAST\$" $BUILD/run/hs.log 2>/dev/null && break; sleep 3; done
  sleep 20
  cp $BUILD/run/hs.log $BUILD/run/bench$r.log
  tools/port/stop-pcsx2.sh > /dev/null 2>&1
  wait
  awk -v r=$r '/^frame [0-9]+: avg/ { f = $2 + 0; ms = $4 + 0; if (f > 1000 && f <= 3750) t += ms * 250 }
               END { printf "run %d: fight %.1f s\n", r, t / 1000 }' $BUILD/run/bench$r.log
done
rm -f $BUILD/run/hs_args.txt
