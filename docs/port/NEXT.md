# Handoff: where HellStation stands and what's next

Written 2026-11-18, rewritten at the end of 2026-11-19, updated through 2026-12-10 (the handover section below is the place to start), for whoever picks the work up next (the
owner is changing Claude accounts, so assume no memory of earlier sessions: everything needed is in
the repo). Read [AGENTS.md](../../AGENTS.md) first (the contract), then this. The full history is
in [PORTING_LOG.md](../../PORTING_LOG.md); each entry opens with an "In short:" line. The task list
is the [issue tracker](https://github.com/Meanski/HellStation/issues).

## Start here: handover of 2026-12-10

**Since the handover (2026-12-10, later): proposal A's first step is built** (PORTING_LOG,
same date; [packs.md](packs.md)). `tools/port/make-packs.py --all` writes
`hellstation.pak` (every monster, 163 MB) beside the MPQs; the loader reads a monster's
sprites from it a facing at a time, every layer in one read. Not whole monster types as
proposed below: the console's numbers say the bytes cost more than the seeks, and a
facing is an eighth of them. PCSX2 bench: 1,255 KiB from the stick for 1,894, repeats 10
for 33, no halt, 4,583 pieces identical to the archive. **Waiting on one console run**:
the owner copies `~/d2data/hellstation.pak` to `mass:/HELLSTATION/` first; the staged
ELF has it (`packs-off` beside the ELF for the comparison). Also in that build and
not shown by PCSX2: monster COFs from the pack (look for `sprite pack: N COFs`), tiles
waiting for on-screen sprites (`waited N x 20 ms`). Next in A: the player's layers,
missiles, overlays and objects into the pack (647 of the bench's 1,255 KiB still come
from the archives); the facings either side read ahead; then B.

Written for a fresh session with no memory of the work. The paragraphs under "Status"
below are the day-by-day history, newest first; this section is the summary and the
plan. Numbers are from the owner's console (SCPH-70002, game data on a USB 1.1 stick,
booted over ps2link) unless they say PCSX2.

### Where it stands

| | On the console |
|-|-|
| Menus, town | steady 25 FPS (40 ms frames) |
| Walking between areas | mostly smooth; a loading screen of 15-30 s on arrival |
| Small and medium fights | 44-53 ms frames, some hitches |
| Big fights (20+ monsters, spells) | 74-105 ms frames; monsters and spells flicker in and out |
| Crashes | none in the last eight console runs |

The owner's verdict on the last runs: "it felt better... monsters can kinda glitch in
and out of seeing them, same with spells". The owner is tired of one-change-a-run:
**batch changes, test them in PCSX2 first, ask for few console runs.**

### The wall, measured

- A big fight asks for about 530 different sprite files in under a minute, some 5 MB.
  What is held: a 2,816 KiB cache of decoded sprites and 608 KiB of files in the IOP.
  So over half of a big fight's sprite reads repeat a read from the last minute
  (`sprite reads: N asked for again within a minute`: 197 of 314 in one 10 s window).
  A sprite being read again is not drawn: that is the flicker.
- The stick gives 600-725 KB/s in a row and about 12 ms to start a read elsewhere: an
  11 KiB sprite file is 30 ms. In a big fight it is busy 80% of the time: sprites 7.8 s
  of an 18 s window, the rest ground tiles (read ahead, and read again after the tile
  cache is trimmed for memory) and sounds on their first play. A sprite read waits its
  turn behind those: 57 ms from asking to having.
- The CPU: 37-47 ms of work a frame in an ordinary fight against a 40 ms budget, more
  in a big one. Spread thin (profile of 2026-12-06): software drawing 21%, libc and
  kernel 15%, memcpy 7%, nothing over 4%.
- PCSX2 shows none of the stick's cost and its fight bench varies 21-55 long frames
  for one build. It is good for "does it halt" and for counts (reads, repeats, GS
  uploads), not for feel. **Measure fights on the console.**

### What 2026-12-06 to 2026-12-10 did

Worked, and in the build:
- Ground tiles read ahead of the player by a thread (`tile_prefetch.cpp`).
- The once-a-second hitch: `host:live.txt` polled on the game's thread (off on a
  console boot; `live-input` turns it on). Any `host:` call there costs 45-65 ms.
- A mid-fight freeze: gsKit malloc'd 300 KiB a frame. The frame and tile textures go
  to the GS by reference (`send_by_reference`, video.cpp).
- Fight-start lock-ups: overlays loaded only to count their frames. The count is
  remembered, and kept between sessions in `overlay-lengths.bin` in the save folder
  (`overlay_frames.cpp`).
- Item-drop pictures (`items\flp*.dc6`) go through the background loader.
- A monster's sprite files are asked for when it comes into range, behind everything
  on screen (`sprite_precache_off.cpp`, `hs_sprite_prefetch`; `monster-wait` turns it off).
- lvlprest's table packed, 313 KiB back, given to the sprite cache (2,560 to 2,816 KiB).
- The frame report: background unpacking time, why a sprite request was not put off,
  repeat reads, GS uploads by kind, a backtrace on slow main-thread reads by file name
  (`hs_main_read_note`, dcc_timing.cpp).

Tried and dropped (don't retry as they were):
- Rationing background unpacking by the frame: no gain (`bg-ration` keeps the code).
- A fixed 448 KiB share of GS texture memory for blended sprites: it turned over 750
  textures in every 250 frames where the shared pool turned over 0-4.
- Moving 768 KiB (or 1,280) from the tile cache to the sprite cache
  (`HS_GS_TILE_MEMORY_TO_SPRITES_KIB`): a fragmented-heap halt after nine minutes, twice
  now. The arena is reserved whole; the tile cache only gives up what it wasn't using.
- 256 KiB more sprite cache: no measurable change in a big fight.
- Reading one facing at a time, fewer facings, a faster `host:` path: see the history.

Not verified:
- The 2,816 KiB sprite cache through Act 4's town (where memory ran out on 2026-11-28).
  `drive.py acts N` failed twice in Act 1's field on 2026-12-10 (`go back: still N
  away`): fix the route before the next memory change.
- The sanitizer sweep has not run since `overlay_frames.cpp`, the sprite loader's DC6
  path, `lvlprest_compact.cpp` and the prefetch went in (`build-linux-nodbg` links
  again as of 2026-12-10; lvlprest and the overlay wrap build on every target).
- A few item-picture headers are still read on the game's thread from outside the
  world draw (one or two a bench run); not traced.

### The two proposals (the owner has agreed to pursue both)

**A. Repack the game data with a build tool.** The stick is the tighter limit, so
this goes first.

- The idea: a tool under `tools/port/` reads the user's own MPQs (`$D2DATA`) and
  writes pack files that sit beside them on the stick (never in the repo). A pack holds
  everything one monster type (or one effect, one player class and gear layer) needs,
  in the order it is needed, so one read at the stick's sequential speed replaces
  10-20 reads of 30 ms each. The same layout is what a disc needs (a DVD drive reads
  2-5 MB/s but pays about 100 ms to move: scattered small files would be worse there
  than on the stick). The owner has no DVD burner today.
- Where it plugs in: the background loader's jobs are keyed by path
  (`sprite_async.cpp`: `want`, `hs_sprite_async_take`, the `loader` thread); the
  range-entry hook already names the unit (`ANIM_ResetMonsterFrameCache` wrap in
  `sprite_precache_off.cpp`). A pack read would fill many jobs from one read. Reads
  through Storm unpack on its I/O thread (0.9-2.7 s of a 10 s fight window): a pack
  read directly, stored as the files' own bytes, skips that (DCC is already packed).
  COFs, `palshift.dat` and overlays belong in the pack too: they are what the game's
  thread still reads itself in a fight (67-220 ms each).
- Open questions to settle with a prototype, not on paper: where a 150-400 KiB pack is
  held (the IOP's 608 KiB ring holds two; the heap has about 1 MB free in a fight, in
  pieces); whether packs are whole monster types or type-and-mode; what the index
  costs in RAM. An idea not checked: store sprites in a form that is drawn without the
  2.5x expansion a DCC decode makes (1,758 KiB in, 4,442 KiB out), so the same cache
  holds more; a DC6 is already drawn from its file bytes (`SpriteCache.cpp:0x379`).
- First step: one monster type (Fallen, token FA, is in every Act 1 bench), packed by
  a script, read by the loader when the pack exists, behind a flag file. Measure in
  PCSX2 with `slow-stick` (reads and repeats), then one console run.

**B. Walls and sprites drawn by the GS.** The CPU side.

- Today (`overrides/renderer_ps2.cpp`, `backend/ps2/video.cpp`): the ground is GS
  quads from a 2.3 MB texture pool (a floor tile is 256x128, 32 KiB), blended sprites
  (draw modes 0-3) are GS quads too, and everything else is drawn in software into an
  8-bit frame laid over them. A frame is about 64 ground, 30 wall, 100-180 image and
  20-50 shadow draws.
- Next: wall tiles, then ordinary sprites (mode 5), then shadows. What stands in the
  way: GS memory (4 MB in all; the pool is full with a screen of floor plus effects, a
  spell effect is a new texture every animation frame, up to 1,770 uploads in 250
  frames in a fight); draw order (the software frame is one layer on top, so moving
  walls without sprites puts sprites over walls they should be behind); palettes (a
  frame asks for up to 8 palette tables). Budget GS memory on paper before starting.
- Worth it for: software drawing is about a fifth of a fight's CPU, and the tile
  cache's main-RAM copies can only go once walls are off it.

Smaller things queued, cheap, good to batch with either:
- Sprites ahead of tile read-ahead and first-play sounds in the stick's queue while a
  fight is on.
- The tile cache is trimmed when the heap is tight and the tiles are then read again
  (`tile cache: the heap is tight`): count how many reads that causes, then stop it.
- Monster COFs through the background loader (they are small; the game's thread reads
  them at range entry now).

### How a console run goes

The owner says "up" or "go" when ps2link is running, and "done" when finished.

```sh
# build, stage, and CHECK the change is in the staged ELF (two runs went to a stale build)
tools/port/ps2.sh cmake --build build-ps2-os        # Docker must be running: open -a Docker
tools/port/ps2.sh mips64r5900el-ps2-elf-strip -o build-ps2-os/run/d2.elf build-ps2-os/d2.elf
strings build-ps2-os/run/d2.elf | grep -c "<a log string the change added>"

# boot (from build-ps2-os/run; usb-data present, no slow-stick)
pkill -x ps2client-classic; : > live.txt; rm -f hs.log
(nohup ~/.local/bin/ps2client-classic -h 192.168.0.10 -t 1800 execee host:d2.elf > ps2client.log 2>&1 &)
# after "done"
pkill -x ps2client-classic; cp hs.log <scratch>/hs-consoleN.log
```

Reading a run: `frame N: avg` lines for pacing; work a frame is (window ms - `the EE
idle`) / 250; `long frame` lines say what was in each frame of 80 ms and up; `main
thread's file reads by kind` and the four slowest; `sprite loads in the background`;
`sprite reads: ... again`; `GS:`; `read windows` and `sprite reads of exactly their
bytes` for the stick. A halt is `Fog halt` (grep without case).

### The PCSX2 fight bench

`usb-data` is a file in `build-ps2-os/run/` that makes a host boot read from the
stick: move it aside for PCSX2 and put it back after (never leave it aside; never run
PCSX2 while the console is connected).

```sh
mv build-ps2-os/run/usb-data <scratch>/usb-data.aside; touch build-ps2-os/run/slow-stick
bash <scratch>/bench.sh <label>      # ~10 min: loads the save, waypoint, 18 rounds; log -> <scratch>/hs-<label>.log
rm -f build-ps2-os/run/slow-stick build-ps2-os/run/input.txt
mv <scratch>/usb-data.aside build-ps2-os/run/usb-data; : > build-ps2-os/run/live.txt
```

`bench.sh`, `walk.py` and `toact1.py` are local helpers, not in the repo: copies are in
`~/.hellstation-bench/` (the scratch folder they lived in was cleaned once). They are
worth turning into a proper `tools/port/` script.

Flag files beside the ELF: `usb-data`, `slow-stick`, `sprite-wait`, `monster-wait`,
`tile-wait`, `sound-wait`, `bg-ration`, `live-input`, `read-trace`, `stick-test`,
`storm-budget`, `net-data`, `log-lines`, `frame-copy`, `packs-off`, `pack-check`.

## Status: sound works; fits in a retail 32 MB; towns ~22 FPS, fights vary

**2026-12-10: in a big fight the stick is busy 80% of the time**, sprites 7.8 s of an
18 s window at the stick's own speed (30 ms a read), tiles and sounds most of the
rest. Moving the tile cache's memory to sprites (768 KiB) halted on a fragmented heap
again (don't retry while the sprite arena is reserved whole). Next candidates: sprites
ahead of tile read-ahead and first-play sounds in the stick's queue during a fight;
fewer tile re-reads (the tile cache is trimmed when the heap is tight, then read
again); then walls and sprites on the GS. The five-act route needs fixing before the
next memory change (`go back` fails in Act 1's field).

**2026-12-08 (night): the sprite cache is 2,816 KiB**, paid for by packing lvlprest's
table (`lvlprest_compact.cpp`, 313 KiB). **Not yet on the console; rerun Act 4's town.**
A fixed share of GS memory for blended sprites was tried and was worse (don't retry at
448 KiB); floor-tile uploads are now counted apart in the `GS:` line. Other cold data
to move: strings 1.2 MB, the sound table 651 KiB, AnimData 557 KiB.

**2026-12-08 (evening): a heavy fight re-reads its own sprites** (console: over half
of the reads repeat one from the last minute; the sprite cache full, the IOP's held
files turning over). The flicker the owner sees is that. Next: memory for sprites,
taken from cold data (raw tables 2.1 MB at DataTbls.cpp:2095, strings 1.2 MB, the
tile cache 2 MB), not more read-ahead.

**2026-12-08 (later): a monster's files are asked for when it comes into range**
(`sprite_precache_off.cpp`, `hs_sprite_prefetch`; a file `monster-wait` turns it off).
The start of a fight on the console was short of stick: 75-187 files wanted at once.
PCSX2 bench: sprite-frames spent waiting 1,748 for 2,750-6,919. **Not yet run on the
console.** Next if it helps: COFs the same way, big files' facings, effects of the
monster's skills.

**2026-12-08: item-drop pictures go through the background loader; overlay lengths
are kept between sessions.** `hs_sprite_defer` takes DC6s under `\items\`
(sprite_async.cpp); `overlay-lengths.bin` in the save folder (overlay_frames.cpp).
A fight on the console still reads on the game's thread: monster `.COF` tables (67-117
ms each), `palshift.dat`, `.ds1` presets; and an item header now and then from outside
the world draw. Next: those, then the tile cache at 78-98% in fights, then units
loaded whole before they are drawn.

**2026-12-07 (evening): fight-start lock-ups were overlays loaded to count frames.**
`GFXUTIL_GetOverlayFrameDelay` is wrapped (`overrides/overlay_frames.cpp`): the count is
remembered per overlay. A backtrace on the main thread's reads by file name
(`hs_main_read_note`) is how to find the next ones: item-drop pictures
(`items\flp*.dc6`), some player layers, `.ds1` presets. After staging a build, check a
string of the change is in the ELF (two console runs went to a build that had not
compiled). Fights: 41-49 ms of work a frame.

**2026-12-07 (later): a mid-fight freeze was gsKit allocating 300 KiB a frame.**
`gsKit_texture_send` copies anything under 512 KiB into a packet it mallocs; the frame
and tile textures now go by reference (`send_by_reference`, video.cpp). Never hand
gsKit a texture under 32,767 quadwords in a per-frame path. The sprite look-ahead
skips requests it knows are cached. A 10-monster fight: 35-48 ms of work a frame.
Open: the tile read-ahead fills the tile cache to 78-98% in fights.

**2026-12-07: the once-a-second stutter on the console was `host:live.txt`.** Read on
the game's thread every 25 frames, 45-65 ms over ps2link. Off on a console boot
(`live-input` beside the ELF turns it on). Any `host:` call on the game's thread costs
that much on the console and nothing in PCSX2: look for others before blaming the game.

**2026-12-06 (night): a big fight is 50-64 ms of work a frame, spread thin.** Profiled
on the console (PORTING_LOG, same date): no function over 4%; software drawing 21%,
libc and kernel 15%, memcpy 7%, the port's own loader bookkeeping 5%, the target glow
3%. Rationing background unpacking did nothing (off; `bg-ration`). The hot drawing
files are -O2. The profiler's `prof.bin` now keeps every report. The PCSX2 bench's long
frame count varies 21 to 55 run to run for one build. Next: the loader's bookkeeping,
the glow, printf in the frame path, then sprites and walls on the GS.

**2026-12-06 (later): ground tiles are read ahead of the player.** The owner's
direction: big changes, loading screens may grow, nothing cut from the game (fewer
facings is dropped; reading over the network doesn't count). First slice
(`overrides/tile_prefetch.cpp`; a file `tile-wait` turns it off): a room's tiles are
read by a thread when the player is within 6 tiles, the arrival rooms' before the first
frame. Console: tile reads while walking under 1 s where they were 8.5 s in 26; loading
screens 2-4 s longer; the owner: "genuine improvement. Still not perfect." Next in the
same direction: a monster's sprites and sounds read when it is spawned, not when it is
first drawn; the loading screen's own tile reads given to the reader; then data repacked
at build time for a disc. Still open: the fight's 40 ms of work, sound effects mostly
silent on the console (parked by the owner).

**2026-12-06: town's big hitches were the log; a fight is 40 ms of work plus 30 of waiting.**
Eight console runs, a measurement each (PORTING_LOG, 2026-12-06). The host log was
written a line at a time on the game's thread: it is written by its own thread now and
town's worst frame in 10 s went from 170-490 ms to 68-92 (the owner: a significant
improvement; smaller stutters remain, single mostly-idle frames of 83-140 ms, cause not
found). A replayed sound plays where the SPU2 keeps it (12.5 ms to 11 us each). The
frame report now has the EE's idle time, the main thread's holds at locks and IOP
calls, and its own file reads by kind of file. A fight on the console: about 40 ms of
work a frame, spread thin (drawing 23%, kernel calls 16%, memcpy/memset 15%, the rest
10% or less each), plus about 30 ms waiting for reads the main thread does itself:
ground tiles one at a time when walking onto new ground (8.5 s of 26), sounds on their
first play, animation tables. PCSX2 shows none of this: **measure fights on the
console.** A sound's first play now asks for its file in the background and skips that
play (`sound_spu_cache.cpp`; a file `sound-wait` turns it off): long frames 139 to
47-72 in the bench, about one play in five silent; **not yet run or listened to on the
console**. Next: an area's tiles read before they are walked onto; then the busy 40 ms (who calls memcpy; the
semaphore traffic of the 2 ms wait loops).

**2026-12-05 (later): measured on the console, a fight is short of data, not CPU.**
`stick-test` (a file beside the ELF) timed the owner's stick: a read at a new place is
about 12 ms + 1.35 ms a KiB aligned (30-40% more unaligned), 725 KB/s in a row; the
`slow-stick` bench's whole-file reads follow that now. A profile of a fight on the
console (`build-ps2-osprof`, `tools/port/prof-report.py`): the EE idle 53% of the time,
no function over 3.5%, the loader reading 354 whole files (5.3 MB) in 250 frames into a
608 KiB ring. Aligned whole-file reads: 66 ms a file (was 84); the owner felt no
difference. One facing at a time and Storm's read budget off: measured, no gain
(PORTING_LOG, 2026-12-05 (later)). Open: 24 ms of each file's read unexplained; the
owner to decide between fewer facings, a faster medium, or living with it.

**2026-12-05: four console runs; better than it was, still stuttery; the stick is the bound.**
Background sprite loads work on the console (no crash in four runs). The owner: "way
better than originally", hard to engage monsters, town still stuttery. The retail heap
is in pieces there, so sprite files are now held in 608 KiB of the IOP (about 1 ms to
bring one back) and each is read from the stick in one transfer of exactly its bytes
(`hs_file_span`; 87 ms a file to 50 in the `slow-stick` bench, **not yet run on the
console**). The stick gives 520-580 KB/s whatever is done; arriving in an area is ~29 s
of frozen frames and a fight's worst stretch 89 ms a frame. Next on the stick: the
game's own reads ahead of the loader's, sounds and tiles in the background. ps2link's
`host:` is only 900 KB/s and runs out of file descriptors (`net-data`), so it is no
stand-in for a faster medium (PORTING_LOG, 2026-12-05).

**2026-12-04 (midnight): sprites load in the background.**
A sprite that isn't in memory is read by a loader thread while the game keeps drawing and
appears a few frames later (`overrides/sprite_async.cpp`; a file `sprite-wait` turns it
off). In PCSX2 slowed to the stick's speed (a file `slow-stick` beside the ELF: use it
for every storage change before asking for the console) the walk to the waypoint went
from 31 long frames to 3. **Not yet run on the console.** What still hitches: tiles and
sounds, loaded on the spot (tiles are 37% of what walking reads, sounds 19% of a fight),
then units drawn in parts for a few frames. Next: the console run; tiles of the rooms
ahead read in the background; a monster's sounds; the held files moved to the IOP's
spare ~1 MB (on the retail heap there is rarely room to hold them after Act 1, so
turning re-reads). `tools/port/readtrace-sim.py` replays a recorded run (`read-trace`
beside the ELF) against storage designs: no cache or read-ahead at that level fixes it
(PORTING_LOG, 2026-12-04 (midnight)).

**2026-12-04 (night): it runs on the owner's real PS2 (SCPH-70002).** Over ps2link and
from a USB stick (`mass:/HELLSTATION/d2.elf` from uLaunchELF; `tools/port/make-usb.sh`;
a host boot with a file `usb-data` reads data from the stick with the log on the network).
Misaligned accesses PCSX2 allowed are fixed at the busiest sites and done in software
elsewhere (`backend/ps2/unaligned.cpp`, ranked in the frame log). OPL hangs at boot
(`sbv_patch_fileio`). **The open problem was stutter while moving**: every sprite load was
synchronous and the stick reads ~620 KB/s, ~26 ms per 16 KiB (a first loader-thread
attempt was backed out; the paragraph above is the second). ps2client: the current ps2dev master gets no
answer from the 2024 ps2link release; use one built from commit f716ada.

**2026-12-02 (end of day): the direction is a hardware renderer (the owner's decision).**
Draw tiles and sprites as GS textures instead of in software, so drawing leaves the CPU and
the tile and sprite caches leave main RAM for the GS's 4 MB. The game draws through one
table (`D2RendererFunctionsStrc`); Blizzard's Direct3D renderer in `Source/D2Direct3D` is
the worked example. Stage 1 is in (`overrides/renderer_ps2.cpp`: the port's own table,
counting and forwarding; a frame is about 250 quads and at most 8 palettes). Stage 2 has
begun: with a file `gs-menus` beside the ELF the main menu is drawn by the GS. The owner
looked and found it worse than the software menu (no controller icons, text harder to
read), so menus stay on the software renderer and the work goes to the map. Stage 3 works
now the default (was behind `gs-renderer`): the ground is GS quads under the software frame, about 6 ms of a 40 ms
town frame given back (PORTING_LOG, 2026-12-03). Next: blended sprites and shadows on the
GS (they blend against nothing now: black halos), the light grid, tiles' RAM copies freed; then ground tiles, then sprites (PORTING_LOG, 2026-12-02,
"a hardware renderer", has the stages). Before stage 3, budget GS memory on paper (frame
buffers, power-of-two textures, palettes). The DCC decoder is not worth rewriting: profiled,
it is 1.3% of a fight (ground tiles are 17%; a decode's 13 ms is mostly the file read and
the wait for it). Hitches are those waits, and half of the waiting is behind streamed
sound on the I/O thread: sound off is 108.7 s for 129.5 (PORTING_LOG, 2026-12-03, evening).
Moving the waits off the main thread gave nothing back (one processor): it is the sound
work itself, continuous streams of music and ambience unpacked and encoded again for the
SPU2. Looping ambience is now kept whole in SPU2 memory and looped by the hardware
(PORTING_LOG, 2026-12-03, night): the benchmark fight is 119 s for 129. **It needs a
listen** (the loop seam). What is left of sound's cost is mostly the music stream. Side
job: cold data out of RAM (string tables 1.2 MB, raw tables 2.1 MB). Act 4's town is
fixed (Tyrael's wing files now get the heap block held for them: 54 ms a frame on arrival
for 383; PORTING_LOG, 2026-12-03, night, 2). **The decode storms were the client's
sprite preloading** (every animation of each monster coming into range, into a 2.5 MB
cache): switched off on the PS2 (`overrides/sprite_precache_off.cpp`), the five-act
route with fights has 4,352 decodes for 22,528 and its worst stretch is 0.16 s a frame
for 2.9 (PORTING_LOG, 2026-12-03, night, 3). In a storm the decoder is 85% of the CPU, so
a faster decoder still helps what is left. **One direction of a sprite a block**
(the game decodes 4 for monsters, 8 for players, then the other group too): the seeded
benchmark fight is 108-110 s for 116 (PORTING_LOG, 2026-12-04). `hs.log` now has a line
for every frame of 80 ms and up saying what was in it (`long frame`), and names decodes
of 40 ms and up (`slow decode`): use those, not averages, for smoothness. The five-act
route (`drive.py acts N`) now lands N attacks in every act's field; with that it found
a heap-in-pieces halt in Act 4 and a 760 ms-a-frame stall in Act 3, both fixed
(PORTING_LOG, 2026-12-04, evening). **The ground is drawn on the GS by default**
(a file `sw-renderer` turns it off): the benchmark fight is 96-97 s for 111.5 (PORTING_LOG,
2026-12-04, night). Next: profile a fight with the GS on; then walls and sprites on the GS.
Parked, the owner undecided: fewer facings and no auras while the cache thrashes.

**2026-12-02 (evening): fights through all five acts in one session.** A sprite with no
room now evicts the cache's oldest instead of halting; the cache grows into spare heap in a
fight and is emptied on waypoint and portal jumps. Still slow: Act 4's town after a long
session (190-290 ms frames for a while) and dense packs.

**2026-12-02: two heap-corruption faults fixed; town to town reaches Act 5.** Sprite
loads asked for "in the background" finished on Storm's I/O thread and evicted sprites under
the drawing thread (they now run on the asking thread), and the act change freed tile
libraries the game server still pointed into. It now frees only the libraries no room uses,
client or server (`overrides/tile_library_trim.cpp`), and the low-memory valve does the same:
town to town reaches Act 5 on the retail heap and the all-acts sanitizer sweep is clean.
A request about to fail now frees unused libraries and cached tiles and tries again
(the heap's last resort), which gets Kurast to the Spider Forest loading after fights in
Acts 1 and 2; the fight there still halts, on fragmentation (2 MB free, no piece over
112 KiB). Slow fight stretches are a decode storm: more sprite blocks on screen than the
2.5 MB cache holds (PORTING_LOG, 2026-12-02, evening, with four ideas measured and dropped).
The morning's "Act 2 mercenary's sprites kept raw" was wrong:
those 1.8 MB are Tyrael's files in Act 4's town (PORTING_LOG, both 2026-12-02 entries).

**2026-12-01: three console-only faults closed before it arrives.** The BIOS's file module is
patched at boot (deletes made folders; `getstat`/`dread` raced with our other IOP transfers,
which PCSX2 never shows), the IOP disc cache sizes itself to what a loader like OPL leaves
instead of taking a fixed 1 MiB ahead of the pad module, and an ELF with no data in reach says
so on screen. The Linux builds link again (a too-strict import check, not memory), so the
all-acts UBSan sweep runs again, and its crashes were two real faults (next paragraph;
PORTING_LOG, 2026-12-01 and 2026-12-02). The character
panel's stat buttons work by pad; the controller is otherwise still paused for a real pad.

**2026-11-28: fights at town speed; the rare freeze found.** IOP cache hits are one DMA
into the game's buffer (231 us, was 2.2 ms); fight frames average 44-48 ms like towns, so what's
left is plain per-frame work that needs the console's cycle counts. The 1-in-4 route freeze was
a null read through Win32's current-thread pseudo-handle every 30 s that sometimes sent the
EE kernel into an endless TLB-miss loop: 16 of 16 routes clean since (PORTING_LOG, both
2026-11-28 entries).

**2026-11-27 (evening): sound listened to; town ambience fixed.** The first listen found town
ambience looping every 15-20 s: Storm's I/O thread, which unpacks the streamed effects, ran
below the main thread (EE priority 60 under 1, no time slicing). It now runs above it, as Storm
asks on Windows; town costs about 3 ms a frame for it (PORTING_LOG, "town ambience looped").
The other port threads still run only while the main thread waits.

**2026-11-27 (later): town to town reaches Act 5.** Sounds replay from the SPU2's own memory
after their first play, so the game's main-RAM copy of each goes: the sound budget is 256 KiB
(was 448) and its arena 288 (was 512). Waypointing town to town on the retail heap gets through
Acts 1-5, three runs of three (PORTING_LOG, "sounds replay from SPU2 memory"). The Act 4 options
below (Tyrael's frames, sound and tile cuts) are no longer needed for that route.

**2026-11-25: where it stands, and real hardware next.** The controller system's steps 1-5
work on the PS2 by scripted pad input (below). It is paused, not finished: the owner can't test
it by hand yet, so no more feel work until a real DualShock 2 is on a console. The owner is
buying a slim **SCPH-70002** (AU/NZ PAL, real IOP, Ethernet) with a FreeMcBoot card; the plan,
boot routes (ps2link first, then the ISO through OPL) and what to check are in
[hardware.md](hardware.md). Nothing has run on hardware yet.

**2026-11-25 (later): ready for a console, part one.** A crash report (registers, return
addresses, the log written out, a screen), a disc boot's log on the memory card, and card
deletes that work (they made folders, so the automap was never saved on a disc boot).
PORTING_LOG, "ready for a console"; `tools/port/mcread.py` reads files off a card image.
Then the all-acts sweep: no alignment reports, a sprite-cache use-after-free (guarded), the PS2
out of heap in the Cold Plains, and Fog halts on the crash screen (PORTING_LOG, "the all-acts sweep").

**2026-11-27: memory across acts, and what slow fights really are.** (PORTING_LOG, the three
2026-11-26/27 entries.) Waypointing town to town on the retail heap now gets through Acts 1-3
every time (it ran out going from Act 2 to Act 3): each act change frees the old act, the tile
cache and every act's tile libraries, and the sprite cache, and the heap sets its largest free
block aside for the new act's big sprite files; the act-change loading screen loads 2 frames
(130 KiB) not 651 KiB; the automap image loads only while the automap is open; the act palette is
read in order into its tables (no 433 KiB temporary); a fresh 2-3 MB hold each act change. Act 4's
town (Tyrael: two sprite files of 789 and 825 KiB, already one direction each) now loads, then
the heap runs out a moment later (a 138 KiB request, 1.5 MB free, largest piece 135 KiB): it is at
the retail heap's limit, and what is left costs speed or looks (PORTING_LOG, "Act 4's town loads;
it runs out a moment later", has the list and prices; the owner decides). The next real speed
lever the profile points at: ground tiles are 52% of a normal frame (`D2GFX_DrawTileAdvanced`
and `DrawTileSimple`, a table lookup per pixel); not worth tuning without cycle counts from the
console (the emulator counts instructions, not the EE's 16 KB data cache). **The profile of a slow fight overturned the earlier story**:
drawing is a small part, about half of the time nothing runs in the game's code (the main thread
waits for workers), decode + file reads + IOP copies are about a tenth; "decoded again and again"
is at best a third of it. The frame report now says where the main thread blocks. The emulator's
timing only ranks changes, so **the console decides** what to optimise next.

Open, in order:
1. **Before the console arrives** (hardware.md, "To do before it arrives"): `run-ps2link.sh` is
   untested until then (a native `ps2client` is built and on PATH); the sweep's last gaps: trading (the pad driver can't walk to the
   vendors yet), the Assassin (`tools/port/class-sweep.sh` covers the other six in town),
   and the other classes in a fight; **a long session's memory**: the Act 3 fight after fights in
   Acts 1 and 2 halts on a fragmented heap, and dense packs start a decode storm
   (PORTING_LOG, 2026-12-02, evening: what was tried, and the cap-raising idea that wasn't);
   **sync with Redivivus, after the first console boot** (its own piece of work, on a branch):
   the snapshot is from 2026-11-15 and upstream was 1,967 commits ahead on 2026-12-02, with
   a new layout: Storm moved from `3rdparty/Storm` to `Source/Storm` (overrides and
   `cmake/port.cmake` name the old paths), x64, Mac and server targets, a Lua layer under
   `Redivivus/`, and changes to `CMakeLists.txt` and `d2_link_support.s` (regenerate
   `link_data.cpp`). `tools/sync-redivivus.sh` can't apply it (directories renamed by letter
   case only, on a case-insensitive disk); `git merge-tree --write-tree
   --merge-base=<UPSTREAM revision> HEAD upstream/main` can, and since HellStation has no
   edits under `Source/` or `3rdparty/`, those trees can be taken from upstream whole. The
   conflicts in paths we carry were `CMakeLists.txt` and `.gitignore`. Overrides hook
   generated code by mangled symbol and file, so expect link errors to fix one by one, then
   the sweep and the PS2 routes again;
   optionally a `mass:` (USB) data path.
2. **On the console**: the first-boot checklist in hardware.md (CPU check, address errors,
   sound, speed, memory), then the controller by hand.
3. **Controller, left for a real pad**: the owner's four decisions (controller.md, "For the
   owner to decide"; built on the proposed defaults); feel tuning; a real cube recipe through
   Transmute (the button's click isn't confirmed); gambling; the skill tree's ✕ Learn with
   points to spend; ✕ on a wandering NPC from ~220 px once didn't open the
   menu; some prompts overlap game text (skill popup's bottom row, the vendor grid; item prompts now ride the game's tooltip); step 6
   (`input.ini` rebinding, SDL GameController for the Linux build).
4. Then the parked list under "Next" (sound encoding, memory for speed, fights, disc loads).

**2026-11-21 (evening): the game plays by pad on the PS2.** Stick walking, a soft target with
a glow on the ground, ✕ to attack / talk / use / pick up, the waypoint list and NPC menus by
D-pad, Select's panels with item hopping: town to a Black Marsh fight and back with pad input
only (PORTING_LOG, "playing in game by pad"; `tools/port/paddrive.py`). Later that night: skill
slots bind and cast, the stash, cube (with Transmute) and vendors (tabs, buy, sell, repair) all
by pad. Footage: `~/Movies/HellStation/2026-11-21-pad-play.mp4` (local). Built on the proposed
design's defaults: **the owner's four decisions (controller.md, "For the owner to decide")
are still open**, and the feel needs a real pad.

**2026-11-21 (late): magic item names were `%1 %2` on the PS2**: two generated formatters read
`va_list` as an x86 stack pointer; replaced (`overrides/varargs_format.cpp`, PORTING_LOG; an
upstream draft in `docs/port/upstream/`).

**2026-11-21: the menus are done by pad, with a native-looking overlay the owner approved.**

**2026-11-20 (end of day): next is the controller system** (see "Next", item 0). The day also
added the UBSan alignment sweep (`tools/port/sanitize-sweep.sh`, four fixes, clean), PCSX2
closing itself after runs, and the sound encoder at -O2 with waste counters.

**2026-11-20 (late): the IOP's spare 1.5 MB is used.** 1 MB caches the disc (town from the
disc 44 s -> 12 s); the rest, up to 1.25 MB when run from the host, holds copies of decoded
sprites (65-73% of fight decodes become 1.8 ms copies). Both are RPC servers in our IOP module.

**2026-11-20 (overnight session): sound.** Both ports play the game's sound. On the PS2 it runs
on SPU2 hardware voices from SPU2 memory (`backend/ps2/audio.cpp` + the IOP module
`backend/ps2/iop/hsaudio.c`, embedded in the ELF). Costs: 1.6 MB of main RAM (sample cache
448 KiB in its own arena, the 651 KiB sound table, a 256 KiB lock scratch), paid for by
dropping the sprite cache from 3 to 2.5 MB; town ~22 FPS (was 25). Fights peak at 24.0 of
25.1 MB. Sounds over 128 KiB stream from the archive. Not yet listened to on the PS2. Details
and numbers: PORTING_LOG, "2026-11-20: sound".

**2026-11-20: the pad can type** (L3+R3 toggles text entry; the D-pad types), and **-Os is the
default EE build** (an -O2 build ran out of memory in the fight test with sound in).

**2026-11-20: a disc image boots.** `tools/port/make-iso.py` (or `run-pcsx2.sh --iso`) builds a
DVD image from the ELF and the user's own MPQs; booted from it, the game reads data from
`cdrom0:` through a 1 MB read cache on the IOP and keeps saves on the memory card (formats an
unformatted card in slot 1). New character -> Rogue Encampment at 22-25 FPS in PCSX2. Loads:
town 12 s, walking stalls up to 4 s. PORTING_LOG, "a disc image boots".

With the heap stopped at a retail 32 MB (PCSX2's Extended RAM off), the game boots, loads saves,
walks every town tested (Act 1 to Act 5) and fights in Act 1's Black Marsh without running out of
memory. Towns run at 22-25 FPS. Fights are 25 FPS most of the time, but some stretches drop to
4-8 FPS while sprites are decoded over and over (see "Fights" below). The owner's
goal is **a disc in a stock retail PS2**; don't pitch emulator-only or "extended RAM" setups.
Every change is measured at the retail cap.

Commits on `main` may not be pushed yet (the owner pushes). `git log origin/main..main`
lists them: the DirectSound shim and SDL mixer, the PS2 sound backend and IOP module, the memory
policies that make room for sound, the yield fix, -Os by default, the disc image and disc boot,
pad text entry, and their docs.

**Overnight gotchas (also in PORTING_LOG):** on the EE a yield only rotates the caller's
priority (`hs_yield` sleeps 100 us now); Sony's CD driver reads a DVD's path table from sector
257; PCSX2 calls an image a CD if its root directory is 2048 bytes; `fstat` on `cdrom0:` reports
nothing; the memory card's getstat answers for missing paths and it refuses O_TRUNC; PCSX2's
memory cards start unformatted; `pkill -f` on PCSX2's path kills any shell whose command line
contains that text (use `tools/port/stop-pcsx2.sh`, which matches the process name).

### What 2026-11-19 did (numbers in PORTING_LOG)

- One TLSF-style heap for malloc and the VirtualAlloc regions (`backend/ps2/memory.cpp`).
- 485 KiB of program image back: unused renderers dropped, a duplicate palette table shared.
- Faster `memset`; the DCC decoder (`Source/D2CMP/SRC/Codec.cpp`) built at `-O2` with inlining.
- **Memory report names owners**: Fog's exact-size blocks are tallied by the file and line that
  asked, and big whole-file loads are listed by name (`overrides/fog_exact_alloc.cpp`, printed
  every 4th `mem` report as `KiB in ... from File.cpp:line` and `files:` lines).
- **Panel art only while its panel is open** (`overrides/panel_art_lazy.cpp`, a wrap on
  `DRAW_UI`): skill tree, character panel, trade, mercenary, party, waypoint list, other acts'
  automap tiles. 1.6 MB back in fights. That paid for a **3 MB sprite cache** (was 2 MB).
- **Decoder clear**: the second 110 KiB block-table clear per direction now clears only what pass 1
  cleared (`overrides/dcc_clear.cpp`, via a redirect of Codec.cpp's `memset` calls). 8% off a
  decode; the first 200 decodes of every run are checked byte-for-byte against the full clear
  (`dcc clear check:` line in `hs.log`).
- Profiler counts memset callers as well as memcpy; the `dcc:` log names the most-decoded files.

### Memory at a glance (Black Marsh fight, `-Os`, 3 MB sprite cache)

Heap limit 25,182 KiB (32 MB minus 6.4 MB program image and kernel); fights peak at about
23,300 KiB taken. Of Fog's 13.4 MB of exact-size blocks: data tables kept raw 2.1 MB, sprite
cache 3 MB, tile LRU 2 MB (67-80% full in Black Marsh), string tables ~1.2 MB, UI art ~1.1 MB,
AnimData.d2 0.56 MB.

## Next, in the order I'd take them

**0. The controller system (owner's priority, agreed 2026-11-20).** The owner wants a complete
controller system, not the current pad-as-mouse: context-aware menus (character select/create by
D-pad focus), stick walking, soft targeting with a glow on the ground, skills on face buttons with
on-screen glyphs, belt on the D-pad, panel hotkeys, cell hopping in inventory/stash/vendor.
Design, default layout and a six-step plan with exit criteria: [controller.md](controller.md).
Steps 1 (groundwork) and 2 (front-end menus by focus) are done, and the front end has an
overlay the owner approved in PCSX2 on 2026-11-21: the focused button lights up with a fire
glow, class portraits get a glow on the ground at their feet, `✕ Select` / `✕ Play` sits
beside the focus, ○ beside the screen's EXIT button (`overrides/controller_overlay.cpp`, a wrap on
`D2GFX_EndScene`). **Read controller.md's "Visual style" before drawing anything**: the owner
wants everything to look native to Diablo II (light the game's pixels, the game's font and gold,
prompts inline beside what they act on), never boxes or a legend bar.

**Steps 3-5 have a first cut (2026-11-21 evening); step 3's exit check passes on the PS2.**
Skill slots bind and cast on the PS2; stash, vendor and cube work by pad. Open: a real cube
recipe through the Transmute button, gambling, the character panel's stat buttons, then step 6 (rebinding, SDL GameController, a per-character sidecar if
the game's own hotkeys aren't enough). **Research done 2026-11-21; design proposed** (controller.md, "In-game: what
the console Diablos did" and "In-game design (proposed)"). The research covered: how Diablo II: Resurrected on console (the main reference), Diablo on the PS1 and
Diablo III on Switch handle targeting and its ground marker, skills on buttons, the belt,
inventory/stash/vendor navigation, always-visible panel hotkeys, pickup, NPCs and waypoints.
Turn that into a per-context design (layout, what's drawn, which glyphs where) and show it to the
owner before building step 3 (stick walking, soft targeting with the ground glow, ✕ interact).
The owner's stated wants: a glowing mark on the ground where you're targeting, panels like the
inventory with their hotkeys always shown on screen, the menus' style throughout.

Code: `Redivivus/port/input/controller.cpp`, `overrides/controller_game.cpp` (game state),
`overrides/controller_overlay.cpp` (drawing), `backend/ps2/pad.cpp` (padman). The SDL backend has
no gamepad support yet; test with `pad` script steps (`tools/port/scripts/pad-*.txt`), and look at
frames (`run-linux.sh --frames`). `pad-load-save.txt` and `pad-new-character.txt` assume the
Linux test save has two characters (Hellstation, AB); a third changes where Down lands.

**Parked, lower priority than the controller:** lazy sound encoding (encode just ahead of each
voice's play position instead of whole buffers at Unlock; `backend/ps2/audio.cpp` logs
`encoded X frames/s ... (Z frames/s unplayed)`, 35-70% of encoding is wasted in fights; costs
per-voice PCM in EE RAM), USB/OPL loading (the practical way onto a retail console), fight speed on
a disc boot (L2 gets only ~300 KiB there).

1. **Listen to it.** Sound has only been checked by readback, voice envelopes and (on Linux) an
   analysed WAV. Run PCSX2 with audio on and listen: effects, ambience, music, the mix balance.
   If a core is silent, look at the MMIX settings in `backend/ps2/iop/hsaudio.c`.
2. **Memory for speed.** With sound in, the sprite cache is back at 2 MB (2.5 MB ran out of
   contiguous memory after minutes in a fight), so big packs are slow again. Room to win back:
   the 651 KiB sound table (sounds.txt rows, fixed 142-byte stride), the 448 KiB sample cache
   (compress it), the 256 KiB DirectSound scratch, raw data tables (2.1 MB). Fragmentation is
   the real enemy: decoded sprites are 20-600 KiB blocks churning through one heap.
3. **Fights: fewer or cheaper decodes.** Done in part: decodes are copied into up to 1.25 MB
   of the IOP's spare RAM and 73% of fight decodes became 2.8 ms copies instead of 13.5 ms
   decodes (`backend/ps2/iop/l2.c`, PORTING_LOG "a second sprite cache"). Still open: a hit
   costs 1.8 ms for 17 KiB (was 3.2 before the ring's entries were aligned); on a disc boot the
   disc cache leaves it only ~300 KiB (512 KiB of disc cache was measured: town load 17 s
   instead of 12, so the disc keeps 1 MB); stores over 32 KiB still wait.
4. **The disc: load times.** It boots and plays from a PCSX2 DVD image, with a 1 MB read cache
   on the IOP: 12 s into town, walking stalls up to 4 s. Next would be laying files out so what
   loads together sits together. Real hardware can't boot a burned DVD-R without a modchip or FreeMcBoot+ESR; USB/HDD
   loading (OPL) is the practical way onto a console and may be worth supporting.
5. **Real hardware** (plan: [hardware.md](hardware.md)): unaligned loads fault there, where PCSX2 reads wrong data quietly.
   `tools/port/sanitize-sweep.sh` (Linux UBSan build at the PS2's 640x480) found four in
   town/waypoint/fight paths, now fixed, and is clean; widen it to other acts, trading, the
   stash and other classes; null
   reads too (PCSX2 logs them as "TLB Miss" and carries on: grep `pcsx2.log` after a run; one in
   GfxHash was fixed, a fight session shows none).
6. **The class-select voice lines** load on demand now, but the scripted run never requested
   one; check by clicking classes by hand.

**Don't retry a self-resizing sprite cache.** Evicting sprites from outside the game's own paths
(at `InitLevel`, from a per-frame governor, or inside a failing allocation, with the cache's pick or
hand-picked idle sprites) froze the game every time, and a limit below what the cache holds makes
the game's next sprite allocation wait forever. Fixed sizes only.

## How to run it

The current PS2 build dir is **`build-ps2-os`** (`-Os`, now the default; retail heap; has the owner's save). `build-ps2` is now -Os too after a reconfigure.
`build-ps2-osprof` is the same with the profiler (`-DHS_PS2_PROFILE=ON`). `build-ps2` is stale.

```sh
tools/port/ps2.sh cmake --build build-ps2-os
tools/port/run-pcsx2.sh --build build-ps2-os --seconds 1200 \
  --script tools/port/scripts/load-save-normal.txt              # loads the save, closes panels
HSB=build-ps2-os tools/port/drive.py wp                          # town waypoint -> Black Marsh
HSB=build-ps2-os tools/port/drive.py hunt 14                     # 14 rounds of fighting
```

- Logs: `<build>/run/hs.log` (over `host:`): `frame N` pacing every 250 frames, `mem` lines,
  owner tallies, `dcc:` decode lines, `panel art:` loads/frees. A RAM ring is read over PINE into
  `run/ring.log` when the runner's sleep ends.
- Profile: build `build-ps2-osprof`, run the same, then aggregate `prof` lines over the frames you
  care about and resolve with `tools/port/ps2.sh mips64r5900el-ps2-elf-addr2line -f -C -e
  build-ps2-osprof/d2.elf <addrs>`. `prof memset/memcpy from <addr>` lines give callers by bytes.
- Fight results vary a lot run to run (which monsters, where the mercenary walks): one run is
  25 FPS throughout, the next has 4-8 FPS stretches. Compare decoder changes with paired
  measurements (the `dcc clear check:` pattern: same decode both ways), not frame times.
- `run-pcsx2.sh` closes any running PCSX2 first, so the owner's open session goes with it. It
  rewrites PCSX2.ini keys (HostFs, PINE, ExtraMemory, logging). The BIOS is the owner's choice in
  PCSX2's settings; never install or pick one. Runs lag the owner's Mac: keep them short.
  The runner closes PCSX2 when the run ends (`--keep` leaves it open); a script that finishes
  early stops it with `tools/port/stop-pcsx2.sh`. Don't use `osascript ... quit`: PCSX2 asks
  for confirmation and the window stays open on the owner's screen.
- Scripts are keyed to presented frames: main menu by ~500, character list ~50 after Single
  Player, town ~60 after the difficulty. **Loading the owner's save** (local only, never
  committed): Single Player (400,308) at 550, OK (700,555) at 760, Normal (400,281) / Hell
  (400,367) at 840. A new build dir has no save: copy `run/hsroot/` from `build-ps2-os`.
- **Live input:** `tools/port/live.sh --build <dir> "<step>"...` appends steps to `run/live.txt`
  (read about once a second). `+N` offsets count from when the file is read, so give them
  cumulatively. Send `move x y`, then `click x y [right]` ~12 frames later. `key 0x49` (I), `0x54`
  (T, skill tree), `0x43` (C), `0x4F` (O, mercenary). `where` logs nearby monsters/objects/exits
  with the point to click (object 119 is Act 1's town waypoint; Black Marsh is about (125, 219) in
  the Act I waypoint list). Teleport doesn't work in town.
- `tools/port/winshot.sh PCSX2 out.png` / `winrec.sh PCSX2 out.mov <secs>` capture the PCSX2
  window. Captures stay out of the repo (game art): put them in a scratch folder.
- Game data is `$D2DATA` (default `~/d2data`), symlinked into the run folder, never copied.

### The other builds (definition of done)

- Stock Windows: `cmake --build build` (must link).
- Linux i686: `tools/port/linux-i386.sh cmake --build build-linux`. **The debug link needs more
  memory than Docker currently has free** (the owner runs other containers; ld was killed three
  times with ~3.9 GB free). `build-linux-nodbg` is configured with `-g0` and links fine. Town smoke
  on it: run the binary as `tools/port/run-linux.sh` does (that script hard-codes `build-linux/d2`)
  with `HS_INPUT_SCRIPT=/src/tools/port/scripts/rogue-encampment.txt`, 900 s; last pass 22,200
  frames, no halt. Don't stop the owner's containers without asking. Both `build-linux-nodbg`
  and `build-linux-asan` (`-g1`) linked on 2026-12-01 with the owner's containers up.

## Gotchas that cost hours (don't relearn them)

1. **PCSX2's EE recompiler loses the upper half of a non-aligned `LWR`.** Every EE object goes
   through `tools/port/ee-cc-launcher.sh` -> `ee-lwr-fixup.py`. Symptom without it: negative values
   from packed structs compare as huge positives (units teleporting along walks).
2. **PCSX2 doesn't fault on misaligned word loads; it reads wrong data.** A real PS2 raises an
   address error. Treat "works on Linux, garbage on PCSX2" as alignment first. Packed structs
   (e.g. D2Client's 34-byte skill-tree entries) need `memcpy` access in hand-written code.
3. **The EE build has no inlining or IPA cloning** (`cmake/ps2-ee.cmake`): overrides patch functions
   by symbol. A hand-written file that needs inlining gets a per-source exemption in
   `cmake/port.cmake` (as Codec.cpp has); otherwise even `inline` helpers become calls.
4. **The EE kernel has only 256 semaphores and no time slicing**, but an interrupt that wakes a
   higher-priority thread pre-empts. Shared state needs interrupts off (DIntr/EIntr) or a lock, and
   every wait or spin must yield.
5. **Single player runs the game server inline on the main thread.**
6. **Docker bind mounts sometimes serve a stale file** right after an edit (CMake "Parse error" or
   an old object). Rerun.
7. **Generated code (`Source/`, `3rdparty/Storm`, `3rdparty/crashy`) is never edited.** Route around
   it in `Redivivus/port/`: overrides (weaken and replace; same-file callers reach yours), wraps
   (rename the definition in one object; only callers outside it reach yours), and statics
   globalized by rename (all in `cmake/port.cmake`, documented in `docs/port/overrides.md`). A
   wrap entry can also name a *reference*: `"D2CMP|Source/D2CMP/SRC/Codec.cpp|memset"` sends that
   object's memset calls to `hs_orig_memset`.
8. **PCSX2's cycle counter is an instruction-count model**, so cycle timings on PCSX2 only rank
   changes that remove work; micro-optimisations need hardware.
9. **Wall-clock decode timings include pre-emption** of the decoding thread: compare paired runs.

## Owner preferences

- Commit finished, verified work as it goes (the owner, 2026-12-02: "just commit as needed");
  push only when asked. Never force-push `main`.
- Commits are the owner's alone: no co-author lines, no tool or model names anywhere (commit
  messages, comments, docs). The commit email is the GitHub no-reply address in this repo's git
  config. The hooks enforce this (`git config core.hooksPath tools/hooks` on a fresh clone).
- Short plain-language status updates while long work runs; report with numbers. PORTING_LOG
  entries open with an "In short:" headline (what got N FPS by doing X).
- The owner wants visible results (footage, a clean README, a working demo) and an honest story
  with numbers: playable progress over infrastructure polish.
- The repo is HellStation's own. Don't re-add Redivivus's scaffolding (CI, templates, README).
- **Show visible work early and often** (a PCSX2 run with `--keep`, or frame captures) and keep
  going between check-ins; don't end a turn on a question when the next step is clear. The owner
  catches off-spec work by looking, and left once for a night that produced only a question.
- UI must look native to Diablo II (controller.md, "Visual style").
- Take dated PCSX2 screenshots of visible progress for the dev log: `docs/devlog/`, named in
  the PORTING_LOG entry (`tools/port/winshot.sh PCSX2 <file>`; AGENTS.md rule 1's exception).

## Local-only state (not in git)

- Build dirs: `build-ps2-os` (current, has the save), `build-ps2-osprof` (profiler),
  `build-linux-nodbg` (links), `build` (mingw), others stale.
- Footage is in `~/Movies/HellStation/` (`before-vs-after.mp4`).
- Build logs (`build*.log`) are ignored.
