#!/usr/bin/env python3
"""Name the functions in a profiler run (a build with -DHS_PS2_PROFILE=ON writes
prof.bin beside the ELF: backend/ps2/profiler.cpp).

  tools/port/prof-report.py build-ps2-osprof/d2.elf build-ps2-osprof/run/prof.bin [first frame [last frame]]

Prints, for the reports in the frame range, the share of samples by function, and the
share outside the program (the kernel: mostly the EE idle, waiting for the IOP).
"""
import struct, subprocess, sys
from collections import Counter

elf, path = sys.argv[1], sys.argv[2]
lo = int(sys.argv[3]) if len(sys.argv) > 3 else 0
hi = int(sys.argv[4]) if len(sys.argv) > 4 else 1 << 30
data = open(path, "rb").read()
at, total, outside, buckets = 0, 0, 0, Counter()
while at + 16 <= len(data):
    frame, t, o, n = struct.unpack_from("<4I", data, at)
    at += 16
    pairs = struct.unpack_from("<%dI" % (2 * n), data, at)
    at += 8 * n
    if lo <= frame <= hi:
        total += t
        outside += o
        for i in range(n): buckets[pairs[2 * i]] += pairs[2 * i + 1]
if not total: sys.exit("no reports in that range")
# nm once, then a search per bucket: quicker than addr2line for thousands of addresses.
syms = []
out = subprocess.run(["tools/port/ps2.sh", "mips64r5900el-ps2-elf-nm", "-C", "-n", "--defined-only", elf],
                     capture_output=True, text=True).stdout
for line in out.splitlines():
    p = line.split(None, 2)
    if len(p) == 3 and p[1] in "tTwW":
        syms.append((int(p[0], 16), p[2]))
import bisect
addrs = [a for a, _ in syms]
funcs = Counter()
for b, c in buckets.items():
    i = bisect.bisect_right(addrs, b) - 1
    funcs[syms[i][1] if i >= 0 else hex(b)] += c
print("%d samples (about %.1f s): %.1f%% outside the program" % (total, total / 998.0, 100.0 * outside / total))
for name, c in funcs.most_common(40):
    print("%5.1f%%  %s" % (100.0 * c / total, name[:110]))
