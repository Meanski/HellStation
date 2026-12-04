#!/usr/bin/env python3
"""Replay a read trace (a file read-trace beside the ELF; backend/posix/files.cpp) against
cache designs, at a USB stick's measured speed, and say how long the game would wait.

  tools/port/readtrace-sim.py build-ps2-os/run/read-trace.txt [bucket seconds]

The stick: a transfer costs 8 ms + 1.125 ms a KiB (16 KiB in 26 ms, 620 KB/s; PORTING_LOG,
2026-12-04 (late)). The game's own work between reads is taken from the trace's gaps.
Reading ahead happens while nothing is asked for; a read that arrives during a transfer
waits for it to end. A cache hit on the IOP costs 2 ms a window (one SIF copy).
"""
import sys
from collections import OrderedDict

W = 16 << 10
def cost(bytes_): return 8 + 1.125 * bytes_ / 1024

def load(path):
    names, reads = {}, []
    for line in open(path, errors="replace"):
        p = line.split()
        if not p: continue
        if p[0] == "o" and len(p) >= 4: names[int(p[1])] = (p[3], int(p[2]))
        elif p[0] == "r" and len(p) == 6:
            fd = int(p[3])
            name, size = names.get(fd, ("?", 1 << 40))
            if not name.lower().endswith(".mpq"): continue
            reads.append((int(p[1]), name, int(p[4]), int(p[5]), size))
    return reads

class Sim:
    """l1: windows on the EE (free to hit); l2: windows on the IOP (hit2 ms to fetch);
    ahead: windows read ahead after each read, once the stick has been idle for `idle` ms;
    music: the music stream gets windows of its own (and its own read-ahead), so it
    doesn't push the game's data out."""
    def __init__(self, l1, l2, ahead, hit2=2.0, idle=5.0, music=0):
        self.l1, self.l2, self.lm = OrderedDict(), OrderedDict(), OrderedDict()
        self.n1, self.n2, self.nm, self.ahead, self.hit2, self.idle_ms = l1, l2, music, ahead, hit2, idle
        self.queue = []
        self.stick_free = 0.0    # the stick is in a transfer until then
        self.T = 0.0             # the game's clock
        self.last_ask = 0.0
        self.fills = self.aheadFills = self.aheadUsed = 0
        self.fresh = set()
    def pool(self, key):
        return (self.lm, self.nm) if self.nm and "music" in key[0].lower() else (self.l2, self.n2)
    def put(self, key, ready):
        d, n = self.pool(key)
        if not n: return
        d[key] = ready
        if len(d) > n:
            old, _ = d.popitem(last=False); self.fresh.discard(old)
    def cached(self, key):
        d, _ = self.pool(key)
        return key in self.l1 or key in d
    def idle(self, until):
        t = max(self.stick_free, self.last_ask + self.idle_ms)
        while self.queue and t <= until:
            key = self.queue.pop(0)
            if self.cached(key): continue
            self.stick_free = t + cost(W)
            self.put(key, self.stick_free); self.fresh.add(key); self.aheadFills += 1
            t = self.stick_free
        self.T = until
    def read(self, name, off, n, size):
        t0 = self.T
        last = (size - 1) // W
        for block in range(off // W, (off + max(n, 1) - 1) // W + 1):
            key = (name, block)
            d, cap = self.pool(key)
            if key in self.l1:
                self.l1.move_to_end(key)
            elif key in d:
                d.move_to_end(key)
                self.T = max(self.T, d[key]) + self.hit2   # still arriving: wait for it
                if key in self.fresh: self.fresh.discard(key); self.aheadUsed += 1
            else:
                self.T = max(self.T, self.stick_free) + cost(W)
                self.stick_free = self.T
                self.fills += 1
                self.put(key, self.T)
            if self.n1:
                self.l1[key] = 1
                if len(self.l1) > self.n1: self.l1.popitem(last=False)
            if self.ahead:
                self.queue = [(name, b) for b in range(block + 1, min(block + self.ahead, last) + 1) if not self.cached((name, b))]
        self.last_ask = self.T
        return self.T - t0

def run(reads, sim, bucket):
    out, prev = {}, None
    frames = {}
    for t, name, off, n, size in reads:
        gap = 0 if prev is None else max(0, t - prev)
        prev = t
        sim.idle(sim.T + gap)
        w = sim.read(name, off, n, size)
        b = out.setdefault(t // (bucket * 1000), [0, 0.0])
        b[0] += n
        if "music" not in name.lower():   # the stream is read on Storm's I/O thread: the game doesn't wait for it
            b[1] += w
            frames[t // 40] = frames.get(t // 40, 0.0) + w
    return out, frames

def main():
    reads = load(sys.argv[1])
    bucket = int(sys.argv[2]) if len(sys.argv) > 2 else 20
    designs = [
        ("now: 16 x 16 KiB on the EE", lambda: Sim(16, 0, 0)),
        ("IOP 56", lambda: Sim(16, 56, 0)),
        ("IOP 52 + music 4", lambda: Sim(16, 52, 0, music=4)),
        ("IOP 52 + music 4, ahead 2", lambda: Sim(16, 52, 2, music=4)),
        ("IOP 52 + music 4, ahead 4", lambda: Sim(16, 52, 4, music=4)),
        ("IOP 52 + music 4, ahead 8", lambda: Sim(16, 52, 8, music=4)),
        ("... ahead 4, idle 30 ms", lambda: Sim(16, 52, 4, music=4, idle=30)),
        ("endless cache (bound)", lambda: Sim(16, 1 << 30, 0, music=4)),
        ("endless cache, ahead 4", lambda: Sim(16, 1 << 30, 4, music=4)),
    ]
    print(f"{len(reads)} archive reads, {sum(r[3] for r in reads) >> 10} KiB asked")
    results = []
    for label, make in designs:
        sim = make(); out, frames = run(reads, sim, bucket)
        results.append((label, sim, out, frames))
    keys = sorted(results[0][2])
    print("waits in seconds per %d s of the trace (KiB asked):" % bucket)
    print("%-28s" % "" + "".join("%7d" % (k * bucket) for k in keys) + "   total  fills  ahead(used)")
    print("%-28s" % "KiB asked" + "".join("%7d" % (results[0][2][k][0] >> 10) for k in keys))
    for label, sim, out, frames in results:
        print("%-28s" % label + "".join("%7.1f" % (out[k][1] / 1000) for k in keys) +
              "%8.1f %6d %6d (%d)" % (sum(v[1] for v in out.values()) / 1000, sim.fills, sim.aheadFills, sim.aheadUsed))
    print("frames of the trace by the wait added to them:")
    for label, sim, out, frames in results:
        v = sorted(frames.values())
        print("%-28s 40-100 ms: %4d, 100-250: %4d, 250-1000: %4d, over 1 s: %3d; worst %.1f s" % (
            label, sum(40 <= x < 100 for x in v), sum(100 <= x < 250 for x in v), sum(250 <= x < 1000 for x in v),
            sum(x >= 1000 for x in v), v[-1] / 1000 if v else 0))
main()
