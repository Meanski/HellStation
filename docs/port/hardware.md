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

`tools/port/run-ps2link.sh` does this with the run folder, scripts and log of `run-pcsx2.sh`
(see "To do before it arrives").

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

1. ~~**Logging without a host.**~~ Done 2026-11-25 (PORTING_LOG): the log file is picked once;
   a disc/OPL boot with no host logs to `mc0:/HELLSTAT/hs.log` (8 KiB batches, 512 KiB cap). Read
   it with uLaunchELF (copy to USB), or from a card dump with `tools/port/mcread.py`. The serial
   copy gives up if the UART stalls.
2. ~~**A crash report.**~~ Done 2026-11-25: address errors, null reads (TLB misses), bus
   errors and traps log the registers and return addresses, write the log out and show the
   registers on screen (`backend/ps2/crash.cpp`). `tools/port/symbolize.sh <log>
   build-ps2-os/d2.elf` (inside `tools/port/ps2.sh`) names the frames.
3. **USB data path (`mass:`), optional.** Loading the MPQs straight from a USB stick with
   `bdm`/`usbmass_bd` IRX modules, without OPL or a disc image. Needs the IRXs embedded like
   `hsaudio.irx`, and `hs_data_dir()` choosing `mass:` when booted from it.
4. ~~**`run-ps2link.sh`**~~ Written 2026-11-25, untested: `tools/port/run-ps2link.sh --ip <console>
   [--script steps.txt] [--crash-test load]` stages the run folder as `run-pcsx2.sh` does and
   serves `host:` from it with a **native** `ps2client` (build it from github.com/ps2dev/ps2client;
   the one in the ps2dev image is Linux and sits behind Docker's NAT). ps2client's `-t` is an
   idle timeout, so the script times the run itself. Unchecked until the console is here:
   whether `host:` follows the `data/` symlink.
5. ~~**`host:` deletes.**~~ Done 2026-12-01: the BIOS's FILEIO is patched at boot
   (`sbv_patch_fileio`: its remove fell through to mkdir, and its getstat/dread raced with
   other transfers), and every `host:` boot checks a delete and logs it.
6. ~~**The IOP's memory under a loader.**~~ Done 2026-12-01: the disc cache leaves 320 KiB of
   the IOP for PADMAN and the rest, and logs what it took.
7. ~~**A native `ps2client`**~~ Done 2026-12-02: built from github.com/ps2dev/ps2client
   (`make`) in `~/src/ps2client`, linked into `~/.local/bin` (local to the owner's Mac).

## What to check on the first boot

- The `CPU check:` line in `hs.log`. `ee-lwr-fixup.py` adds `sll rt,rt,0` after every LWR to
  work around PCSX2's recompiler; on hardware it should be a no-op and the check should read
  correct. PORTING_LOG "2026-11-17: units teleporting in town" has the probe.
- `FILEIO check: patch applied, delete ok` (a ps2link boot) or `patch applied` (a disc boot).
  `FAILED` means the BIOS's file module isn't the one ps2sdk's patch knows: deletes and
  directory listings are then suspect.
- On a disc or OPL boot, `disc: N KiB read cache on the IOP (its largest free block was M
  KiB)`: under OPL, M says how much of the IOP its modules leave us. Then `audio: IOP memory
  free` and `pad: port 1 open` should still follow.
- `sprite decode on thread`: there should be none (sprite loads run on the drawing thread
  since 2026-12-02). `tile cache: the heap is tight` lines say the heap got within 640 KiB of
  full; `heap: failure` then a `Fog halt` on the crash screen is running out for real.
- **Address errors.** A real EE faults on misaligned loads where PCSX2 reads wrong data. The
  UBSan sweep (`tools/port/sanitize-sweep.sh`) is clean on towns, waypoint, Black Marsh fights
  and the pad paths; anything else may crash. A crash shows "HellStation stopped" with EPC,
  BadVAddr, RA and SP, and the log (with `HS-FRAME` lines) is in `hs.log` or on the card.
- **The crash report itself**: a file named `crash-test` beside the ELF (ps2link boots) holding
  `load` (a misaligned load) or `fetch` (a misaligned jump) crashes on purpose at boot. PCSX2
  can't raise either; the console should show the report for both.
- Null reads (PCSX2 logs them as "TLB Miss" and carries on; hardware faults).
- Sound on SPU2 (never listened to on any PS2, emulated or real).
- Speed: towns 22-25 FPS and fights in PCSX2 are an instruction-count model, not hardware.
- Memory: the `mem` lines' peak against the 25,182 KiB heap limit.
- **The controller with a real DualShock 2**: the in-game scheme (controller.md) has only been
  driven by scripted pad steps. Feel (stick dead zone, target cone, repeat rates) needs hands.
