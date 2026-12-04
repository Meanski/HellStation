#!/usr/bin/env bash
# Boot the PS2 build on a console running ps2link (docs/port/hardware.md, route A).
#   tools/port/run-ps2link.sh --ip <console> [--build build-ps2-os] [--seconds N] [--script steps.txt]
#                             [--crash-test trap|break|fetch|load]
# Stages <build>/run/ as run-pcsx2.sh does (the stripped ELF, data/ -> $D2DATA,
# hsroot/ for saves, input.txt, an empty live.txt), then runs ps2client from that
# folder: ps2link's host: is ps2client's working directory, so the game reads
# data/, writes hs.log and takes live.sh/drive.py steps exactly as under PCSX2.
# ps2client serves host: only while it runs: --seconds (default 600) is how long
# the game has its files. The game's stdout goes to
# <run>/ps2client.log as well as here. The console is reset to ps2link at the end.
# PS2_IP can stand in for --ip.
#
# ps2client must be a native macOS build: the console opens connections back to
# it, which a container behind Docker Desktop's NAT likely won't get. Build it once from
# github.com/ps2dev/ps2client (make; put bin/ps2client on PATH).
#
# ps2client's -t is an idle timeout (seconds without console output or host:
# requests; read from its source), and the game logs every few seconds, so the
# run's length is kept here: ps2client is stopped after --seconds, or stops
# itself after 120 quiet seconds (a console that hung or lost the network).
#
# Not run against a console yet (none arrived when this was written). Unchecked:
# whether host: follows the data/ symlink (PCSX2's does).
set -euo pipefail
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
IP=${PS2_IP:-}; BUILD=build-ps2-os; SECS=600; SCRIPT=""; CRASH=""
while [ $# -gt 0 ]; do
  case "$1" in
    --ip) IP=$2; shift 2 ;;
    --build) BUILD=$2; shift 2 ;;
    --seconds) SECS=$2; shift 2 ;;
    --script) SCRIPT=$2; shift 2 ;;
    --crash-test) CRASH=$2; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
[ -n "$IP" ] || { echo "the console's address: --ip <address> or PS2_IP" >&2; exit 2; }
command -v ps2client >/dev/null || { echo "ps2client isn't on PATH: build it natively (see this script's header)" >&2; exit 1; }

RUN="$ROOT/$BUILD/run"
mkdir -p "$RUN/hsroot"
ln -sfn "${D2DATA:-$HOME/d2data}" "$RUN/data"
if [ -n "$SCRIPT" ]; then cp "$SCRIPT" "$RUN/input.txt"; else rm -f "$RUN/input.txt"; fi
if [ -n "$CRASH" ]; then echo "$CRASH" > "$RUN/crash-test"; else rm -f "$RUN/crash-test"; fi
rm -f "$RUN/log-to-card"
: > "$RUN/live.txt"
"$ROOT/tools/port/ps2.sh" mips64r5900el-ps2-elf-strip -o "$BUILD/run/d2.elf" "$BUILD/d2.elf"

cd "$RUN"
# ps2link must be up and answering (a reset sent here, to stop a game still
# running, left a freshly started ps2link not answering on the first console run:
# it takes longer than a few seconds to come back). Restart it by hand if not.
ps2client -h "$IP" -t 20 ping || { echo "ps2link at $IP isn't answering: start it again on the console" >&2; exit 1; }
echo "booting $BUILD on $IP for ${SECS}s; log: $RUN/hs.log"
ps2client -h "$IP" -t 120 execee host:d2.elf > "$RUN/ps2client.log" 2>&1 &
CLIENT=$!
tail -f "$RUN/ps2client.log" & TAIL=$!
( sleep "$SECS"; kill "$CLIENT" 2>/dev/null ) & TIMER=$!
wait "$CLIENT" 2>/dev/null || true
kill "$TIMER" "$TAIL" 2>/dev/null || true
ps2client -h "$IP" -t 5 reset >/dev/null 2>&1 || true
grep -q "HellStation CRASH\|HellStation stopped" "$RUN/hs.log" 2>/dev/null &&
  echo "it stopped; frames: tools/port/ps2.sh tools/port/symbolize.sh $BUILD/run/hs.log $BUILD/d2.elf"
exit 0
