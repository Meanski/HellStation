#!/usr/bin/env python3
"""Test fixture for the controller's level-up paths: writes a copy of a save with unspent
stat and skill points (and, optionally, gold in the bag and the stash), so the character
panel's "+" buttons and the skill tree's Learn have something to spend.

  tools/port/d2s-points.py in.d2s out.d2s [statpts=20] [newskills=5] [gold] [stash gold]

Use it on a throwaway character in a test run folder (as build-ps2-pad/run/hsroot was made
from the Linux test save); never on a save you care about, and never commit a save.
Rewrites the stats section, the file size and the checksum; nothing else."""
import struct, sys
BITS = {0:10,1:10,2:10,3:10,4:10,5:8,6:21,7:21,8:21,9:21,10:21,11:21,12:7,13:32,14:25,15:25}
d = bytearray(open(sys.argv[1], 'rb').read())
gf = d.index(b'gf', 765 - 2); end = d.index(b'if', gf)
bits = int.from_bytes(d[gf + 2:end], 'little'); pos = 0; stats = {}
def take(n):
    global pos
    v = (bits >> pos) & ((1 << n) - 1); pos += n; return v
while True:
    i = take(9)
    if i == 0x1FF: break
    stats[i] = take(BITS[i])
print('class', d[40], 'level', d[43], 'name', bytes(d[20:36]).split(b'\0')[0], 'stats', stats)
stats[4] = int(sys.argv[3]) if len(sys.argv) > 3 else 20
stats[5] = int(sys.argv[4]) if len(sys.argv) > 4 else 5
if len(sys.argv) > 5: stats[14] = int(sys.argv[5])
if len(sys.argv) > 6: stats[15] = int(sys.argv[6])
out = 0; n = 0
for i in sorted(stats):
    out |= i << n; n += 9
    out |= stats[i] << n; n += BITS[i]
out |= 0x1FF << n; n += 9
blob = out.to_bytes((n + 7) // 8, 'little')
d[gf + 2:end] = blob
struct.pack_into('<I', d, 8, len(d)); struct.pack_into('<I', d, 12, 0)
c = 0
for b in d: c = (((c << 1) | (c >> 31)) + b) & 0xFFFFFFFF
struct.pack_into('<I', d, 12, c)
open(sys.argv[2], 'wb').write(d)
