# Running on a real PS2

Written 2026-11-25. Nothing here has been run on hardware yet: every result so far is PCSX2
(2.8.2, the owner's SCPH-70004 BIOS, retail 32 MB). This is the plan and what to check.

## The console

The owner is buying a **slim SCPH-7000x** (SCPH-70002, the Australia/NZ PAL model; the last
digit is the region: 1 US, 2 AU/NZ, 3 UK, 4 Europe). Why that series:

- **A real IOP.** From the 75000 series on (75000, 77000, 79000, 9000x, and the Bravia
  KDL-22PX300 TV) the IOP is emulated by a PowerPC ("Deckard"). We run our own IOP module
  (`backend/ps2/iop/`: SPU2 sound, the disc read cache, the second sprite cache in the IOP's
  spare 1.5 MB), so the 7000x is the hardware that code was written for.
- **Ethernet built in**, for ps2link (below).
- **FreeMcBoot** runs on every 7000x.
- Same 32 MB as every PS2.

The owner also has a Bravia KDL-22PX300 (PS2 in the TV's base). It is a fallback: OpenTuna
(not FreeMcBoot) is reported to run on it and OPL to work, but its IOP is Deckard and it's
unknown whether its Ethernet and USB ports reach the PS2 side. If something fails on the TV,
the 7000x tells us whether it's our code or the late hardware.

Shopping list: the console with its power brick, a memory card with FreeMcBoot pre-installed
(8 MB or more; the game saves to `mc0:/HELLSTAT`), a FAT32 USB stick, a component cable or an
HDMI adapter (the game outputs NTSC 60 Hz 640x448; PAL composite may show black and white), an
Ethernet cable, an original DualShock 2.

## Two ways to boot it

### A. ps2link over Ethernet (development; do this first)

1. Run ps2link from FreeMcBoot (via uLaunchELF), console on the same network as the Mac.
2. On the Mac, from the build's `run/` folder (where `data/` links the MPQs and `hsroot/`
   holds saves): `ps2client -h <ps2-ip> execee host:d2.elf`.
3. `host:` is then the Mac over the network: data, `hs.log`, `input.txt` scripts and
   `live.txt` steps all work as in PCSX2. Loads will be slower (network file reads).

Not yet in `tools/port/`: a `run-ps2link.sh` that does what `run-pcsx2.sh` does (run folder,
script, log) against a console. `ps2client` isn't in the ps2dev image's PATH yet either; check.

### B. The disc image through OPL (what a player would do)

1. `tools/port/make-iso.py` (or `run-pcsx2.sh --iso`) builds the ISO from the ELF and the
   owner's own MPQs. It already boots in PCSX2 as a DVD.
2. Copy it to `DVD/` on a FAT32/exFAT USB stick (or an HDD on a fat PS2 with the network
   adapter, much faster than PS2 USB 1.1 at about 1 MB/s).
3. Start Open PS2 Loader from FreeMcBoot and pick it. OPL presents the ISO as `cdrom0:`, so the
   game takes its disc path: data from `cdrom0:`, saves on `mc0:/HELLSTAT`.

Untested: whether our IOP module and the disc read cache work under OPL's CDVD emulation
(OPL replaces CDVDMAN; we call Sony's CD driver), and load times off USB.

## To do before it arrives

1. **Logging without a host.** `hs_log` (`backend/ps2/main.cpp`) tries `open("host:hs.log")`
   on every call until it succeeds. On a disc or OPL boot with no host that is a failed open
   per log line (cost unknown on hardware). Try once; on a disc boot write the log to
   `mc0:/HELLSTAT/hs.log` instead (capped; the card is 8 MB) or keep the RAM ring only and
   dump it on exit. The serial port (`sio_puts`) needs soldering; don't count on it.
2. **USB data path (`mass:`), optional.** Loading the MPQs straight from a USB stick with
   `bdm`/`usbmass_bd` IRX modules, without OPL or a disc image. Needs the IRXs embedded like
   `hsaudio.irx`, and `hs_data_dir()` choosing `mass:` when booted from it.
3. **`run-ps2link.sh`** (above).

## What to check on the first boot

- The `CPU check:` line in `hs.log`. `ee-lwr-fixup.py` adds `sll rt,rt,0` after every LWR to
  work around PCSX2's recompiler; on hardware it should be a no-op and the check should read
  correct. PORTING_LOG "2026-11-17: units teleporting in town" has the probe.
- **Address errors.** A real EE faults on misaligned loads where PCSX2 reads wrong data. The
  UBSan sweep (`tools/port/sanitize-sweep.sh`) is clean on towns, waypoint, Black Marsh fights
  and the pad paths; anything else may crash. An exception screen's EPC goes through
  `tools/port/symbolize.sh`.
- Null reads (PCSX2 logs them as "TLB Miss" and carries on; hardware faults).
- Sound on SPU2 (never listened to on any PS2, emulated or real).
- Speed: towns 22-25 FPS and fights in PCSX2 are an instruction-count model, not hardware.
- Memory: the `mem` lines' peak against the 25,182 KiB heap limit.
- **The controller with a real DualShock 2**: the in-game scheme (controller.md) has only been
  driven by scripted pad steps. Feel (stick dead zone, target cone, repeat rates) needs hands.
