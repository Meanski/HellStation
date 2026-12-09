#!/usr/bin/env python3
"""Sprite packs for the PS2's USB stick (docs/port/packs.md).

Reads the user's own MPQs ($D2DATA, default ~/d2data) and writes hellstation.pak beside
them (never in the repo: it is game data). The game reads a monster's sprites one
facing at a time, from four to ten files an animation, each read a seek on the stick
(12 ms before a byte arrives on the console's). In the pack an animation's files are
cut by facing and laid side by side: one read brings one facing of every layer.

  tools/port/make-packs.py FA FS           # these monster tokens
  tools/port/make-packs.py --all           # every token in monstats.txt
  tools/port/make-packs.py --list FA       # what a token has, nothing written

The pack (little-endian, every part on a 512-byte boundary):
  "HSPK", version 1, groups, 0
  groups x { key, head offset, head size }, sorted by key
     key: FNV-1a of token + mode + weapon class in lower case ("fanuhth")
  a group's head: files, facings, COF size, 0
     facings x { run offset in the pack, run size }
     files x { name[16], file size, the file's first 144 bytes (its header and facing table) }
     the animation's COF
  a group's runs: for each facing, that facing's bytes of each file, in the head's order
"""
import argparse, os, struct, sys, zlib

def _crypt_table():
    t = [0] * 0x500
    seed = 0x00100001
    for i in range(256):
        for j in range(5):
            seed = (seed * 125 + 3) % 0x2AAAAB
            a = (seed & 0xFFFF) << 16
            seed = (seed * 125 + 3) % 0x2AAAAB
            t[i + j * 0x100] = a | (seed & 0xFFFF)
    return t
CT = _crypt_table()
M = 0xFFFFFFFF

def mpq_hash(name, kind):
    s1, s2 = 0x7FED7FED, 0xEEEEEEEE
    for ch in name.upper().replace('/', '\\').encode('latin-1'):
        s1 = CT[kind * 0x100 + ch] ^ ((s1 + s2) & M)
        s2 = (ch + s1 + s2 + (s2 << 5) + 3) & M
    return s1

def decrypt(data, key):
    n = len(data) // 4
    words = list(struct.unpack('<%dI' % n, data[:n * 4]))
    seed = 0xEEEEEEEE
    for i in range(n):
        seed = (seed + CT[0x400 + (key & 0xFF)]) & M
        w = words[i] ^ ((key + seed) & M)
        key = ((((~key) << 21) + 0x11111111) & M) | (key >> 11)
        seed = (w + seed + (seed << 5) + 3) & M
        words[i] = w
    return struct.pack('<%dI' % n, *words) + data[n * 4:]

# PKWARE DCL "implode", decoded (the format as described in Mark Adler's notes on it).
def _huff(rep):
    lens = []
    for b in rep:
        lens += [b & 15] * ((b >> 4) + 1)
    count = [0] * 16
    for l in lens: count[l] += 1
    offs = [0] * 17
    for l in range(1, 16): offs[l + 1] = offs[l] + count[l]
    sym = [0] * len(lens)
    o = offs[:]
    for s, l in enumerate(lens):
        if l: sym[o[l]] = s; o[l] += 1
    return count, sym
_LIT = _huff([11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11,
              7, 9, 11, 12, 6, 7, 22, 5, 7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12, 8, 12, 5, 38, 5,
              38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12,
              61, 12, 45, 44, 173])
_LEN = _huff([2, 35, 36, 53, 38, 23])
_DIST = _huff([2, 20, 53, 230, 247, 151, 248])
_BASE = [3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264]
_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]

def explode(src):
    lit, dic = src[0], src[1]
    if lit > 1 or not 4 <= dic <= 6: raise ValueError('not imploded data')
    val = int.from_bytes(src[2:], 'little')
    total = (len(src) - 2) * 8
    pos = 0
    out = bytearray()
    def bits(n):
        nonlocal pos
        if pos + n > total: raise ValueError('imploded data ends early')
        v = (val >> pos) & ((1 << n) - 1)
        pos += n
        return v
    def decode(h):
        nonlocal pos
        count, sym = h
        code = first = index = 0
        for l in range(1, 16):
            code |= ((val >> pos) & 1) ^ 1
            pos += 1
            c = count[l]
            if code < first + c: return sym[index + (code - first)]
            index += c; first += c; first <<= 1; code <<= 1
        raise ValueError('bad code in imploded data')
    while True:
        if bits(1):
            s = decode(_LEN)
            n = _BASE[s] + bits(_EXTRA[s])
            if n == 519: break
            low = 2 if n == 2 else dic
            d = (decode(_DIST) << low) + bits(low) + 1
            if d > len(out): raise ValueError('imploded data reaches back too far')
            for _ in range(n): out.append(out[-d])
        else:
            out.append(decode(_LIT) if lit else bits(8))
    return bytes(out)

class Archive:
    def __init__(self, path):
        self.path = path
        self.f = open(path, 'rb')
        head = self.f.read(32)
        magic, hsize, asize, ver, shift, hpos, bpos, hn, bn = struct.unpack('<4sIIHHIIII', head)
        if magic != b'MPQ\x1a': raise ValueError(path + ': not an MPQ')
        self.sector = 512 << shift
        self.f.seek(hpos); self.hash = struct.unpack('<%dI' % (hn * 4), decrypt(self.f.read(hn * 16), mpq_hash('(hash table)', 3)))
        self.f.seek(bpos); self.block = struct.unpack('<%dI' % (bn * 4), decrypt(self.f.read(bn * 16), mpq_hash('(block table)', 3)))
        self.hn = hn

    def find(self, name):
        a, b = mpq_hash(name, 1), mpq_hash(name, 2)
        i = start = mpq_hash(name, 0) & (self.hn - 1)
        while True:
            n1, n2, _, blk = self.hash[i * 4:i * 4 + 4]
            if blk == 0xFFFFFFFF: return None
            if n1 == a and n2 == b and blk != 0xFFFFFFFE:
                e = self.block[blk * 4:blk * 4 + 4]
                return e if e[3] & 0x80000000 else None
            i = (i + 1) & (self.hn - 1)
            if i == start: return None

    def read(self, name):
        e = self.find(name)
        if e is None: return None
        off, csize, fsize, flags = e
        key = None
        if flags & 0x10000:
            key = mpq_hash(name.replace('/', '\\').split('\\')[-1], 3)
            if flags & 0x20000: key = ((key + off) & M) ^ fsize
        self.f.seek(off)
        raw = self.f.read(csize)
        if not flags & 0x300:
            return (decrypt(raw, key) if key is not None else raw)[:fsize]
        if flags & 0x01000000: raise ValueError(name + ': single-unit file')
        n = (fsize + self.sector - 1) // self.sector
        table = raw[:(n + 1) * 4]
        if key is not None: table = decrypt(table, (key - 1) & M)
        offs = struct.unpack('<%dI' % (n + 1), table)
        out = bytearray()
        for i in range(n):
            s = raw[offs[i]:offs[i + 1]]
            if key is not None: s = decrypt(s, (key + i) & M)
            want = min(self.sector, fsize - i * self.sector)
            if len(s) < want:
                if flags & 0x100: s = explode(s)
                else:
                    mask, s = s[0], s[1:]
                    if mask == 0x08: s = explode(s)
                    elif mask == 0x02: s = zlib.decompress(s)
                    else: raise ValueError('%s: packed in a way this tool does not unpack (%#x)' % (name, mask))
            if len(s) != want: raise ValueError('%s: sector %d unpacked to %d bytes, not %d' % (name, i, len(s), want))
            out += s
        return bytes(out)

# The order the game looks in (later archives are searched first).
ORDER = ['patch_d2.mpq', 'd2exp.mpq', 'd2xmusic.mpq', 'd2xtalk.mpq', 'd2xvideo.mpq', 'd2data.mpq', 'd2char.mpq', 'd2sfx.mpq',
         'd2music.mpq', 'd2speech.mpq']
class Data:
    def __init__(self, folder):
        have = {n.lower(): n for n in os.listdir(folder)}
        self.archives = [Archive(os.path.join(folder, have[n])) for n in ORDER if n in have]
    def read(self, name):
        for a in self.archives:
            if a.find(name) is not None: return a.read(name)
        return None
    def where(self, name):
        for a in self.archives:
            e = a.find(name)
            if e is not None: return os.path.basename(a.path), e
        return None


LAYERS = 'HD TR LG RA LA RH LH SH S1 S2 S3 S4 S5 S6 S7 S8'.split()
MODES = 'DT NU WL GH A1 A2 BL SC S1 S2 S3 S4 DD KB SQ RN'.split()
CLASSES = 'HTH 1HS 2HS BOW 1HT STF XBW 2HT 1JS 1JT 1SS 1ST HT1 HT2 2HA 2ST'.split()
HEADER = 144

def fnv(s):
    h = 2166136261
    for c in s.lower().encode('latin-1'): h = ((h ^ c) * 16777619) & M
    return h

def table(data, name):
    t = data.read('data\\global\\excel\\' + name)
    if t is None: sys.exit(name + ' is not in the archives')
    rows = [r.split('\t') for r in t.decode('latin-1').split('\r\n') if r]
    return rows[0], rows[1:]

def tokens_and_variants(data):
    """Each monster token's armour variants by layer, from monstats.txt and MonStats2.txt."""
    h1, r1 = table(data, 'monstats.txt')
    h2, r2 = table(data, 'MonStats2.txt')
    low2 = [c.lower() for c in h2]
    by_id = {r[0].lower(): r for r in r2}
    out = {}
    for r in r1:
        code, ex = r[h1.index('Code')].upper(), r[h1.index('MonStatsEx')].lower()
        if len(code) != 2 or ex not in by_id: continue
        v = out.setdefault(code, {l: set() for l in LAYERS})
        for l in LAYERS:
            cell = by_id[ex][low2.index(l.lower() + 'v')]
            v[l].update(x.strip().upper() for x in cell.replace('"', '').split(',') if len(x.strip()) == 3)
    return out

def groups_of(data, token, variants):
    """(mode + class, cof bytes, [(name, bytes)]) for each animation the token has."""
    for mode in MODES:
        for wc in CLASSES:
            cof = data.read('data\\global\\monsters\\%s\\cof\\%s%s%s.cof' % (token, token, mode, wc))
            if cof is None or len(cof) < 28: continue
            files = []
            for i in range(cof[0]):
                rec = cof[28 + i * 9:37 + i * 9]
                if len(rec) < 9 or rec[0] >= len(LAYERS): continue
                layer, lwc = LAYERS[rec[0]], rec[5:8].decode('latin-1').upper()
                for arm in sorted(variants[layer]):
                    name = '%s%s%s%s%s' % (token, layer, arm, mode, lwc)
                    b = data.read('data\\global\\monsters\\%s\\%s\\%s.dcc' % (token, layer, name))
                    if b is not None and not any(n == name for n, _ in files): files.append((name, b))
            yield mode + wc, cof, files

def facings(name, b):
    """A DCC's facings as (offset, size); None when it is not laid out as expected."""
    if len(b) < 15 or b[0] != 0x74: return None
    n = b[2]
    if not 1 <= n <= 32 or len(b) < 15 + 4 * n: return None
    offs = list(struct.unpack_from('<%dI' % n, b, 15)) + [len(b)]
    if offs[0] != 15 + 4 * n or any(offs[i] >= offs[i + 1] for i in range(n)): return None
    return [(offs[i], offs[i + 1] - offs[i]) for i in range(n)]

def pad(out):
    out += b'\0' * (-len(out) % 512)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('tokens', nargs='*')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--data', default=os.environ.get('D2DATA', os.path.expanduser('~/d2data')))
    ap.add_argument('-o', '--out')
    a = ap.parse_args()
    out_path = os.path.abspath(a.out or os.path.join(a.data, 'hellstation.pak'))
    repo = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    if not a.list and (out_path + os.sep).startswith(repo + os.sep) and '/build' not in out_path[len(repo):]:
        sys.exit('the pack is game data: it does not go in the repo')
    data = Data(a.data)
    variants = tokens_and_variants(data)
    tokens = sorted(variants) if a.all else [t.upper() for t in a.tokens]
    if not tokens: ap.error('name some tokens, or --all')
    groups = []   # (key, head bytes without run places, [run bytes])
    total_in = 0
    for token in tokens:
        if token not in variants: sys.exit(token + ': no such token in monstats.txt')
        tok_bytes = tok_files = 0
        for anim, cof, files in groups_of(data, token, variants[token]):
            cut = [(n, b, facings(n, b)) for n, b in files]
            dirs = max((len(f) for _, _, f in cut if f), default=0)
            keep = [(n, b, f) for n, b, f in cut if f and len(f) == dirs]
            for n, b, f in cut:
                if not f or len(f) != dirs: print('  left out (the game reads it from the archive): %s' % n)
            if a.list:
                print('%s %s: cof %d B, %d facings; %s' % (token, anim, len(cof), dirs,
                      ' '.join('%s=%d' % (n[2:7], len(b)) for n, b, _ in keep)))
            tok_bytes += sum(len(b) for _, b, _ in keep) + len(cof)
            tok_files += len(keep)
            if not keep: continue
            runs = [b''.join(b[f[d][0]:f[d][0] + f[d][1]] for _, b, f in keep) for d in range(dirs)]
            head = b''.join(struct.pack('<16sI', n.encode('latin-1'), len(b)) + b[:HEADER].ljust(HEADER, b'\0') for n, b, _ in keep)
            groups.append((fnv(token + anim), len(keep), dirs, head, cof, runs))
        total_in += tok_bytes
        print('%s: %d files, %d KiB' % (token, tok_files, tok_bytes >> 10))
    if a.list: return
    if len({g[0] for g in groups}) != len(groups): sys.exit('two animations share a key')
    groups.sort(key=lambda g: g[0])
    out = bytearray(struct.pack('<4sIII', b'HSPK', 1, len(groups), 0))
    index_at = len(out)
    out += b'\0' * (12 * len(groups))
    pad(out)
    for i, (key, nfiles, dirs, head, cof, runs) in enumerate(groups):
        head_size = 16 + 8 * dirs + len(head) + len(cof)
        head_at = len(out)
        run_at = head_at + head_size + (-head_size % 512)
        places = b''
        for r in runs:
            places += struct.pack('<II', run_at, len(r))
            run_at += len(r) + (-len(r) % 512)
        out += struct.pack('<IIII', nfiles, dirs, len(cof), 0) + places + head + cof
        pad(out)
        for r in runs:
            out += r
            pad(out)
        struct.pack_into('<III', out, index_at + 12 * i, key, head_at, head_size)
    with open(out_path, 'wb') as f: f.write(out)
    print('%s: %d animations of %d tokens, %d KiB (from %d KiB of files)' % (out_path, len(groups), len(tokens), len(out) >> 10, total_in >> 10))

if __name__ == '__main__':
    main()
