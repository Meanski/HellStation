#!/usr/bin/env bash
# Turn the HS-FRAME lines of a crash log into function and file:line.
#   tools/port/symbolize.sh <log> [binary]   (run inside tools/port/linux-i386.sh)
#   tools/port/symbolize.sh <log> build-ps2-os/d2.elf   (run inside tools/port/ps2.sh:
#       the PS2 crash report's frames, backend/ps2/crash.cpp; d2.elf in the build
#       dir keeps its symbols, the copy in run/ is stripped)
set -euo pipefail
LOG=$1; BIN=${2:-build-linux/d2}
case "$BIN" in *.elf) A2L=mips64r5900el-ps2-elf-addr2line ;; *) A2L=i686-linux-gnu-addr2line ;; esac
# Each "HellStation backtrace"/"fatal signal" header starts a new stack.
awk '/HellStation backtrace/ {print "== " $0; next} /HS-FRAME/ {print $2}' "$LOG" | while read -r a b; do
  if [ "$a" = "==" ]; then echo "$a $b"; else
    $A2L -f -C -p -e "$BIN" "0x$a" | sed 's|/src/||; s| (discriminator [0-9]*)||'; fi
done
