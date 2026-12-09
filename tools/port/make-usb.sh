#!/usr/bin/env bash
# The USB stick's contents for a console (backend/ps2/usb.cpp): one folder HELLSTATION
# holding the stripped ELF and the user's own MPQs, zipped (stored, not compressed) to
# carry to another computer. Unzip at the stick's top level and run
# mass:/HELLSTATION/d2.elf from uLaunchELF. Built under <build>/export/, which git
# ignores: the MPQs are game data and never go in the repo. The MPQs are hard links.
#   tools/port/make-usb.sh [build-ps2-os]
set -euo pipefail
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
BUILD=${1:-build-ps2-os}
DATA=${D2DATA:-$HOME/d2data}
OUT="$ROOT/$BUILD/export"
rm -rf "$OUT"
mkdir -p "$OUT/HELLSTATION"
"$ROOT/tools/port/ps2.sh" mips64r5900el-ps2-elf-strip -o "$OUT/HELLSTATION/d2.elf" "$ROOT/$BUILD/d2.elf"
# Every archive but the classic cinematics (d2video.mpq), which the port can't play.
for f in "$DATA"/*.mpq; do
  name=$(basename "$f")
  [ "$(echo "$name" | tr 'A-Z' 'a-z')" = "d2video.mpq" ] && continue
  ln "$f" "$OUT/HELLSTATION/$name" 2>/dev/null || cp "$f" "$OUT/HELLSTATION/$name"
done
# The sprite pack (tools/port/make-packs.py), when it has been made.
[ -f "$DATA/hellstation.pak" ] && { ln "$DATA/hellstation.pak" "$OUT/HELLSTATION/hellstation.pak" 2>/dev/null || cp "$DATA/hellstation.pak" "$OUT/HELLSTATION/hellstation.pak"; }
(cd "$OUT" && zip -q -r -0 HellStation-USB.zip HELLSTATION)
ls -la "$OUT/HellStation-USB.zip"
