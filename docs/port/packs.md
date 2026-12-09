# Sprite packs

A file `hellstation.pak` beside the MPQs (on the stick: `mass:/HELLSTATION/`), written
from the user's own archives by `tools/port/make-packs.py`. It is game data: it is
never in the repo, and `make-usb.sh` carries it with the MPQs when it is there.

```sh
tools/port/make-packs.py --all        # every monster: 163 MB, 15 s
tools/port/make-packs.py --list FA    # what one token has
```

## Why

The game reads a monster's sprites a facing at a time out of four to ten files an
animation (one for each layer and armour variant). On the console's stick a read costs
12 ms before a byte arrives and 1.35-1.6 ms a KiB after; the loader read a file of up
to 64 KiB whole to pay the 12 ms once, which brings eight facings for the one wanted.
A big fight asked for 5 MB a minute that way and the stick was busy 80% of the time
(PORTING_LOG, 2026-12-10).

In the pack an animation's files are cut by facing and the same facing of every file
laid side by side. One read brings one facing of every layer: a Fallen standing is
13 KiB a facing where its four files are 108 KiB.

## Layout

Little-endian; every part starts on a 512-byte boundary (the stick answers an aligned
read a third faster).

- `"HSPK"`, version 1, the number of animations, 0.
- An index, 12 bytes an animation, sorted by key: key, the head's offset, its size.
  The key is FNV-1a of token + mode + weapon class in lower case (`fanuhth`), which
  the loader gets from a file's name without knowing the animation's other files.
  This is all that is held in memory: 13 KiB for every monster.
- For each animation a head: files, facings, the COF's size, 0; for each facing where
  its run is and how long; for each file its name (16 bytes), its size and its first
  144 bytes (a DCC's header and facing table); then the animation's COF.
- For each animation its runs: facing 0 of every file in the head's order, facing 1, ...

## In the game

`overrides/sprite_async.cpp`, the part headed "Sprite packs". The background loader's
jobs are unchanged: a request for a file's header is answered from the animation's
head (read once, twelve kept), a request for a facing reads that facing's run and
puts each file's part in the IOP's ring as the job it would have been. A file the pack
has not got, or a facing over 256 KiB, is read from the archive as before.

Flag files beside the ELF: `packs-off` (the pack is not used), `pack-check` (what the
pack gives is compared with the archive's bytes; `checked N, wrong 0` in the frame log).

## Not done yet

- COFs are in the pack and not read from it: the game's thread still reads them from
  the archive when a monster comes into range.
- Monsters only. Missiles, overlays, objects and the players' layers have other naming
  and are read from the archives.
- The facings on either side of the one read are not read ahead.
