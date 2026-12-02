#!/bin/sh
# Fail if a wrap in cmake/port.cmake's HS_PORT_WRAPS didn't take: every wrap renames
# a symbol to hs_orig_<symbol>, so that name has to be in the linked binary. A wrap
# whose symbol isn't in the object changes nothing and says nothing (2026-12-02: one
# function's link name differs on i686, and its hook was never installed there).
#   tools/port/check-wraps.sh <nm> <binary>
# An entry named for the other target's mangling is excused when its twin (the same
# name without the i686 "U7stdcall" qualifiers) is present.
set -eu
NM=$1; BIN=$2
syms=$("$NM" "$BIN" | awk '{print $NF}' | grep '^hs_orig_' | sort -u)
missing=""
for s in $(awk '/^set\(HS_PORT_WRAPS/ {on=1; next} on && /^\)/ {exit} on' cmake/port.cmake | sed -n 's/^ *"[^"|]*|[^"|]*|\([^"]*\)".*/\1/p'); do
  echo "$syms" | grep -qx "hs_orig_$s" && continue
  twin=$(echo "$s" | sed 's/U7stdcall//g')
  found=0
  for t in $(echo "$syms" | sed 's/U7stdcall//g'); do [ "$t" = "hs_orig_$twin" ] && found=1 && break; done
  [ $found = 1 ] || missing="$missing $s"
done
if [ -n "$missing" ]; then
  echo "check-wraps: these wraps changed nothing (no hs_orig_ symbol in $BIN; wrong link name or file?):" >&2
  for s in $missing; do echo "  $s" >&2; done
  exit 1
fi
echo "check-wraps: ok"
