#!/usr/bin/env python3
"""Read files out of a PS2 memory card image (PCSX2's Mcd00N.ps2, or a dump of
a real card): the crash/boot log a disc boot writes to mc0:/HELLSTAT/hs.log,
or the saves beside it.

    tools/port/mcread.py <card.ps2>                      list every file
    tools/port/mcread.py <card.ps2> HELLSTAT/hs.log      print one file
    tools/port/mcread.py <card.ps2> HELLSTAT/x.d2s -o x  copy one out

Read-only. The format (pages of 512 bytes, plus 16 of ECC in a raw image;
two-page clusters; a FAT reached through an indirect list in the superblock;
512-byte directory entries) is the one documented by the PS2 homebrew tools
(ps2sdk's mcman headers, mymc's documentation); written from those docs, not
from their code.
"""
import argparse
import struct
import sys


class Card:
    def __init__(self, path):
        self.raw = open(path, "rb").read()
        if not self.raw.startswith(b"Sony PS2 Memory Card Format "):
            sys.exit(f"{path}: not a PS2 memory card image (or not formatted)")
        (self.page_len, self.ppc, _ppb, _, self.clusters, self.alloc_off, _alloc_end,
         self.root) = struct.unpack_from("<HHHHIIII", self.raw, 0x28)
        self.ifc = struct.unpack_from("<32I", self.raw, 0x50)
        pages = self.clusters * self.ppc
        # A raw image carries 16 bytes of ECC after each page; a bare one doesn't.
        self.stride = self.page_len + 16 if len(self.raw) >= pages * (self.page_len + 16) else self.page_len
        self.csize = self.page_len * self.ppc

    def cluster(self, n):
        out = bytearray()
        for p in range(self.ppc):
            at = (n * self.ppc + p) * self.stride
            out += self.raw[at:at + self.page_len]
        return bytes(out)

    def fat(self, n):
        per = self.csize // 4
        ind = struct.unpack_from(f"<{per}I", self.cluster(self.ifc[n // (per * per)]))
        fat_cluster = ind[(n // per) % per]
        return struct.unpack_from("<I", self.cluster(fat_cluster), (n % per) * 4)[0]

    def chain(self, first):
        n = first
        while True:
            yield n
            e = self.fat(n)
            if not e & 0x80000000:
                raise ValueError(f"cluster {n} isn't allocated")
            n = e & 0x7FFFFFFF
            if n == 0x7FFFFFFF:
                return

    def read(self, first, length):
        out = bytearray()
        for n in self.chain(first):
            out += self.cluster(n + self.alloc_off)
            if len(out) >= length:
                break
        return bytes(out[:length])

    def entries(self, first, count):
        data = self.read(first, count * 512)
        for i in range(count):
            e = data[i * 512:(i + 1) * 512]
            mode, length = struct.unpack_from("<HxxI", e, 0)
            cluster = struct.unpack_from("<I", e, 0x10)[0]
            name = e[0x40:0x60].split(b"\0")[0].decode("ascii", "replace")
            if mode & 0x8000 and name not in (".", ".."):
                yield name, mode, length, cluster

    def walk(self, first=None, count=None, prefix=""):
        if first is None:
            first = self.root
            count = struct.unpack_from("<I", self.read(first, 512), 4)[0]
        for name, mode, length, cluster in self.entries(first, count):
            path = prefix + name
            if mode & 0x20:
                yield path + "/", mode, length, cluster
                yield from self.walk(cluster, length, path + "/")
            else:
                yield path, mode, length, cluster


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("card")
    ap.add_argument("path", nargs="?")
    ap.add_argument("-o", "--out")
    a = ap.parse_args()
    card = Card(a.card)
    if not a.path:
        for path, _mode, length, _c in card.walk():
            print(f"{length:>9}  {path}" if not path.endswith("/") else f"{'dir':>9}  {path}")
        return
    for path, mode, length, cluster in card.walk():
        if path.lower() == a.path.strip("/").lower() and not mode & 0x20:
            data = card.read(cluster, length)
            if a.out:
                open(a.out, "wb").write(data)
            else:
                sys.stdout.buffer.write(data)
            return
    sys.exit(f"{a.path}: not on the card")


if __name__ == "__main__":
    main()
