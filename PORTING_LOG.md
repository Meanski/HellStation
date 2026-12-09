# Porting log

Append-only, newest last. Each entry is dated and records one fact: a stub, an alignment fix, a memory
measurement, a decision and its evidence.

## 2026-11-17: project set up

- Base: Redivivus `dd289669` (2026-11-15). `upstream` = jaenster/redivivus (fetch-only).
- Scope: LoD 1.14d. Classic is a fallback only if a measured memory profile forces it.
- Controller support in scope from Phase 1 (`docs/port/controller.md`).
- Host: Apple Silicon (arm64), macOS 26.7.1. Docker 27.4. `ps2dev/ps2dev:v2.0.0` is a native arm64
  image (the brief expected amd64 under emulation). It has EE GCC 15.2.0, plus SDL2, gsKit, audsrv,
  padman, ps2mouse, ps2kbd and bdm in the image. That settles the brief's "verify" on SDL2-for-PS2:
  the port is present.

## 2026-11-17: Phase 0 build

- `cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake` + ccache, Homebrew mingw-w64 14.0.0:
  510 steps, no errors, 2m31 wall on this Mac. `build/d2.exe`: PE32 i386 GUI, 327 MB with debug info.
  The brief's psapi workaround wasn't needed with these headers.
- **Watch:** Homebrew's mingw-w64 targets **UCRT** (imports `api-ms-win-crt-*`), whereas upstream CI on
  Ubuntu links msvcrt. D2 reads MSVC `FILE` (`_iobuf`) fields directly, and the UCRT `FILE` layout
  differs. If the Mac-built exe misbehaves at runtime on Windows/Wine, rebuild with an msvcrt mingw
  (the Ubuntu toolchain in `tools/port` or upstream CI) before suspecting anything else.
- Module gates: 59 wrong-direction pairs, 33 internal-include pairs (upstream's baseline; not ours).
- Not run yet: needs the owner's 1.14d data and Wine/CrossOver or a Windows PC.

## 2026-11-17: Phase 1 container

- `tools/port/linux-i386.sh` builds `hellstation/linux-i386:bookworm`: i686 userland under qemu-i386,
  GCC 12.2, CMake 3.25.1, SDL2 2.26.5, `LONG_BIT` 32. First image build took 3m23.
- Docker Desktop on arm64 had no x86 binfmt handler (`exec format error`). The wrapper re-registers
  `qemu-i386` through `tonistiigi/binfmt` when the probe fails; the registration doesn't survive a
  Docker restart.
- CMake 3.25 in bookworm is above the ≥3.24 the brief requires.

## 2026-11-17: first pixels on an emulated PS2

- `tools/port/ps2-smoke` (gsKit) draws a 640×480 PSMT8 texture with a 256-entry CT32 CLUT, scaled
  to the display, and cycles the palette every frame without re-uploading the indices. That's the
  presentation path planned for D2Gdi's back buffer.
- Runs in PCSX2 2.8.2 (native arm64, Metal) on OpenPS2BIOS 0.6 (MIT, no Sony firmware; sha256
  `3702baa5…1a84`, kept outside the repo in PCSX2's bios folder). Boots with
  `-fastboot -elf`; GS 640×448 NTSC, 60 FPS / 60 VPS, GPU 3%. Gradient and CLUT ordering are correct
  (the CSM1 8–15/16–23 swizzle is handled).
- The ps2dev image ships no make or cmake. `tools/port/Dockerfile.ps2` layers make, cmake, ninja,
  ccache and python3 on the pinned `v2.0.0` image as `hellstation/ps2dev:v2.0.0`.
- PCSX2 rejects a hand-written ini without `[UI] SettingsVersion = 1`.

## 2026-11-17: Phase 0 exit: main menu under Wine

- `tools/port/run-wine.sh` runs `build/d2.exe -w` (Homebrew mingw, UCRT) under Wine 11.0 (Gcenx build;
  Homebrew's own Wine casks were disabled on 2026-09-01), prefix `~/.wine-hellstation`, from a run dir
  of symlinks to `$D2DATA`. Data: the owner's 1.14d LoD set, all 11 MPQs (`MPQ\x1a` headers checked)
  plus binkw32/SmackW32/ijl11.
- Reaches the LoD main menu with the `R2109` build stamp. The UCRT `FILE` concern above didn't block
  startup; it stays on the watch list until a save/load and a log write have been exercised.
- Not yet exercised: single player, character creation, in game.
- `tools/port/winshot.sh` captures one app's window by CoreGraphics window id. Full-screen captures
  are not used: they pick up whatever else is on the owner's screen.

## 2026-11-17: Phase 1: the whole generated tree compiles for i686 Linux

- **Toolchain:** the Phase 1 image is now Debian trixie on the host's own arch, with `g++-i686-linux-gnu`
  14.2 (compiling runs at native speed) and the i386 runtime multiarch (`libsdl2-dev:i386`), so the
  32-bit binary runs in the same container through qemu-i386.
- **Header strategy, decided by measurement:** the non-`_WIN32` half of `d2_platform.h` is a stale
  skeleton. The generated code uses SDK spellings it doesn't provide or provides differently
  (`tagPALETTEENTRY`, `LARGE_INTEGER::u`, `_RTL_CRITICAL_SECTION`, `BITMAPINFO`), and it's generated,
  so it can't be fixed here. The `_WIN32` half is proven against mingw-w64's headers by the shipping
  build. So port builds define `_WIN32` + `_X86_` and compile against **mingw-w64's Win32 API headers**
  (`-idirafter`, public domain, build dependency only), with the host C library underneath.
  `Redivivus/port/prelude.h` reconciles the two: calling conventions (real attributes on i386),
  `__declspec`, the C library owning `FILE`/`timeval`, Winsock owning `fd_set`, 16-bit `wchar_t`
  (`-fshort-wchar`, game wide-CRT calls routed to `wcrt16`), and the MSVC CRT names glibc lacks
  (`win32/msvcrt.h`).
- **Result:** `tools/port/probe-compile.sh`: 462/462 TUs (Source/, Storm, crashy) pass `-fsyntax-only`.
  The first probe on the non-`_WIN32` path failed every TU.
- **Watch on PS2:** `_X86_` gives the x86 `CONTEXT`/`NT_TIB` layouts on MIPS, which is what the code
  reads.

## 2026-11-17: Phase 1: one code path for every port target

- The first full compile failed in two TUs on `d2_platform.h`'s x86 SEH dispatcher: inline asm that
  calls `_RtlUnwind@16`, a PE-only spelling the ELF assembler rejects. It's enabled by `__i386__`.
- A global `#undef __i386__` in the prelude doesn't work: mingw's `winnt.h` `#error`s without an
  architecture and its `Interlocked*` intrinsics disappear.
- Decision: `Redivivus/port/include/x86intrin.h` interposes the one header `d2_platform.h` includes
  between the SDK headers and its x86-only blocks. It forwards to the real header, then retires
  `__i386__`. SDK headers keep their architecture; everything after (the SEH block, the tree's
  `__i386__` paths) takes the generic paths the PS2 build takes, so Phase 1 tests PS2 code paths on
  an easy-to-debug host. Calling-convention attributes are fixed earlier by the prelude, so the i386
  ABI is unchanged. A per-thread `%fs` TIB is no longer needed and was removed.

## 2026-11-17: Phase 1: the LoD main menu renders on i686 Linux

`build-linux/d2 -w` (the generated tree unchanged + `Redivivus/port/`) boots in the Phase 1 container,
opens all 11 LoD MPQs through the virtual `C:\Diablo II`, creates its 800×600 window and DIB section,
and presents the animated main menu through D2Gdi → GDI shim → SDL (headless frame dumps, stable for 4
minutes). Steps and findings, in order:

- **Link:** 162 undefined symbols, all resolved: 116 real, 42 stub-ok (no counterpart on port
  targets), 4 stub-todo (DirectSound, FindFirstFileW). `docs/port/symbols.tsv` has each one with its file.
- **The link-name trap:** Win32 functions that share a name with a host-library function (Winsock vs
  BSD sockets: `socket`, `select`, `send`, `gethostbyname`, …; also `rand`, `fopen`) never showed up as
  undefined. The linker bound the game's stdcall calls to glibc's cdecl functions with other structures.
  The first crash (`NET_GetLocalIp`) came from this. Fixed by defining them in the shim; MSVC `rand`
  (own LCG, `RAND_MAX` 0x7FFF) and path-translating `fopen` come in through `msvcrt.h`.
  **Guard:** `tools/port/check-imports.sh` runs post-link and fails on any host import not in
  `docs/port/host-imports.txt`. It caught a mis-typed `select` immediately.
- **The reverse trap:** SDL's own `socket()` call bound to *our* stdcall `socket` (a non-PIE executable
  exports what shared libraries reference) and smashed the stack inside SDL init. Fixed with
  `-fvisibility=hidden` for game, shim and backend; check-imports now also fails on exported symbols.
- **Storm needs Windows' VirtualAlloc guarantees:** (1) reservations are cheap: zero-filling a whole
  reservation up front stalled Storm's async I/O worker for minutes under qemu. Now `hs_vm_reserve`
  (lazy mmap), decommit = zeroed pages. (2) Reservations are 64 KiB-aligned: `SMemFree` finds a heap's
  descriptor from the top 16 bits of a block address (`uLink << 16`), so 4 KiB alignment crashed.
  **PS2 note:** there's no virtual memory there; Storm's reservation sizes will need tuning to real RAM.
- **Handles:** the game passes non-window HWNDs (e.g. `GetDesktopWindow()`); window handles are
  validated by registry membership, never by dereferencing.
- **Diagnostics built on the way:** symbolized crash/long-wait/critical-section stacks
  (`tools/port/symbolize.sh`), frame-pointer walking from the signal context (glibc `backtrace()` fails
  inside handlers under qemu), stack scanning for frames interrupted in libraries, all-thread sampling on
  SIGINT, `HS_TRACE`/`HS_TRACE_WAITS`. Non-PIE link so addresses are file addresses (as on the PS2).
- **Not yet ported from upstream's `d2_patch.cpp`:** the LRU single-node unlink fix (Blizzard's bug; its
  callers are in the same TU, so `--wrap` can't reach them; it needs a weakened-symbol override),
  the `R2109` version stamp, and the Patch_D2/levels check.
- **Watch:** Storm's lists treat negative pointers as terminators (`(intptr_t)p <= 0`), which assumes
  every node is below 2 GB. That holds here (stack 0x408…, heap low) and on the PS2, but anything
  that moves allocations above 0x80000000 would break it.

## 2026-11-17: Phase 1: in game, Rogue Encampment (Act 1), on i686 Linux

`tools/port/scripts/rogue-encampment.txt` drives the build headlessly: main menu → Single Player → new
**LoD** Barbarian "Hellstation" → OK → Rogue Encampment, next to Warriv, with rain, the campfire and the
full HUD. It stayed stable in town for thousands of frames (14,600 presented frames in the run).

- **Scripted input:** `HS_INPUT_SCRIPT` steps keyed to the presented-frame count (deterministic at any
  host speed), injected through the same event path as real input. This is the smoke test and the
  future controller harness.
- **`D2.LNG`:** the game loads its language module as a data file for accelerators and error strings,
  both of which have fallbacks. The owner's 1.14d bundle has no `D2.LNG`, and port targets have no PE
  resources anyway; `LOAD_LIBRARY_AS_DATAFILE` loads now yield a resource-less module.
- **First generator defect found:** `PALETTE_LoadFromFile` computes the end of its path buffer from
  another local's address (a VC8 frame-layout artefact), so under GCC entering a game halts (Fog line
  57). An upstream issue is drafted in `docs/port/upstream/palette-frame-artefact.md`.
- **Overrides mechanism** (`HS_PORT_OVERRIDES`, `docs/port/overrides.md`): weaken the generated
  definition in the module archive (`objcopy`), rename and globalize the file-statics it needs, and link
  the hand-written replacement as objects into the executable. A per-module stamp source makes the table
  a build input. The palette fix and upstream's LRU single-node unlink fix (portable now: no x86
  `CALL` rewriting) both use it.

## 2026-11-17: Phase 2: the game builds for the PS2 and boots in PCSX2 (blocked in OpenPS2BIOS)

- **Compile:** all 476 TUs for `mips64r5900el-ps2-elf` (GCC 15.2, n32 ILP32) with the same prelude.
  On non-x86 the SDK headers are shown `__i386__` (the x86 layouts the game was decompiled against)
  and the interposer retires it. x86 asm bodies the SDK and `d2_platform.h`'s early part define
  (`%fs` TEB read, INT3, CPUID) are renamed aside and restored as portable definitions; `NtCurrentTeb`
  is a fake TEB/PEB with an empty module list. `time_t` is the C library's; `int32_t` is forced to
  `int` for game code (EE GCC makes it `long`, which collapses `d2_platform.h`'s overloads); RDTSC is a
  counter; `d2_crt_impl.cpp`'s x87 `__ftol2` is excluded (declared, never called).
- **Link:** `cmake/ps2-ee.cmake` on ps2dev's own toolchain file minus `-O2`, plus the WHOLE_ARCHIVE
  link feature CMake lacks for "Generic". The R5900 has no LL/SC, so `__sync_*`/`__atomic_*` are
  library calls; `backend/ps2/atomics.cpp` implements them with interrupts masked (one core).
- **Size:** first link was 27.3 MB, mostly 16.6 MB of `.rodata`. `d2_enums.h` gives every TU its own
  copy of thousands of namespace-scope `static const` constants. `-ffunction-sections
  -fdata-sections --gc-sections` (all port targets) cut the image to **10.3 MB** (text 6.7 MB, rodata
  0.2 MB, bss 2.5 MB), leaving about 21 MB of a stock 32 MB PS2 for the heap. No Extended RAM needed so
  far (and OpenPS2BIOS mis-places the stack at 0xFFFF8000 when it's enabled).
- **Backend:** `backend/posix` (files, threads) is now shared by Linux and the EE (newlib + ps2sdk
  pthread glue); `backend/ps2` adds gsKit PSMT8+CLUT presentation, logging and the atomics.
  Data reaches the EE through PCSX2's `host:` (needs `[EmuCore] HostFs = true`).
- **Debugging without a console:** OpenPS2BIOS doesn't route EE printf, and file I/O is unavailable
  during static construction (fio is set up by a constructor). `hs_log` writes into a 64 KiB RAM
  ring, and `tools/port/pine-log.py` reads it out of a paused/crashed PCSX2 over PINE. abort/terminate
  log their callers; `--wrap=malloc…` logs large allocations with callers.
- **Found with those:** (1) the game asks `CreateThread` for multi-MB stacks (virtual on Windows, real
  RAM on the EE); EE thread stacks are fixed at 1 MiB. (2) **The link-name trap, EE edition:**
  ps2sdk's kernel `CreateThread(ee_thread_t*)` was bound to our Win32 `CreateThread` (pthread glue's
  thread creation landed in Win32 code), and likewise for Exit/Resume/Suspend/TerminateThread, the
  BSD socket calls and newlib's internal `_mkdir`. `include/hs_ps2_renames.h` renames them (`hs_w32_`)
  for game and shim code; `tools/port/ps2-collisions.sh` runs post-link and fails on any new collision.
- **Blocked:** static construction now gets as far as the game's own threads, then OpenPS2BIOS halts
  with "unsupported syscall=0161ed98" at `SignalSema` (ps2sdk's stub is `li v1,66; syscall`).
  OpenPS2BIOS reads `v1` correctly, so `v1` was changed between those two instructions: an interrupt
  (or a reschedule from one) returning without restoring `v1`. This is a BIOS-level fault, reportable
  to TamaribaEmu/OpenPS2BIOS. Play! 0.72 loads the ELF but shows nothing and doesn't map `host:` to the
  ELF's folder.

## 2026-11-17: Phase 2: the PS2 build reaches the game's init, opens every MPQ, loads its first string table

With the owner-selected Sony BIOS (SCPH-70004 v2.00) in PCSX2. Found and fixed, in order:

- **Static-initialisation order:** ps2sdk's `PTHREAD_MUTEX_INITIALIZER` is `(ptr)-1`, not a constant
  expression, so every `std::mutex` in the shim is initialised at run time by its file's static
  constructor, *after* upstream's game initialisers (which run first) have already called
  `VirtualAlloc`. Zero-mutex → `EINVAL` → `std::system_error` → libstdc++'s exception pool looped
  until the heap was gone. Glibc's initializer is all-zero, which hid this on Linux. Shim locks are
  now `HsLock` (constant-initialised, creates its mutex atomically on first use); file-scope shim
  objects the game can reach early are function-local.
- **Kernel semaphore exhaustion:** the EE kernel has 256 semaphores; ps2sdk's pthread mutexes take one
  each, and the game creates hundreds of critical sections at start-up (356 semaphores requested).
  Failed creations and double deletes left libkernel's priority-0 helper thread spinning, which
  starved `main` (the EE never time-slices). EE locks are now semaphore-free: owner id +
  compare-and-swap, with waiters sleeping briefly; condition waits sleep in slices and re-check.
- **Critical sections the shim didn't create** (zeroed or copied by the game) are no longer destroyed
  on `DeleteCriticalSection` (tagged in `SpinCount`).
- **`-w` by default** on the EE: without it the game looks for a Direct3D device and exits.
- **`_sbrk`:** replaced (fixed heap end read once on the main thread); `HS_PS2_EXTENDED_RAM`
  continues the heap at 0x02000000-0x08000000 for PCSX2 Extended RAM bring-up.
- **Diagnostics:** wrappers for `__cxa_throw` (type + thrower), pthread mutex failures, and a
  call-free recorder for kernel `CreateSema`/`DeleteSema` (runs before libc exists), read over PINE.

**Where it stands:** `WinMain("-w")` runs; every LoD MPQ opens through `host:`; the 800×600 window and
DIB section are created; `string.tbl` (from `d2data.mpq`) loads and passes its CRC. Then loading the
next table (`patch_d2.mpq` / `d2exp.mpq`) returns NULL before any allocation, while Linux loads all
three. Next: why Storm can't find or decompress files in those archives on the EE. Suspect: an
unaligned read in a decompressor or the hash/block table code (PCSX2 doesn't fault on these).

**Memory at this point:** image 10.3 MB + ~19.7 MB of Storm/Fog heap reservations before the main
menu. On the EE every reservation is real RAM; fitting 32 MB means tuning those pools (Phase 3).
`docs/port/overrides.md` notes the temporary `STRTABLE_CalculateCRC` diagnostic override.

## 2026-11-17: Phase 2 milestone: the LoD main menu on an emulated PS2

PCSX2 2.8.2 (owner's SCPH-70004 BIOS, Extended RAM for bring-up), `d2.elf` from this tree: the 1.14d
LoD main menu renders through D2Gdi → GDI shim → gsKit PSMT8+CLUT, animated (snow, torches), at 25
FPS with emulation at 100% speed, PAL 640×512. Data read from the owner's MPQs over `host:`.

The last blocker was a **second generator defect**: `Storm::SMem::SMemCalculateAllocationLayout`
emits `(n ? 7 : 0) + n` for the original `(n + 7) & ~7`, so every Storm heap block is 15 bytes over its
request and none is 8-aligned. Storm's archive records landed at odd addresses (0x…2F3); on MIPS their
32-bit fields are unaligned loads (PCSX2 returns wrong data rather than faulting), so every lookup
except in the first archive failed (`patchstring.tbl` "not found"). The function is static and
reached through its section, so it can't be redirected at link time: on MIPS its entry is patched at
the first `SMemAlloc` to jump to a corrected copy (`overrides/storm_align.cpp`), and `SMemAlloc` is
wrapped to round requests (new `HS_PORT_WRAPS` mechanism: rename the definition in one object,
interpose everywhere else). x86 doesn't care about alignment, which is why Linux never saw it.

Memory: the heap ran past 32 MB into Extended RAM before the menu (DC6 buffers at 0x23…). Fitting a
retail PS2 means trimming Storm/Fog pool reservations (~20 MB at the menu) and the 6.7 MB of
unoptimised code: Phase 3.

## 2026-11-17: in game on PS2; -O0 was the frame-rate problem

- The Rogue Encampment smoke script now runs on the EE as well (`run-pcsx2.sh --script`, staged as
  `host:input.txt`). The script player moved to `Redivivus/port/input/script.cpp`, shared with SDL.
- Controller layer 0 is in: `input/virtual_mouse.cpp` (neutral) + `backend/ps2/pad.cpp` (rom0
  SIO2MAN/PADMAN, libpad). Left stick coarse cursor, right stick fine, ✕/R2 left click, ○/L2 right
  click, Start Esc, △ I, □ S, R1 C, Select Tab, L1 Shift, L3 R, R3 Alt, D-pad belt 1-4. The pad
  comes up digital (mode 4); analogue is re-requested every 30 reads until it reports mode 7.
- Measured in PCSX2 (Extended RAM, EE at 100% speed), standing in town next to Warriv:
  - default build (no -O, -g): 10 FPS;
  - `-O2 -fno-inline -fno-ipa-{cp,sra,icf,modref,pure-const} -fno-strict-aliasing -fwrapv
    -fno-delete-null-pointer-checks`: 25 FPS, the game's own cap.
- Plain -O2 doesn't link: inlining removes the statics the override mechanism weakens and patches
  (SMemCalculateAllocationLayout, LRUCACHE_PopOldest), and template members a TU instantiated only
  inline are never emitted for other TUs (TSHashTable). No inlining and no IPA cloning keep every
  function a real, patchable symbol. The other flags cover UB the decompiled code may lean on.
- In-game hs.log cost: Storm reserves 64 KiB blocks continually (4,247 log lines per run), each
  written to host: one byte per syscall. Reserve logging is now per 4 MiB of growth, and log writes
  go one per contiguous ring run.

## 2026-11-17: units teleporting in town = PCSX2 recompiler LWR bug

- Symptom: NPCs and the player sometimes covered a whole walk (4-11 subtiles) in one frame, at
  the same spots every time. Linux x86, same script: 0 jumps. PS2: 43 per run.
- Chain, each link measured: no server corrections (packet 0x15 never fired); frame pacing clean
  (1 server tick per frame); the jump is one `PATH_AdvanceUnitAlongPath` step;
  `PATH_ComputeDirectMovementVector` decided the target was within one step and set the velocity
  to the whole remaining distance (seen as `DRLGPATH_NormalizeFixedPointPair` input (0x80000,
  -0x30000)). Its velocity fields sit at unaligned offsets in packed `D2DynamicPathStrc` (0x72,
  0x76) and load through LWL/LWR, then `slt` compares 64-bit registers. Every snapping walk had a
  negative velocity component.
- Probe (`backend/ps2/lwlr_probe.cpp`, packed int -4263): recompiler `lwl;lwr` gives
  0x00000000ffffef59, interpreter gives 0xffffffffffffef59. `lwr;lwl` and `lwl;lwr;sll 0` are
  correct on both. PCSX2's EE recompiler zeroes the upper half on a non-aligned LWR.
- Fix: every EE object goes through `tools/port/ee-cc-launcher.sh` -> `ee-lwr-fixup.py`, which
  appends `sll rt,rt,0` after each LWR (a delay-slot LWR is hoisted above an ordinary branch;
  branch-likely or a conflict fails the build). After: 0 snaps, 1 jump (the spawn, as on Linux).
- Real hardware is expected to be unaffected (interpreter follows MIPS III) but is unverified.
  Draft report: `docs/port/upstream/pcsx2-lwr-sign-extension.md`.
- `-mstrict-align` doesn't stop GCC emitting LWL/LWR for the R5900.

## 2026-11-17: EE build optimised by default

- `cmake/ps2-ee.cmake` now builds `-O2 -g -fno-inline -fno-ipa-{cp,sra,icf,modref,pure-const}
  -fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks` (was: no -O). Town in PCSX2: 10 FPS
  -> 25 FPS (the game's cap), steady 40 ms frames.
- The investigation's diagnostics (pacing trace, warp/jump detector, path-step wraps, function
  instrumentation, a pre-empted D2PathPointStrc that turned out not to matter) are removed. The LWR
  probe stays as a one-line start-up `CPU check:`.
- `-DHS_EE_LWR_FIXUP=OFF` rebuilds without the fix-up, to reproduce the bug.
- Correction to the layer-0 bindings above: □ sends T (the skill tree in 1.14d); S is the skill speed
  bar. Fixed in `input/virtual_mouse.cpp`.

## 2026-11-17: Redivivus as a snapshot import

- History restarted from one commit importing jaenster/redivivus at dd289669c82a (credited there,
  in the README and in LICENSE); HellStation's commits replay on top, tree unchanged.
- Dropped upstream's project scaffolding (CI, issue templates, plugin config, byte-match oracle,
  progress tracking, citation, contributing guide, its README and build docs); `UPSTREAM` lists
  them so syncs skip them. The build needs none of them.
- Upstream changes now arrive through `tools/sync-redivivus.sh` (three-way apply of the upstream
  diff since `UPSTREAM`'s revision); the pre-commit hook accepts generated-code changes only with
  `HS_UPSTREAM_SYNC=1`.

## 2026-11-18: first-boot diagnostics removed (#12)

- Linux town smoke re-verified first (`run-linux.sh --script tools/port/scripts/rogue-encampment.txt`,
  tree at `dea0a2cb`): new LoD Barbarian in the Rogue Encampment next to Warriv, rain, campfire and
  HUD, 17,040 presented frames in 900 s under qemu with no halt or crash.
- Removed: `overrides/diag_d2lang.cpp` (`STRTABLE_CalculateCRC` logging), `overrides/diag_d2hell.cpp`
  (`D2FILE_AllocAndLoadD2File` logging, same body as the generated one; plus the
  `SFileOpenArchive` wrap), and `backend/ps2/alloc_trace.cpp` (the malloc/calloc/realloc/memalign,
  `__cxa_throw`, pthread mutex and `CreateSema`/`DeleteSema` link wraps), with their entries in
  `cmake/port.cmake` and `docs/port/overrides.md`. Logging of large allocations goes with them; #5
  measures the heap on its own terms.
- After removal: the generated `STRTABLE_CalculateCRC` and `D2FILE_AllocAndLoadD2File` are strong
  definitions again in both port builds, and `d2.elf` has no `__wrap_` symbols. Linux smoke: same
  result (town, 14,400 presented frames in 900 s, no halt). PCSX2 `town-walk.txt`: all 13 steps
  (town, walks, inventory open/close), `CPU check` line present, 40 ms frames standing in town
  (0 frames over 50 ms per 250); hitches of up to 180 ms while walking and opening the inventory
  (125 frames over 50 ms in frames 3500-3750).

## 2026-11-18: memory measured at the menu and in town (#5, part 1)

**Tooling.** A `mem` line every 250 presented frames (`win32/system.cpp`, via `win32/memstats.h`),
and one line per Fog pool manager every 500 (`port/fog_pools.cpp`, which reads Fog's
`pGlobalPoolSystem` block table and overflow buckets). Fields, in KiB, `now/peak`:
`crt` is the C heap (taken from the program break, live malloc bytes, and the retail limit);
`vm` is VirtualAlloc regions, reserved and committed (high-water per region), split by how they
were asked for: `reserve` (MEM_RESERVE alone: Storm's heaps), `commit` (MEM_COMMIT alone: Fog's
pool blocks), `both` (lookup tables); `w32` is HeapAlloc & co. On the EE every VirtualAlloc region
is real RAM inside the C heap. Backend side: `hs_mem_query` (`platform.h`). The old cumulative
"total reserved" log only counted up (300 MB by the town) and is gone.

**Retail budget.** `_end` is 0x842080 with the `-O2` build: image 7,432 KiB (text+data+bss from
0x100000; it was 10.3 MB at -O0). 32 MiB less the 1 MiB kernel area, the image and the 128 KiB main
stack leaves the heap **24,184 KiB**.

**Measured** (PCSX2, Extended RAM, `town-walk.txt`; KiB):

| | Main menu (f2500) | Rogue Encampment (f4500) |
|-|-|-|
| C heap in use | 28,168 | 46,889 |
| C heap taken (peak) | 32,917 | 64,201 (60,293 with the alignment change below) |
| Fog "Client Pool System": committed / slots in use | n/a | 18,304 / 14,473 (79%) |
| Fog "Global Pool System": committed / slots in use | 8,128 / 4,343 (53%) | 7,424 / 5,564 (74%) |
| Fog overflow (straight to malloc) | 6,847 in 16 allocs | 7,301 in 2,940 allocs |
| Storm heaps: reserved / committed | 1,856 / 232 | 2,240 / 284 |
| Other commit regions (not in a live Fog block table) | 4,804 | 4,804 (same at boot: unattributed) |
| Other C heap (3 game threads x 1 MiB stack, DIB, gsKit texture, Fog block headers, libc) | ~6,900 | ~6,900 |

- **The town needs about twice the retail heap.** Live allocations alone are 46.9 MB against
  24.2 MB; Fog's slots in use plus its overflow are 27.3 MB, over the budget with zero waste.
- **The Client pool is the working set** (sprite and tile caches for the area): 14.5 MB of
  power-of-two slots. The menu's big overflow allocs are its full-screen DC6 backgrounds
  (477 KiB each). The town's 2,940 overflow allocs are mostly data tables.
- **The game doesn't size anything from RAM:** `GlobalMemoryStatus` feeds only the FPS overlay and
  the out-of-memory log (D2Client `DRAW_UI_FPSStats`, Fog `OutOfMemoryHandler`).
- **Taken vs in use:** about 14 MB in town is free space malloc holds, either fragmentation or
  the town-load spike; the current counters can't tell which (peak in-use isn't tracked).

**Change (an experiment that's kept):** VirtualAlloc gives 64 KiB alignment only to MEM_RESERVE-alone
regions (Storm, which finds a heap's descriptor from an address's top 16 bits); the rest get page
alignment (Fog finds blocks by binary search over start addresses, `FindBlockContainingAddress`).
Peak taken in town: 64,201 -> 60,293 KiB. Town walk and inventory still run, 25 FPS.

**Verdict so far: LoD vs classic isn't decided by this.** The memory is in the area working set
(Client pool) and data tables, which a classic town also needs; classic itself is not measured.
Either target needs real memory work (cache caps, table trimming, streaming) to fit 24 MB. Still to
measure: Act 5 town and a busy fight.

## 2026-11-18: does it fit in 32 MB? Feasibility check (#5, part 2)

- **Stock RAM today:** PCSX2 without Extended RAM runs out of heap during start-up (break at
  0x1F7B000), before the first menu frame; the game exits cleanly with Fog error 8.
- **The game sizes its caches from `GlobalMemoryStatus`** (D2Client `UI/Draw.cpp`): avail = total
  - 11 MB; sound cache 10% (3-5 MB); a 6 MB tile LRU; the sprite cache gets a third of the rest,
  clamped to 24-64 MB; below 64 MB avail it also turns on "sprite cache conversion" (D2CMP
  `GFX_InitCelDataCache`). It refuses to start under 22.5 MB. The shim said 256 MB (sprite limit
  64 MB). The EE now reports 32 MB (`hs_mem_info.phys_total`), a retail PS2 even under Extended
  RAM. Town: in use 46.9 -> **41.8 MB**, peak taken 61.1 -> **54.0 MB**, Client pool committed
  18.3 -> 13.2 MB; sprite cache 5.2 MB used of its 24 MB limit. Town walk and pacing unchanged.
- **Client pool by slot size (before the change):** 8.3 MB in 64-256 KiB slots, 5.4 MB in
  8-32 KiB slots: decoded sprites and tiles. Fog rounds every request up to a power of two.
- **Heap cap (`-DHS_PS2_HEAP_LIMIT_KB`) at 46 MB:** the menu is fine, the town load fails
  (a 512 KiB Fog block). The 54 MB town-load peak is needed as the game loads today, not idle
  fragmentation.
- Also fixed: `run-pcsx2.sh` edited PCSX2's settings before closing the old instance, which then
  wrote its own settings back (Extended RAM stuck off); and it appended a `HostFs` line per run.

**Where that leaves it:** town peak 54 MB (41.8 MB live) against a 24.2 MB heap: 2.2x. The
levers found, with rough sizes: sprite and tile cache caps (~3 + ~3 MB in town, more in fights),
thread stacks (~2 MB), Fog pool slack and power-of-two rounding (~4-7 MB, needs replacing Fog's
allocator), the town-load spike (up to ~12 MB, cause not yet found), data tables in Fog overflow
(7.3 MB, partly trimmable), a smaller image (-Os, ~1 MB), 4.8 MB unattributed. Closing the gap
needs nearly all of them, several invasive, and smaller caches cost EE time re-decoding sprites.
Act 5 and fights (not measured) will need more than the town.
- **Classic not measured:** with only the classic archives (no `d2exp.mpq`/`d2x*.mpq`, links in a
  scratch folder) the EE halts before the menu in `Bnclient::GetBattlenetRealmsList`
  (`BNGatewayAccess.cpp:221`, Fog halt line 392), a path the LoD set-up doesn't take. Unfixed.

## 2026-11-18: the bounded attempt at 32 MB (#5, part 3)

Gate set beforehand: the town walk loads with the C heap capped at 35 MB. Result: **missed by
about 2.4 MB** (fails mid-load at 33.2 MB live; uncapped peak 37.4 MB). Town peak over the day:
61.1 -> 37.4 MB taken.

| Change | Town in use | Peak taken |
|-|-|-|
| Start (game told 256 MB) | 46.9 MB | 61.1 MB |
| Tell the game 32 MB | 41.8 | 54.0 |
| Two-ended heap (regions from the top, malloc from the bottom) | 41.8 | 44.4 |
| Thread stacks 1 MiB -> 128 KiB | 39.1 | 41.5 |
| Sprite cache capped at 2 MB (was 5.2 MB used of 24) | 35.1 | 37.4 |

- **Fragmentation was the "load spike":** at a 46 MB cap the town failed with only 34.7 MB live; free
  space was in pieces smaller than Fog's 512 KiB block. `backend/ps2/memory.cpp` now carves
  VirtualAlloc regions down from the top of RAM with their own coalescing free list, and malloc's
  break grows up from `_end`. Without `HS_PS2_EXTENDED_RAM` the top stops at a retail 32 MB.
- **Thread stacks:** ps2sdk's pthread glue ignores `pthread_attr_setstack` (it mallocs its own);
  each thread now paints its stack (bounds from `ReferThreadStatus`) and the report shows the
  deepest use: 16 KiB (the unpainted margin) over the town walk. 128 KiB each.
- **Sprite cache cap** (`overrides/sprite_cache_cap.cpp`, a wrap of D2CMP `GFX_InitCelDataCache`,
  only when the backend reports <= 32 MB). Cost: standing in town went from 0 to 22-28 frames over
  50 ms per 250; walking peaks at 220 ms.
- **The 4.8 MB "unattributed" regions are Storm's large blocks** (`SMEM_AllocateHeapBlock`): mostly
  the MPQ hash and block tables, 3,886 KiB for the 11 archives (read from their headers);
  `d2data.mpq` and `d2exp.mpq` each have 65,536 hash slots for about 10,000 files.
- The tile LRU (6 MB limit) is 18% used in town and allocates as it fills: capping it saves nothing
  there.

**Levers left, rough sizes:** Storm heaps reserve 2.2 MB and commit 0.3 MB (~1.9 MB); MPQs repacked
with right-sized hash tables (~1.5 MB) and music/video archives opened on demand (~0.4 MB); Fog
pool slack, 3.5 MB in the Client pool alone with the cache cap (allocator replacement); the 7.3 MB
of data tables in Fog overflow (unknown how much is trimmable); a smaller image (~1 MB). From
37.4 MB to the 24.2 MB budget is 13.2 MB, before sound (its cache is 3-5 MB) and before Act 5 and
fights, which are not measured.

## 2026-11-18: Act 5 measured; the project stops

- **Harrogath, Hell**, with a level 96 Sorceress (a save downloaded from a community armory, kept
  out of the repo; its start byte set to Hell Act 5 and the header checksum recomputed). With all of
  the day's cuts: **peak taken 40.3 MB, 38.1 MB live** after walking around town. The same build
  peaks at 37.4 MB in the Rogue Encampment. **15 FPS, every frame over 50 ms**, at 100% emulated
  speed. A walk out of town to a fight didn't arrive (the scripted walk stuck on a building), so
  fights are not measured.
- The two "cheap" cuts proposed weren't: Storm's 64 KiB heap windows are fixed (`SMEM_AllocateHeap`
  reserves 0x10000, its block sizes are 16-bit) and a failed commit inside one returns NULL to its
  callers. Shrinking an MPQ's hash table needs every file name, which the archives may not carry.
- **Decision (owner):** stop. Act 5 needs ~16 MB more than a retail PS2's 24.2 MB heap after every
  cheap cut, before sound (3-5 MB) and fights. The remaining levers (Fog's allocator, the data
  tables, the MPQ tables) roughly match the gap with no margin. The frame rate is already 15 FPS
  in Act 5, and memory cuts so far have cost speed. **LoD vs classic** was not decided by
  measurement (the classic-only data set halts before the menu); the memory is in area graphics
  and tables, which classic also needs.

## 2026-11-18: picked up again as a long shot; 640x480 in game

The owner decided to keep going after all, aiming at the original goal (a disc in a retail PS2),
low-risk levers first.

- **640x480 in game** on small-RAM targets: the shim's registry seeds `Resolution = 0` (D2Client
  `UI/EscMenu.cpp`: 0 = 640x480, 1 = 800x600, the default) when the backend reports <= 32 MB. The
  menus stay 800x600 (LoD). Rogue Encampment: peak 37.4 -> 36.8 MB, standing back to 0 frames over
  50 ms per 250 (was 22-28 with the sprite cap), walking 6-16 (was 22-137). **Harrogath (Act 5,
  Hell): 1 frame over 50 ms per 250, about 23-25 FPS, against every frame over 50 ms at 800x600**;
  peak 37.0 MB. (The 800x600 run had a panel open and had walked; the comparison is close, not
  exact.) Mostly a speed win; memory barely moves.
- **-Os, tried and dropped:** text 4,877 -> 4,315 KB (-562 KiB; the build already doesn't
  inline). The -Os build behaves differently: opening character select takes 14.5 MB more than
  the -O2 build (39.7 vs 28.5 MB in use) and its OK button does nothing. Likely undefined behaviour
  in decompiled code that -Os exposes; not worth half a megabyte.
- bss is 2.5 MB of the game's static state, spread over many tables of 256 KiB or less: no cheap
  target.

**Where it stands:** Act 1 and Act 5 towns peak at about 37 MB against a 24.2 MB heap, at full
speed in both. The levers left are the medium and high ones in the entries above.

## 2026-11-18: Fog's pools exact-size above 256 bytes (#5, first medium lever)

`overrides/fog_exact_alloc.cpp` wraps the seven Fog memory entry points the game imports
(`Alloc`, `AllocClientMemory`, `AllocServerMemory`, `ReAllocServerMemory`, `FreeClientMemory`,
`FreeServerMemory`, `FreeMemoryPool`). On a target reporting 32 MB or less, requests over 256 bytes
get exactly their size from malloc behind a 16-byte header. Each header sits on its pool manager's
list, so `FreeMemoryPool` frees them along with Fog's blocks. Smaller requests, which pack densely,
stay in Fog's pools. Frees and reallocs recognise a header by a check word tied to its address.
Managers with a pool id (data tables during loading) keep Fog's own malloc path. Linux and Windows
are unchanged.

| Peak taken (MB) | Before | After |
|-|-|-|
| Rogue Encampment, existing character | 36.8 | **27.5** |
| New-character screen (every class's animations) | not separated | 34.1 |
| Harrogath, Act 5 Hell, level 96 character | 37.0 | **28.2** |

- **Fog's Client pool held 13.2 MB of blocks in town; now 0.2 MB, plus 8 MB exact-size.** The
  pools' cost was rounding up to a power of two and half-empty 64/512 KiB blocks, as measured.
- **Speed unchanged:** Rogue Encampment and Harrogath at 25-26 FPS, 1-2 frames over 50 ms per 250.
- **Alignment:** every block malloc gave was 16-byte aligned (the report counts any that aren't).
- **Load-time allocations, by source line** (a temporary log, removed): whole-file reads
  (`.\SRC\Archive.cpp:207`, 14.5 MB over 64 calls, up to 575 KiB each, the menus' DC6 backgrounds
  among them) and sprite decoding (`.\SRC\Codec.cpp:1377`, 4 MB over 65). The new-character screen
  has 22 MB of them live at once; it's now the highest point of a session.
- Not checked: whether the game relies on fresh pool slots being zero (malloc doesn't zero; Fog's
  first use of a block did). Nothing misbehaved in either town.

**Where it stands:** Act 1 and Act 5 towns peak at 27.5 and 28.2 MB against a 24.2 MB heap: 3-4 MB
short, before sound and fights. The new-character screen needs about 10 MB more than that. Next:
the MPQ tables (3.9 MB), and the character-creation spike.

## 2026-11-19: MPQ hash tables compacted (#5)

Storm keeps each archive's whole hash table: 16 bytes a slot, and `d2data.mpq` and `d2exp.mpq` have
65,536 slots for about 10,000 files each. On the EE, `overrides/mpq_compact_index.cpp` patches
Storm's `SFILE_SearchHashTable` (a file-static, so its first instruction jumps to the
replacement, as `storm_align.cpp` does). The first lookup in an archive replaces its table with
only the non-empty slots, in slot order, with each one's slot number. The probe is the original's:
along the run of non-empty slots from the name's start slot, wrapping, with the same locale and
platform preference. `SFILE_GetBlockTableEntry` reads `pHashTable[index]` unchanged. 2,512 KiB freed
over the 11 archives.

| Peak taken (MB) | Before | After |
|-|-|-|
| Harrogath, Act 5 Hell | 28.2 | **25.9** |
| Rogue Encampment, new character's walk | 27.5 | **24.3** |
| Rogue Encampment, existing character | | 25.1 |
| New-character screen | 34.1 | 31.7 |

Full speed in both towns (0-2 frames over 50 ms per 250).

- **One unexplained item loss.** The first Act 5 run of the compact index came up without the
  character's weapon, and the game saved the character 104 bytes shorter. It didn't happen again
  in 7 more runs from the same save, including a run with the original order of operations, so
  the cause is unknown. Two precautions went in:
  - compaction now re-checks after allocating, and points the archive at the new table before
    freeing the old one. Storm's heap lock yields on the EE, so another thread could otherwise see
    a freed table.
  - Fog exact-size allocations under 64 KiB are zeroed. Fog served objects from fresh, zeroed
    blocks; malloc reuses memory.

  A check mode that ran both searches side by side found no disagreement over a full Act 5 load.
- The save used for Act 5 is copied fresh before each run (local only).

## 2026-11-19: both towns run in a retail 32 MB memory map (#5)

Three more changes, and then the gate test (a build with the heap stopped at a retail 32 MB, on
PCSX2 with Extended RAM off) passes in both towns.

- **Storm's small allocations exact-size** (`overrides/storm_exact_alloc.cpp`, wraps of `SMemFree`
  and `SMemReAlloc`; `storm_align.cpp`'s `SMemAlloc` asks it first). Storm keeps a heap per
  allocating source line, each a 64 KiB window: 2.2 MB reserved for 0.3 MB used. Requests below
  Storm's large-block size (0xfe88) now come from malloc behind an 8-byte header. Storm's flags are
  kept: 8 zero-fills, and 0x10 ("realloc in place only") fails for growth, which every caller
  follows with alloc-copy-free. Reserved windows 2,240 -> 192 KiB.
- **Big Fog blocks go to the region allocator.** The first capped run failed 70 KiB short with
  about 1 MB in holes: whole-file reads (up to 575 KiB) and sprite decodes in malloc's heap had cut
  it up. Exact-size Fog blocks of 64 KiB and more now come from the top-of-RAM regions, which
  coalesce. That includes those of a manager with a pool id (the global manager while a game
  loads), whose small blocks stay with Fog.
- **Pooled blocks that outgrow their slot move to exact-size.** The next capped run failed asking
  for a 512 KiB Fog pool block (the failure log now names the caller: `AllocatePoolBlock`). The
  game's `ReAllocServerMemory` grew a small pooled block past 1 KiB, and Fog's own realloc moved it
  to a size class whose blocks are 512 KiB. The wrapper reads the slot size from Fog's sorted block
  table and moves such blocks to exact-size.

**Gate test: retail cap (24,161 KiB heap), PCSX2 `ExtraMemory = false`**

| | Peak taken | Speed |
|-|-|-|
| Harrogath, Act 5 Hell, level 96 Sorceress | **23.4 MB** | 26 FPS, 1 frame over 50 ms per 250 |
| Rogue Encampment, existing level 1 Barbarian | **23.3 MB** | 25 FPS, 0 frames over 50 ms |
| New-character screen | fails: `hs_vm_reserve(727 KiB)` with 5.3 MB break and 18.5 MB regions | |

The character's items and stats came through intact; the Act 5 save came out of each run the
same size it went in.

**Not yet:** creating a character (the class-select screen loads all 7 classes' animations, about
22 MB), sound, fights and leaving town, the main thread's 128 KiB stack under load, disc loading,
real hardware. Margins are thin: 0.7-0.9 MB.

## 2026-11-19: creating a character fits too

The class-select screen loaded all seven classes' animations at once: 12.3 MB of DC6 (from the
archives' block tables: Sorceress 1.2 MB up to Druid 2.5 MB). Idle and mouse-over (rows 0 and 1 of
each class's `FORMS_AnimFrameStrc` table) are needed for every class, 2.5 MB together. Walking
forward, standing selected and walking back (rows 2-4, with their overlays) are needed only for the
class under the cursor or selected.

`overrides/charcreate_lazy.cpp`, on a target reporting 32 MB or less:
- **A wrap of D2Win `IMAGE_LoadDC6`** skips the row 2-4 files, leaving their slots null.
- **A wrap of the `D2WinAnimImage` constructor** gives the class controls a draw function. It loads
  a class's row 2-4 images as soon as its control leaves row 0 (checked before and after the
  original draw, which is where the mouse-over is detected), and frees them once it's back in row
  0. A press only reaches row 2 from row 1, so nothing reads a slot before it's loaded. The menu's
  teardown frees every slot, and `IMAGE_FreeImage` ignores null.

At the retail cap: the class-select screen is at 21.1 MB (was 31.7, and failed). The Barbarian
walks forward when picked and back when the Sorceress is picked instead. A new character is
created, enters the Rogue Encampment and walks around; peak 22.7 MB.

## 2026-11-19: walking Harrogath at the retail cap; the tile LRU

A scripted walk from Harrogath's waypoint terrace down the stairs into the lower town, at the
retail cap:

- **First run: out of memory** at 24,151 KiB. The cause was Fog's realloc of a **null** pointer, an
  allocation that `ReAllocServerMemory` passed through to Fog's pools; it made a 512 KiB pool
  block. The wrapper now serves it exact-size. A temporary log of every request over 256 bytes
  still reaching Fog then showed only data-table loads, under a pool id, which already go to
  malloc at their exact size.
- **Next run: out of memory again**, on a 65,535-byte sprite decode. The game's tile LRU (a flat
  6 MB, D2Client `UI/Draw.cpp`) fills as the player explores: 1.2-1.3 MB standing in town, 2.4 MB
  at the failure.
- **Three changes:**
  - `GFX_InitLRUCache` is wrapped, beside the sprite-cache cap, to cap the LRU at 2 MB on a
    small-RAM target.
  - The region allocator places blocks best-fit instead of first-fit.
  - Game thread stacks are 64 KiB (the deepest use is still the 16 KiB painting margin).

  The walk then completes. Peak 23.7 MB (with a 1.5 MB LRU and first fit it had been 23.9).
- **But it runs at 15 FPS** in the lower town (every frame over 50 ms), with the LRU and sprite
  cache both 99% full. The upper town stays at 25.
- **An uncapped LRU hangs there.** With Extended RAM and the cap lifted to compare speed, the game
  stopped presenting frames in the same spot (PCSX2 FPS N/A, last frame 3150), with the LRU at 37%
  of 6 MB. The capped runs walked on past frame 6,000. Two sessions ago an Act 5 walk also stopped
  moving near there (then put down to the path). Not investigated.

At the retail cap now: new character 22.5 MB peak at full speed, Rogue Encampment 23.3 MB,
Harrogath upper town 23.4 MB at full speed, lower town 23.7 MB at 15 FPS.

## 2026-11-19: Harrogath's lower town at 25 FPS; a profiler; two file-system bugs

The lower town's 15 FPS turned out not to be the capped caches: with Extended RAM and both caches
uncapped (the sprite cache grew to 6 MB) it ran just as slowly. Measured instead:

- **A profiler** (`-DHS_PS2_PROFILE=ON`, `backend/ps2/profiler.cpp`): EE timer 1 interrupts at
  about 998 Hz and records the interrupted address; every 250 frames the busiest 16-byte buckets
  are logged, with memcpy's callers (memcpy is wrapped). The first version sampled at vertical
  blank. Frames are locked to vertical blank, so it kept landing at the same points of a frame
  and blamed whatever ran there: `D2GFX_FindNearestPaletteIndex` looked like the hottest function,
  and a call count showed about 16 cheap calls a frame (`PANEL_InitBeltColors`).
- **memcpy:** about 8,000 calls a frame in the lower town, from the run-length blitters
  (`fpDrawVisTile` for floor tiles, `FASTCMP_DecompressRLE` for sprites), mostly under 16 bytes
  at unaligned addresses. newlib's memcpy copies a byte at a time unless both pointers are
  word-aligned. `backend/ps2/memcpy.cpp` replaces it: unaligned doublewords (LDL/LDR, SDL/SDR),
  one overlapping doubleword for the tail, and a self-test at startup (`memcpy check: ok`, 5,184
  sizes and alignments). memcpy's share fell about fourfold.
- **The flip:** `gsKit_sync_flip` spins until the next vertical blank, and the timer profile put
  27% of the lower town's time there. The display is PAL (640x512, 50 Hz), so every frame rounded
  up to whole 20 ms fields: about 48 ms of work became 60-80 ms frames. Buffers now flip from a
  vertical-blank interrupt handler. A present draws into the back buffer and marks it ready; the
  handler shows it at the next blank; the next present waits (on a semaphore) only if that blank
  hasn't come. No tearing in captures.

Result, the same walk at the retail cap (`HS_PS2_EXTENDED_RAM=OFF`): **lower town 40-42 ms a frame
(24-25 FPS, the game's own 25)**, from 66; PCSX2's counter shows 25. Peak 22.5 MB in use, 23.7 MB
taken. The pacing line now gives the average frame time.

**Still open: a 50-80 second slideshow on the stairs into the lower town** (frames 3000-3250 of
`act5-walk`: 203-327 ms a frame, worst gap 0.9-1.2 s; last night's retail run had it too, but
nothing logged the average). The profile of that window is DCC decoding (D2CMP `Codec.cpp`:
`CODEC_ReadBits`, `CODEC_DecodeFramePixels`, `CODEC_EncodeRLE`, `GFX_RemoveCacheEntry`): the 2 MB
sprite cache holds less than the animations in view, so it evicts and decodes the same ones every
frame until the view changes. The uncapped run has no stall.

Two file-system bugs, found by logging `CreateDirectoryA` (the line is gone again):

- **Junk-named folders in the game folder** (`hsroot/Diablo II/<junk>/Diablo II`, one per boot).
  Fog's `GetAndCreateSavePath` migrates the registry's "Save Path" to `SFILE_GetSaveGamePath`'s
  folder whenever "NewSavePath" is missing, which was every boot. On our path
  (`SHGetKnownFolderPath` isn't available) that function appends "Diablo II\Save" to a buffer it
  never filled, and the migration then moves the save folder there (`SFILE_MoveDirectoryRecursive`).
  The shim's registry now seeds NewSavePath with the save folder, so no migration runs. Whether
  this had a hand in the one lost item is unknown.
- **The automap files were directories** (`mang.ma0`..`ma3`). Under PCSX2's host device, unlinking a
  file that doesn't exist left a directory of that name, and the automap deletes its slots before
  writing them. `hs_file_delete` now checks first. `mang.ma0` is a file again.

Debugging switches kept: `HS_GAME_CACHES_UNCAPPED` (compile definition: the game's own sprite and
tile cache sizes, needs Extended RAM) and `HS_PS2_PROFILE`.

The hang with an uncapped tile LRU (previous entry) didn't come back: six Extended RAM runs of the
same walk, with the LRU and then both caches uncapped, all walked past frame 6,000.

## 2026-11-19: first fights at the retail cap; the sprite cache against fragmentation

Live input (`tools/port/live.sh`, read from `host:live.txt` about once a second) and a `where`
command (`overrides/debug_where.cpp`: units around the player, with the screen point to click;
checked against a screenshot, within 2 pixels) make it possible to play from the host. The test
character is a level 96 Sorceress, Act 1 Normal, Rogue Encampment waypoint to the Black Marsh.

Build: `-DHS_EE_OPT_LEVEL=-Os -DHS_EE_FUNCTION_SECTIONS=ON` (new options in `cmake/ps2-ee.cmake`).
Program text drops from 4.89 to 4.33 MB and the heap limit rises from 24,157 to 24,707 KiB; the
lower town costs about 2 FPS (43.5 ms a frame against 41).

| Sprite / tile cache | Black Marsh, fighting a mixed pack | Memory |
|-|-|-|
| 2 MB / 2 MB (default) | **2-4 FPS** (221 ms average, 1.5 s gaps): sprite cache 2,041/2,048 KiB, decoding every frame | 23.8 MB taken of 24.7, no failure |
| 3 MB / 1 MB | **25 FPS** (worst frame 52 ms) | **ran out**: `VirtualAlloc(512 KiB)` from Fog failed with 16 KiB left |

At the failure, 23,345 KiB was in use but 24,652 KiB taken: 1.3 MB sat in 27 free runs, none 512 KiB
long. The tile LRU was at 99% of 1 MB without visible harm. With `-O2` (limit 24,019 KiB in the
profiling build) the 2 MB / 2 MB setting already ran out at the Black Marsh waypoint.

So fights are fast enough with a 3 MB sprite cache, and the memory to pay for it is mostly
fragmentation. Next: Fog pool blocks smaller than 512 KiB so the gaps are usable, then dropping
D2Direct3D, D2Glide and D2DDraw from the PS2 link.

## 2026-11-19: the sprite cache can't buy fights back; the heap is split in two

Follow-up to the entry above, same build, same character, Black Marsh at the retail cap. Every
heap failure is now logged (the first 20, then every 100th), not only the first.

- **3 MB sprite cache, Fog pool blocks capped at 64 KiB** (Fog grows a size class 512 KiB at a
  time from 1 KiB up): arrival in the marsh failed with 24,123 KiB in use of 24,705, so this time
  memory was really full, not fragmented.
- **Giving sprite memory back from inside a failing allocation** (evict the least recently used
  sprites, retry): it worked twice (156 and 239 KiB given back), then the game froze during a
  waypoint load with no further failure logged. Evicting while a level loads isn't safe; dropped.
- **A governor** (once every 5 frames, after drawing: shrink the cache below 1.5 MB free, grow it
  above 2.3 MB): the town kept 1.9 MB free with a full 3 MB cache, and the waypoint load (one long
  frame, no chance to act) took 1.4 MB at once and failed.
- **The default 2 MB / 2 MB caches**, a pack of two monster types: **out of memory** too.
  `VirtualAlloc(128 KiB)` failed with 23,423 KiB in use and 24,669 taken: 1.25 MB free, about
  730 KiB of it in malloc's free lists and 513 KiB in 25 gaps between regions, none 128 KiB.

So the margin is lost to fragmentation, and the split heap is why: malloc grows up from the end of
the program, the region allocator (blocks of 64 KiB and up) grows down from the top, and memory
freed in one can't serve the other. Next: one allocator for both, with immediate coalescing and a
good fit (TLSF-style), then the sprite cache question again.

## 2026-11-19: one heap for malloc and the regions

`backend/ps2/memory.cpp` now manages all RAM from `_end` to the top as one pool, TLSF-style:
8-byte headers with 16-byte aligned payloads, 16 size classes per power of two found through two
bitmaps, immediate merging with free neighbours, best fit within a large request's own class
before the next class up. It replaces the whole newlib allocator (`malloc` ... `_malloc_trim_r`,
so no libc member is linked; `tools/port/ps2-collisions.sh` allows them) and serves the region
calls with `memalign`. `crt taken` in the memory report now means the heap minus its largest free
block, so fragmentation shows as taken minus in use.

- The first build lost blocks: threads aren't time-sliced on the EE, but an interrupt that wakes a
  higher-priority thread (the vertical-blank handler) pre-empts, and newlib's malloc had a lock.
  The pool is now changed with interrupts off. Checked on the host with a 300,000-operation random
  test (malloc, free, realloc, memalign up to 64 KiB alignment, pattern checks, a full heap walk);
  not kept in the tree.
- Rogue Encampment: 21.1 MB in use, largest free block 2.8 MB (before: 21.4 MB in use, 2.3 MB
  between break and regions plus scattered gaps).
- Black Marsh fight, default 2 MB / 2 MB caches, three monster types: nine attacks, then a
  354 KiB Fog overflow block failed with **23,872 KiB in use, 842 KiB free** (largest 282 KiB).
  The split heap failed the same fight sooner with 23,423 in use and 1,246 free.

So fragmentation went from about 1.25 MB to 0.84 MB at the failure, and what's left is a real
shortage of about 1 MB in a busy fight, before any sound. Fights also run at 9-15 FPS with the
2 MB sprite cache.

## 2026-11-19: 485 KiB of program image back; a fight survives

- D2CMP's item palette table (236 KiB) duplicated D2Win's: same files, same layout, and D2CMP
  reads only the rows both load. D2CMP now uses D2Win's (`overrides/d2cmp.cpp`).
- D2gfx's renderer selector table was the only reference keeping DirectDraw, Glide and Direct3D
  in the link; its references now name empty tables (`overrides/renderers_dropped.cpp`).
- Function and data sections are now on by default for the EE, so `--gc-sections` drops both.

`-Os` build: program image 6,897 -> 6,412 KiB, heap limit 24,715 -> 25,199 KiB. Same Black Marsh
test as the entry above: **16 attacks on two monster types, no failure**, peak 23,743 KiB taken
(1.45 MB spare). The fight runs at about 4 FPS (270 ms a frame): the 2 MB sprite cache again.

## 2026-11-19: a sprite cache that resizes itself doesn't work; fights stay at 2 MB

**In short: 3 MB of sprite cache makes most fights 25 FPS, but there isn't room for it, and every
way of making the cache give memory back on demand froze the game. Fights stay at 2 MB (they
don't run out of memory, but big packs are slow); the next step is making sprite decoding cheaper.**

What was tried, all with a 3 MB sprite cache and a 1 MB tile LRU on the `-Os` build:
- **Trim at level builds** (a wrap on D2Common's `InitLevel`, which runs for waypoints, portals,
  stairs and neighbouring areas): evicting with the cache's own pick froze the next waypoint load
  (it can take a sprite the loader is still filling); lowering the limit below what the cache
  held froze it too (the game's next allocation finds no room and its caller waits forever);
  choosing victims by hand (holding data, unlocked, not drawn for 5 s) gave back 1,037 KiB at the
  Black Marsh's build and froze a few seconds into the fight. Skipping the trim while loads are in
  flight made it never run.
- **A governor** (5 times a second, after drawing): on total free memory it never acted, and a
  354 KiB request failed with 1.8 MB free (largest block 315 KiB); the largest free block is the
  signal that matters. With eviction unsafe it has no lever anyway.
- Fixed 3 MB / 1 MB, two runs: one peaked at 24,980 of 25,199 KiB, the other failed that 354 KiB
  request. Too thin.

The draft (`InitLevel` wrap, governor plumbing, the sprite cache made global) isn't committed.

## 2026-11-19: sprite decoding 20% cheaper

**In short: with the sprite cache stuck at 2 MB, the cost of decoding sprites is what makes busy
scenes slow. A faster `memset` and compiling the decoder at `-O2` with inlining cut the cost of a
decode by about 20%. The stairs stall is still there some runs: how much gets decoded depends on
timing.**

- Profile of a slow fight (`-Os`, 2 MB sprite cache, `-DHS_PS2_PROFILE=ON`): `memset` 8% of
  samples (newlib's, a word at a time: every large allocation is zeroed), DCC decoding about 30%
  (`CODEC_ReadBits` 11%, `CODEC_DecodeFramePixels` 9%, `CODEC_EncodeRLE` 5.5%), sprite cache
  removal 5%, outside the program 14%.
- `memset` now stores doublewords (`backend/ps2/memcpy.cpp`; a self-test logs
  `memset check: ok (0 of 648 cases wrong)` at boot).
- `Source/D2CMP/SRC/Codec.cpp` gets `-O2 -finline -finline-small-functions` on the EE, even in an
  `-Os` build: the bit reader was a function call per field under `-fno-inline`, and nothing
  patches a function in that file.
- Measuring it: the `act5-walk` stairs window gave 45 ms frames in one run and 205 ms in the next
  with the same build (116 ms before the change), so frame times can't tell. A wrap on
  `CODEC_DecompressAllFrames` (`overrides/dcc_timing.cpp`) now logs decode time from the EE's
  cycle counter every 256 decodes: at 1,280 decodes, **1,109 us per KiB decoded against 1,370**
  with the decoder at `-Os` (37.9 against 52.2 ms a decode). Both include time the decoding
  thread spends pre-empted, so they're for comparison only.

The game re-encodes every decoded sprite to RLE when it sees under 64 MB
(`gbSpriteCacheConversionEnabled`), which makes cache entries smaller but costs a pass per decode
(`CODEC_EncodeRLE`); a candidate to measure next.

Correction to the entry above: `gbSpriteCacheConversionEnabled` only decides whether *player*
sprites skip a conversion step on load (`SPRITECACHE_LoadSpriteWithConversion`); the RLE encode
in `CODEC_DecompressAllFrames` is part of every decode and isn't optional. Not a lever.

## 2026-11-19: panel art only while its panel is open; a 3 MB sprite cache; a cheaper decode

**In short: 1.6 MB of a Black Marsh fight's memory was art for closed panels. It's now loaded
when a panel opens and freed two seconds after it closes, which pays for a 3 MB sprite cache. A
wasted 110 KiB clear per sprite direction is gone too (8% off a decode). Busy fights still drop
to 4-8 FPS some runs: the player's and the mercenary's own layered sprites don't fit even 3 MB.**

- **Who owns the heap.** The memory report now tallies Fog's exact-size blocks by the file and
  line that asked (`fog_exact_alloc.cpp`, packed into the existing header), and D2Hell's
  whole-file loader is wrapped so its buffers count against their real caller, with big files
  listed by name. In a fight, of 13.4 MB: D2Client UI art 2.7 MB (124 files), data tables kept
  raw 2.1 MB, sprite cache 1.9 MB, tile LRU 2.0 MB, string tables 1.2 MB, AnimData 0.56 MB.
- **Panel art** (`overrides/panel_art_lazy.cpp`, a wrap on `DRAW_UI`): skill tree 367 KiB,
  character panel 276, trade window, mercenary inventory, party screen and waypoint list 138
  each, and the Act 2, Act 4 and Act 5 automap tilesets 388 in Act 1. Each is read only by its
  panel's draw under `DRAW_UI` (checked in the source); the automap's tileset 0 draws every act's
  floors and stays. UI art in a fight: 2,680 -> 1,094 KiB. Skill tree, inventory, character and
  mercenary panels checked on screen after a reload.
- **3 MB sprite cache, 2 MB tile LRU**: fight peaks 23.3 of 25.2 MB taken (1.9 MB spare; the
  2 MB cache had 1.45 MB spare before this change).
- **The slow fights**: a decode log by file name (`dcc: most decoded:` lines) showed the same
  files decoded over and over: the Sorceress's and the Act 2 mercenary's ten-odd components per
  direction and mode, and state overlays (`AuraMightBack`, `blade_shield`, `painwormcurse`),
  about 20 times per 256 decodes. A decoded direction averages 22 KiB, so 3 MB holds ~140; two
  composite units turning and changing mode need more. Profile of a 4-8 FPS stretch: decoding
  ~95% (`CODEC_ReadBits` 19%, the decode loop 19%, `CODEC_EncodeRLE` 16%, `memset` 12%). Profile
  of a smooth fight: floor tiles 53% (`D2GFX_DrawTileAdvanced`/`Simple`), `GetStatListByState` 8%.
- **The memset**: the profiler now counts memset callers too. One line was 2.5 GB in 750 frames:
  `CODEC_DecompressAllFrames` clears the whole 110 KiB block table for pass 2 of every direction,
  where pass 1 clears only the blocks the direction covers, on the same bounds. Codec.cpp's
  memset calls are redirected (`overrides/dcc_clear.cpp`) to clear what pass 1 cleared. Checked
  by decoding the first 200 directions both ways: 200 of 200 identical, 6,886 against 7,498 us a
  decode.

Next for fights: the decoder itself (bit reader, RLE re-encode), or keeping the player's own
sprites out of the shared LRU's churn.

Checked: stock mingw build links; Linux port links with no undefined symbols, and the town smoke
(`rogue-encampment.txt`) ran its 900 s, 22,200 frames, in the Rogue Encampment with no halt.
The Linux link was built in a local `-g0` build dir: with debug info (960 MB of archives) `ld`
was killed for memory three times in a Docker VM with 3.9 GB free, `--no-keep-memory` and
`--strip-debug` notwithstanding. A full debug Linux link needs a VM with more free memory.

## 2026-11-19: a faster RLE re-encode isn't faster; decode-bound fights are cache churn

**In short: rewriting the decoder's RLE re-encode to scan 8 pixels at a time gave the same speed
as the byte loop, so it isn't kept. The repeated decodes in slow fights are ordinary sprite-cache
churn, not a bug.**

- `CODEC_EncodeRLE` rewritten with aligned 64-bit scans (byte-identical to the generated logic on
  25,000 random frames on the host). On the EE, timed by its own cycle counter over 3,000 frames
  (1.78 M pixels), alternating which version ran first: 13,556 against 12,564 cycles per 1,000
  pixels cold, 13,427 against 12,732 warm. Sprite rows are short runs of pixels and gaps, so
  per-run overhead dominates and wide scans skip nothing. PCSX2's Count register advances by an
  instruction-count model, so small speed-ups to the decoder need real hardware to judge.
- An overlay decoded over and over (`AuraMightBack`, the Act 2 mercenary's Might aura on him and
  the player) is one direction of 18 KiB per decode, decoded again after the cache evicted it.
  In the slow stretches the scene's sprites simply don't fit 3 MB.

## 2026-11-20: sound

**In short: the game has sound on both ports. On the PS2 it plays on the SPU2's own voices
from its own memory: an IOP module of ours, with the EE encoding the game's PCM to ADPCM. The
game's 4.3 MB of DirectSound buffers never touch main RAM; its sample cache (now 448 KiB, long
sounds streamed) and sound table cost 1.6 MB, paid for by a 2.5 MB sprite cache (was 3). Fights
peak at 24.0 of 25.1 MB. Town runs at about 22 FPS with sound (25 without).**

- **DirectSound** (`win32/dsound.cpp`): D2Sound and Storm fill their rings strictly in order,
  so a buffer keeps no ring: each Unlock appends to a backend voice (`platform.h`: append-only
  PCM streams, a played-frame count, volume/pan/rate), and the play cursor is where the played
  count lands in the ring. A write out of order (a reused buffer) or SetCurrentPosition restarts
  the stream. One Lock scratch for all buffers (per-buffer scratch had kept up to 1.6 MB). No 3D
  or EAX: the game only asks with 3D sound on, and shuts sound down cleanly without it.
- **SDL** (`backend/sdl/audio.cpp`): a software mixer. Checked headless with SDL's disk driver:
  382 of 383 s carry sound, and the high-frequency share (0.001-0.1) is natural audio, not noise.
  A WAV of the first two minutes is in the owner's footage folder.
- **PS2** (`backend/ps2/audio.cpp`, `backend/ps2/iop/hsaudio.c`): each voice channel is a ring of
  ADPCM blocks in SPU2 memory that a hardware voice loops over; appended PCM is encoded on the
  EE, 112 frames (one 64-byte DMA) at a time, and written at the ring position of its frame
  number. The played count comes from each voice's read address (NAX). Stereo is a pair of
  voices on one core, keyed together. The IRX (2.5 KB, built with ps2sdk's rules, embedded and
  loaded with `SifExecModuleBuffer`) only writes SPU2 memory, sets voice registers, keys voices
  and reads addresses back, over SIF RPC. Start-up check, every boot: a tone read back from SPU2
  memory decodes at about 40 dB signal-to-error, and a voice plays 2,212 frames in 101 ms
  (2,227 expected).
- **Encoder cost**: the first encoder (try all five filters, divide to quantise) was 37% of the
  EE in town. Quantising by shift, a fast path for silence (the game pads every short sound to
  its whole buffer) and choosing the filter from three correlation sums instead of trying all
  five: 6,436 -> 3,070 cycles a block (the tone: 50 -> 40 dB).
- **A hang, fixed**: leaving the menu, D2Launch waits `while (menu sound playing) Sleep(0)`.
  On the EE a yield only rotates the caller's priority, and the sound thread that clears the
  flag runs below the main thread, so it spun forever (found with a stall watchdog in the
  profiler build that reports samples when no frame comes for 4 s). `hs_yield` now sleeps
  100 us on the EE. Menus got smoother too: 40 ms frames, none over 50 ms (was 48 ms).
- **Memory**: entering a game with sound ran out (24.5 MB in use). Panel art is now freed right
  after the game loads it (wraps on `InitializeUI` and `UI_LoadAllPanelAssets`), not 50 frames
  later. The sound cache (`SOUNDHDR_SetGlobal4`, 3 MB on a 32 MB machine) is capped at 448 KiB,
  in an arena of its own (its churn had left 1.3 MB free in pieces of 73 KiB). Sounds over
  128 KiB (166 of 4,698, 40 MB of files: ambience, speech) stream from the archive instead; that
  also routes around a Blizzard bug that let any file bigger than the budget load anyway. Fight
  test, 20 rounds: no failure, peak 24,054 KiB taken of 25,113.

Not yet checked: what it sounds like on the PS2 (needs ears: PCSX2 plays it), and real hardware.

## 2026-11-20: -Os is the default EE build

**In short: with sound in, an -O2 build runs out of memory in the fight test; -Os doesn't.**

Same save, same `drive.py wp` + `hunt 20`: the -O2 program image is 7,037 KiB (-Os: 6,500),
leaving a 24,575 KiB heap; a 187 KiB request failed with 24,215 KiB in use and the largest
free block 93 KiB. The -Os build peaks at 24,054 of 25,113 KiB in the same test. -O2 stays
available (`-DHS_EE_OPT_LEVEL=-O2`) for speed comparisons.

## 2026-11-20: a disc image boots

**In short: `tools/port/make-iso.py` builds a bootable PS2 DVD image from the ELF and the user's
own MPQs, and the game runs from it in PCSX2 (real BIOS): data from `cdrom0:`, saves and settings
on the memory card. Getting there took five fixes, below.**

- **The image** (`tools/port/make-iso.py`, plain ISO9660, every file in the root as `NAME.EXT;1`,
  SYSTEM.CNF booting `cdrom0:\HS.ELF;1`; `--no-video` drops the classic cinematics, 441 MB).
  `run-pcsx2.sh --iso` builds it into the run folder and boots it. 1.4 GB: a DVD.
- **DVD vs CD in PCSX2**: PCSX2 calls an image a CD when its root directory record says 2048
  bytes (`InputIsoFile::tryIsoType`), and read our DVD-sized image with CD offsets. A big image
  gets a two-sector root.
- **Sony's CD driver on a DVD reads the path table from sector 257**, whatever the volume
  descriptor says (PCSX2's CDVD read log: sector 16, then 257; a path table at 18 was never read
  and the ELF "couldn't be opened"). The path tables now sit at 257-258, the root at 259, as on
  Sony-mastered discs; CDs follow the descriptor, so the layout serves both. A CD-sized image had
  booted from the start.
- **File sizes on the disc**: `fstat` on a `cdrom0:` file reports nothing, so Storm saw every
  archive as empty and the game quit at start. On the EE the size comes from seeking to the end.
- **The game needs the expansion cinematics archive** (d2xvideo.mpq) or it asks for the
  expansion disc forever; only the classic one can be left out.
- **The memory card**: PCSX2's card was unformatted, so nothing could be written; on a disc boot
  an unformatted card in slot 1 is formatted (a formatted one is never touched). The card refuses
  `O_TRUNC` (files are replaced instead), and missing folders are created when a file is (the
  game logs under `Users/player/Documents/...`, which Windows always has).
- **Load times from the disc** (PCSX2 emulates DVD seeks): the long-sound scan took 29 s there
  (opening 4,700 files): its result is now cached in the writable root (`hs_stream.txt`). The
  character-select screen takes 26 s to load its art from the disc.
- **Reading the disc through a cache**: loading town from the disc was 33,500 reads of 4 KiB
  (Storm reads archives a sector at a time) and still going after ten minutes. Disc files now
  read through four 32 KiB windows (128 KiB, least recently used out; simulated on the logged
  reads first: 3,200 reads with this cache, 1,900 with 256 KiB). Result: 6,900 reads; the
  character-select screen loads in 3.4 s (was 26 s), entering town takes 38 s, then the game
  plays from the disc at 22-25 FPS. Walking into new ground still stalls (one of 20 s).
- **Menu voice lines**: the main menu loads every class's select and deselect line at once
  (3.9 MB of WAVs); creating a character ran out of memory with them. On a small-RAM target
  they're skipped (`sound_stream_long.cpp`), so picking a class is silent.

Checked in PCSX2 2.8.2 with the owner's real BIOS (SCPH-70004): `run-pcsx2.sh --iso` with the
new-character script ends in the Rogue Encampment at 22 FPS. Not checked: real hardware (a
burned DVD-R doesn't boot on a stock PS2 without a modchip or a loader such as FreeMcBoot+ESR,
and real seek times will differ from PCSX2's).

## 2026-11-20: typing a name with the pad

**In short: clicking both sticks (L3+R3) toggles text entry; the D-pad then types: up/down
picks a letter (A-Z, a-z, - and _), right keeps it and moves on, left deletes.** It knows
nothing about which screen is up (`input/virtual_mouse.cpp`): it sends the same WM_CHAR and
backspace events as the scripted `text` step that names characters in the test scripts. The
hotkeys are off while typing; clicks and Start still work, so OK and Esc do. Checked on the host
by driving the virtual mouse with pad states (types "BA", no key left held); the pad itself can't
be driven from a script in PCSX2, so the full path on the PS2 is untested.

## 2026-11-20: a long session, two crashes fixed

**In short: a fight session of several minutes found two failures, both fixed: the heap ran out
of contiguous memory with the 2.5 MB sprite cache (back to 2 MB), and a Storm race between ending
a streamed sound and finishing one of its reads jumped the EE to address 0. With both fixed, 3
minutes idle in the Black Marsh plus 40 rounds of fighting (about 15 minutes) ran clean, peak
24,666 of 25,113 KiB.**

- **Fragmentation**: standing in the Black Marsh for three minutes, a 376 KiB sprite decode
  failed with 1.9 MB free, none of it in a piece over 360 KiB. Decoded sprites are 20-600 KiB
  blocks churning through the cache. The sprite cache goes back to 2 MB (fights get slower in
  big packs, as before sound).
- **Storm's stream race** (`overrides/storm_stream_race.cpp`): the I/O thread checks a stream
  read's stream, then calls `SFILE_HandleAsyncReadError`, which takes the stream lock and writes
  through the stream's DirectSound buffer; `SFileDdaEnd` nulls the in-flight request's stream and
  frees the stream record under that lock. Ended in between (the EE switches threads exactly at
  that lock wait), the handler called through null. The handler is static, so on MIPS its entry
  now jumps to a guard that takes the lock, returns if the stream is gone and otherwise runs the
  original through a trampoline holding it. Streaming every long sound had made it happen in
  minutes; music always streamed this way.
- `GFXHASH_CalcDirectionIndex` (GfxHash.cpp:157) read through a null sprite-cache entry four
  times on entering a game (a sprite `SPRITECACHE_LoadDCC` couldn't load: player, class 0,
  mode 0); PCSX2 lets the read through, real hardware would fault. It now reads a null entry as
  one with no data (`overrides/gfxhash_null.cpp`): no null reads left entering town.
- The class-select voice lines now load when played instead of being skipped, but in the
  scripted new-character run the menu never asked for one (only `button.wav`), so that path is
  unexercised.

## 2026-11-20: the disc read cache moves to the IOP

**In short: the IOP has 1.5 MB of its own RAM free; 1 MB of it now caches the disc. Entering
town from the disc takes 12 s (44 s with the EE's 128 KiB cache), walking stalls are 4 s at
most (20 s), and the EE gets its 128 KiB back.**

- `backend/ps2/iop/disc.c`: a second RPC server in our IOP module, on its own thread so a read
  waiting on the drive doesn't hold up audio. It finds a file's first sector
  (`sceCdSearchFile`) and serves byte ranges from sixteen 64 KiB windows of the disc, least
  recently used out, read with `sceCdRead`. The windows are allocated at the first disc request,
  so a game run from the host never takes the IOP's memory.
- `backend/ps2/disc.cpp` is the EE client; `backend/posix/files.cpp` uses it for `cdrom0:` files
  when it answers and keeps the EE windows as the fallback (allocated only if used).
- Same new-character script from the disc image: CD reads 4,420 -> 1,231 (now 64 KiB each), the
  worst gap entering town 44.1 s -> 11.7 s. IOP memory free before the cache: 1,527 KiB.
- Linux town smoke re-run on the current tree: 20,750 frames in 900 s, no halt.

## 2026-11-20: a second sprite cache in the IOP's memory

**In short: copies of decoded sprites now live in up to 1.25 MB of the IOP's spare RAM. In a
Black Marsh fight 73% of decodes became copies (6,656 of 9,132): 2.8 ms a hit instead of a
13.5 ms decode, about a minute of decoding saved over a 12-hunt run, for 1.8 ms a store on a
miss. The EE heap pays nothing (peak 23,775 of 25,024 KiB).**

- The game's 2 MB sprite cache can't hold a fight's player, mercenary and overlay directions, so
  it decodes the same ones over and over. `backend/ps2/iop/l2.c` (a third RPC server in our IOP
  module) keeps decodes in a FIFO ring sized at the first store from what the IOP has free, less
  192 KiB; `backend/ps2/l2.cpp` is the EE client (`hs_l2_store`/`hs_l2_fetch` in `platform.h`;
  SDL answers "no").
- `overrides/dcc_timing.cpp` looks each decode up first, keyed by file name, frame range, size and
  hashes of the compressed bytes. A hit is put back as the decoder would leave it: the output in a
  block from the same pool with the decoder's tag, the per-direction offsets it writes into the
  decode state, and the size. The first 64 hits are decoded anyway and compared byte for byte
  (`dcc cache check:`: 64 of 64 identical in each run); a hit that differs is thrown away in
  favour of the decode.
- Bug found on the way: after the ring wraps, the entries a new one overlaps aren't always the
  oldest, so they weren't all dropped and a hit could return overwritten bytes (a sprite cache
  halt at SpriteCache.cpp 0x58c). Every overlapped entry is dropped now; a host stress test
  (20,000 random puts/gets against a shadow copy) is clean.
- Stores of one call (<= 32 KiB, most sprites) are sent without waiting: 3.5 ms -> 1.8 ms.
- On a disc boot the disc cache takes 1 MB of the IOP first, leaving this cache about 300 KiB.
  Not yet measured from the disc (the test save lives on the host).
- Measured the other split: a 512 KiB disc cache (to leave the sprite copies more) entered town
  from the disc in 17.2 s with 1,432 reads, against 11.7 s and 1,231 with 1 MB. The disc keeps
  1 MB.
- Correctness: one run logged 63 of 64 checked hits identical (one `CRLHsbbDDbow` direction
  differed; the game got the fresh decode). A run checking 2,000 hits found all 2,000 identical
  (11,264 hits, 8,887 misses). So one mismatch in about 2,100 checks, cause unknown: a key
  collision, or a decode that depends on leftover state. A mismatch now decodes a third time
  with the game's whole-table clear and logs which copy that matches (`dcc cache differs:`).
- Fetches ask for the stored size (the EE remembers it per key) and skip the IOP for keys never
  stored. The hit cost didn't move (2.5-3.9 ms across runs, emulator load included), so the
  reply size isn't what makes a hit slow.
- What made a hit slow was the IOP's copy: entries started at arbitrary byte offsets in the
  ring, so the IOP copied byte by byte. Entries now start 64-byte aligned: a hit 3.2 -> 1.8 ms
  (17 KiB), a store 1.7 -> 0.6 ms (12-hunt fight: 9,728 hits, 5,126 decodes at ~13.5 ms).

## 2026-11-20: the sound encoder is a fight's biggest single cost

**In short: in a Black Marsh fight the EE encodes 250,000-650,000 samples a second to SPU2
ADPCM (about 15% of the EE by the profiler), and 35-70% of them are thrown away unplayed when
the game cuts a sound short or reuses its buffer. -O2 makes the encoder 18% faster (3,061 ->
2,519 cycles a 28-sample block); encoding only what's about to play is the bigger win, not
done yet.**

- Profiler, frames 2,250 on of a 12-hunt fight: `encode_block` ~4,800 of ~62,000 busy samples,
  the most of any function; Storm's MPQ sound decompression (Huffman + ADPCM) another ~2,000.
- `audio:` lines now report encoded frames/s, voice resets/s and frames/s discarded unplayed at
  reset. One run: 163k/59k, 314k/167k, 290k/107k, 647k/453k (encoded/unplayed per second).
- `backend/ps2/audio.cpp` is built at -O2 with inlining and unrolling (nothing patches it); the
  start-up read-back check still passes.
- Next: encode lazily, a little ahead of each voice's play position, instead of everything at
  Unlock. Needs the PCM held somewhere until then, and EE RAM is the constraint.

## 2026-11-20: alignment sweep under UBSan

**In short: the first full alignment-sanitizer run (boot, menus, the owner's save, Act 1 town,
waypoint, 17 attacks in Black Marsh, all at the PS2's 640x480) found four misaligned accesses,
all in hand-written code, each a crash on a real PS2. Fixed; the run after the fix reports
none.**

- `win32/sync.cpp` GetLocalTime/GetSystemTime: the game passes a SYSTEMTIME at an odd address
  (inside a packed struct). Filled locally and copied out.
- `win32/dsound.cpp` CreateSoundBuffer: the WAVEFORMAT points into a WAV header at a 2-byte
  offset. Copied before reading.
- `win32/dsound.cpp` Lock: the out-parameters (pointer and size) can be misaligned. Stored
  with memcpy.
- `overrides/fog_exact_alloc.cpp` D2FILE_AllocAndLoadD2File wrapper: the caller's size
  out-parameter can be misaligned. Stored with memcpy.
- The generated code itself raised nothing on these paths.
- Plumbing: the sanitizer option now covers the overrides, keeps running after a report
  (`UBSAN_OPTIONS=halt_on_error=1` stops at the first), links the UBSan runtime statically
  (the containers don't ship libubsan.so) and skips check-imports (the runtime imports libc;
  the plain build runs the check on the same game code). The SDL backend takes live input
  (`HS_LIVE_INPUT`, wired by `run-linux.sh --build`), and `HS_PHYS_MB=32` gives a Linux run
  the PS2's 640x480 and small-RAM policies, so `drive.py` works on it.
- `tools/port/sanitize-sweep.sh` repeats the run. Not covered yet: Acts 2-5, trading,
  the stash, other classes' skills, the options menus and cinematics.
- Also checked on the way: the owner's PS2 save folder had `mang.ma0`-`ma3` as empty
  directories (automap files that never saved), left by an older build. The current build
  writes them as files (4,872 bytes after save and exit).

## 2026-11-20: controller groundwork (plan step 1)

**In short: the controller now knows which screen it's on. A script can log the context
(front end, world, panel, ...) with every front-end control (11 on the main menu, 22-26 on
character create) and the units near the player in town (37), and `pad` script steps drive
it. Play is unchanged: the virtual mouse still handles every context.**

- `overrides/controller_game.cpp` reads (never writes) D2Win's control list
  (`pFormImage ?: pFormsList`, walked as `INPUT_FormMouseHandler` 004fa860 does; rect is
  `x in [PosX, PosX+SizeX)`, `y in [PosY-SizeY, PosY)`; state bit 0 visible, bit 2 active),
  each button's hotkey VK (`D2WinButton` +0x50) and label (+0x64), D2Client's panel flags
  (`GFX_bShowUIFlag`) and the player (`GetPlayerUnit_UI` 00463dd0). Plain-C interface in
  `input/game.h`, so `input/` and the backends still see no game types.
- `input/controller.{h,cpp}`: context detection, the default bindings of controller.md per
  group (front end / world with an L1 layer / panel), action edge sets. A button still held
  when the context changes (the press that opened a panel) doesn't fire again in the new one.
- Script steps `pad <buttons> [lx ly rx ry]` (held until the next) and `context`; both
  backends take them. The SDL backend now runs the controller too (no SDL game controller yet).
- `docs/port/host-imports.txt` allows `sqrtf`: the SDL link now pulls in the virtual mouse.
- Checked with `tools/port/scripts/controller-probe.txt` on `build-linux-nodbg` (800x600):
  main menu -> character create -> town, triangle opens the inventory (context world ->
  panel), Start closes it (panel -> world). The PS2 build links; not run in PCSX2 for this.
- Found for step 2: character select already moves through its grid with arrow keys
  (`CHARSEL_HandleKeyNavExpansion` 00439e90), Esc clicks the screen's escape button
  (`INPUT_FormEscapeKey` 004fa760), OK's hotkey is Enter, and the class portraits on
  character create are image controls with no hotkeys (clicked by position).

## 2026-11-20: the pad drives the front end (plan step 2)

**In short: main menu -> new character -> Rogue Encampment, and main menu -> saved character
-> town, now run on pad steps only (`pad-new-character.txt`, `pad-load-save.txt`, Linux
build). One rule for every D2Win screen: the D-pad moves a focus between the screen's
clickable controls, ✕ clicks, ○ is Esc.**

- Focusable: visible, active, with its own press callback (`D2ControlStrc::fpOnPress`, +0x34;
  the per-type `fpPush` at +0x24 is set on every control, so it tells nothing), or an edit
  box (no callback). Nearest in the pressed direction by along + 2 x across, within a cone;
  nothing there sends the arrow key. Directions repeat after 12 frames, then every 4.
- Character select: each slot is a name box and a class-icon box sharing
  `CHARSEL_HandleCharListClick`; the focus takes only name boxes holding a character (three
  D2Launch statics globalized for this, docs/port/overrides.md). Selection follows focus with
  one click, never on the slot already selected (a second click within 500 ms plays it). ✕
  sends Enter. The log shows `selected 0 -> 1 -> 0` as the focus moves right and back.
- Character create: the class portraits ignore clicks until the screen's intro is over (a ✕
  ~550 frames after the screen opened did nothing; ~850 frames worked). The name box takes
  the focus, ✕ turns D-pad text entry on, ✕ again off; "AB" typed with up / right / up up.
- Not checked yet: ○/Esc on each screen, the difficulty prompt (a modal list), more
  characters than slots (scrolling), and any of it in PCSX2 at 640x480.

## 2026-11-21: the menus show what the pad does (overlay)

**In short: the front end now marks the focus and prompts inline, drawn into the game's own
frame so it looks native: the focused button lights up with a fire glow, class portraits get a
glow on the ground, `✕ Select` sits beside the focus and `○ Exit` in a corner. Approved by the
owner in PCSX2; menus still 40 ms a frame on the PS2.**

- Drawing: a wrap on `D2GFX_EndScene` (004f6190) draws into `gpRenderBackBufferBits` after the
  game's cursor (`overrides/controller_overlay.cpp`). Text is D2Win's `DRAW_text` in Font16
  (`SetAndReturnLastFont`, restored after). Colours are tables over the live palette
  (`prgbq_00989c40`): lighten, three glow strengths, two shades, each entry mapped to the
  nearest tinted colour; rebuilt only when the palette changes (a hash per frame).
- The controller fills an `hs_overlay` (`input/game.h`) each frame: the focus rect, whether it's
  a figure (ground glow) or has a caption above it, the prompts beside it, the screen's prompts,
  and the controls to keep clear of. The hint goes right of the focus, else left, below, above;
  the corner prompt at the lowest spot clear of controls.
- The cursor is hidden while the pad has the focus (`D2WINMAIN_SetCursorVisible(0)` every frame;
  D2Win shows it again at each mouse move, so the controller moves it only for clicks). The
  right stick brings it back.
- Iterations the owner steered: a gold box and a legend bar ("Move / Select / Exit Diablo II")
  in the small Exocet font were unreadable once the PS2 scaled 800x600 to the TV, and looked
  "photoshopped on"; the D-pad prompt was dropped as obvious; ✕'s prompt moved beside the focus.
- Found: the renderer's draw mode 4 (burn) turns front-end pixels black (its table isn't a
  lighten there); character create's OK button has its visible bit clear while greyed out; the
  class portraits' click rects end at the knees; a script listing steps out of order never
  starts; scripts must live inside the repo for the Linux container to see them.
- Screenshots (PCSX2, the owner's save): `docs/devlog/2026-11-21-main-menu-pad-overlay.png`,
  `docs/devlog/2026-11-21-character-select-pad-overlay.png`.
- Checked: Linux frames of the main menu, character select, character create, name entry and the
  name-taken popup; new character -> town and load save -> town on pad steps; PCSX2 with the
  owner's save through the difficulty prompt (focus, ○ back out, Nightmare/Normal).
- Follow-up (owner): ○ now sits beside the screen's own back button (EXIT, CANCEL) as a symbol
  alone; `○ Back` near the bottom edge only where the back button has no label or is off screen
  (the difficulty prompt).

## 2026-11-21: playing in game by pad (controller steps 3-5, first cut)

**In short: on the PS2 (PCSX2, retail 32 MB, the owner's save) a run now goes from town to a
fight in the Black Marsh and back with pad input only: the left stick walks, a soft target
lights the ground under one unit (ember red for a monster, gold for the rest), ✕ attacks /
talks / takes the waypoint / picks up, the D-pad picks the waypoint row, Select opens the
panels and the D-pad hops the inventory. Step 3's exit check passes; steps 4 and 5 have a
first cut. Built on the proposed design's defaults while the owner's four decisions are open.**

- How it drives the game: the controller moves the cursor and presses buttons exactly as a mouse
  does, and makes its pick the game's hover unit (a wrap on `SELECT_UpdateSelectedUnit`, after
  the game's own `HitTestScreen(unit, 0, 0, null)` check), so the game's own click handling,
  names and health bars apply (`input/controller_ingame.cpp`, `overrides/controller_world.cpp`).
  Skill slots are the game's 16 skill hotkeys (saved in the `.d2s` by the game); their `F1`
  labels on the icons become pad glyphs (`SPELLSEL_DrawKeyBindingText` replaced). Panels: the
  focus targets are read from the game's own layout every frame (`overrides/controller_panels.cpp`:
  grids, items, body slots, the skill popup, the skill tree, waypoint rows).
- `tools/port/paddrive.py` plays it with `pad` steps only (`wp`, `hunt N`, `loot N`, `npc CLASS`);
  `PAD=1 tools/port/sanitize-sweep.sh` runs the same under UBSan.
- Found and fixed while checking on the PS2:
  - **NPC menus ignored ✕ and ○.** The controller sent Enter, but `DIALOG_HandleEnterKeyEvent`
    (UI/Dialog.cpp) swallows Enter in an NPC's menu whenever Enter is bound to the chat command,
    which it is by default. The controller now calls the selected line's `fpOnClick` as
    `INPUT_DialogEnterKey` does (`hs_game_dialog_choose`). Checked: ✕ Talk opens Warriv's topics,
    ○ backs out to his menu, ○ again leaves.
  - **✕ took the waypoint instead of the monster beside it** (the hero went back to town mid-fight):
    while a monster is in the cone, only monsters are targets now (D2R's "monsters first").
  - **A target off the screen's edge** (x 659 of 640) was picked over monsters in view: only units
    on screen are candidates.
  - **R3 (show items) kept the facing cone**, and drops land behind the hero after a fight: with
    items shown the nearest item anywhere is the target.
- Measured (PCSX2, retail heap, Black Marsh): 6-12 rounds a run with a monster targeted and ✕ held;
  two gold piles picked up by ✕ on the targeted item; frame pacing unchanged (40 ms a frame in town;
  fights still drop to 2-4 FPS during sprite decodes, as before).
- Screenshots (PCSX2, the owner's save): `docs/devlog/2026-11-21-pad-target-glow.png` (the glow
  under a skeleton in the Black Marsh), `docs/devlog/2026-11-21-pad-inventory.png` (Select's
  panels: L1/R1 panel names, the focused boots with `✕ Take off`), `docs/devlog/2026-11-21-pad-loot.png`
  (the targeted gold's label after a fight).
- Skill slots on the PS2: L1+L2 opens the game's skill list with each bound hotkey's pad glyph on
  its icon; □ over an icon bound it to slot 1 (`hotkey 0 bound`); holding L1 shows the second set's
  icons above the right skill (`L1+□`, `L1+R1`, `L1+R2`, the owner's own F-key bindings). In the
  Black Marsh □ cast slot 1 (Attack, right hand) at the soft target, L1+R2 cast slot 10 (skill 43),
  L1+○ logged its slot as empty. (L1 in the same frame as the button is set 2 too: the bindings
  read the held buttons; a first try that logged nothing was a live step that never arrived.)
- UBSan (`PAD=1 tools/port/sanitize-sweep.sh`, Linux at 640x480): waypoint, 3 fight rounds, 10
  panel focus moves, 0 reports.
- Stash and vendor on the PS2: ✕ on the stash opens it; □ moves the focused bag item to the
  stash's first free cell and the focus hops to the nearest item left, so □ □ □ empties a grid
  item by item (bag -> stash -> bag checked). Gheed by pad: ✕ talk, D-pad + ✕ Trade, R1 to his
  Weapons tab (L1/R1 page a vendor's tabs with goods: Inv's `gaNpcShopTabs` / `CurrentInventoryPage`
  globalized, the tab strip `INPUT_InventoryLeftClick` tests), D-pad into his grid, ✕ on a claw
  brings the game's Buy confirmation, ✕ Yes (any dialogue over a panel now takes ✕ / ○ / D-pad
  like an NPC's menu), the claw lands in the bag and the stash gold drops; □ on it sells it back
  (no confirmation: the game asks none for a sale). After a sale the focus stays on the emptied
  cell: hopping on would put the next item one □ from being sold.
- Found, not the controller's: **magic item names show as a literal `%1 %2`** in tooltips and the
  vendor's Buy box (PCSX2, the owner's save: a claw, a grand charm). Not yet checked on Linux or
  the Windows build; a string-format path in D2Lang/D2Client is the suspect.
- Seen once: ✕ on Gheed while he wandered, from about 220 px away, didn't open his menu (the
  target was right, the hero didn't go to him); from 130 px and from beside him it always did.
- Not checked yet: the cube on
  the PS2, the skill tree's ✕ Learn with points to spend, a real DualShock 2 (feel: stick dead
  zones, target stickiness, glow brightness).

## 2026-11-21: magic item names were "%1 %2" on the PS2 (va_list)

**In short: two generated wide-string formatters read their `...` arguments as if `va_list`
were a pointer into the x86 stack, which the EE's ABI doesn't give them, so every magic item
name on the PS2 came out as the bare format ("%1 %2"). Hand-written replacements read the
arguments with `va_arg`; the charm that showed "%1 %2" now reads "Stout Small Charm of Good
Luck" (PCSX2, the owner's save).**

- Found while buying from Gheed by pad: the Buy box and the tooltips of a magic claw and a grand
  charm showed `%1 %2`. A probe on `where` printed the formats: string 0x6b2 (magic item name)
  is `%0 %1 %2`, 0x6b0/0x6b1 `%0 %1`, 0x2769 `%0`: positional, filled by D2Client's own
  `wsprintf` (UI/Inv.cpp; built as `wsprintfA` by the platform header) through
  `INV_SubstituteFormatToken`.
- Both `D2Client::UI::Inv::wsprintf` and `D2Lang::Unicode::UNISYS::UNICODE_FormatWideString` take
  their arguments as `*(uint16_t**)__va`, then `ppArgCur[1]`: MSVC x86's va_list. On i686 Linux
  the same layout holds, so only the PS2 was wrong. `UNICODE_FormatWideString` feeds the death
  message, the gold prompts and some stat lines (ui.cpp), and D2Launch's character-select
  expiry text. A grep of `Source/` and `3rdparty/` finds no other `__va` dereference.
- Fix: `overrides/varargs_format.cpp` (weakened and replaced in `cmake/port.cmake`), same
  behaviour including the quirks (every %-spec takes an argument; a null or empty `%s` ends
  the formatting). Upstream: a generator report (variadic bodies that dereference `__va`).
- One run crashed at character select (EE jump to 0 after the save folder was read) on the first
  boot of this build; the next boot of the same ELF went through and the item names were right.
  Not reproduced since; noted in case it is this change.

## 2026-11-21: the cube by pad

**In short: △ on the cube in the bag opens it, □ moves bag items in and out, and the Transmute
button is a focus target with `✕ Transmute` (PCSX2, the owner's save).**

- The button's rect is the one Inv.cpp's cube click handler tests second (`CheckSomeCoords`:
  x +0x90..+0xb8, y H-0xdf..H-0xb7 from the panel offset), which is the button drawn under the
  grid; the first test (`INV_IsMouseOverTransmuteBtn`, x +0x113..+0x13b, y H-100..H-60) covers
  no visible button at 640x480. Names in the generated code may be swapped; not checked in Ghidra.
- The cube no longer offers `□ To cube` for itself.
- Checked: a charm into the cube and back with □; ✕ on Transmute with one charm in the cube (no
  recipe, so nothing visible: the click itself isn't confirmed yet; try a real recipe, e.g. 3
  chipped gems).
- The D-pad's spatial hops crossed panels freely (up from the cube's top row landed on the helm
  slot); up and down now stay in the focus's half of the screen, and only left and right cross
  between the panels. Linux pad-world script unchanged (all 48 steps).

## 2026-11-21: a vendor's repair buttons by pad

**In short: Charsi's Repair and Repair All buttons are focus targets (`✕ Repair` /
`✕ Repair all`); Repair All by pad repaired the owner's gear and took the gold (stash 1,648,411 ->
1,642,692; PCSX2).**

- Read from Inv's own layout: `gaNpcShopButtons` (active when `nSelectedState` is 1; `nActionType`
  1 repair all, 4 repair, 2 buy, 3 sell, 9 close), `gaNpcShopButtonTable[0]` (how many),
  `NPCButtonArray[CurrentNpcButtonSelection * 4 + i]` (x), y H-0x6d..H-0x41: the rects
  `INPUT_InventoryLeftClick` tests. All four statics globalized (cmake/port.cmake). Buy, sell and
  close stay off the focus: ✕, □ and ○ do them already.

## 2026-11-25: ready for a console: crash report, log without a host, card deletes

**In short: a crash on the PS2 now leaves a report (registers, return addresses, the log written
out, a screen saying where the log is); a disc/OPL boot logs to `mc0:/HELLSTAT/hs.log`; and
deleting on the memory card works. It used to make a folder, which is why the automap
(`<char>.ma0`) was never saved on a disc boot.** Done in PCSX2 2.8.2 (owner's BIOS), while the
controller waits for a real pad.

- **Crash report** (`backend/ps2/crash.cpp`, ps2sdk's libeedebug + libdebug, ~39 KiB of heap).
  PCSX2 reads misaligned words quietly and logs null reads as "TLB Miss"; a console raises an
  exception, and with nothing installed a disc boot would stop on a frozen frame and leave
  nothing. Now TLB, address, bus, breakpoint, reserved-instruction, overflow and trap
  exceptions copy the registers and resume the thread in a report routine on a stack of its own:
  `HellStation CRASH: <cause>` with EPC/BadVAddr/RA/SP and the argument/saved registers,
  `HS-FRAME` lines (EPC, RA, then each return address on the stack that follows a call), the log
  written out, the registers on screen. `tools/port/symbolize.sh <log> build-ps2-os/d2.elf`
  (inside `ps2.sh`) resolves the frames. Coprocessor-unusable is left alone in case the kernel
  switches FPU/VU0 state lazily.
  Tested with a `crash-test` file in the run folder (`trap`, `break`, `fetch`, `load`): `trap`
  gives the report, the screen and frames that resolve to `crash_test` -> `main` -> `_main`, both
  over `host:` and on a disc boot with the log on the card. PCSX2 can't test the rest: a
  misaligned load reads `05040302` without faulting, and a jump to a misaligned address stops
  the emulator ("R5900 Exception: Jump to unaligned address"). Null and misaligned faults are
  for the console to show.
- **Logging** (`backend/ps2/main.cpp`). The log file is picked once in `main()` instead of
  retrying `open("host:hs.log")` on every line: `host:` if it opens (PCSX2, ps2link; a disc boot
  tries it once too, so PCSX2's `--iso` runs still log beside the image), else on a disc boot
  `mc0:/HELLSTAT/hs.log`, written in 8 KiB batches, closed after each batch, capped at
  512 KiB, else the RAM ring only. A `log-to-card` file in the run folder forces the card in
  PCSX2. Disc boot to town with the card log: 25,238 of 25,282 bytes on the card (the last line
  was still waiting for its batch), town at 40.0 ms a frame as before.
  ps2sdk's `sio_puts` spins on the serial FIFO with no time limit (disassembled: `lw 0x1000F130`
  until the full bit clears). On a console the UART sends every byte at its baud rate, cable or
  not (~9 ms a line at 115200, which PCSX2 doesn't charge), and a UART nobody set up may never
  drain. The serial copy now gives up for good after a byte waits 2 ms. stdout gets lines only
  on host boots (ps2client shows them).
- **Deleting on the card made folders.** `tools/port/mcread.py` (new; reads files out of a PCSX2
  card image or a dump) showed empty folders named `hs.log`, `Hellstation.ma0` and an old game
  log `D2261119.txt`, which was a 796-byte file one run earlier. A probe on a disc boot:
  `unlink()` of a card file returned 0 and left an empty folder of that name; `unlink()` of a
  missing path returned 0 and made one; libmc's `mcDelete` deleted properly. `unlink()` is
  ps2sdk's `fioRemove` (FILEIO RPC 6, checked in libcglue's path-ops table) to the BIOS's FILEIO.
  Whether the RPC number or the module is at fault isn't settled; the "unlink on host: left a
  directory" note in files.cpp was the same thing. Card deletes now go through `mcDelete`
  (`backend/ps2/card.cpp`): `hs_file_delete` and the replace-instead-of-O_TRUNC path. That path
  deleted unconditionally, so a file the game first creates with CREATE_ALWAYS came out a
  folder and the write failed; the automap was one. After the fix: Save and Exit on a disc boot wrote
  `Hellstation.ma0` (4,914 bytes; it had been a folder) and a `Hellstation.d2s` whose length and
  checksum are right. The old folder was cleared by the same delete. Saves that shrink no longer
  keep a stale tail: the old file is really gone before the new one is written.
  Still open: `host:` deletes (ps2link boots on a console keep saves on the Mac) go through the
  same FILEIO remove with nothing else to call; `hs_file_delete` checks first (as before), so a
  missing file isn't made a folder there, but whether an existing one is deleted is unchecked. Loading
  ps2sdk's `iomanX`/`fileXio` would replace FILEIO for everything. Renames on the card are
  unchecked too.
- Left on the PCSX2 card from the probe: empty folders `HELLSTAT/p1.txt` and
  `HELLSTAT/p3-missing.txt` (harmless; the PS2 browser deletes them with HELLSTAT).
- **`tools/port/run-ps2link.sh`** (new, not yet run against a console): stages the run folder as
  `run-pcsx2.sh` does and boots the ELF with `ps2client execee host:d2.elf` from that folder, so
  `host:` serves data, saves, `hs.log` and live input exactly as under PCSX2. Needs a native
  macOS ps2client (the console connects back to it). Unchecked until the console arrives:
  whether ps2client's `-t` is the whole run or an idle timeout, and whether ps2link's `host:`
  follows the `data/` symlink.
- **Seen in passing, not from this work: a long session slows to 2-4 FPS.** In a PCSX2 session
  with the owner's Sorceress, after many waypoint trips and teleports, frames averaged 417 ms,
  then 345 ms. In 500 frames the IOP sprite copy (L2) served ~27,000 hits at 2.2 ms each while
  the 2 MB sprite cache thrashed and the heap was full (23,603 of 24,879 KiB taken). Same story
  as NEXT.md's "memory for speed": too little sprite cache for what's on screen. Why it builds
  up over a session (rather than in one busy fight) isn't measured.

## 2026-11-25: the all-acts sweep: no alignment reports, one use-after-free, a heap failure

**In short: the alignment sweep now walks every act (`drive.py acts`), and its Linux runs found
no new misaligned access but crashed twice in the same place: the sprite cache can free the
frame it just handed out. A guard is in (`overrides/sprite_frame_check.cpp`); on the PS2 the
same route ran out of heap in the Cold Plains, and that halt (and every Fog halt) now reaches
the crash screen.**

- **`drive.py acts N`**: each act's town by waypoint, the list's second destination, N hunting
  rounds, back to the waypoint it arrived at (teleporting to the arrival point, `go_back`), on to
  the next act. `ACTS=1 tools/port/sanitize-sweep.sh N` runs it on the Linux UBSan build.
  Two harness bugs fixed on the way: the sweep waited for "step 4" in the *previous* run's
  `hs.log` (run-linux.sh clears it in the background) and drove the main menu; and the game's
  container wasn't stopped at the end (now named `hs-sweep` via `HS_CONTAINER` in
  `linux-i386.sh`, and stopped by name).
- **Alignment: clean.** Three runs, Act 1 town, Cold Plains, Act 2 town and Sewers: 0 UBSan
  reports. Acts 3-5, the stash, trading and other classes are still untested (the runs stopped
  at the crash below).
- **Use after free in the sprite cache.** Both crashes: `GetDC6OffsetY` (CelCmp.cpp:2280) <-
  `GFXUTIL_CalcMaxSpriteHeight` <- `DrawUnitShadows`, reading the frame block
  `SPRITECACHE_GetOrLoadSprite` had just returned, at an unmapped address (0x49ac81de in the Cold
  Plains, 0x53c75a50 in the Act 2 sewers). Reading the generated code: after it finds the frame
  block, the call can go on to load a converted copy (`LoadSpriteWithConversion` ->
  `LoadCelAndCache`/`LoadDCCAndCache`), whose `SPRITECACHE_AllocEntry2` evicts least recently
  used sprites until the copy fits; under the 2 MB cap that can be the sprite the block points
  into. Linux unmaps big freed blocks, so it faults; the PS2 heap would hand back freed memory
  and the game would draw from it. Not proven which sprite was evicted: the Linux build can't
  link at the moment (Docker's memory, below), and the PS2 run below died before a fight.
  The guard: the exact-size allocator records frees and allocations while the call runs
  (`hs_fog_watch_frees`; decoded sprites are all exact-size), and a block in freed memory is
  logged (`sprite frame check:`), loaded again, and skipped as "not loaded" if still stale. A
  first version counted frees only and fired on every first load in town (a decode frees a
  scratch block and allocates the result at the same address); counting allocations fixed that:
  0 lines from boot to the Cold Plains. Whether it fires where the crashes were is the next run.
- **PS2: out of heap in the Cold Plains.** `drive.py acts 3` on `build-ps2-os` (the owner's
  Sorceress, mercenary along): arriving at the Cold Plains, `malloc(106 KiB)` and then
  `memalign(512 KiB)` failed with 289 KiB free, the largest piece 61 KiB (24,585 of 24,875 KiB
  in use; sprite cache 2,045/2,048 KiB, tile LRU 87% of 2 MB, Fog exact-size 13,860 KiB live),
  and Fog halted (line 800). Fragmentation, as NEXT.md's "memory for speed" warns. A console
  would hit it too.
- **Fog halts reach the crash screen.** The EE's `hs_backtrace` was a stub, so a Fog halt (the
  one above) logged one line and the game exited: on a console, a frozen frame. It now logs
  the return addresses on the stack (`HS-FRAME`, as the crash report does) and, for a Fog halt
  or RaiseException, stops on the crash screen. `crash-test` takes `halt` to try it: in PCSX2,
  frames `crash_test` -> `main` -> `_main` and "HellStation stopped: Fog halt".
- **The Linux UBSan build no longer links**: ld is killed (signal 9) even with
  `--no-keep-memory --reduce-memory-overheads -S`; Docker has 2.9 GB available with the owner's
  other containers up, and swap is full. Its `d2` is a 0-byte file until a link succeeds.

## 2026-11-26: a sprite cache arena: less fragmentation, not faster; off

**In short: walling the sprite cache into its own 2.5 MB region cut a fight's unusable free
heap from 1,433 to 317 KiB but didn't stop fights dropping to 3 FPS, and on the all-acts route
the reservation was the memory that ran out. Off by default (`HS_SPRITE_ARENA_KIB`). The act
change's out-of-memory is a 651 KiB loading-screen image, loaded while the old act is still
in memory.**

- **What went in the arena** (`overrides/fog_exact_alloc.cpp`, the sound arena made reusable):
  decoded frames (`Codec.cpp:0x561`, peak 2,185 KiB in the baseline fight), the compressed sprite
  files read for decoding (`SpriteCache.cpp:0x3da`, peak 933-1,468 KiB, a site not counted
  before) and the cache's frame tables and entries (`0x517`, `0x96d`). First fit with
  coalescing, 1,024 spans; full, blocks go to the heap. The memory report prints each arena's
  use, largest free piece and blocks sent to the heap.
- **Black Marsh, retail cap, the owner's Sorceress, `drive.py wp` + `hunt 14`, one run each**
  (fight speed varies run to run):

  | | Without | 2.5 MB arena |
  |-|-|-|
  | Frame avg at frames 2250 / 2500 / 2750 | 105 / 152 / 141 ms | 345 / 800 / 426 ms |
  | Heap taken - in use, last report | 1,433 KiB | 317 KiB |
  | Heap in use, last report | 22,953 KiB | 23,918 KiB |
  | Arena, last report | - | 1,702 of 2,560 KiB used, largest free 431 KiB, 193 blocks sent to the heap |

  Both runs fall to a few FPS once the fight is busy: the cache thrashing (the IOP copy served
  7,208 and 15,077 hits), not the heap. The arena fragments too.
- **All-acts route with the arena:** out of memory again, now on the change to Act 2:
  `malloc(651 KiB)` failed with 552 KiB free in all (24,313 KiB in use) while the arena held
  708 KiB unused. The halt's stack: `AllocAct` -> `Draw_UI_LoadGame` -> `LoadingsScreen` ->
  `IMAGE_LoadDC6Ex` (`DATA\GLOBAL\UI\Loading\Loadingscreen`) -> Fog halt (Memory.cpp line 904).
  The loading screen is loaded whole at the moment memory is fullest. Without the arena, the same route
  failed a step earlier the day before (arriving in the Cold Plains, a 512 KiB block, 289 KiB free).

## 2026-11-26: the act-change loading screen in 130 KiB, not 651

**In short: the act-change loading screen (`Loadingscreen.dc6`, 10 frames of ~65 KiB) was loaded
whole while the old act was still in memory, and that 651 KiB was what ran the all-acts route
out of heap. On a 32 MB target it now loads 2 frames (130 KiB) straight from the archive; the
route gets one act further, into Lut Gholein, and runs out there with the heap simply full.**

- `overrides/loading_screen_trim.cpp`, called from the `D2FILE_AllocAndLoadD2File` wrapper:
  reads the DC6 header and frame offsets, then only the kept frames (evenly spaced, first and
  last always), into one block from `AllocClientMemory` as the game's own load does; the game's
  `CELCMP_FixupPointersAndPrepare` takes it as any DC6, `DC6_FreeAndDelete` frees it.
  `Draw_UI_LoadGame` shows frame N on its Nth draw clamped to the file's last frame, so the
  animation just reaches its end sooner. Budget `HS_LOADING_SCREEN_KIB` (128). Logged:
  `loading screen: 2 of 10 frames kept, 130 KiB instead of 650 KiB`.
- **All-acts route, PS2, retail cap:** before, out of memory on the change to Act 2 (the
  loading screen's 651 KiB). Now Act 1 town, Cold Plains, the change to Act 2, then out of
  memory in Lut Gholein, twice: 24,782 / 24,724 KiB in use, 81 / 139 KiB free.
- **The 512 KiB requests in these halts are a symptom.** A log of every block over 256 bytes
  that the exact-size allocator turned down found one: a 44 KiB sprite block
  (`SpriteCache.cpp:873`) that malloc couldn't place. Fog then fell back to its pools, whose
  1 KiB-and-up classes grow in 512 KiB regions, and halted when that failed too. The heap is
  full, not just fragmented.
- **Acts kept by the server: not the problem.** Act 1's map pieces (`BorderCliffs.ds1` and
  others, 554 KiB from `Preset.cpp:768`) were still loaded in Lut Gholein, and the inline
  server does keep every act visited (D2Game builds one on first entry, `InitDrlgAct`, and
  frees them only in `GAME_DestroyGame`; the client frees its last act in `CLIENT_AllocAct`).
  Measured with a wrap on D2Common's `AllocAct`/`FreeAct` logging heap in use (removed after):
  server builds Act 1 +90 KiB, client Act 1 +17, server Act 2 +160; the client freeing Act 1
  gave back 24 KiB. Acts cost tens to a couple of hundred KiB, so freeing the server's
  (which would respawn monsters and lose items on the ground) isn't worth it. The 6 MB between
  town and Lut Gholein are the caches and art: sprite cache 2 MB, tile LRU 2 MB, UI images
  ~1.5 MB (`ARCHIVE.CPP:83`), data and string tables. The server's game pool can't be told
  apart by Fog manager: it passes no pool (`pGame->pMemoryPool = 0`), so it lands in the
  global one.

## 2026-11-26: clearing out at act changes: Acts 1-3 by waypoint, Act 4 short by 50 KiB

**In short: the town-to-town route (waypoint Act 1 -> 2 -> 3 -> 4 -> 5, no fighting) used to run
out of heap changing from Act 2 to Act 3. With the old act's tiles and sprites cleared at each
act change it reaches Act 3 every time (7 of 7 runs; one run hung inside Act 3's load, once in
about 8), and Act 4's town now fails by about 50 KiB: Tyrael's two sprite files (789 + 825 KiB)
need 1,614 KiB in one piece and the best free block is 1,566.**

- **The clear-out** (`overrides/act_change_flush.cpp`, a wrap on `CLIENT_AllocAct`; small-RAM
  only). When an act is already loaded: free it, then what the game's own shutdown does with
  tiles (`SPRITECACHE_Init(1)`: the tile cache, then every act's tile libraries; the cache
  set up again as first asked, `sprite_cache_cap.cpp` keeps those arguments), then the sprite
  cache the way `SPRITECACHE_ReleaseMemory` does (cancel unfinished loads, evict least
  recently used until empty or an entry is busy). Nothing draws meanwhile. Logged:
  `act change: ... heap in use 22,500 -> 21,000 KiB; 90-140 sprites evicted -> 18,800 KiB`:
  3.5-3.8 MB back per change. Evicting sprites from the game's own cleanup path, not from
  inside an allocation, did not freeze it (NEXT.md's warning is about the latter).
- **Heap placement** (`backend/ps2/memory.cpp`): `malloc` of 256 KiB or more takes the highest
  free block that fits and is carved from its top end; a smaller request that would split a free
  block of 64 KiB or more splits the lowest such block. Small blocks fill from the bottom and
  no longer pin big gaps. The first-failure log prints a map of the heap (free runs of 64 KiB
  and up, with what is used between them).
- **A held block** (`hs_heap_hold_big`): right after the clear-out, when free memory is least
  broken up, the heap sets the largest free block aside (up to 2 MB, 15 s), gives it back for
  any request of 512 KiB or more or for any request that would otherwise fail. Measured: 1,666,
  1,645, 1,666 KiB held at the Act 1->2 and 2->3 changes, 1,566 at 3->4. Without the hold, the
  Act 4 failure had a 637-776 KiB largest block; with it the first Tyrael file (789 KiB) lands
  in the held block and the second (825 KiB) finds 776 KiB.
- **Why Act 4, the smallest act:** its town's NPC Tyrael is two raw DC6 files read whole
  (`TYRAlitNUhth.dc6` 789 KiB, `TYLAlitNUhth.dc6` 825 KiB, `SpriteCache.cpp:0x379`), kept as the
  sprite, 1.6 MB for one man, and no earlier town asks for a block over 500 KiB.
  A null async handle halts the game (`SPRITECACHE_LoadCelFileAndCache`, line 0x37d), so a
  file that doesn't fit can't be skipped.
- **Tried and dropped:** a 2.5 MB sprite arena (previous entry); reading the loading palette
  (`pal.pl2`, 432 KiB, kept whole while its slices are copied out) in pieces: Storm halts on a
  seek in the compressed archive file; sending `memalign` (Fog's pool blocks, the sound arena,
  38 regions, about 4 MB) through the same placement made it worse: holds of 1.1-1.5 MB and a
  400 KiB largest block at Act 4.
- **Next:** about 50 KiB more contiguous space at Act 4, or a smaller Tyrael. Not the sound
  arena: it showed 235 of 512 KiB used at one report but its peak is 494, so shrinking it only
  sends samples back to the heap. What would help is whatever long-lived block sits directly
  above the largest free block (the heap map shows only sizes, not owners): freeing or
  shrinking that one grows the hole. Or Tyrael's frames.

## 2026-11-27: where a slow fight's time goes (profile), and Act 4 after the hold

**In short: in the Black Marsh hunt's slow stretch (a sorceress teleporting across the map), the
game spends almost none of its time drawing: it is stopped waiting for sprites and sounds being
prepared, about half of all time with nothing running in the game's code at all. A bigger sprite
cache would not fix that. File reads, sprite copies from the IOP and decoding together are
about a tenth of it; the rest I could not attribute on the emulator.**

- **Profile** (`build-ps2-osprof`, ~998 Hz samples; the same save, `drive.py wp` + `hunt 14`).
  Normal window (frame 1,250, 40 ms a frame): drawing 67% of all time (ground tiles alone 52%),
  waiting/sync 9%, sound 7%, memcpy/memset 6%, sprite decode 4%, 4% outside the game's code.
  Slow windows (frames 2,000 and 2,250, 360-400 ms a frame, ~190 s): **48% of samples outside
  the game's code** (every thread blocked or sleeping); of the rest, sprite decode and RLE
  re-encode ~18% of all time, sound (Storm ADPCM decode, Huffman, our SPU2 `encode_block`)
  ~13%, archive (PKWARE `explode`, `SFILE_Hash`) ~9%, sync ~7%, memcpy ~2%; drawing too small
  to list. Only the top addresses per window are logged, so the shares are approximate.
- **The slow stretch is one burst, not steady-state**: frames 1,750-2,750 of 3,500 (the hunt:
  new monsters and sounds arrive as the sorceress teleports) took ~75% of the whole run's time;
  at 2,750 it is back to 41 ms. Run-to-run variance is large (frame 2,250 averaged 695, 184 and
  63 ms in three runs of the same route).
- **Main thread blocked** (new counters in the frame report, `win32/blockstats.cpp`): in the
  worst window 83 s of 174 s in `WaitFor*` (about 150 waits a frame), its own file reads zero
  (the loaders are worker threads), sleeps/yields small. Reads by all threads in a slow window:
  1.3 s for 8,123 reads, 35 MB; IOP sprite copies 0.5-1.4 s per 250 frames; decodes 3.3 s per
  250 frames. Those do not add up to the wait. Not found: what the workers are blocked on.
  (Totals over all threads count every idle worker, so they aren't comparable to wall time.)
- **So**: "fights drop to 4-8 FPS because sprites are decoded over and over" (NEXT.md) is at
  best a third of the story. Open, in order: what the idle time is (on the console, file reads
  from USB or over ps2link will change the picture completely), sound loading and encoding
  in fights (a converted-sound cache would take the decode and encode out of play), and warming
  the caches during loading screens, where time is free.
- **Act 4, after the act-change hold** (`bcb42a48`, `3d9a217e`): the held block is ~2 MB at every
  act change once the automap image is lazy; requests that fit nowhere else are served from it;
  it is given back for a request of 700 KiB or more. Tyrael's two files now load (the tally shows
  1,777 KiB in three blocks at `SpriteCache.cpp:889`) and the town fails later, on a 433 KiB
  request with 22.7 of 24.9 MB in use and the rest in pieces of 144 KiB or less. The town is
  simply near the retail heap's limit.
- **A stall seen twice** (a hold of 1.6-2 MB held, nothing in the log, no crash screen: once in
  Act 3's load, once at frame 2,125 in Act 2's town with the waypoint list open) did not repeat on
  the profiler build, whose watchdog would have reported where the game was spinning. Cause not
  found; rare (2 in about 20 runs).

## 2026-11-27 (later): Act 4's town is half a megabyte short; what was tried

**In short: Act 4's town (waypoint from Act 3) needs roughly 0.5 MB more than the retail heap has,
whichever way the heap is arranged; each fix moves the failure to another request.** Acts 1-3
are reliable. What the town loads: Tyrael's two sprite files (789 and 825 KiB, kept raw as the
sprite) plus 163 KiB, decoded sprites ~1.7 MB, the act's palette twice as a 433 KiB temporary
(loading screen, then the act), the rest of the act. At the failure 22.7 of 24.9 MB is in use.

- **Tried: a block of its own for the palette temporaries** (448 KiB, reserved at the first
  load): the palette stopped failing, and Tyrael's second file failed instead (3.85 MB free,
  largest piece 619 KiB). The reservation costs what it saves. Removed.
- **Kept: free idle panel art at every act change** (`hs_panel_art_flush`): the waypoint list's
  138 KiB was resident through the load.
- **Not tried, with their price**: Tyrael's frames halved (certain for him, changes how he
  animates); the sound sample cache 448 -> 320 KiB and the lock scratch 256 -> 128 KiB (about
  250 KiB, more sound re-decoding in fights); the tile cache 2 -> 1.5 MB (the NEXT.md walk to 15
  FPS); lowering Fog's pool slack (~400 KiB committed unused in the global pool). All trade speed
  or looks for memory: the owner's call.
- **Linux sanitizer build**: all 553 objects compile (build-linux-asan0, `-g0`, stripping link,
  ~3 min with ccache) but `ld` is killed (signal 9): Docker has 7.8 GB, 20 of the owner's
  containers hold 5.6 GB and swap is full. Needs about 4 GB free: raise Docker Desktop's
  memory or stop containers (not done without asking). The alignment sweep of the last
  days' changes (act-change flush, the sprite guard, `files.cpp`) waits on it.

## 2026-11-27 (night): Act 4's town loads; it runs out a moment later

**In short: town-to-town by waypoint now loads Act 4's town (Acts 1-3 every time); the heap runs
out in the town itself soon after (a 138 KiB request, 1.5 MB free, the largest piece 135 KiB).
What got it this far: no 433 KiB palette temporary, a fresh 2-3 MB hold at every act change, and
16 KiB pool regions. The town is at the retail heap's limit; what is left costs speed or looks.**

- **The act palette is read in file order into its tables** (`overrides/palette_load_pieces.cpp`,
  an override of `D2WINPAL_LoadPaletteFiles`): the 432 KiB `.pl2` was loaded whole into a
  temporary twice at every act change (the loading screen's, then the act's). The first try,
  with seeks, halted at boot (Storm can't seek in a compressed file); the second, in order,
  halted on a short read: the generated copy of the last slice runs 3,328 bytes from 3 bytes
  into an entry, a few bytes past the end of the file, into the 800 bytes of slack the
  game's loader adds. The last read is cut to the file's size and the rest of that table left
  zero (the slack was uninitialised). Boot to town: same colours, no warnings. The slices'
  offsets are checked to lie back to back (a log line if not).
- **Pool regions of 16 KiB** (`fog_exact_alloc.cpp`, `shrink_pools`): Fog's small-object pools
  (16-256 byte blocks) took 64 KiB regions, the last of each class mostly empty. Set before a
  class has a region: global and client pools committed 1,344 -> about 1,170 KiB for the same
  live slots (about 200 KiB), in-use at the failure about 300 KiB lower.
- **A fresh hold at every act change**: the first hold lived through Acts 2 and 3, eaten by
  ordinary requests, and was ~1.2 MB by Act 4. Each act change now gives the old one back
  and takes the biggest free block, up to 3 MB (2.0-2.4 MB in practice). Requests that fit
  nowhere else are served from it; it is given back for a request of 700 KiB or more.
- **The heap checks its own bookkeeping at every act change** (`heap_check`): every block's
  size and flags, no touching free blocks, the free lists against the walk: ok at all
  three changes of every run since.
- **Tried, and dropped**: placing every block of 4 KiB and up from the top (the largest
  piece at the Act 4 failure 88 -> 139 KiB, not enough, and more list scanning per allocation);
  the heap map at that failure shows why: one gap of 64 KiB or more, the other 2.4 MB of free
  memory in holes under 64 KiB among 3,541 blocks, a live set with many blocks of about
  100 KiB. Fragmentation of that kind needs the lifetimes separated (permanent against
  transient), not another placement rule.
- **Left, with their price** (owner's call): Tyrael's layers (789 and 825 KiB, already one
  direction each; halving frames changes his animation); the sound sample cache 448 -> 320 KiB
  and the lock scratch 256 -> 128 KiB (~250 KiB, more sound re-decoding in fights); the tile
  cache 2 -> 1.5 MB (15 FPS in busy towns, NEXT.md); no waypoint travel through Act 4's
  town on the retail heap.

### 2026-11-27 (night): the stall hunt on the profiler build

**In short:** six more town-to-town runs on `build-ps2-osprof` did not reproduce the rare stall.
The watchdog's "no frame for 4 s" lines in five runs (about 104 each) all come after
"HellStation stopped: Fog halt", the game being stopped, not a spin. The profiler build's
heap is 24,687 KiB (176 KiB less than the plain build's), so it runs out in Act 2 or 3 (five
of six runs, largest free block 116-147 KiB) where the plain build gets through. Run 4 ended
inside Act 3's load with no report and no failure, most likely the route's time limit under
the profiler. Two sightings of the stall in about 26 runs remain unexplained; the next
time it appears on the plain build, its log has no halt and no crash screen, which tells it
apart from these.

## 2026-11-27: sounds replay from SPU2 memory; town to town reaches Act 5

**In short:** a sound's converted copy is kept in the SPU2's own memory after its first play,
so the game's main-RAM copy of the file goes and a replay reads no file. The client's sound
budget drops from 448 to 256 KiB and its arena from 512 to 288 KiB (224 KiB back to the heap,
in one piece, at boot). Waypointing town to town on the retail heap now gets through Acts 1-5,
three runs of three (every earlier run ran out in Act 4's town). Fight frame times unchanged.

- **Measured first**: in a Black Marsh fight the voices' rings use at most 818 KiB of the
  SPU2's 1,920 KiB; the client's sound cache held up to 438 KiB, 388 KiB of it sounds
  that were playing. But a sound that doesn't loop and is shorter than its channel's buffer
  (every cached sound: longer ones stream) is written into the buffer whole at its start
  (`SOUNDSMP_LoadWavDataIntoBuffer`), and its PCM is never read again.
- **The store** (`backend/ps2/audio.cpp`): the top 640 KiB of SPU2 memory (the rings keep
  1,280). After such a load, the ring's blocks are copied there (through the IOP: read back,
  written again); a later play copies them into a ring with the loop flags of their new
  positions, then 0.74 s of silent blocks (the game stops a sound within 50 ms of its end
  and clears behind the play position itself). Filled in order, the oldest overwritten.
  Checked: the first 20 replays read back from the ring identical to the kept blocks, and
  not silent.
- **The game side** (`overrides/sound_spu_cache.cpp`, wraps on `SOUNDSMP_LoadWavDataIntoBuffer`
  and `SOUNDHDR_LoadSoundFile`): after the first play the row's file is freed and swapped for
  a 16-byte token that counts nothing against the budget; a token play fills the channel from
  the store and sets the channel's fields as the original write would; a sound evicted and
  asked for again loads as a token without reading its file. If the store has overwritten it,
  the file is read once into a temporary block and kept again. Looping and streamed sounds
  and the menu's own sounds are untouched.
- **Numbers**: fight, 14 rounds: 1,036 plays filled from SPU2, 0-14 read again; sound arena
  peak 266 of 288 KiB (was 494 of 512). A fill cost 15.5 ms with the whole buffer padded
  with silence, 6.5 ms with 0.74 s of it. An early version padded in 64 small appends and
  the main thread's waits went from 1-4 s to 20-112 s per 250 frames; with blocks written
  straight, a fight's frame times match the run before the change (33-44 ms after the first
  minute). One later fight had a 400 ms stretch: 8,700 decodes in a Poison Nova pack, the
  known decode thrash; the fills were about 1.3 s of each 30 s there.
- **Route**: `drive.py hop 5`, three runs: Acts 2, 3, 4 and 5 arrived, no heap failure.
- **Not checked**: by ear. The Linux build compiles but its link was killed for memory again
  (Docker has about 7.6 GB, most of it used by other containers); the replay is off there
  (no store), so Linux behaviour is unchanged.

## 2026-11-27 (evening): town ambience looped every 20 s; Storm's I/O thread above the game

In short: the owner listened for the first time. The menu was right; in town, 15-20 s after
loading, the sound looped and echoed, came right, then did it again. Four ambience streams were
playing past what had been written to them. Storm's I/O thread unpacks them (they're compressed
in the archive), and on the EE it ran below the game's main thread. Storm asks for it to run
above normal, as it does on Windows, and the shim now honours that: no stream ran dry in three
runs of 2-2.5 minutes. Town costs about 3 ms a frame for it (40 -> 43 ms).

- **What was heard**: a voice whose ring isn't refilled in time sounds the old blocks still in
  it, and the SPU2 loops the ring, so the old blocks repeat until the writes catch up. A new check
  logs this once per stream (`audio: voice N ... plays past what was written`). Four
  streams in the Rogue Encampment (three stereo, one mono: long effects that
  `sound_stream_long.cpp` streams to save memory) each started about 45,000 frames ahead,
  fell to 0 in 15-20 s and recovered; the music, stored uncompressed, never fell behind.
  This was there from the start; the SPU2 replay change (the entry before) has nothing to do
  with it.
- **Measured, step by step**: Storm's read budget (`SFileSetAsyncBudget`, 256 KiB/s from
  Fog) doesn't apply to stream reads, which are due at once; raising it changed nothing.
  The I/O thread never waited in town; of each 5 s it spent about 0.25 s reading, 1.2 s
  writing to the buffers and 3.3 s (wall clock) in `SCompDecompress` (Huffman + ADPCM +
  implode, methods 0xc9).
- **Why**: the main thread runs at EE priority 1; every thread the port starts runs at 60. With
  no time slicing a thread at 60 runs only while the main thread waits, about a quarter of
  the time in town, which was just about what four compressed streams need: some runs kept up,
  most didn't. `SetThreadPriority` was a no-op.
- **Fix** (`win32/sync.cpp`, `backend/posix/threads.cpp`, `backend/ps2/main.cpp`):
  `SetThreadPriority` above normal raises the thread above the main thread
  (`hs_thread_raise`: main's priority minus the level, at most 0). Only Storm asks for it.
  The audio lock (`backend/ps2/audio.cpp`) now runs its holder at that level too: its holder
  waits on the IOP inside it, and at 60 it then waited for the main thread to yield while
  the I/O thread waited on the lock. Storm's `SComp.cpp` is built at -O2 with inlining, like
  the DCC decoder (not measured on its own).
- **After**: the I/O thread waits about 80% of the time; decompression about 0.5 s and buffer
  writes 0.4 s of each 5 s. Town frames average 42.5-44 ms (were 40) and 36-41 of each 250
  frames go over 50 ms (were 2-20), worst 108-137 ms. Three runs of 2-2.5 minutes in town,
  PCSX2 restarted between them: no stream ran dry. The owner listened: it sounds right.
- **Tried and dropped**: a higher read budget; raising only by one step from the creating
  thread's priority (the creator was at 60, so it went to 59, still below the main thread).
- **Not checked**: fights and other acts by ear; other threads the game would expect to
  time-slice with the main thread (the sound thread, the decode workers) still run only while
  it waits.

## 2026-11-27 (night): the fight's waits: wake-ups, and sprite loads that skip the archive

In short: in a slow fight the main thread mostly waits on Storm's I/O thread for synchronous
archive reads of spell and state overlays (Holy Freeze, poison, Might, Poison Nova) that the
2 MB sprite cache keeps dropping. Two fixes that make each of those cheaper: thread waits now
wake at once instead of polling every 2 ms, and a sprite load the IOP's decode cache can answer
no longer reads the archive at all. Whole-fight frame times can't show them: the hunt varies too
much run to run (the worst window was 204 ms a frame in the baseline, 294 and 843 ms in later
runs, each with different packs). A repeatable fight benchmark is next.

- **Where the main thread waits** (new: the frame report names the top `WaitFor*` call sites):
  in the slow window 24 of 27 s at `SFileReadFileEx2` (`SFile.cpp:4850`: a synchronous read
  queued to Storm's I/O thread), 2.5 s in `ASYNCDATA_Free` (freeing a load still in flight).
  By file, over 15 s: `HolyFreeze.dcc` read 69 times (3 MB), `rabies.dcc` 70, `painwormcurse.dcc`
  74, `blade_shield.dcc` 70, `AuraMightFront/Back.dcc` 69 each: overlays drawn on many units every
  frame, evicted and loaded again. The game reads only the direction it needs (checked, not a
  whole-file read).
- **Waits polled** (`backend/posix/threads.cpp`): on the EE a wait slept 2 ms at a time and
  `hs_cond_broadcast` did nothing, so a woken thread noticed at its next poll. Baseline slow
  window: 9,956 waits, 23.3 s (2.3 ms each). Now a waiter sleeps (`SleepThread`) until a
  broadcast wakes it (`WakeupThread`); timeouts come from one timekeeper thread at priority 0
  that wakes each millisecond. A first version set a kernel alarm per wait, about 80 a second:
  the 64 alarms ran out within a minute and every thread slept for good (one 210 s freeze, one
  for the rest of the run; the profiler's watchdog now dumps every thread's state). The
  timekeeper version ran four whole fights and a town run without a freeze. Normal fight
  windows: 19,000 waits cost 0.3-0.6 s.
- **Sprite loads skip the archive on a cache hit** (`overrides/dcc_timing.cpp`, wraps on Fog's
  `STRUCT_AllocAsyncData_Line0x128` and `ERRORMANAGER_FReadFile`): the IOP decode cache's key
  hashed the read bytes, so a hit still paid the whole read and decompression (a sync read queued
  to the I/O thread, 2-5 ms). It is now keyed by file name, first frame, frame count and size,
  known before the read: the load's wrap fetches first, the read is skipped, the decode takes
  the fetched frames. Switched on after the first 64 hits matched fresh decodes. One fight:
  25,600 loads answered without a read, none read after all.
- **Still slow**: loads the cache doesn't answer (a Poison Nova pack: `poisonNova.dcc` read 131
  times in 15 s), the IOP copy of a hit (2.2 ms for 25 KiB), decodes (11-12 ms each). Town is
  unchanged (43 ms a frame, no sound stream ran dry).

## 2026-11-28: a fight benchmark that repeats

In short: `tools/port/fight-bench.sh` replays a recorded Black Marsh hunt in a seeded game; two
runs of one build took 155.5 and 166.3 s for the fight (7% apart), where unseeded hunts varied
two- to fourfold. Changes to fight speed are measured with it from now on.

- **Seed**: the game's own `-seed` option (`GAME_SetForcedGameSeed`). On a host boot the PS2
  build reads extra arguments from `hs_args.txt` beside the ELF (`backend/ps2/main.cpp`).
  Seeded, `drive.py`'s hunt still diverged after it started reacting to monsters (two runs:
  173 and 230 s): it answers what it sees, in wall-clock time.
- **Recorded inputs**: every live input step is logged as `input record: <frame> <step>`
  (`input/script.cpp`); `tools/port/scripts/fight-bench.txt` is one seeded `wp` + `hunt 14`
  session's steps, after the save-loading script, replayed by frame. Its `where` steps log the
  player's position: two replays matched exactly for the first nine and stayed within a few
  units after.
- **Tried and dropped**: a frame-locked clock for the main thread (40 ms a frame, sleeps
  moving it on) to make runs identical. The front end and the game loop wait on time in ways
  it didn't satisfy (the game stopped presenting), and the first two tries read a frame counter
  that never moved (a weak `extern "C"` reference to a C++ function).

## 2026-11-28: a 2.5 MB sprite cache: 19% off the fight, and Act 4 runs out

In short: with the sprite cache at 2.5 MB instead of 2, the fight benchmark took 128.2 and 131.2 s
(155.5 and 166.3 s at 2 MB): about 19% faster, no memory failure in the fight. But the
town-to-town route then ran out at the Act 3 -> 4 change in one run of two. Kept at 2 MB.

- **Fixed 2.5 MB**: route run 1 reached Act 5; run 2 halted entering Act 4 (a 512 KiB request,
  23.6 MB in use, 1.2 MB free, largest free 101 KiB).
- **2.5 MB except in Act 4** (the limit, `pMaxMemory` at +0x04 of the cache's control block,
  set at each act change after the cache is emptied): halted entering Act 4 on the first run
  (22.0 MB in use, 2.8 MB free, largest free 168 KiB). The bigger cache in Acts 1-3 leaves the
  heap in pieces that the act change's eviction doesn't put back together.
- **So**: the speed is there if sprites stop breaking up the heap. A sprite arena of its own
  (as the sound samples have, `fog_exact_alloc.cpp`) would keep their churn out of the general
  heap; it needs Act 4's big sprite files (Tyrael, 789 + 825 KiB) to fit too. Not tried yet.
- **Arena and cache both 2.5 MB** (`HS_SPRITE_ARENA_KIB=2560`, sprites' allocations kept out of
  the general heap): the route halted entering Act 4 on the first run too. Act 4's town leaves
  no room to grow the sprite cache however it is placed; the cheaper lever is making a cache
  miss cost less (the IOP copy of a hit, 2.2 ms; loads it doesn't answer).

## 2026-11-28 (later): the sprite cache at 2.5 MB in an arena of its own: fights 19% faster

In short: the sprite cache's budget and a sprite arena are both 2.5 MB, and the sprites kept as
their raw file (`SpriteCache.cpp:0x379`, Act 4's Tyrael) and the reads for decoding (`0x369`) go
into the arena too. Fight benchmark: 134.4 and 127.9 s (155.5 and 166.3 s at 2 MB in the shared
heap). Town to town: Acts 1-5 in 4 runs of 5.

- **Why the raw files matter**: with the arena but Tyrael's two files (789 + 825 KiB) still in
  the shared heap, Act 4 failed on the 825 KiB one with the largest free block at 807 KiB. In
  the arena, emptied by the act change's eviction, they fit.
- **Open**: the fifth route run stalled at the first town load (frame ~800, before any act
  change): no heap failure, no halt, nothing in the log. The same kind of stall was seen twice
  in about 20 runs before (2026-11-27), before any of today's changes; one in five can't say
  whether this change makes it likelier. The profiler build's watchdog now dumps every thread's
  state when it happens; its heap is too small for the route, so it needs catching in a town.

## 2026-11-28: an IOP cache hit is one DMA into the game's buffer, 10x cheaper

In short: a sprite the IOP cache holds now comes back as one SIF DMA from the IOP's pool straight
into the buffer the game decodes into (`backend/ps2/l2.cpp`, `iop/l2.c`, `HSL_GET_DIRECT`), not
32 KiB at a time through both sides' RPC buffers with a copy at each end. Paired in one run
(alternate fetches each way): **231 us a hit (20 KiB average) against 2,230 us (28 KiB)**, about
7x per KiB. Fight benchmark: 128.7, 132.6, 127.8 s (134.4, 127.9 before): inside its 7% spread,
so hits weren't what a fight waits on any more; this frees the time, it doesn't show in the total.

- The buffer is allocated from the entry's stored size before asking (the size hints the store
  keeps); a miss after all frees it and drops the hint. The DMA covers the buffer's 64-byte
  aligned middle (written back and invalidated in the EE's cache around it); the ragged head and
  tail, under 64 bytes each, come back in the RPC's reply. A buffer too small for an aligned
  middle takes the old chunked path.
- The first 64 hits are still checked against fresh decodes: 64 of 64 identical, both runs.
- Emulator timings only rank: PCSX2 makes SIF DMA close to free and charges the IOP's memcpy, so
  on a console the gain will be smaller (the DMA's own time stays). Still strictly less work.

## 2026-11-28: the rare freeze was a null read every 30 s; 16 of 16 routes clean

In short: about one town-to-town route run in four froze or aborted (the "stall at the first town
load" of the last two days). Fog's high-resolution timer refresh (`LogManager.cpp`, every 30 s)
calls `GetThreadPriority`/`SetThreadPriority` on `GetCurrentThread()`, Win32's pseudo-handle
`-2`; our handle lookup read the object's magic through it, a load from address `0x2`. PCSX2
logs those as "TLB Miss" and usually carries on, but sometimes the EE kernel then wrote through
a near-null pointer itself and looped forever in a TLB-miss handler with interrupts off: the
whole machine stopped, no thread logged. Handle lookups now refuse small, misaligned and
pseudo-handle values before reading anything (`win32/handles.h`, `hs_handle_plausible`). After:
16 of 16 route runs reached Act 5's town (8 on the profiler build, 8 on the normal one; before,
failures came 1 in 3-5 runs), and the normal build's `pcsx2.log` has no TLB miss at all.

- **How it was found.** The profiler's watchdog never fired, so the thread dump was useless;
  the RAM log ring (read over PINE) stopped where the host log did. A buffer of the profiler's
  last 256 sampled PCs (`hs_prof_recent`, read over PINE) didn't move between two reads 2 s
  apart: interrupts were off. PCSX2's own log was 920 MB of `TLB Miss, pc=0x8000464c
  addr=0x5328`, preceded by one kernel store to `0x2` (pc `0x800045b4`) and, minutes before,
  our loads from `0x2` in `hs_handle_get`. The kernel code read over PINE is
  `ReferThreadStatus` (a 76-byte thread table at `0x8001a648`) writing its result through the
  caller's pointer. Every caller in the ELF passes a good pointer; `ReferThreadStatus` is now
  wrapped (`-Wl,--wrap`, `backend/ps2/crash.cpp`) to log and refuse a bad one. It never fired
  in the 16 runs. That the kernel's bad store follows our null reads is inferred from the
  timeline; the fix removing both the reads and the freezes is the evidence.
- **On a console** the null read itself would have been an address error, every 30 s:
  `hs_handle_plausible` matters there regardless.
- **The other failure, an abort in the Act 2 -> 3 change**: `operator new` of 32 MB from the
  path resolver (`files.cpp`), the path string's length being a main-stack address. Seen twice,
  both in runs that also had the null reads; not seen since. Guards stay: the first heap
  failure logs its exact size and a backtrace, and a path over 1 KiB (4 KiB as a string) is
  logged with a backtrace before anything is allocated for it.
- **The main thread's stack** is now painted and reported (`main thread stack: deepest use`):
  39 KiB of 128 through the route, so it isn't near the heap below it.

## 2026-11-29: README screenshots

In short: two captures of the current build for the README, cropped to the game's picture:
`docs/devlog/2026-11-29-main-menu.png` (the LoD main menu with the pad's `✕ Select` prompt) and
`docs/devlog/2026-11-29-rogue-encampment.png` (the owner's level 96 Sorceress in the Rogue
Encampment, retail heap). PCSX2 window captures, scaled to 1280 wide.

## 2026-12-01: before the console: the BIOS's FILEIO patched, the disc cache sized to the IOP, a no-data screen

**In short: three things a console would have met and PCSX2 hid. The BIOS's file module has two
documented faults (a delete makes a folder; `getstat`/`dread` race with other transfers) and
ps2sdk's patch for them is now applied at boot, with a delete checked in the log. The IOP disc
cache no longer takes a fixed 1 MiB: it leaves 320 KiB for the modules that load after it, so a
loader with its own IOP modules (OPL) shrinks the cache instead of starving the pad. And an ELF
started with no data in reach says so on the screen. The Linux builds link again.**

- **FILEIO.** The 2026-11-25 entry left "unlink makes a folder" unsettled between the RPC
  number and the module. It is the module: ps2sdk's `fileio.h` marks `fioRemove` "broken; falls
  through to the next case (mkdir)", and `fioGetstat`/`fioDread` "unstable; does not suspend
  interrupts prior to performing DMA transfers on the IOP side"; `sbv_patches.h` has
  `sbv_patch_fileio()` for both. The second fault never shows in PCSX2 and is the kind that
  would on a console: our sound and cache RPCs run on other threads while the game stats
  files. `main()` applies the patch before the first file call and logs
  `FILEIO check: patch applied, delete ok (remove returned -1)` on a `host:` boot (it creates
  and deletes `hsroot/hs-delete-check` and looks). PCSX2's `host:` answers -1 for a delete that
  worked, so `hs_file_delete` on the EE now judges by the file being gone, and removes a
  folder an unpatched FILEIO would leave. Card deletes stay on `mcDelete`. A disc boot logs
  `FILEIO check: patch applied` and reaches town as before.
- **The disc cache and the IOP's memory.** On a disc boot the IOP's largest free block is
  1,405 KiB when the cache is first used (now logged: `disc: 1024 KiB read cache on the IOP
  (its largest free block was 1405 KiB)`); after it, sound came up with 387 KiB free and
  PADMAN loaded after that. OPL keeps its disc emulation and USB or network modules on the IOP,
  so less is free there; a fixed 1 MiB would either fail (no cache) or leave nothing for
  PADMAN. The cache is now `(largest free - 320 KiB) / 64 KiB` windows, 16 at most, off below
  2. A first try with a 704 KiB reserve cut PCSX2's cache to 640 KiB, which is how the 1,405
  was measured. How much OPL leaves is unknown until the console: read that log line.
  A slip of mine on the way, caught by a last disc boot: the reply's two new fields were
  written before `sceCdSearchFile` had read the file name from the same bytes, so no file was
  found and every read went round the cache: town from the disc took 34.3 s (11.0 s on the
  commit before, 11.4 s fixed). The EE now logs a file the cache can't find.
- **No data.** `d2data.mpq` is looked for before the game starts; without it the crash screen
  reads `HellStation stopped: no d2data.mpq at host:data: boot by ps2link or disc image` (seen
  in PCSX2 with the data link pointed nowhere). Before, the game halted somewhere in Storm.
- **The Linux builds.** `build-linux-nodbg` hadn't linked since 2026-11-27 (a 0-byte `d2`), and
  not for memory: `check-imports.sh` rejected the three weak `hs_` hooks only the PS2 backend
  defines (`hs_audio_store_take/put`, `hs_heap_hold_big`). Weak undefined `hs_` names are now
  allowed. The UBSan build (`-g1`) links too, with the owner's containers up.
- **The all-acts sweep** then faulted on Linux at the Act 1 -> 2 change, in the exact-size
  allocator's own test for "is this block mine" (`ours()` reads the 16 bytes before a pointer;
  `FreeAct` freed a pooled block at the start of a mapping, 0x44b00000, and the page before
  can't be read). Always readable on the EE, so not a PS2 fault. Off the EE a header that would
  start in the page before is now tried through the kernel first (`hs_mem_readable`: a write
  into a pipe; `mincore` says yes for a reserved page). With that the sweep went through all five acts once (9 arrivals,
  7 fights, 0 alignment reports), then crashed in two of the next three runs; those crashes
  are the next entry. The sweep now starts every run from the same save (`Save.start` beside
  `Save`): a run that ends in another act used to leave the next one starting there.
- **Controller (small, while checking the baseline; the scheme is still paused for a real
  pad).** The character panel's four `+` buttons are focus targets when there are points to
  spend (`gaStatScreenButtons`, globalized; the rects `INPUT_StatScreenMouseDown` tests): on a
  level 1 test character with 20 points, ✕ took Strength 30 -> 31 and Dexterity 20 -> 22, 17
  left (PCSX2). With points to spend the focus starts there, and `SELECT` sits beside the
  game's own level-up button in the world (Select opens the skill tree instead when only skill
  points are waiting). The D-pad now hops from thing to thing and takes an empty cell only
  when nothing else lies that way; the left stick goes cell by cell (controller.md's design; an
  empty bag used to put nine cells between the bag and the character panel). An item's prompts
  are drawn as one more line of the game's own tooltip, on the side away from the item (a wrap
  on D2WinFont.cpp's calls to `D2GFX_DrawSolidRectEx` notes the tooltip's box), instead of
  over the grid. `L1 Mercenary` moved off the hero's name, and ○ sits beside the character
  panel's close button. The test character is a local fixture (a level 1 save given points by
  `tools/port/d2s-points.py`, in its own run folder `build-ps2-pad`; not in the repo). Screenshots (PCSX2, the test character):
  `docs/devlog/2026-12-02-pad-level-up-hint.png` (`SELECT` beside New Stats),
  `docs/devlog/2026-12-02-pad-stat-points.png` (`✕ Add` on Strength, 19 points left),
  `docs/devlog/2026-12-02-pad-tooltip-prompts.png` (`✕ Pick up  △ Use` on a scroll's tooltip).
- A native `ps2client` is built (github.com/ps2dev/ps2client, `make`, on PATH). Its `-t` is
  an idle timeout (no console output or `host:` request for that long), not the run's
  length, so `run-ps2link.sh` now stops it after `--seconds` itself and gives `-t 120` to
  catch a hung console. The script is still untested for want of a console.

## 2026-12-02: what the all-acts sweep's crashes were: sprites decoded on the I/O thread, tile libraries freed under the server

**In short: two faults of ours, both found by the Linux sweep and both live on the PS2. Sprite
loads the game asks for "in the background" finished on Storm's I/O thread, whose last step
evicts sprites from the cache while the drawing thread can be in the middle of a cache call
(counted on the PS2: 3 of 45 in one town load); they now run on the asking thread. And the
act-change flush freed every tile library while the game server, in the same process, kept
pointers into them; it now empties only the tile cache. The price of the second: town to
town reaches Act 3 on the retail heap, not Act 5. The fight benchmark is unchanged by the first: 141.7 and 130.0 s with it, 137.3 and
145.4 s without.**

- **Seen**: Linux, `free(): invalid pointer` under `SPRITECACHE_EvictEntry` in two fights;
  Linux, a fault in `FINDTILE_Lookup` under the server's `GAME_OnClientRoomChange` on arriving
  in Act 3; PS2, a Fog halt at SpriteCache.cpp line 0x993 (`SPRITECACHE_Query`: the cache's free
  list empty while its count says there is room) in a Cold Plains fight. None is an alignment
  report; all are heap or list corruption.
- **Sprite decodes off the drawing thread.** DCC loads go through
  `STRUCT_AllocAsyncData_Line0x128(..., bAsync = 1, ...)` (SpriteCache.cpp:0x3da) with
  `SPRITECACHE_DecodeFrameByIndex` as the completion, which Storm calls on its I/O thread:
  decode, then `SPRITECACHE_FreeMemory` -> `SPRITECACHE_EvictEntry`, whose list handling takes
  no lock (only the byte counter does). Since 2026-11-27 that thread runs above the game's on
  the EE, and on Linux threads pre-empt freely. A counter in the decode wrap
  (`overrides/dcc_timing.cpp`, with `sprite_frame_check.cpp` marking when the drawing thread
  is inside `SPRITECACHE_GetOrLoadSprite`) logged, on the PS2, `45 such decodes, 3 of them
  while it was`. This is very likely what the 2026-11-25 "frame block freed during its load"
  crashes were too. Fix: in the `STRUCT_AllocAsyncData_Line0x128` wrap a background request
  with that completion is made a same-thread one (`bAsync = 0`), the path the game's CEL loads
  already take (0x369). After it: no decode off the drawing thread in an all-acts PS2 run
  (512+ loads moved). The counter stays in the log (`sprite decode on thread`).
  The fight benchmark (`tools/port/fight-bench.sh`, two runs each way; a file `sprite-async`
  beside the ELF keeps the old behaviour for such comparisons): 141.7 and 130.0 s on the asking
  thread, 137.3 and 145.4 s in the background, where 16 of 120 and 16 of 153 background
  decodes landed while the drawing thread was inside the cache.
- **Tile libraries freed under the server.** `overrides/act_change_flush.cpp` called
  `SPRITECACHE_Init(1)` at the client's act change: the tile cache, then `TileProjects::Free()`,
  every library. But the server builds the new act's levels before the client hears of it, and
  keeps every act it has made until the game ends (`D2Game` Level.cpp:363 allocates, only
  Server.cpp:762 frees); its rooms hold the libraries' hash pointers (`pRoomEx->apTiles`,
  read by `DRLG_FindHTile` -> `TILEPROJECT_LookupTilesInAllProjects`) and tile entries. On
  Linux that faulted; on the PS2 the lookups read freed memory, which usually still held the
  same bytes because the client loads the same libraries again straight after (16 of 16 route
  runs "worked"). Going back to an act visited earlier would read memory long since reused.
  Fix: the flush frees the cached tiles (`LRUCACHE_FreeAll`, which tells each library entry)
  and the cache's node table, sets the cache up again, and leaves the libraries. Emptying
  without setting up again halted at the next tile drawn (LRUCache.cpp 0x9f on the PS2, a null
  write on Linux); why isn't known, the re-init is what ran before. The node table used to
  leak, 80 KiB an act change.
- **What keeping the libraries costs** (PS2, retail heap, town to town): heap in use after
  each act change 21.0, 22.2, 22.7 MB, libraries 1,145 KiB by Act 4, where it runs out
  (a 44 KiB request, 70 KiB free). With the libraries freed it reached Act 5. The old
  behaviour is a build option, `-DHS_ACT_CHANGE_FREES_TILE_LIBRARIES=ON`, for the owner to
  weigh: reach against reading freed memory. Act 1 -> Act 2 -> back to Act 1 -> a Cold Plains
  fight ran clean with the libraries kept.
- **The tile cache gives way** (`hs_tile_cache_give_way`, `overrides/d2cmp.cpp`, called
  between frames): with under 640 KiB free on the PS2 heap, 384 KiB of the oldest tiles are
  freed through the cache's own `LRUCACHE_FreeEntry`, never below 768 KiB. In the Act 3 fight
  it freed 1.3 MB over twelve steps and the fight still ran out, so it is a margin, not a
  cure. A first trigger ("or no free piece of 160 KiB") fired every fourth frame with
  1.2 MB free: tiles are 9 KiB blocks and don't mend fragmentation.
- **Where the Act 3 fight's memory goes**: with the owner's save, the Act 2 mercenary
  (monstats 338). Its sprites are loaded "as cel" (`SPRITECACHE_GetOrLoadSprite(..., 1)`),
  kept as raw files from SpriteCache.cpp:0x379: 1,778 KiB in 5 blocks at the failure, on top
  of 2,503 KiB of decoded sprites, against a 2,560 KiB cache. Not fixed. It is also what the
  frame guard reloads over and over in a bad stretch (`sprite frame check:` 128 times in
  250 frames that averaged 661 ms, Cold Plains, after Act 2 and back). Next lever for fights
  and memory both: why a hireling's layers are converted, and whether they must be.
- **A block freed twice is named**: the exact-size allocator marks a freed header and logs
  `fog exact-size: block ... freed again` with a backtrace. It didn't fire in these runs.
- **The sweep after both fixes** (`ACTS=1 tools/port/sanitize-sweep.sh 4`, Linux UBSan at the
  PS2's 32 MB): three runs of three went through all five acts (9 arrivals each; 6, 10 and 10
  fights), 0 alignment reports, no crash, no `freed again`, no decode off the drawing thread.
  Before them two runs of three crashed. Still not covered: the stash, trading, other classes.
  The pad sweep (`PAD=1`): Warriv by pad, the waypoint to the Black Marsh, 11 panel focus
  moves, 0 reports (`paddrive.py npc` now backs out of every level of an NPC's menu: one met
  before has no speech to skip, and the second ✕ opened his topics).

## 2026-12-02 (later): tile libraries freed by use; town to town reaches Act 5 again; the "mercenary's sprites" were Tyrael's

**In short: at an act change the port now frees exactly the tile libraries no room points at,
on client or server, instead of all of them (unsafe) or none (0.4 MB an act). Town to town
on the retail heap reaches Act 5 again, and the all-acts sanitizer sweep is clean with it.
A correction to this morning's entry: the 1.8 MB of sprites "kept as raw files" is not the
Act 2 mercenary. It is Tyrael's two files in Act 4's town, known since 2026-11-27.**

- **The correction.** The `1,778 KiB in 5 from SpriteCache.cpp:889` tally came from the Linux
  sweep's logs while standing in the Pandemonium Fortress (monster 367, Tyrael, in the
  `where` list beside the mercenary, 338). A PS2 run of Acts 1-3 with fights and a log line
  for every such load of 32 KiB or more (`sprite cache: kept as read`, `dcc_timing.cpp`)
  printed none. SpriteCache.cpp:0x379 is the path for sprite files that aren't DCC; the
  mercenary's are DCC. So there is no mercenary lever; the slow stretch of sprite reloads
  seen this morning is unexplained.
- **Who holds a tile library.** A room's 32 slots (`pRoomEx->apTiles`, filled by
  `DRLGROOMEX_InitTileData`, read whenever the room is tiled, kept while it is untiled), and
  one town file per act in `pDrlg->apTileProjects` (Acts 1-3). `LVLTBLS_LoadLvlTypeTileLibraries`
  would hold more but isn't called in the game. The client also loads an act's whole set
  ahead (`CLIENT_AllocAct`) and keeps no pointer.
- **The fix** (`overrides/tile_library_trim.cpp`): wraps on `DRLGROOMEX_InitTileData` and
  `DRLGROOMEX_FreeDrlgRoomEx` (the one place a room's memory is freed) keep a set of the
  rooms whose slots are filled. `hs_tile_libraries_trim`, from the act-change flush, frees
  each library that no such room has in a slot and that isn't one of the three town files,
  with the game's own calls (`TILECMP_FreeTileCache`, `FINDTILE_FreeHashTable`). The server
  does destroy the rooms of an act it has left: the set held 47-153 rooms throughout.
  `HS_ACT_CHANGE_FREES_TILE_LIBRARIES` is gone.
- **Numbers, PS2, retail heap.** Town to town, Acts 1-5: arrived in all five (this morning's
  build stopped entering Act 4). Freed at the four act changes: 44 of 86 libraries, 56 of
  104, 42 of 82, 30 of 80. With fights (`drive.py acts 4`): 43 of 86 and 75 of 105 freed,
  heap in use after each act change 21.1 and 21.0 MB.
- **Still open: Kurast to the Spider Forest.** That route stops there (`malloc(231 KiB)`,
  626 KiB free, largest piece 181 KiB). It did before this morning's change too. Act 3's
  town alone has 24.5 of 24.8 MB in use.
- **The low-memory valve frees them too** (`hs_tile_cache_give_way`): with under 640 KiB
  free, first the unused libraries (at most once in 256 frames), then old tiles as before.
  No run reached that naturally, so it was forced (threshold raised to 8 MB for one run):
  in Act 1's town 44 of 62 libraries went (286 KiB of headers down to about 90), the
  waypoint to the Black Marsh and a fight ran on 14-20 libraries, no halt, no TLB miss in
  `pcsx2.log`. A room that wants a freed library loads it again.
- **Linux, all-acts sanitizer sweep** (`ACTS=1 tools/port/sanitize-sweep.sh 3`): three runs of
  three through all five acts (9 arrivals each; 7, 2 and 4 fights), libraries freed at all
  four act changes each run (43, 75, 21 and 27 in the first), 0 sanitizer reports, no crash.
- **ps2client** is built natively and on PATH; its `-t` is an idle timeout, so
  `run-ps2link.sh` times the run itself.

## 2026-12-02 (evening): the heap's last resort; Act 3 after two acts of fights is fragmentation, not size

**In short: a request about to fail on the main thread now frees the unused tile libraries
and every cached tile and tries again. Kurast to the Spider Forest, which halted, now loads;
the fight there after fights in Acts 1 and 2 still halts, with 2 MB free and no piece over
112 KiB. Four ideas for the fragmentation were measured and dropped. The slow stretches in
fights are a decode storm: more sprite blocks on screen than the cache holds.**

- **The last resort** (`hs_heap_last_resort`, `overrides/d2cmp.cpp`, called by
  `backend/ps2/memory.cpp` before `malloc` or `memalign` gives up): `hs_tile_libraries_trim`,
  then `LRUCACHE_FreeEntry` until the tile cache is empty, then the request again. A level
  load is where the heap runs out and no frame ends during one, so the between-frames valve
  never ran there. Only on the main thread (another thread's request can land while the
  main thread draws a tile) and never for the tile cache's own requests (`LRUCache.cpp`: it
  is mid-insert). Seen working: `a 244 KiB request (.\SRC\Codec.cpp) found no room: 21
  unused tile libraries and 2044 KiB of cached tiles freed`, and the run went on into the
  Spider Forest; it also fired once in a Black Marsh benchmark fight, which finished.
- **Where it stands** (`drive.py acts 4`, retail heap, two runs on the last-resort build):
  Acts 1 and 2 with fights, Kurast, the waypoint to the Spider Forest, 3-4 attacks there,
  then `malloc(224 KiB)` fails with 2,032 KiB free, largest piece 112 KiB (the other run:
  231 KiB asked, 1,776 free, largest 163). The requests are decoded sprite directions
  (117-244 KiB) that didn't fit the sprite arena. Town to town, Acts 1-5: arrived in all five on
  this build, no halt, no last resort needed.
- **Measured and dropped:**
  - *Sprite arena, big blocks from the top, small from the bottom.* Fight benchmark 120.2
    and 136.2 s with it, 141.7, 130.0 and 137.6 s without; blocks sent to the heap 131 and
    117 with, 108, 102 and 98 without. No effect.
  - *A 1,536 KiB arena for the tile cache* (cap 1,472). The reservation is paid even when
    the cache is empty: heap in use after an act change 22.7 MB, not 21.0, and Kurast
    halted with 967 KiB free.
  - *Sprite cache cap 2,304 KiB under the 2,560 KiB arena* (the game allocates a decode,
    then evicts, so at a full cache each new block goes to the heap). One run got through
    the Act 3 fight and halted arriving in Act 4 (1,396 KiB free, largest 117); the next
    hit the decode storm below; blocks sent to the heap weren't fewer (196 and 336).
  - *Tyrael's two raw files outside the sprite arena.* The act change's held block was
    1,132 KiB and they need 789 + 825: Act 4's town halted. They stay in the arena, which
    the act change has just emptied.
- **The decode storm.** In the Spider Forest a pack of Thorned Hulks (token TH: torso,
  arms, head, each mode and direction its own block, 76 KiB a decode on average) with the
  player and the mercenary needed more blocks than the cache holds: each frame evicted
  blocks the next frame drew. 250 frames averaged 665 ms; the run's count passed 22,000
  decodes at 38 ms each; the IOP copy cache answered 11,375 of 33,391. That run had the
  2,304 KiB cap, but this morning's 661 ms stretch at 2,560 KiB is the same thing. Raising
  the cap while it lasts is the idea not yet tried (never lowering it below what the cache
  holds: that hangs the game's next sprite allocation).
- **Tools.** `drive.py field N [rounds]`: from act N's town to its field area and fight,
  for saves that start in a later act (Act 3's waypoint is out of range of the docks, so
  not there yet). The PS2 test save moved to Act 3 when a run got that far and the game
  saved; `hsroot/Diablo II/Save.start` (local) now holds the starting copy, as on Linux.

## 2026-12-02 (night): three more tries at the long session's memory, one small fix kept

**In short: a bigger sprite arena, a lower "big block" threshold in the heap and a sprite cap
that follows Tyrael's files were each measured and dropped. The last resort now also serves
the tile cache's own requests. The long route (fights in Acts 1 and 2, then Act 3) reaches
the Act 3 fight every run and gets through it in some; what stops it changes with the
monsters met, so single runs don't rank changes.**

- **Kept: the last resort serves the tile cache's own request.** One run halted on a
  38 KiB tile request with 198 KiB free while the tile cache itself held 2 MB: the last
  resort skipped `LRUCache.cpp` requests. In `LRUCACHE_GetOrAlloc` the entry being filled
  is already linked as the newest, with no buffer yet, so the last resort now frees every
  entry but that one. Not seen firing since (no later run failed that way); the fight
  benchmark on the build: 142.6
  and 144.5 s in two runs, and one run that halted (next item).
- **Dropped: sprite arena 3,072 KiB with the cap at 2,560** (the game allocates a decode
  before it evicts, so at a full cache each new block goes to the heap). Blocks sent to the
  heap fell from 100-340 a run to 15-58, as meant. But town to town, heap use in Act 2's
  town peaked at 24,452 of 24,778 KiB (23,074-23,242 before): about 0.3 MB of margin on
  the simplest route. On the long route two of four runs with it got through the Act 3
  fight (none of two without), each with other changes alongside: not enough to pay for it.
- **Dropped: the heap's top-placement threshold at 64 KiB** (`kTop`, 256 KiB). One run
  ended with the heap packed full and no gap of 64 KiB (the aim), the next with 1,835 KiB
  free in pieces up to 391 KiB while a single 513 KiB sprite direction was asked for.
- **Dropped: the sprite cap lowered while Tyrael's raw files are loaded.** The premise
  was wrong: the cache does count them (1,729 KiB held right after they loaded), so the
  lower cap evicted Tyrael's own files.
- **The benchmark fight can halt too.** One of today's seven runs of the seeded Black
  Marsh fight halted: a 383 KiB sprite direction, and after the last resort freed 47
  libraries and 1,673 KiB of tiles there were 3,092 KiB free with no piece over 365 KiB
  (the freed room was parted by a few blocks of 3-40 KiB). In another run the last resort
  fired once and the fight finished. None of last night's four runs halted.
- **A number for it**: `heap room: N KiB free, largest piece M KiB` is logged every 256
  frames (`hs_tile_cache_give_way`). In a normal benchmark run the heap is not broken up:
  16 samples, 1.4-3.3 MB free, the largest piece 1.3-2.2 MB of it (lowest 792 KiB).
- **Dropped: tiles and spilled sprites placed at the top of the heap** (with the blocks
  of 256 KiB and up, no reservation). Same benchmark, on and off: mean largest piece
  1,599 and 1,598 KiB, lowest 666 and 792 KiB; 144.5 and 142.6 s. No effect.
- **What stops the long route, by run:** 224-244 KiB decoded directions with 1.8-2.0 MB
  free in pieces under 170 KiB (twice); a 38 KiB tile with the heap full (fixed above);
  a 106 KiB direction arriving in Act 4 after getting through Act 3 (twice, 1.3-1.4 MB
  free in pieces under 120 KiB); a 12 KiB request with 247 KiB free in Act 4; a 513 KiB
  direction in Act 3. A session that fights through three acts ends up within 1-2 MB of
  the heap's size with that room in small pieces; the cures left are a smaller standing
  footprint (the lists in NEXT.md: sound table, raw data tables, string tables) or
  evicting sprites when a decode has no room, which froze the game when tried on
  2026-11-20, before the I/O-thread race was fixed, and hasn't been tried since.

## 2026-12-02 (late): the sweep widened to six classes and the stash; a wrap that never took on Linux

**In short: new characters of six classes and the stash by pad are alignment-clean on the
Linux sanitizer build. Making a Barbarian crashed there: one wrap's link name is different
on i686, so the hook that loads class art on demand was never installed on Linux. The PS2
was never affected. The build now fails when a wrap changes nothing.**

- **`tools/port/class-sweep.sh`**: per class, a new character made by script, the Rogue
  Encampment, the skill tree, character panel, inventory and quest log, a walk and a
  right-click, at the PS2's 32 MB. Amazon, Sorceress, Necromancer, Paladin, Barbarian,
  Druid: the save's class byte is the class asked for, town reached, 0 sanitizer reports.
  Not the Assassin: no click point tried selects her on the create screen (her portrait
  overlaps the Necromancer's). Not covered either: these classes in a fight.
- **The crash it found** (Linux, 32 MB mode only): clicking the Barbarian faulted in
  `IMAGE_GetFramesCount(null)` under `D2Win::Draw(D2WinAnimImage*)`. `charcreate_lazy.cpp`
  defers each class's row 2-4 art and installs a draw function that loads it, through a
  wrap on `D2Win::D2WinAnimImage`. On i686 that function's mangled name carries the
  callbacks' calling convention (`PU7stdcallFiP12D2ControlMsgE`), on the EE it doesn't
  (`PFiP12D2ControlMsgE`): the wrap entry matched nothing on Linux, quietly, so the art
  was deferred and never loaded. Other classes survived by luck of ordering. Both names
  are now listed and the override picks its link name per target.
- **`tools/port/check-wraps.sh`**, run after every port link: each wrap in
  `HS_PORT_WRAPS` must leave an `hs_orig_<symbol>` in the binary (an entry spelled for the
  other target's mangling is excused when its twin is there). All 36 were present on the
  PS2; this one was the only miss on Linux.
- **PS2 check**: a new Barbarian by the same script (pointer and click in one frame)
  reaches the Rogue Encampment, class byte 4, no TLB miss in `pcsx2.log`.
- **`TOWN=1 tools/port/sanitize-sweep.sh`**: the stash by pad (two quick moves, 15 panel
  focus moves), 0 reports. The two vendors weren't reached: `paddrive.py vendor` (new,
  untested past the walk) walks in a straight line and Charsi is behind the camp's tents;
  Akara is out of `where`'s range from the stash. Trading is still not swept.

## 2026-12-02 (last): sprites give way instead of the game halting; fights through all five acts in one session

**In short: when a sprite has no room, the cache now gives up its oldest sprites instead of
sending the new one to a cut-up heap, and the long route (fights in every act, Act 1 to
Act 5 in one session) ran start to finish for the first time: no halt, no failed request.
The cache also grows into spare heap during a fight (benchmark: 768 decodes for 1,280,
128.5 s for about 140) and is emptied on waypoint and portal jumps as at an act change.
Two scenes are still slow, because the cache is still too small for them.**

- **Evict to fit** (`hs_sprite_make_room`, `overrides/d2cmp.cpp`, asked by the sprite
  arena in `fog_exact_alloc.cpp`). A decoded sprite the arena can't hold used to go to
  malloc; with the heap cut up that failed with megabytes free. Now the cache's oldest
  entries go, three at a time, through the game's own `SPRITECACHE_EvictEntry`, until the
  block fits. Evicting from outside the game's paths froze the game on 2026-11-20; what
  makes it safe now: (1) sprite loads no longer finish on the I/O thread (2026-12-01),
  (2) the entry being filled is marked in use for the while, as `SPRITECACHE_FreeMemory`
  itself marks it (`pDecodeState->pCacheEntry` for a decode, the ordinary queue's newest
  for a sprite file read whole, lines 0x379 and 0x369), and (3) the pick is predicted
  first: with both queues in use `EvictEntry` unlinks its candidate before it looks at
  the mark, and a marked one would then be in neither queue for good.
- **The cache grows while the heap has room.** Every 48 frames: 24 or more decodes with
  the cache at its cap, 1.5 MB free and a piece of 512 KiB, and the cap rises 256 KiB, to
  1,280 KiB over the game's 2,560 at most. A block the arena can't hold may go to the heap
  when the heap has 1 MB free and a piece 256 KiB larger than the block. Between frames
  with under 640 KiB free the oldest sprites go until the cache is back at 2,560 KiB and
  the cap follows. Benchmark (seeded Black Marsh fight): the cap reached 3,840 KiB; 768
  decodes and 9.9 s of decoding against about 1,280 and 18.5 s; 128.5 s against 137-144 s;
  frames 45.1 ms on average against 47.8.
- **Growth alone made it worse**: the first try (cap growth, no eviction) halted in the
  same benchmark, a 386 KiB sprite with 2.2 MB free in pieces under 243 KiB. More cache
  in the heap is more fragmentation; the eviction is what makes the growth affordable.
- **The caches are emptied on a long warp of the player** (a wrap on
  `CLIENT_TeleportUnitToPosition`: 150 subtiles or more in one step, so a waypoint or a
  portal, not the Sorceress's Teleport), with the act change's own flush, now
  `hs_caches_flush`. Not within ten seconds of another flush: arriving in a new act is a
  long warp too, and the second flush threw out Tyrael's files as they loaded.
- **The long route** (`drive.py acts 4`, retail heap): Act 1 to Act 5, every town and a
  field fight in each, 11,750 frames, 10 attacks, 5,360 sprites evicted to fit along the
  way, no `heap: failure`, no last resort, no TLB miss. Four runs before it halted at
  Act 4's Tyrael (an 825 KiB file) while the protection rules were being got right: first
  "the newest eight entries stay" (nothing to evict just after a flush), then "every
  queue keeps two" (a lone entry in the priority queue stopped all eviction).
- **Still slow**: arriving in Act 4's town after the long session, 500 frames at 190-290
  ms (Tyrael's 1.8 MB of files and the town's sprites don't both fit a 2.5 MB arena; one
  earlier run read 70 MB from disc in 250 frames there before the heap-room rule was
  loosened), and a window at 82 ms in Act 5's field. The cache is as large as main RAM
  allows; the way out is the next entry's subject.
- **Tools**: `drive.py` stops waiting the moment the log says the game has stopped.

## 2026-12-02 (last, 2): a hardware renderer, stage 1: the port's own renderer table

**In short: the owner's decision: draw through the GS, not in software. The game draws
through one table of 55 functions and Blizzard's own Direct3D implementation of it is in the
tree as a worked example, so this is a fifth renderer, not a rewrite. Stage 1 is in: the
game now selects the port's table, which counts each kind of draw and passes it on. Nothing
on screen changes.**

- **Why**: the sprite and tile caches (2.5 + 2 MB) are what main RAM can't afford and what
  fights thrash; ground tiles are 52% of a frame in software. The GS has 4 MB that holds
  one uploaded frame today, and it draws 8-bit textures through a palette natively.
- **The interface**: `D2RendererFunctionsStrc` (Source/D2gfx/D2GFX.h). `Source/D2Direct3D`
  (5,800 lines and 1,600 of texture caches for floors, wall pieces and sprites) shows what
  each entry becomes on hardware: blend modes, palettes, lighting by vertex colour.
- **Stage 1** (`overrides/renderer_ps2.cpp`; `cmake/port.cmake` renames D2gfx's reference
  to the GDI table to `hs_renderer_table`): a copy of the GDI table whose drawing entries
  count and forward. Every 250 frames: `draws a frame: ...`.
- **What a frame is made of** (PS2, Act 1 town, then a Black Marsh fight): 62-65 ground
  tiles, 9-24 wall tiles, 3-14 shadow tiles, 48-79 images and 13-51 palette-shifted
  images, 21-33 shadows, 37-144 lines (the automap), 3 rectangles; the menus 16-49
  images and 67-193 shifted ones (text). By blend mode almost all are mode 5 (solid),
  then mode 3 and mode 1; at most 8 different palette tables in one frame. So: about 250
  textured quads a frame, and a handful of palettes live at once, both far inside what
  the GS does.
- **The stages**: 2, menus and UI images as GS textures; 3, ground tiles (the tile cache
  moves to GS memory); 4, sprites, walls, shadows, the blend modes (the sprite cache
  moves); 5, lights, the automap, cutscenes, then the RAM caches retired and measured.
  The software path stays selectable throughout as fallback and reference image.

## 2026-12-02 (last, 3): a hardware renderer, stage 2 begun: the main menu drawn by the GS

**In short: with a file `gs-renderer` beside the ELF, frames with no map in them (the menus)
are drawn as GS textures: each sprite frame an 8-bit texture with the game's palette as its
CLUT, each draw a quad. The main menu comes out right at the software renderer's speed
(42.8 ms a frame; the menu is paced, not bound). Off by default: texture memory is too
small yet and the menu re-uploads four textures a frame.**
`docs/devlog/2026-12-02-gs-renderer-main-menu.png`

- **GS side** (`backend/ps2/video.cpp`): `hs_gs_texture_find/put` and `hs_gs_quad`.
  Textures live in the GS memory the frame buffers and the software frame's texture leave
  (1,022 KiB with the switch on: the software texture is 1024x512 then), sorted by address,
  least recently drawn first out; one drawn this frame is only evicted after the queue has
  been drawn. A frame that drew any quad is shown instead of the software frame.
- **Game side** (`overrides/renderer_ps2.cpp`): `DrawImage` and `DrawShiftedImage` as the
  Direct3D renderer does them: the frame rasterised by `CELCMP_DrawCelFrame` into a
  power-of-two buffer, the quad at x + offsetX, y + offsetY - height; blend modes 5/7
  solid, 3 additive, 0-2 by vertex alpha, 4 darken (below); text colour a
  vertex tint from palette table 0x45.
- **Learned the hard way**: an 8-bit texture's footprint isn't w*h. The GS keeps 8-bit
  texels in 128x64 pages of Z-ordered 16x16 blocks, so a 32x256 strip takes four pages and
  drew over its neighbours (the menu's right edge) until sized so. The menus are 800x600:
  the software frame's texture has to stay 1024 tall without the switch. A weak reference
  to a variable in the backend read as null from the overrides; a function works.
  `SetPaletteTable`'s array is copied at the call, not kept.
- **The owner's "cursed"**: the buttons' lettering was a grey smudge. It is drawn in mode
  4, darken (the screen times the sprite), which the first cut stood in for with a half
  blend. Now a second CLUT carries each colour's brightness as its alpha and the blend is
  Cd * As; the transparent colour's alpha there is 0x80 (times one), since index 0 is kept
  off the screen by its alpha in the blend, not by the alpha test (a first try with 0
  drew black boxes).
- **Open before stage 2 is done**: 996 uploads in 250 frames (the background alone is
  twelve pieces, about 600 KiB with power-of-two padding, and the logo animates): pack
  small images and glyphs into atlas pages, and take the frame buffers to 16 bits or the
  software texture away in menus. The controller's glow (drawn into the software frame)
  doesn't show. Texture keys are a block's address plus its size: a stale match is
  possible once sprites are evicted. Rectangles, crops and the fast draw aren't on the
  GS. Not tried past the main menu.

## 2026-12-02 (last, 4): the owner's look at the GS menu; menus stay on the software renderer

**In short: the owner looked at the GS-drawn main menu and found it worse than the software
one: no controller icons, text harder to read. Both are true. The menus gain nothing from
the GS (they are paced, not CPU-bound), so they are back on the software renderer; the
GS menu path is kept behind its own switch (`gs-menus`) as the test bed for textures and
blending. The renderer's work goes where it pays: the map.**

- **No controller icons**: the overlay (`controller_overlay.cpp`) draws its glyphs and the
  focus glow straight into the software frame at EndScene, and a GS-drawn frame doesn't
  show that frame. Whatever draws the map on the GS has to keep showing the software frame
  on top of it, or the overlay has to learn to draw quads.
- **Text harder to read**: not looked into yet. Candidates: the frame is 800x600 squeezed
  to 640x512 by the GS with nearest sampling per quad (the software path scales one whole
  frame with linear filtering), and text tint by vertex colour as Direct3D does it rather
  than the software renderer's remap table (`gpPaletteTable[shift + 0x34]`).
- **The plan for the map (stage 3)**, from reading both renderers: `DrawGroundTile` gets
  the tile and a 6x6 grid of lights with screen positions (`D2GfxLightExStrc[36]`); the
  Direct3D renderer draws the tile's texture on that grid (or on its four corners, entries
  0, 5, 0x23 and 0x1e, in low quality) with the lights as vertex colours, from a floor
  texture cache (`Source/D2Direct3D/d3dFloorCache.cpp`; Glide's
  `GLBLOCKS_RenderTileSubBlocks` rasterises a tile into a buffer). On the PS2: ground
  tiles as GS quads first, under the software frame shown with its untouched pixels
  transparent, so sprites, walls, the UI and the overlay stay as they are. What that
  breaks until it moves too: anything the software renderer blends against the ground
  (shadows, transparent sprites, lights) blends against nothing.

## 2026-12-03: a hardware renderer, stage 3: the ground drawn by the GS

**In short: with `gs-renderer` beside the ELF, floor tiles are GS textures and quads, and
the software frame (sprites, walls, panels, the controller overlay) is shown on top with
its untouched pixels transparent. Standing in Act 1's town the main thread idles 10.5 ms a
frame instead of 4.3: about 6 ms of a 40 ms frame given back, by PCSX2's count. The picture
is right except where the software renderer blends against the ground, which it no longer
has (an aura draws a black halo).** `docs/devlog/2026-12-03-gs-ground-tiles-town.png`

- **How** (`overrides/renderer_ps2.cpp`, `backend/ps2/video.cpp`): `DrawGroundTile`
  rasterises the tile with the Glide renderer's `GLBLOCKS_RenderTileSubBlocks` into a
  256x128 texture (32 KiB) and draws one quad at x - 80, y, tinted by the mean of the
  tile's four corner lights. `BeginScene` always clears the software frame; at present
  that frame is uploaded as before and drawn over the GS's with index 0's alpha at 0.
- **GS memory**: with the switch the frame buffers are 16-bit, dithered: 1,789 KiB for
  textures instead of 509. At 509 a screen's 65 tile draws (40 different tiles) cost 37
  uploads a frame; at 1,789 none while standing (40 textures, 1,280 KiB).
- **Measured** (PS2, town, 250-frame windows, main thread's sleep time): software 1,064
  and 1,081 ms; GS ground 2,573 and 2,695 ms. Frames 43.3-45.2 ms before, 40.8 after,
  which is the game's own 25 FPS pace. The tile cache in main RAM is still filled (the
  tile's data is fetched through it to rasterise); freeing a tile's RAM copy once it is
  on the GS is the memory half, not done.
- **Wrong, and why**: blends against nothing. The software renderer's transparent and
  additive sprites and its shadows read the frame under them, which is now empty there:
  the Sorceress's aura has a black halo. Per-tile lighting is one flat level, not the
  6x6 grid. Walking (new tiles a frame) and other acts aren't measured. Roofs, walls and
  shadow tiles are still software.
- **Next**: transparent and additive sprites and shadows on the GS (they then draw under
  the software sprites until those move too), the light grid as vertex colours, tiles'
  RAM copies freed, then walls.
- **Later the same night: blended sprites on the GS too, and the fight benchmark.** Sprites
  in the transparent and additive modes (0-3) go to the GS on the map, so they blend with
  the ground again: the aura's black halo is gone
  (`docs/devlog/2026-12-03-gs-ground-tiles-fight.png`). They draw under every software
  sprite for now. The seeded Black Marsh fight with the switch on: 121.5 s against 128.5 s
  the same evening without it, frames 42.3 ms on average against 45.1 (the game paces at
  40), the main thread asleep 2,856 ms in 250 frames against 2,121. No halt, no TLB miss.
  The field is short of GS memory: 88-121 textures in 1.7 of 1.8 MB and 4-5 uploads a
  frame (floor tiles at 32 KiB each, half of it the empty corners of a 256x128 buffer
  round a 160x80 diamond; the aura's frames). Packing two diamonds into one buffer, or
  the software frame's texture (1 MB, 1024x1024 only for the 800x600 menus) cut to 512
  rows while a game is running, would each about double what fits.
- **2026-12-03, morning: the ground lit at its corners, and 2.3 MB of GS memory.** The
  owner watched a run: in-game it looks right, the flat lighting is the visible fault,
  fights are still slow. (`docs/devlog/2026-12-03-gs-ground-lit.png`)
  - *Light*: a tile's light table is entries of 12 bytes (intensity first), eight to a
    row, the tile's 6x6 points from row 1, column 1 (`fpDrawGroundTile` in D2gfx reads
    it so; the Direct3D renderer's indexes 0, 5, 0x23, 0x1e are another table and read
    garbage here). `hs_gs_tile` draws the tile's rectangle as four shaded triangles round
    its centre, the diamond's four corner lights carried out to the rectangle's corners,
    so neighbours still overlap as rectangles and no seam shows.
  - *GS memory*: the software frame's texture is 1024x1024 only for the 800x600 menus.
    It is sent whole every frame, so it can move: with a frame of 512 rows or fewer it is
    1024x512 at the very top and the pool ends there (2,301 KiB), and a tall frame takes
    512 KiB back (textures there are dropped). Fight in the Black Marsh: 44-66 uploads
    in 250 frames (it was 950-1,200), none standing.
  - *Two mistakes on the way*, both visible as tiles full of other pictures: lending the
    half of the texture the frame itself was using, and the software path's whole-height
    upload writing the last menu's rows over tiles.
- **2026-12-03: the tile cache's memory to the sprite cache.** With the ground on the GS
  the tile cache in main RAM holds wall tiles and floors on their way to GS memory, so
  with `gs-renderer` its cap is 768 KiB (2,048) and the sprite cache and its arena get
  the 1,280 KiB: 3,840 KiB (2,560), growing to 4,352 in the fight as before. The seeded
  Black Marsh fight: **114.7 s** (121.5 with the GS ground alone, 128.5 software the same
  evening, about 140 the morning before), frames 40.9 ms on average against the game's
  40 ms pace, 512-767 decodes for the 1,280 of two days ago, no texture uploads in the
  last window, no halt, no TLB miss. One run each: the fight varies by 7% run to run.
- **2026-12-03: the memory move doesn't survive a long session; it is off.** Fights
  through the acts with `gs-renderer` (`drive.py acts 4`), three runs:
  - with 1,280 KiB moved to the sprite cache: Act 3's field at 670 ms a frame for 750
    frames (176 MB read from disc in 250 of them), then a halt arriving in Act 4
    (138 KiB asked, 1,690 KiB free, largest piece 133);
  - the same with evict-to-fit bounded (after 24 sprites the block goes to the heap if
    the heap can hold it): Act 3 at 500-840 ms for 1,000 frames, a halt in Act 4's field
    (75 KiB asked, 1,312 free, largest 69);
  - with nothing moved (GS ground only): no halt through Act 4's field, 13,250 frames;
    the known slow arrival in Act 4's town (390-990 ms for about 750 frames, Tyrael);
    the driver then missed the waypoint to Act 5 (the player didn't move), as once before.
  So the GS ground is sound over a long session and the bigger sprite arena isn't: the
  arena and the heap both end up in pieces, and evict-to-fit then empties the cache for
  one block. `HS_GS_TILE_MEMORY_TO_SPRITES_KIB` (0) keeps the code. The benchmark's
  114.7 s was with the move; without it the figure is the 121.5 s above. What the tile
  cache no longer needs is still there to use, but it needs a sprite cache that doesn't
  fragment (fixed-size slots, or compaction), not just a bigger one.

## 2026-12-03 (later): room in the sprite arena made where it is cheapest; Act 4's town is a capacity problem

**In short: the sprite arena now knows which cache entry owns each of its blocks, and makes
room for a new block by evicting the cheapest run of neighbours (the run whose most
recently drawn sprite was drawn longest ago), never sprites drawn in the last second while
the heap can take the block instead. Fights through Acts 1-3 lost their slow stretches;
Act 4's town did not, because Tyrael's files leave the rest of the town 780 KiB. Six runs,
none clean end to end; what is committed is the best of them.**

- **Why**: "evict the oldest few until it fits" frees scattered pieces. With the arena in
  pieces one block could cost the whole cache, every frame (Act 3: 176 MB read from disc
  in 250 frames of 670 ms).
- **How** (`fog_exact_alloc.cpp`, `sprite_window_evict`; owners from `d2cmp.cpp`): a table
  of the arena's used blocks by address, each with its owner: the decode's entry for a
  decode's output, the newest entry of the queue touched last for a file read whole or a
  frame table (lines 0x379, 0x369, 0x3da, 0x517), found by its data pointer for an
  entry's own block. Free spans and blocks merge into one list; the cheapest contiguous
  run of the size wanted, with no block of unknown or busy owner in it, is evicted through
  the game's `SPRITECACHE_EvictEntry` with that entry as the candidate.
- **The runs** (`drive.py acts 4`, `gs-renderer`, retail heap; frames are 250-frame means):
  1. window eviction, any age: all five acts, no halt, but Act 4's town at 1.9 s a frame:
     Tyrael's two files (789 and 825 KiB) evicted each other every frame, 438 MB read in
     250 frames;
  2. not sprites drawn in the last second while the heap can hold the block: Acts 1-3 with
     no window over 70 ms (the first run of any build to do that), then a halt loading
     Tyrael (no run without a block of unknown owner, and "the oldest until it fits" was gone);
  3. "the oldest until it fits" back as the last step: all five acts, no halt, but Act 1's
     field at 1.2 s a frame (it fired for ordinary blocks and emptied the cache);
  4. that step only for files of 512 KiB and up: Acts 1-3 fine (two windows at 70-75 ms),
     Act 4's town at 390 ms then a 30 s freeze, and the driver gave up in Act 4's field.
     **This is what is committed.**
  5. and 6. with the tile cache's 1,280 KiB moved to the arena (with and without the
     cap's growth): a halt in Act 1's field (a 235 KiB file buffer, largest piece 158),
     then Act 3 at 700 ms and a halt in Act 4's field (138 KiB, largest 105). The move
     stays at 0: the heap can't spare it over a long session, whatever the eviction.
- **Act 4's town**: Tyrael's three files are 1,778 KiB of a 2,560 KiB arena, and after
  three acts the heap has 1.3-2.8 MB free in pieces of 100-650 KiB, so the town's other
  sprites have nowhere to be. It is one character; the cure is his files (drawn from the
  GS as textures, or kept in a block set aside at the act change), not the cache's policy.
- **The decoder isn't where a fight's time goes** (profile of the seeded benchmark fight,
  software renderer, `build-ps2-osprof`, 134,416 samples over frames 1,000-3,750): ground
  tiles 17% (`D2GFX_DrawTileAdvanced` 7.3, `DrawTileSimple` 5.9, the two lit-tile helpers
  2.7, `GetIntensityFlagsForTile` 1.1), sound 3.4% (the SPU2 encoder 1.7, Storm's ADPCM
  1.3, Huffman 0.4), the sprite blitter 1.0, and the DCC decoder 1.3% in all
  (`CODEC_DecodeFramePixels` 0.6, `CODEC_DecompressAllFrames` 0.5, `CODEC_EncodeRLE` 0.1).
  The 60 hottest places hold 28% of the samples; the rest is spread thin or idle. So a
  decoder three times as fast would give back under 1% of a fight: the plan to rewrite
  it is dropped. A decode's 13 ms on the wall is mostly not the decoder running: it is
  the file read and the wait for the thread that does it, which is also what the
  hitches are (`main thread ... waits for other threads` in the frame report).

## 2026-12-03 (evening): what a fight's hitches are: the main thread waiting for a read, behind sound

**In short: the main thread's "waits for other threads" in a fight are one place, Storm's
synchronous file read (`SFileReadFileEx2` hands the read to the I/O thread and waits). Most
of those waits are under a millisecond, but 300 of 2,300 take 17-70 ms each and are 12 of
the 16 seconds. With sound off (`-ns`) there are a third as many long ones and the fight is
108.7 s instead of 129.5: the I/O thread is busy with streamed sound when the read
arrives. Sound, not sprites, is the lever for fights now.**

- **Found by**: the frame report's `main thread waits from` site (it resolves to
  SFile.cpp line 4850, the `WaitForSingleObject` in `SFileReadFileEx2`; an earlier
  reading of it as `SFileDdaEnd` was against the wrong ELF) and a histogram of the main
  thread's wait lengths, new in the frame report (`main thread waits by length`).
- **The seeded benchmark fight, software renderer, one run each**:

  | waits of | 0-1 ms | 2-4 ms | 5-16 ms | 17-64 ms | longer | total |
  |-|-|-|-|-|-|-|
  | sound on | 1,269 (0.8 s) | 440 (1.2 s) | 282 (1.9 s) | 263 (7.9 s) | 45 (4.3 s) | 16.1 s |
  | sound off | 1,312 (0.7 s) | 374 (1.0 s) | 276 (1.8 s) | 80 (2.3 s) | 23 (2.4 s) | 8.1 s |

  Fight 129.5 s and 45.0 ms a frame with sound, 108.7 s and 39.2 ms without. The file
  reads themselves are about 0.1 ms each (1,470 reads in 158 ms in a busy window).
- **Not the cause, though fixed on the way**: the EE's lock (`hs_mutex_lock`) polled a
  held lock in 100 us sleeps; its first waiter is now woken at the unlock. The benchmark
  didn't change (16.9 s of waits for 17.6): these waits are for an event, not a lock.
- **Next**: what the I/O thread is doing for those 17-70 ms. Candidates, by what is
  known: a streamed sound's chunk unpacked (ADPCM) and encoded for the SPU2 at Unlock
  (`backend/ps2/audio.cpp`: 35-70% of that encoding is of sound never played, NEXT.md's
  parked "lazy sound encoding"), all at a priority above the game's. Encoding off the I/O
  thread, or only just ahead of the play position, would take it out of the reads' way.
- **Taking the wait away doesn't give the time back** (same day). Storm reads directly on
  the asking thread when an archive's type is 0; a wrap kept the types at 0 for archives
  no sound streams from, with the fake `SetFilePointer` + `ReadFile` made one step per
  thread. The main thread's waits fell from 2,299 (16.1 s) to 137 (2.5 s) in the benchmark
  fight, and the fight took 127.0 s for 129.5, frames 44.1 ms for 45.0: nothing. The EE is
  one processor: the sound work runs at a higher priority and takes its time whether the
  main thread is waiting on it or merely not running. (Putting a streaming archive's type
  back to 0 as well broke the stream's own reads: `d2sfx.mpq: error 131` and an exit.)
  Dropped, not kept: a thread-safety change for no measured gain.
- **So it is the sound work itself** (the 21 s that `-ns` gives back). What is measured of
  it (`audio append` lines, new in the 30 s audio report): Storm's I/O thread appends
  about 300 chunks in 30 s of a fight, 9,300 frames and 9 ms each, 2.5 s in 30: 1.4 s in
  the SPU2 encoder, 1.0 s in SPU2 writes (waiting on the IOP, which the game can use).
  Four voices play throughout and 110-165 thousand frames a second are encoded, a
  quarter to a third of them never played: the music and the area's ambience, long
  sounds that stream since 2026-11-20 to keep them out of main RAM, unpacked from the
  archive and encoded again for the SPU2 continuously, loops included.
- **Open**: ambience loops kept encoded in SPU2 memory after their first pass (the
  hardware loops them for nothing; 640 KiB of SPU2 memory already does this for short
  sounds), and encoding only what will be played. Neither is started.

## 2026-12-03 (night): looping ambience kept in SPU2 memory; fights 8% faster

In short: the benchmark fight takes 119 s for 129 (five runs: 115.6-123.1 s; sound off is
108.7) by keeping each looping ambience whole on the sound chip and letting the hardware
loop it, instead of reading, unpacking and converting it again on every pass.

- **Which sound it was** (the audio report now has a line a voice, and each stream's
  start is logged with its file and voice). In 30 s of the fight: the music 1.31 M
  channel-frames converted, `ambient\scene\wilderness day 2.wav` 1.29 M, `rain2.wav`
  1.18 M, `object\fire4.wav` 0.63 M. So the music is 30% and three looping sounds are
  70%. Their sizes: 655, 200 and 217 KiB of PCM, 306 KiB as SPU2 blocks; 462 KiB of SPU2
  memory was unused.
- **Kept loops** (`backend/ps2/audio.cpp`): a loop is the whole sound converted once into
  SPU2 memory, loop-start flag on its first block and loop-end on its last. A voice
  attached to one is pointed there instead of at its ring; appends to it are dropped.
  The length is cut to whole 112-frame groups (at most 5 ms off the end) and the first
  block is encoded with filter 0, which predicts nothing, so the jump back from the end
  decodes cleanly. Up to 8 loops; the least recently used one no voice plays goes when
  SPU2 memory runs short (for a new loop or for a voice's ring).
- **The game's side** (`overrides/sound_stream_long.cpp`, a wrap on
  `SOUNDSMP_OpenAndStreamFile`; `win32/dsound.cpp`): for a looping stream of up to
  768 KiB the wrap asks for the buffer to go on the kept loop at its next restart, then
  starts the stream as before, so D2Sound's and Storm's state is what it always was.
  Storm refills a stream behind the buffer's play cursor; a buffer on a kept loop reports
  a cursor that doesn't move, so Storm fills it once (dropped unconverted) and reads no
  more. The loop itself is read from a second handle on the file, 16 KiB a frame from the
  main thread (up to four when a voice plays within 0.75 s of its end), then the handle
  is closed. A later stream of the same file attaches at once, from the position the
  game asked for. The music (21-41 MB a track) streams as before.
- **Checked**: each finished loop's ends are read back from the SPU2 (first block filter
  0 and flags 06, last block flags 03: as wanted, all three), and a voice that has played
  more than its loop holds while still inside it is logged ("went round its kept loop on
  the hardware": seen for all three). Town to town with fights through Acts 1-5 on the
  retail heap: no halt; 9 loops made, 6 let go, at most 396 KiB kept. The Linux build
  links (its backend keeps no loops; the wrap does nothing there).
  **Not checked: how it sounds.** The loop's seam and the 5 ms cut need a listen.
- **Numbers** (seeded benchmark, fight section): before 128.1, 131.9 s (and 127.0, 129.5
  earlier today); after 115.6, 115.8, 122.0, 123.1, 118.4 s. The I/O thread's appends in
  30 s of the fight: 81 calls and 0.72 s (the music alone), from about 280 and 2.4 s.
- **What is left of sound's cost** (about 10 of its 21 s): the music stream, Storm's one
  fill of the buffer at each stream start (read and unpacked, then dropped), and
  whole-buffer fills of sounds on their first play (20 ms each on the main thread).

## 2026-12-03 (night, 2): Act 4's town was a routing fault, not a capacity problem

In short: arriving in Act 4's town is 54 ms a frame for 383, then a steady 40, because
Tyrael's two wing files now go to the heap block that was being held for them all along.

- **What it was.** After an act change the heap sets its largest free piece aside for the
  act's big files (`hs_heap_hold_big`, 2026-11-27: 1.4-1.6 MB, for 90 s or until a request
  of 700 KiB or more, which lands in it). That was written when sprite files came from
  malloc. Since the sprite arena, a sprite file asks the arena first and, finding it
  full, evicts there; it never asks malloc, so the held block was never released to it.
  And while a block is held `hs_heap_room` answers "no room", so the arena's "try the
  heap" step was off too. Tyrael's right and left wings (`TYRAlitNUhth.dc6` 789 KiB,
  `TYLAlitNUhth.dc6` 825 KiB: DC6 files drawn as read, every frame) then evicted each
  other in a 2,560 KiB arena for the 90 s the block sat unused: 96 loads of the three
  files on the five-act route. (Temporary logging of each big request showed it: "arena
  full ... heap free 0", freed "by window, any age", again and again.)
- **The fix** (`backend/ps2/memory.cpp` `hs_heap_holds_for`, `overrides/fog_exact_alloc.cpp`):
  a sprite-arena request the held block would take goes straight to malloc, which
  releases the block to it. The first wing lands there; the second and the 162 KiB body
  stay in the arena, where nothing their size competes any more.
- **Measured**: town to town to Act 4, the arrival window 53.8 ms a frame (was 383.4),
  then 40.0-40.5; the three files load 5 times on the five-act route with fights (was 96);
  the route reaches Act 5's field without a halt.
- **Also found, by the Linux sweep**: `raw_alloc` called the PS2 heap's `hs_heap_room`
  without checking the weak symbol, so the Linux builds crashed entering a game since
  the eviction work of 2026-12-02 (a call through null; no sweep had run on it). Guarded.
- **A lesson about stale builds**: the first test of the fix measured nothing because
  `memory.cpp` hadn't been recompiled (Docker served the old file, gotcha 6). `nm` on the
  ELF for the new symbol is the check.
- **Still slow: the fight in Act 4's field** (City of the Damned, finger mages and trapped
  souls): 2.4-2.9 s a frame for two windows, 1,868 decodes in 48 frames at the cap. Before
  this change the same stretch was 3.3 s a frame, so it is its own problem: next.

## 2026-12-03 (night, 3): the decode storms were the client's sprite preloading

In short: the five-act route with fights spends 524 s in frames for 1,721, with 4,352
sprite decodes for 22,528, and its worst stretch is 0.16 s a frame for 2.9, by switching
off the client's preloading of sprites it isn't drawing.

- **The symptom**: Act 4's field (finger mages and trapped souls), 2.4-2.9 s a frame for
  500 frames; 1,868 decodes in 48 frames; half of all decodes were five files,
  `FRS1lit{DT,NU,WL,A1,S1}hth` (the finger mage's glow layer in five animation modes,
  about 250 KiB decoded each), and the frame check kept reporting blocks "freed during
  their load".
- **A profile of a storm** (`build-ps2-osprof`, the same fight): the DCC decoder is about
  85% of the CPU there (`CODEC_DecodeFramePixels` 24.5%, `CODEC_EncodeRLE` 17%,
  `CODEC_DecompressAllFrames` 19%, `CODEC_AdvanceFrameIterator` 9%, `DecompressFrameData`
  8%, `ReadBits` 5%). In the Act 1 benchmark fight it was 1.3% (same day): both are true.
  The code is direct enough that a rewrite would be worth perhaps 2x, which doesn't cure
  39 decodes a frame. The question was who asks for them.
- **Who asks** (a backtrace logged when 8 decodes fall within 100 ms):
  `NET_D2GS_CLIENT_Incoming0xAC` (a monster comes into range) ->
  `ANIM_ResetMonsterFrameCache` -> `GFX_PrecacheMonsterModeSprites` ->
  `GFX_AsyncLoadMonsterSprites` -> `GFX_AsyncLoadUnitSprites` -> `GFX_LoadCompositCof` ->
  `SPRITECACHE_GetOrLoadSprite`. The client preloads every animation mode a monster has
  (up to 15: `gaMonsterModePrecacheEntries`), every layer, in the direction it faces, when
  it arrives; and a throttled sweep of the rooms round the player
  (`Gfx_UpdateNearbyUnitGfx`) does it again for every monster there and for eight of
  the player's modes. On a PC these are background loads into an 8 MB cache. Here they
  are decodes on the game's thread (2026-12-02) into 2.5 MB: each arrival evicted what was
  on screen for sprites nobody was looking at, and the next frame's drawing evicted
  those. Not a working set too big for the cache: a cache fed things it didn't need.
- **The fix** (`overrides/sprite_precache_off.cpp`): the preloads skip a mode whose status
  says "loaded". On a small-RAM target both status tables (monsters by class, players by
  class) are filled with "loaded" when `GFX_InitCofSystem` makes them, and
  `ANIM_ResetMonsterFrameCache`, which clears a monster's entry and starts its preload,
  does nothing. A sprite loads when it is first drawn. The two preload counts couldn't be
  zeroed instead: the compiler folded those statics into the code.
- **Facings**: the monsters' table is also why an 8-direction monster is drawn with 4
  facings until its preload is done (`GFXUTIL_GetNumDirectionsForUnit`): Blizzard's own
  fallback while sprites stream in. "Loaded" throughout keeps all 8.
- **Measured**, town to town with two rounds of fighting in each act's field, retail heap:

  | | before | after |
  |-|-|-|
  | decodes | 22,528 | 4,352 |
  | time decoding | 1,148 s | 72 s |
  | time in frames (38 and 41 windows of 250) | 1,721 s | 524 s |
  | worst window, a frame | 2,909 ms | 163 ms |
  | windows over 100 ms a frame | 2 (2.9 and 2.4 s) | 3 (146, 163, 109 ms) |

  All nine arrivals, no halt. The seeded Act 1 benchmark fight: 116.6 and 116.4 s (119
  before: no preload storm in it to remove). After the fix the bursts of decodes that are
  left all come from drawing (`GFX_DrawUnitComponents`, `DrawUnitShadows`).
- **The price**: a monster's first attack, or first death, decodes then (13-25 ms) where
  a PC would have had it ready.
- **Left**: three windows at 110-160 ms a frame (fights in Act 3's and Act 4-5's fields).
- **The Linux sanitizer sweep on all of today's changes** (`ACTS=1 tools/port/sanitize-sweep.sh 2`,
  the UBSan build at 32 MB): nine arrivals, every act's town and field, no sanitizer
  report and no fault. The first sweep since the eviction work of 2026-12-02 (the Linux
  builds crashed entering a game until the guard above). Thin on fighting: the driver
  landed 2 attacks at that build's speed.
- **Next lead**: in Act 5's field `poisonNova` is 94-157 of every 256 decodes. A nova is a
  ring of missiles, each its own direction and so its own decoded block.

## 2026-12-04: one direction a block; what a long frame is made of

In short: the seeded benchmark fight takes 108-110 s for 116 and its slow decodes fall from
42 to 6, by decoding and caching one direction of a sprite at a time where the game does
4 (monsters) or 8 (players).

- **A report of each long frame** (`long frame N: ...` in `hs.log`, `backend/ps2/video.cpp`):
  every frame of 80 ms or more, with the decodes in it and their time, the second sprite
  cache, the main thread's waits and reads, the sound it converted itself, and the rest.
  The average fight frame was already 40-45 ms against the game's 40 ms cap; what the
  owner sees as "not smooth" is these. And `slow decode: <file>` names each decode of
  40 ms and up.
- **The self-checks were still on.** The first 200 decodes of every run were done twice
  (the shortened clear against the whole one, 2026-11-19) and the first 64 hits on the
  second cache were decoded anyway, which also kept "loads answered without reading the
  archive" off until then. Every run since has passed. Now 8 of each (`kSelfChecks`).
  The benchmark has 250-770 decodes, so most of its decodes had been doubled.
- **Four directions at a time, then the other four.** The slow decodes were all
  "4 frames from 0" then "4 frames from 4": `GFXHASH_CalcDirectionIndex` gives the
  number of directions that go into one cache block, 4 for a monster with 8 directions
  and 8 for a player, and after loading one group `SPRITECACHE_LoadSpriteWithConversion`
  loads the other (`nFrameStep > 1`). One Wendigo facing one way: all 8 directions
  decoded. Its death was two decodes of 172 ms and 770 KiB of the 2.5 MB cache, and
  the death block was decoded five times in a row in one run.
- **One direction a block** (`overrides/gfxhash_null.cpp`, which already replaced that
  function for a null read): on a small-RAM target the divisor is 1, as the game itself
  uses for monsters with 16 or 32 directions and for a dead player, so every path that
  reads a block already handles it; the second-group load doesn't happen.
- **Measured, the seeded benchmark fight** (two runs each): 115.9 and 115.4 s with the
  self-checks cut; 110.0 and 108.1 s with one direction a block (129 two days ago; 108.7
  was "sound off" then). Decodes of 40 ms and up: 44 and 42, then 7 and 6. All decoding in
  a run: about 2.0 s for 768 decodes (2.6 ms each; it was 13-15 ms each). Worst gap in a
  window: mostly 90-200 ms (250-1,100).
- **The route through all five acts**: 1,792 decodes and 5.7 s of decoding (4,352 and
  72 s the day before), 407 s in frames (524), no window over 100 ms a frame (three), no
  halt. **But that route barely fights** (the owner, watching): the driver teleports
  toward monsters and landed 0-2 attacks a run, in this run and in the earlier ones this
  log calls "with fights". Like for like, but it is a test of walking into packs, not of
  combat. The driver needs to engage in every act.
- **What is left in a long frame**: the ordinary frame already takes 38-40 ms of the
  40; a unit turning is 9 small decodes (10 ms) and 9 reads' worth of waiting (25-50 ms
  in all); a sound's first play is 17-40 ms on the main thread.

## 2026-12-04 (later): streamed music fed a little every frame; long frames halved

In short: frames over 50 ms fall from 8-12 to 0-3 in a 250-frame window in town, and from
17-57 to 2-16 in the benchmark fight, by feeding the music stream 4 KiB every 40 ms
instead of 16 KiB lumps every 250 ms. The fight's time is unchanged (111.5 s).

- **Why one frame in ten was long, standing still**: Storm's I/O thread tops up each
  playing stream when it wakes (for a request, else every 250 ms: the idle wait in
  `SFILE_CdThreadProc`), a 16 KiB chunk at a time until the buffer is full. On the PS2 a
  chunk is read, unpacked and converted for the SPU2 at a priority above the game's:
  15-25 ms taken from whichever frame it lands on, about four times a second.
- **The change** (`overrides/storm_stream_pace.cpp`): `gnSSystemWaveBufferSize` is set to
  4 KiB (one MPQ sector) before the first stream begins, and SFile.cpp's calls to
  `WaitForSingleObject` are wrapped so the 250 ms idle wait is 40 ms. The first try set
  the chunk only if it was still 0; Storm had already defaulted it, and nothing changed
  (appends still 9,000 frames each): the log line saying what was set is the check.
- **Measured** (seeded benchmark, second of two runs each): frames over 50 ms by window,
  town 8-12 -> 0-3, fight 17-57 -> 2-16; frames of 80 ms and up in the whole run 102 -> 51;
  the I/O thread's appends 90 of 9 ms -> 722 of at most 2 ms in 30 s, 0.76 -> 0.99 s in
  all (more, smaller SPU2 writes). No "plays past what was written" (no underrun).
  **Not yet heard by the owner** with this change in.

## 2026-12-04 (evening): the five-act route made to fight; a halt and a stall it found

In short: with the driver landing four attacks in every act's field, the route first
halted in Act 4 (heap in pieces) and stalled at 760 ms a frame in Act 3 (cancelled reads
waiting on an idle thread); with both fixed it runs all five acts, 20 attacks, no halt,
worst window 68 ms a frame.

- **The driver** (`tools/port/drive.py`, `hunt(rounds, attacks=)`): the acts route gave each
  field two rounds and spent them teleporting toward monsters (0-2 attacks a run; the
  owner noticed). It now goes on until the asked number of attacks have landed, looking
  further when no monster is near.
- **The halt, Act 4's field, second attack**: `memalign(512 KiB)` failed with 1,662 KiB
  free, the largest piece 56 KiB. A sprite block the arena has no room for went to the
  heap when the heap had 1 MB free and a piece 256 KiB larger than the block. That rule
  was written for blocks of 100-400 KiB; with one direction a block (10-100 KiB, this
  morning) nearly every block passed: 1,953 went to the heap in the session and left it
  in pieces. Now it takes 1.5 MB free and a piece left over of 768 KiB (`heap_spare`,
  `overrides/fog_exact_alloc.cpp`): 659 in the same route. And the heap's last resort,
  once it has no tiles or libraries left to free, evicts every sprite not in use
  (`hs_heap_last_resort`, `overrides/d2cmp.cpp`); it wasn't needed in the rerun.
- **The stall, Act 3's field**: 250 frames at 731 ms each, no decodes in them, "waits
  670 ms (24-28)" in each. All from one site: `ASYNCDATA_Free`, which for a read that
  hasn't finished cancels it and waits without limit for the I/O thread's answer. The
  I/O thread answers at the top of its loop and nothing wakes it for a cancel, so each
  wait lasted until its idle wait ran out: about 27-51 ms with today's 40 ms, and up to
  250 ms on every build before today. The sprite cache frees unfinished reads when it
  evicts a sprite file still loading (the files read whole, line 0x379, are true
  background reads). Fog's `AsyncData.cpp` calls to `WaitForSingleObject` now come through
  the same wrap as Storm's, and an unlimited wait sets the I/O thread's event first
  (`overrides/storm_stream_pace.cpp`). Waits of over 64 ms in the whole rerun: 46.
- **The rerun**: nine arrivals, four attacks in each act's field, no halt, no heap
  failure. Frame windows by act's fight: Act 1 40-41 ms, Act 2 41 ms, Act 3 45-56 ms
  (83-89 frames of 250 over 50 ms), Act 4 46-55 ms, Act 5 57-68 ms (110-120 over 50 ms).
  The first run of the same route: 229 and 731 ms windows in Act 3, then the halt.
- **Left**: Acts 3-5 fights run at 15-20 frames a second with half the frames long.
  57 decodes of 40 ms and up in the route; the arena is full throughout (largest free
  piece 57 KiB in 160 spans).

## 2026-12-04 (night): the ground on the GS by default; a fight is 13% faster

In short: the seeded benchmark fight takes 96-97 s for 111.5 by drawing the ground on the GS
by default (it was behind a test switch since 2026-12-03), and a sound's first play costs
about half what it did.

- **A profile of an Act 5 fight** (`build-ps2-osprof`, Frigid Highlands, eight attacks): of
  the hottest samples, `D2GFX_DrawTileAdvanced` 29%, `D2GFX_DrawTileSimple` 20%, the two
  ground-tile lighting helpers 10%, `GetIntensityFlagsForTile` 4%: drawing the floor,
  about 63%. Both tile routines are called only from the ground helpers, which the GS
  ground renderer replaces (`overrides/renderer_ps2.cpp`, `hw_ground`). Sprites and
  decoding are small since this morning.
- **Measured** (seeded benchmark, two runs): software 111.5 and 111.4 s, GS ground 95.9 and
  97.3 s; frames of 80 ms and up in the fight 51 -> 32-39; quiet windows run at 24-31 ms a
  frame (the game draws faster than its 25 a second when it can). The five-act fighting
  route (nine arrivals, 20 attacks): no halt, no heap failure, no TLB miss in
  `pcsx2.log`, no sound underrun; 687 s in frames for 732 in software, Act 5's fight
  windows 41-55 ms for 57-68 (different monsters each run: a rough comparison).
- **Now the default** (`backend/ps2/main.cpp`): a file `sw-renderer` beside the ELF draws
  everything in software; `gs-renderer` is gone. Menus are still drawn in software, as
  the owner chose (2026-12-02), but with the GS on the screen buffers are 16-bit and
  dithered (they were 24-bit): menus and HUD come out with colours rounded to 32 levels
  a channel. **For the owner to look at.** Not yet run on a console.
- **A sound's first play** (`win32/dsound.cpp`, `quiet_tail_cut`): a short sound is loaded
  by one write of its whole buffer (the PCM, then silence), and all of it was converted
  for the SPU2 on the game's thread: 20 ms a load. Only 16,384 frames of the silence go
  through now, as a replay from SPU2 memory already did. 11 ms a load on average; no
  underrun. **For the owner to listen to.**
- **What is left in a fight's long frames** (Act 5, both renderers): about half the game's
  own work, a third waiting for the I/O thread to unpack sprite files the main thread
  asked for (`SFileReadFileEx2`), the rest decoding. Next profile with the GS on.

## 2026-12-04 (late): the port's own overhead; and a profiler caveat

In short: three costs of the port's own making are gone (a 64-bit software divide in
every clock read, a system call in every lock, a stack scan in a memory query on hot
paths); the benchmark fight is 94.5-97.3 s for 95.9-97.3 and its long frames 28-31 for 32-39.

- **With the ground on the GS, a profile of the benchmark fight is flat**: no single game
  function over 7%. Of the port's own: `__udivmoddi4` 4.4% (ps2sdk's `clock_gettime` goes
  through `gettimeofday`, a bus-clock-to-microseconds conversion and an RTC offset, all
  64-bit divides in software, and `hs_ticks_ms` divided again), `hs_ee_stack_usage` 3.3%
  (`hs_mem_query` scans every thread's stack, and a dozen overrides call it on hot paths
  to read `phys_total`), `GetThreadId` 3.1% (every lock and every `hs_thread_id`, the
  latter through the C library's thread-local lookup).
- **Fixes**: on the EE `hs_ticks_ms` is `(GetTimerSystemTime() >> 14) / 9` (bus ticks /
  147,456 with a 32-bit divide, good for 132 hours) and `hs_perf_counter` is the bus tick
  count at `kBUSCLK` (`backend/posix/files.cpp`; every user divides by
  `hs_perf_frequency`). The calling thread is found by its stack pointer among the stacks
  each thread paints at its start (`ee_tid`, `backend/posix/threads.cpp`; the kernel
  only for a thread not listed; a reused stack's entry is rewritten). The stack scan in
  `hs_mem_query` runs at most once a second. Town windows still read 40.0 ms a frame.
- **Measured**: the seeded benchmark 97.3 and 94.5 s (95.9 and 97.3 before); the three
  are gone from the profile. Smaller than their share of samples suggested.
- **A caveat about the profiler**: `DrawSolidRectEx` was 5.8% of samples, but tallying
  its calls showed about 2,000 pixels a frame in the fight (the stamina bar, the
  mercenary's health bar, a hovered name): a few microseconds. The profiler samples at
  about 1,000 Hz from timer 1 and the game runs frames on a 40 ms rhythm, so what is drawn
  at a fixed point of every frame can be sampled far beyond its cost. Small entries in
  these profiles are not to be trusted; the seeded benchmark is the measure.


## 2026-12-04 (afternoon): the mercenary portrait under the ground; its popup in every game

In short: the hireling portrait was drawn on the GS under the HUD, with the ground showing
through it, until a waypoint; it is drawn in software again. The once-only "your
hireling" popup opened the mercenary's inventory in every game; it is marked shown.

- **The portrait** (seen by the owner on first entering a game; whole after a waypoint,
  and whole with `sw-renderer`): `HIRELING_DrawPortraitIcon` (UI/Hireables.cpp) draws it
  in draw mode 1 (`DRAW_TRANSPARENT`). On the map the renderer sends modes 0-3 to the GS as
  blended sprites, under the software frame, so the portrait went under the HUD layer, half
  transparent, with the ground through its index-0 pixels. Images drawn from `DRAW_UI` now
  stay in the software frame (`hs_drawing_ui`, set by the `DRAW_UI` wrap in
  `overrides/panel_art_lazy.cpp`, read by `overrides/renderer_ps2.cpp`). Checked in
  PCSX2 with the GS ground on: the portrait whole on first load.
- **The popup**: `UI_InitializeHirelingIconsUI` reads `PopupHireling` from the registry,
  and if it isn't set, `UI_DrawHireableIcons` opens the mercenary's inventory and writes
  it. The port's registry lives only for a session, so the panel opened (and its 137 KiB
  of art loaded) in every game with a mercenary. It is seeded as 1
  (`win32/system.cpp`). Checked: no mercenary panel on entry.

## 2026-12-04 (evening): first boots on a real PS2 (SCPH-70002)

In short: the game boots on the console over ps2link, runs its menus at 40 ms a frame with
the title music on the SPU2, after six fixes for misaligned accesses that PCSX2 performs
quietly; the rest are done in software by the exception handler (about 280 a frame in
the menus, 30 sites), and logged by address for proper fixes.

- **How it got on**: the owner's work Mac can't write USB sticks (device control), and an
  OPL boot of the disc image showed a white screen and never reached the memory card.
  ps2link went onto the card over uLaunchELF's FTP server (PS2Net, `curl -T`), and
  `ps2client execee host:d2.elf` boots it with `host:` served from the Mac. The current
  ps2client (ps2dev master, with the #36 health check) gets no answer from the 2024
  ps2link release, so the run used a build of ps2client from before its ping
  (f716ada); `run-ps2link.sh` now checks ps2link answers instead of resetting it first
  (a reset left a fresh ps2link not answering), and a crash needs ps2link restarted by
  hand on the console.
- **Hardware answers to hardware.md's list**: `CPU check: ... (spec behaviour)` (the LWR
  fix-up is a no-op on silicon), memcpy/memset checks pass, `FILEIO check: patch
  applied, delete ok`, the SPU2 self-check reads back (`audio check: read back ok`).
- **Faults, in boot order** (each an address error PCSX2 never raised):
  1. `SStrPack` (Storm's bounded strcat, word stores at any address), building Fog's
     log path: replaced with byte-wise `SStrCopy`/`SStrPack` (`overrides/storm_strings.cpp`).
  2. `MISC_GetValueFromD2Ini`: `*(UINT*)` into the pack(1) `D2IniConfigStrc` at odd
     offsets; replaced, and `PreInitApplication` keeps the struct 8-aligned
     (`overrides/ini_config_aligned.cpp`). Still open there: the command line's numeric
     options (`-seed`) store the same way.
  3. `SFILE_Decrypt` (static) on sectors at odd offsets: its first instruction jumps to a
     memcpy-based copy (`overrides/storm_decrypt.cpp`, as storm_align.cpp does).
  4. `SCompDecompress`: the method byte read through a `uint32_t*`; the codecs now run
     from an aligned copy into aligned buffers (`overrides/storm_decompress.cpp`).
  5. `CELCMP_FixupPointersAndPrepare`: DC6 frames start wherever the last one ended.
  6. ...and the generated code has 38 word-at-a-time copies of the same kind in 29 files.
  So misaligned loads and stores are now done in software from the address-error
  exception (`backend/ps2/unaligned.cpp`, called first by crash.cpp's handler), as Linux
  does for MIPS: lh/lhu/lw/lwu/ld, sh/sw/sd, lwc1/swc1, in a branch delay slot too. The
  frame log names each new site and the count (`unaligned:` lines): 30 sites by the
  character screens, 280 accesses a frame in the menus; the hot ones get proper fixes.

## 2026-12-04 (night): from a USB stick on the console; why it stutters there

In short: the game runs from a USB stick on the SCPH-70002 (ps2sdk's USB and FAT modules
embedded); the busiest misaligned accesses are fixed (6.9 million a game load down to
300 thousand), and what's left is storage: the game loads sprites as they come into view,
on the drawing thread, and each read from the stick takes ~10 ms.

- **OPL**: the disc image stopped at the boot trace's "patching the file module"
  (`sbv_patch_fileio` under OPL's IOP); without the patch a disc boot hangs in PCSX2 too,
  at its first archive read. Not pursued: the USB path instead.
- **USB** (`backend/ps2/usb.cpp`): iomanX, usbd, bdm, bdmfs_fatfs and usbmass_bd from
  ps2sdk, embedded and loaded at boot; FILEIO reaches `mass:` through iomanX. Booted from
  `mass:/FOLDER/d2.elf` the data is that folder and saves go to the card; a host boot with
  a file `usb-data` reads its data from the stick (the log stays on the network). The stick
  was readable 300 ms after the modules loaded; 200 random reads compared against the
  same file over `host:` were identical. `tools/port/make-usb.sh` zips the folder.
- **A crash on the first USB run**: a sprite decode asked for 876 MB, under the IOP's
  second sprite cache, which takes all but 192 KiB of the IOP's free memory; with the
  USB drivers allocating as they go it is now off when the data is on USB. Not seen since.
- **Misaligned accesses**, ranked per site by the new report: `STRTABLE_FindStringByKey`
  (17-byte hash nodes; 6.9 million while a game loads), the sprite cache's DC6 frame
  finder, and the COF packs (records back to back; read for every unit every frame) now
  have byte-safe code (`overrides/strtable_lookup.cpp`, `dc6_frames.cpp`, `cof_aligned.cpp`).
  In town about 240 a frame remain, under a millisecond.
- **What the stutter is**: 250 frames timed on the Mac's clock took 10.07 s against the
  game's 10.2, so the clock is right and the game makes ~25 frames a second standing
  still. Moving, frames wait on reads: entering town, 49 s of reads for 7.9 MB (5,040
  calls, ~10 ms each, 160 KB/s). PCSX2's `host:` hid this. A DVD would be worse
  per read (seeks of 100 ms and more). The game's own on-demand sprite loads are
  synchronous (it preloads in the background, which `sprite_precache_off.cpp` turned off
  on 2026-12-03 for its decode storms); a background load now reads on the I/O thread and
  hands its decode to the drawing thread (`overrides/dcc_timing.cpp`), the foundation for
  bringing preloading back. USB files read through 8 x 64 KiB windows of their own, with
  hits, fills and the stick's speed in the frame log.

## 2026-12-04 (late): the stick's speed measured; background sprite loads tried and backed out

In short: the USB stick reads at ~620 KB/s in 16 KiB pieces (seeking 12% of it), entering
town reads 6.9 MB in 26 s, and every one of the game's sprite loads is synchronous: a
load can't leave the drawing thread without the draw paths learning to wait, which they
don't yet. Tried, measured in PCSX2, backed out; notes for the next attempt.

- **The stick**: 16 x 16 KiB windows: 1,017 fills entering town in 26.1 s, 3.1 s of it in
  seeks; 622 KB/s. 8 x 64 KiB read 43 MB to give the game 8 MB (64 s). The bound is the
  stick's throughput on the PS2's USB 1.1, not FAT seeking in the 250-350 MB archives.
- **Every sprite load is synchronous**: tallied by source line through
  `STRUCT_AllocAsyncData`, a run through town and a fight made 531 loads from
  SpriteCache.cpp:0x369 (`SPRITECACHE_LoadCelFileAndCache`, `bAsync = 0`) and none from the
  background path (0x3da, taken only for entries with `dwCacheFlags & 2`). Turning the
  client's preloading back on (`sprite_precache_off.cpp` off) added no background loads.
- **Storm doesn't read an archive's file in the background**: `SFileReadFileEx2`, for a file
  inside an MPQ (`hFile == -1`), reads inline and sets the overlapped event without calling
  the completion. A load converted to `bAsync = 1` completed undecoded and the player wasn't
  drawn.
- **A loader thread of the port's own** (the read queued from the `ERRORMANAGER_FReadFile`
  wrap, read with `SFileSetFilePointer` + a synchronous read on a thread below the drawing
  thread, the decode handed to the drawing thread, `ASYNCDATA_GetResult` answering nothing
  until done, `SPRITECACHE_LoadAndCacheDC6` skipped until done by a patched entry and a
  trampoline over its two prologue instructions, `ASYNCDATA_Free` skipping a queued decode
  for the load it frees): the player and town NPCs drew, but overlays (auras) and, in the
  Black Marsh, monsters loaded this way were never drawn: the draw paths that find a
  sprite not ready the first time don't all come back for it (`SPRITECACHE_GetOrLoadSprite`
  has separate single-frame and multi-frame branches, and the unit's own state may mark
  it). Backed out whole; the decode hand-off to the drawing thread (committed earlier)
  stays, unused until something loads in the background.
- **Next for the stutter**, in order: study `SPRITECACHE_GetOrLoadSprite`'s callers and the
  unit's gfx state for how a not-yet-loaded sprite is retried (D2 played from CD in 2000);
  or prefetch: the sprites of the monsters a level can hold, read into the IOP's spare
  memory at the loading screen (USB boots leave ~1 MB there with the second sprite cache
  off), so the synchronous loads hit memory.

## 2026-12-04 (midnight): sprites read in the background; what the stutter is made of

In short: at the stick's measured speed, walking to the waypoint and arriving in the
Black Marsh is 30.1 s for 750 frames with 3 frames of 80 ms and up, against 39.0 s with
31 (23 of them 200 ms or more): a sprite that isn't in memory is now read on a loader
thread while the game goes on drawing, and appears a few frames later. Measured in
PCSX2 with its reads slowed to the console's 26 ms for 16 KiB; **not yet run on the
console**.

- **Measured first** (`read-trace` beside the ELF records every file read;
  `tools/port/readtrace-sim.py` replays the record against cache designs at the stick's
  speed, 8 ms + 1.125 ms a KiB a transfer). A 200 s run, town to a Black Marsh fight:
  10,797 archive reads, 29 MB asked. Waits the game would see on the stick: 67 s with
  today's 16 x 16 KiB windows; 57 s with 56 windows on the IOP; 55 s with the music
  stream kept out of them (it reads 32 KiB/s all the time, through the same windows);
  59-62 s reading 2-8 windows ahead in the background (worse: what is read ahead is
  wrong half the time and the next read waits for it); 45 s reading exactly what is
  asked in one transfer with 900 KiB kept; **38 s with a cache that forgets nothing**.
  Fetching a monster's other files when its first is touched: no gain in 900 KiB.
  No design at the storage level fixes it: most of what is read is new.
- **What is read** (the record's offsets mapped to file names through the archives'
  tables): walking, 60 s: tiles 916 KiB, the player's sprites 602, monsters' 440,
  missiles and overlays 257, sounds 182. The fight, 40 s: monsters' sprites 2,044 KiB,
  sounds 770, the player's 618, tiles 447, missiles and overlays 187. Sprites are 58%
  and 70%. A sprite file is small: a Fallen's 46 files are 745 KiB, the Sorceress's 43
  are 760 KiB. Monsters' DCCs are stored uncompressed in d2data.mpq; the player's are
  compressed (Storm reads a sector table for each open handle before the data).
- **Why the 2026-12-04 attempt lost auras**: `GFXUTIL_GetOverlayFrameDelay` asks for an
  overlay's sprite once, for its length, and gives it one frame of life when told "not
  loaded". The game never draws a sprite that isn't ready (its own background loads
  are waited for when the draw comes), so "not ready" is only safe where the question
  is asked again every frame: in the world draw.
- **What it does now** (`overrides/sprite_async.cpp`; a file `sprite-wait` turns it
  off): inside `ViewDraw2`, a request for a sprite that isn't in the sprite cache is
  worked out before the game sees it, the way the game would (header entry, hash, the
  direction's bytes), and its file is read by a loader thread through Storm: whole if
  it is 64 KiB or less (every facing of that layer and its header in one read), else
  the one direction. The request answers "not loaded" until then; the draw paths draw
  nothing and ask again next frame. When the bytes are in, the game's own load runs
  and its read is handed them (the read wraps in `dcc_timing.cpp`); the decode is on
  the drawing thread as always. Nothing half-loaded is in the game's cache. Files stay
  held, up to 512 KiB, least recently asked-for out: the player turning, or a sprite
  decoded again after the sprite cache dropped it, reads nothing. Requests outside the
  world draw load at once as before.
- **One direction a read first, then whole files**: per direction it was 148 reads of
  1.3 KiB at 44 ms each in the first 250 frames, half of them dropped unclaimed (the
  player had turned); whole files: 37 reads, 611 KiB, 3.0 s, and then none for
  stretches of 250 frames with 27-63 loads served from what was held. The marsh
  stretch: 10 frames of 80 ms and up for 750, against 20 per direction.
- **Memory, two tiers**: files are held only while the heap is roomy (the rule sprite
  blocks follow: 1.5 MB free and a 768 KiB piece left over), and the heap's last resort
  gives them back first. The five-act route showed that is rare after Act 1: with that
  rule alone the loader held nothing in 35 of 56 reports and 1,539 sprites went the old
  way. So with the heap tight only the bytes being drawn are read in the background (a
  header's 143 bytes, then one direction, a few KiB) and freed once the game has them;
  the game's own blocking load is the last fallback (under 384 KiB free). While the
  heap holds its largest block back for an act's big files it reports no room; the
  small reads go ahead then (a first version didn't, and 2,082 sprites of a five-act
  route loaded the old way).
- **Checked**: towns and field areas of Acts 1-4 by waypoint with the final build at
  PCSX2's own speed: 10,750 frames, no fault, 912 background reads (833 of them the
  small kind), 830 loads handed to the game, none the old way. Two faults of the
  tight tier found on the way and fixed: a failed read kept under the wrong key filled
  the table (new sprites stopped appearing for up to a minute), and a file shorter than
  a header's most (62-byte layer files, from Act 3 on) was queued for ever. At the
  stick's speed after an act change (tight tier): the Black Marsh, 1,750 frames, 34 of
  80 ms and up, 4.5 s waited; no run the old way on that route to set beside it. The
  route driver's five-act mode no longer gets through fights: the test save's right
  button isn't Teleport now, so it can't get back to the waypoint.
  The Linux build links (import and wrap checks pass); there the game's behaviour is
  kept (the code is EE only), so the sanitizer sweep doesn't cover it.
- **A test bench**: a file `slow-stick` beside the ELF sends the archives through the
  USB windows with 26 ms slept for every fill, and turns the IOP's sprite cache off as
  a USB boot does: PCSX2 then hitches the way the console does (the old way, the walk
  to the waypoint had 31 long frames; PCSX2's own reads gave 3).
- **Left in the hitches**: tiles and sounds, still loaded on the spot (in the new run
  the long frames are waits with no decode in them), and the first load of a game.
  Layers of one unit arrive separately, so a new unit can be drawn in parts for a few
  frames; a unit changing to an animation never seen can blink for a frame or two.

## 2026-12-05: background sprite loads on the console; files kept in the IOP; whole files in one transfer

In short: the background loads run on the real PS2 (four runs, no crash) and the owner
finds it "way better than originally", still stuttery; the stick's 520-580 KB/s is the
bound, so the work went to asking it for less: sprite files are held in 608 KiB of the
IOP and each is read in one transfer of exactly its bytes (87 ms a file to 50 in the
bench; **the last step has not run on the console**).

- **Run 1 (the 2026-12-04 midnight build), 38,500 frames, no crash.** 843 background
  reads, 816 loads handed over, none loaded the old way. But the heap stayed in pieces
  (largest free piece 523 KiB of 1.9-2.5 MB free), so whole files were never held: every
  facing was its own read of 37-69 ms for 1-2 KiB, and in a fight sprites waited about a
  second to appear (2,950 requests put off for 110 loads in 250 frames). 600 frames of
  80 ms and up in the session, 180 of them 200 ms and up; fight stretches 63-70 ms a
  frame. The owner: better than before, hard to engage monsters.
- **Why a small read costs that much**: reads go through 16 KiB windows on window
  boundaries, and Storm asks for a file a 4 KiB sector at a time (7,797 of the recorded
  run's 10,802 reads), after its sector table: a 1 KiB facing and a 13 KiB file both
  come to about two fills (26 ms each) and a seek.
- **Files in the IOP** (`backend/ps2/l2.cpp`, `iop/l2.c`: on a USB boot the ring holds
  sprite files as read, not decodes; `HSL_CONFIG` sets what it leaves free). A file is
  read whole into a buffer that lives for the read, copied to the IOP, and brought back
  (about 1 ms) when the game loads from it; a checksum guards what comes back.
  Run 2, leaving 512 KiB free: a 417 KiB ring, oldest out whatever its use, with 128 KiB
  of margin in the bookkeeping: a fight read 5.4 MB in 250 frames, the same files again
  and again (339 dropped, 148 ms a frame). Worse than run 1, and the owner felt it.
  Run 3, leaving 320 KiB (a 608 KiB ring; 340 KiB of the IOP stayed free), the ring
  followed exactly on the EE and a file in use put in again at the head: town after its
  first load read nothing; the fight's worst 250 frames were 89 ms a frame with 137
  files never seen before read (1.8 MB, 12 s of stick time), the rest 42-45 ms. The
  owner: about the same as run 1, town still stuttery.
- **In those long frames**: of 14.5 s, 6.3 s is the main thread waiting for its own
  reads (sounds, tiles, sprites asked for outside the world draw), queued on the one
  stick behind the loader's; most of the rest is not broken down.
- **Arriving in the Black Marsh by waypoint is about 29 s** (three frames of 13, 9 and
  7 s), the same in runs 2 and 3: the area's tiles and the rest, read on the spot.
- **Data over ps2link's `host:`** (a file `net-data`: the archives through the same
  windows, no stick): 900 KB/s, 1.5 times the stick, and ps2link runs out of file
  descriptors with every archive open (the character list came up empty: the saves
  could not be opened). Not a faster medium to test with; dropped.
- **Whole files in one transfer** (`hs_file_span`, `backend/posix/files.cpp`): the
  loader takes the file's place in its archive from Storm's open-file record and the
  first read that lands there fetches exactly the stored bytes, the file's other reads
  copying from that. In PCSX2 at the stick's speed (the bench sleeps 8 ms + 1.125 ms a
  KiB for it): 27 ms a file for the transfer, 50 ms a file for the loader in all (87
  before), on the same route. The console will say what a transfer of 13 KiB really
  costs (`whole files in one transfer` in the frame log).
- **Where this leaves the stick**: three builds got from "unplayable" to "can move
  around". Left to take: the game's own reads ahead of the loader's, sounds and tiles in
  the background. None of it makes 550 KB/s fast: an area is 7 MB and a fight wants
  megabytes it has not seen, with no memory to read them ahead into.

## 2026-12-05 (later): what the stick really costs; a profile from the console; three ideas measured

In short: the console's own numbers replaced my model of the stick, and a profile of a
fight there shows the EE idle 53% of the time, waiting for the stick, with no function
over 3.5%: the fight is short of data, not of CPU. Whole-file reads are now aligned
(56 ms to 42 for the transfer, 84 to 66 a file in all); the owner felt no difference.

- **The one-transfer read ran slower on the console than in the bench**: 50-58 ms for a
  ~15 KiB file where the bench slept 27. The bench's model (8 ms + 1.125 ms a KiB) was
  one measured point, 16 KiB aligned, stretched to other sizes.
- **`stick-test`** (a file beside the ELF; `backend/ps2/main.cpp`): reads straight from
  the driver at eight sizes and six alignments, 8 each at random places in d2data.mpq.
  The owner's stick on the SCPH-70002, mean ms a read:

  | | 512 B | 2 KiB | 4 KiB | 8 KiB | 12.7 KiB | 16 KiB | 32 KiB | 64 KiB |
  |-|-|-|-|-|-|-|-|-|
  | offset on 16 KiB, buffer aligned | 20 | 13 | 17 | 16 | 35 | 34 | 53 | 96 |
  | offset on 512, buffer aligned | 17 | 13 | 21 | 22 | 31 | 33 | 55 | 104 |
  | offset odd, buffer aligned | 20 | 15 | 26 | 33 | 43 | 48 | 76 | 135 |
  | offset on 16 KiB, buffer + 4 | 18 | 13 | 17 | 32 | 37 | 43 | 72 | 134 |

  So a read at a new place is about 12 ms + 1.35 ms a KiB when both the offset and the
  buffer are aligned, and 30-40% more when either isn't. In a row, 16 KiB is 22 ms
  (16 x 16 KiB in 353 ms; 256 KiB in one read 352 ms: 725 KB/s). The bench's
  one-transfer sleep now follows this.
- **Aligned** (`hs_file_span`: the start down to 512, the buffer on 64): 42 ms a
  transfer on the console, 66 ms a file for the loader in all. About 24 ms of each
  file's read is not the transfer and not yet explained (the same in the bench: 61 ms a
  file for 33 of transfer).
- **A profile from the console** (`-DHS_PS2_PROFILE=ON`; every bucket now goes to
  `prof.bin` beside the ELF and `tools/port/prof-report.py` names the functions; over
  ps2link only the last report survives, appending doesn't work there). The fight, 250
  frames in 38.7 s: 53.4% of samples outside the program (the EE idle); memcpy 3.5%,
  the SPU2 encoder 2.4%, WaitSema 2.0%, ADPCM 1.7%, nothing else over 1.2%. In that
  stretch the loader read 354 whole files (5.3 MB, 14.9 s of transfers) into a 608 KiB
  ring, the windows filled for 8.2 s more, and the main thread waited 8.8 s for its own
  reads. The profiler build's memcpy/memset caller counts are their own switch now
  (`HS_PS2_PROFILE_MEM`): with those wraps linked, Storm's first packed read from
  d2exp.mpq fails (not understood); and the old `build-ps2-osprof` had a compiler
  launcher set that bypassed the LWR fixup.
- **One facing at a time, tried and dropped**: reading just the facing asked for (2-4 KiB,
  13-17 ms) and keeping facings in the ring. Units turn: the bench route that reads 105
  whole files read 820 facings, 99-130 long frames for 64. The plumbing stays (a part of
  a stored file is read as its 4 KiB sectors in one transfer; of a packed file, each of
  Storm's reads as asked), used for files over 64 KiB.
- **Storm's read budget, switched off, no change in the bench**: Fog sets 256 KiB/s in
  16 KiB chunks, which makes Storm's I/O thread leave 62 ms between queued reads. Off
  on small-RAM targets (`storm_stream_pace.cpp`; a file `storm-budget` keeps it):
  60 ms a file either way in the bench. Not yet run on the console.
- **Where that leaves it**: on this stick a fight asks for megabytes in seconds and gets
  550 KB/s; the cache is too small for what a fight touches and there is no memory for a
  bigger one. What is left is less demand (fewer facings, the parked idea), a faster
  medium, or accepting hitching when new monsters appear.

## 2026-12-06: eight console runs; the log itself was town's hitching; what a fight's time is

In short: the big hitches in town were the port's own log, written to the host a line
at a time on the game's thread (170-490 ms every 250 frames down to 68-92 on the
console; the owner: "SIGNIFICANT improvement in town"). A replayed sound went from
12.5 ms of the main thread to 11 us. Fights are still rough: measured on the console
they are about 40 ms of work a frame plus 30 of waiting for the game's own reads.

Yesterday's entry blamed the stick for everything. Half of a fight's slow-frame time
on the console turned out to be in none of the things the frame log counted, so the
day went on measuring instead of guessing, a console run for each question.

- **Replayed sounds played where they are kept.** A sound that plays again was copied
  from the replay store into its voice's ring through the RPC buffer, with 0.74 s of
  silence behind it: 17 KiB through the SPU2 for a 4 KiB sound, 12.5 ms of the main
  thread on the console (6.8 in PCSX2), 364 times in 22 s of one fight and 1.4 s of
  every 10 in town. SPU2 transfers cost by the byte (about 2 ms for 4-9 KiB in PCSX2;
  doing the copy on the IOP, our own wait for the transfer, and one write for sound and
  silence all changed nothing). Now the voice is pointed at the store entry, as a
  voice on a kept loop is (`hs_audio_store_put`, `Voice::shot`); the entry's last block
  carries flag 1, which ends and mutes the voice on the hardware; the play position of
  such a voice is the clock's; the store never writes over an entry a voice points at.
  11 us a replay on the console, 791 replays in 175 ms. **It was not listened to in those runs** (the owner had the sound
  off, which this entry first got wrong). The first listen, later the same day: music
  plays, item drops sometimes, spells and characters make no sound. Replays from the
  store are the suspect (386 of them in that run) along with the skipped first plays
  below; not yet looked into.
  It did not change how the game felt.
- **An unaligned access done in software costs 1.6 us** on the console (2,000 timed at
  boot, `hs_unaligned_selftest`): the fight's few hundred a frame are nothing.
- **Locks, critical sections and IOP calls** on the main thread, timed by call site
  (`hs_block_note_held`; `-Wl,--wrap=SifCallRpc`): 2.3 s of 55 s of unexplained
  long-frame time. Not it.
- **The EE's idle time, measured** by a thread below every other that only reads the
  cycle counter (`idle_counter`, backend/ps2/video.cpp): in the frame report and on
  every long frame's line. Town: 25 ms of work in a 40 ms frame. A fight window of 250
  frames at 72 ms: 40 ms of work, 32 idle. With that thread running, the profiler's
  "outside the program" is gone (idle samples land in `idle_counter`).
- **The profile of that fight window**, by kind, as a share of the EE's busy time:
  drawing 23%, kernel calls (semaphores, timers, thread switches) 16%, memcpy/memset
  15%, game logic 10%, sprite decoding 10%, streamed sound 9%, file unpacking 6%,
  logging 2%. No function over 5.1% (memcpy). PCSX2 runs the same fight at 40 ms a
  frame: its timing does not show this.
- **The log.** Each line was a write to `host:hs.log` and a second to stdout, on the
  thread that logged it: about 5 ms a line over ps2link. The frame report every 250
  frames was a 170-250 ms hitch (466 ms every 2,000 frames); 77 of a quiet stretch's
  171 long frames were on report frames and most of the rest on whole seconds. Lines
  now gather in the RAM ring and a thread above the main thread writes what has
  gathered twice a second in one write (`host_writer`, backend/ps2/main.cpp; a file
  `log-lines` beside the ELF keeps the old way, for a hang's last lines). Town's worst
  frame in 10 s: 68-92 ms. What is left there: single frames of 83-140 ms, mostly
  idle, a few every 10 s, cause not found.
- **What the main thread waits for in a fight**, by file (the frame report's "main
  thread's file reads by kind", `hs_main_read_note` in dcc_timing.cpp): walking onto
  new ground, ground tiles read one at a time (`.dt1`: 180 reads, 8.5 s of a 26 s
  window, 47 ms each where a window fill is 25); in a fight, sounds on their first
  play (`.wav`: 18 reads a window, 68-200 ms each), animation tables (`.cof`, 75 ms),
  and a sprite's 15-byte header now and then (110 ms). Once an area's tiles and
  sounds have been met, a window runs at 42 ms a frame.
- **The sprite loader standing aside for the game's own reads, tried and dropped**:
  nothing new started in the loader while the drawing thread was in a read or within
  60 ms of one. In the bench it never once had to wait: the loader starts a file the
  moment the drawing thread asks for a sprite, and the drawing thread's own read comes
  later in the frame and finds that file's transfer already under way.
- **A sound's first play no longer reads its file on the drawing thread** (not yet run
  on the console). GAME/Sound.cpp asks `SOUNDHDR_LoadSoundFile` with force for a sound
  about to play that isn't loaded; `overrides/sound_spu_cache.cpp` now asks without, as
  the game does for an `Async_Only` row: the file is read in the background, that play
  is skipped, and the next finds it loaded. Room is made first with the eviction's
  second pass, as a forced load makes it (without that the cache filled, every load
  was refused and nothing played: 351 plays skipped, 2 sounds heard). Stick-speed
  bench: the drawing thread's `.wav` reads 6.7 s (82) to 0.12 s (4); in-play long
  frames 139 to 47-72. The price: 131 first plays skipped against 518 sounds played in
  one bench, several asks for some sounds (a file loaded but not yet played is the
  first to go when the 256 KiB cache needs room). A file `sound-wait` beside the ELF
  keeps the game's way. To do if it is kept: convert a file for the replay store when
  its load completes, so it doesn't wait in the cache for a second play.
- **The last run of the day, with that in**: once an area's tiles were in, three
  windows of 250 frames ran at 51-52 ms a frame with the EE idle 1.1-1.2 s of 13:
  about 47 ms of work a frame and almost no waiting. The owner: no better, "the
  gameplay is bad enough", leave sound alone. A fight on the console is now short of
  CPU first: the frame's work has to come down from 47 ms to under 40 before removing
  waits shows.
- **The frame sent to the GS as it lies** (backend/ps2/video.cpp; a file `frame-copy`
  keeps the old way): the game's 640x480 buffer goes up directly (buffer width 640,
  300 KiB) instead of a 307 KiB memcpy into the 1024-wide texture and a 512 KiB send,
  every frame. On the console the fight's three windows after it: 38, 44 and 39 ms of
  work a frame (47 in the run before; different fights, so that is a direction, not a
  measurement). The owner: feels the same.
- **One halt on the console, not explained**: on the way into the game a string table
  failed its checksum after being read (`strtable.cpp`, Fog halt line 206), in a run
  that never reached the new frame code. The next boot of the same build was fine. The
  first read known to come back wrong in 17 console runs; nothing else checks reads, so
  it may not be the first. Suspects: the stick, or the log's writer thread writing to
  the host while the game reads.
- **Where the day leaves it** (the owner: "moving a needle, not a truck"): town went
  from big hitches to small ones; a fight is 38-47 ms of work a frame against a 40 ms
  budget, plus waits on a 600 KB/s medium for tiles and sprites. No single fix found
  today is worth more than a few ms. The large levers are a faster medium (SMB or UDPBD
  over the Ethernet already plugged in, MX4SIO, a laid-out disc: none measured),
  sprites and walls drawn by the GS (drawing is 23% of the work), and fewer facings.

## 2026-12-06 (later): ground tiles read ahead of the player

In short: a room's tiles are read by a background thread when the player comes within
6 tiles of it, and the arrival rooms' tiles before the first frame after a load. On the
console the main thread's tile reads while walking went from 8.5 s in 26 to under 1 s;
the owner: "genuine improvement. Still not perfect."

- **Why**: the game reads a tile's pixels at its first draw (`SPRITECACHE_AllocEntry`:
  open, seek, read, close; 47 ms each from the stick), so walking onto new ground was a
  hitch a tile.
- **What** (`overrides/tile_prefetch.cpp`): the rooms kept by `tile_library_trim.cpp` are
  scanned once their tile arrays exist (`InitTileData` is too early: it only loads
  libraries). For a room within 6 tiles of the player, each wall, floor and roof tile not
  in the cache is queued. A thread above the main one reads them in file order, holding
  at most 192 KiB unplaced. The drawing thread puts up to 8 a frame into the game's own
  tile cache by calling `SPRITECACHE_AllocEntry` with the read answered from memory
  (`hs_file_feed`), after checking the tile's library is still loaded. After a load gap
  it waits up to 8 s for the queue to empty before the first frame. A file `tile-wait`
  beside the ELF turns it all off.
- **The range matters**: every tiled room filled the 2 MB tile cache to 99% and pushed
  out what was on screen; 14 tiles still too much; at 6 the cache sits at 52-74%.
- **Bench** (PCSX2, `slow-stick`, same route): long frames in play 59 (14.4 s) to 29
  (6.9 s); main-thread `.dt1` reads in play about 9.8 s to 2.8 s; loading freezes 34 s
  to 44 s in all.
- **Console** (run 18, the game load, a waypoint, a walk): 197 tiles (1.4 MB) placed in
  3.7 s at the first loading screen and 108 in 2.3 s at the waypoint; 8 of 381 queued
  tiles were drawn before they came. Main-thread `.dt1` reads in the six play windows:
  788 ms (9 reads of ~20 KiB each), 34 ms, and none in the other four. The two windows
  holding a load still have 124 and 76 `.dt1` reads on the main thread (2.4 s each):
  those are inside the loading screen, where the reader could take them too.
- **What is left in that log**: 117 frames of 80 ms and up in about 2,500. Outside the
  loads they are 80-300 ms and mostly not reads: "the rest" 50-110 ms with the EE idle
  for half of it, and waits of 40-540 ms on sprites arriving. Sprite headers (`.dcc`,
  `.dc6`), `.cof` and `.ds1` are the main thread's remaining reads in play.
- The Linux build (`build-linux-nodbg`) links with these changes.

## 2026-12-06 (night): a big fight profiled on the console: 50-64 ms of work, nothing over 4%

In short: with a large pack the EE is busy 50-64 ms of every frame (89 in one fight of
22 monsters) against a 40 ms budget, and no function is over 4% of it. Rationing the
background unpacking did not help and is off; the hot drawing files are built -O2.

- **The first 15 s after arriving** (run 18) were 61 ms a frame with the EE busy 80-100 ms
  in the long ones and little waiting. Suspected: files unpacked in one go above the
  drawing thread. Every archive read is unpacked by Storm's I/O thread, whoever asks
  (found by counting calls by thread; the loader and tile reader never unpack). It is
  now timed (`overrides/storm_decompress.cpp`, also SFile.cpp's calls to PKWARE explode
  through a reference wrap): in the frame report and each long frame.
- **Rationing it** (6 ms a frame, then asleep until the next frame, never while the
  drawing thread is in a read of its own): run 19, a fight of about 22 monsters, 120 ms
  a frame, 89 ms of it work; unpacking was 2-30 ms of long frames of 80-200, and a sprite
  file's read took 123 ms where it was 35-58. Off by default; a file `bg-ration` turns it
  on. The PCSX2 bench gave 21 and 55 long frames for the same build in two runs: it
  cannot judge a change like this.
- **The profiler's file** held only its last report: ps2client's `host:` starts a
  reopened file from nothing whatever O_APPEND says. Opened once now. One console run
  was wasted on it.
- **The profile** (run 21, frames 751-1250, 34,774 samples, 18% idle), share of busy
  time: software drawing 21% (D2gfx 10.2, sprite blits 5.6, light map 3.0, view 1.3),
  libc and kernel 15% (printf about 3), D2Common 9.0, D2Client 7.6, memcpy 7.4, sprite
  cache and codec 6.3, Storm 6.1, the background loader's own bookkeeping 4.7
  (`find` 1.5, `sum_of` 1.1, plus the look-ahead's path building in D2CMP), the
  controller overlay 2.9 (the target glow, a pixel at a time), WaitSema 2.7, the rest
  under 2.5 each. The profiler's memcpy caller counts read 0 calls: not working.
- **-O2 for the hot drawing files** (`cmake/port.cmake`: FastCmp, CelCmp, LightMap,
  D2GfxHelperStrc and explode with inlining; D2GFX, GAME/View and GAME/Draw without):
  9.5 KiB of text. Run 22: fight windows 45-54 ms of work a frame (run 21 with the
  profiler: 50-64; the fights differ, so no gain is claimed). The owner: walking felt
  better, fights still choppy, slightly better maybe. A menu frame is 25 ms of work.
- One PCSX2 boot of this build stopped early in start-up (the log ends at the MPQ
  indexes); the next boot of the same ELF and the console run were fine. Not explained.
- **Next**: the loader's bookkeeping, the glow, printf in the frame path; then sprites
  and walls on the GS.

## 2026-12-07: the once-a-second stutter was the live-input file

In short: the game's thread opened and read `host:live.txt` once a second
(`tools/port/live.sh`'s channel). Nothing in PCSX2; 45-65 ms over ps2link. Not read on a
console boot now: frames over 50 ms in a still window went from about 10 in 250 to 0-5.

- **Found** standing still in town (run 23): a frame of 84-111 ms at every multiple of
  25 frames, the EE idle for 47-64 ms of it, no read, wait, lock or IOP call recorded
  (a plain `fopen` on `host:`). These were the "single mostly-idle frames of 83-140 ms,
  cause not found" of 2026-12-06, and they fell in walks and fights as well.
- **Fix** (`backend/ps2/main.cpp`, `video.cpp`): a boot with its data on the stick
  (`usb-data`) doesn't poll; a file `live-input` beside the ELF turns it back on.
- **Run 24**: the menu's worst frame 45 ms with none over 50 in each 250 (was 1-6 over,
  worst 100+); town standing 40.0 ms, worst 65, 5 over 50; of 97 long frames in play 7
  fall on multiples of 25 (chance).
- **-O2 and inlining for the port's own frame-path files** (`cmake/port.cmake`; 20 KiB of
  text): runs 23 and 24, fight windows 42-55 ms of work a frame, as before: no gain
  shown. Kept (no cost found either).

## 2026-12-07 (later): a freeze mid-fight: gsKit copied every frame into a 300 KiB block

In short: `gsKit_texture_send` sends by reference only whole blocks of 32,767 quadwords;
anything smaller it copies into a packet it allocates. The 640x480 frame was a 300 KiB
memalign and copy every frame, and in a fight with the heap in pieces it failed and
gsKit stored through null. The frame and the tile textures now go by reference from a
fixed packet. Also: the loader's look-ahead skips requests known to be in the cache.

- **The freeze** (run 25): `heap: failure 1: memalign(300 KiB) ... 2970 KiB free, largest
  free block 261 KiB`, asked for 307,344 bytes (the frame plus nine quadwords of tags),
  from `gsKit_texture_send` under `hs_video_present`; then a TLB miss on a store at
  0x20 in the same function. Read from the disassembly (the image has no gsKit source):
  the packet is `packets*3 + 9 + remainder` quadwords, the remainder inline. Yesterday's
  "frame as it lies" (640 wide instead of the 1024x512 texture, which is exactly one
  block) is what put the whole frame in the remainder.
- **The fix** (`backend/ps2/video.cpp`, `send_by_reference`): a fixed packet of BITBLTBUF,
  TRXPOS, TRXREG, TRXDIR, then an IMAGE tag and a REF tag per block, TEXFLUSH; no
  allocation, no copy. Used for the frame and for the ground tiles' textures (which fell
  back to gsKit's copy when unaligned). The 1 KiB palette still goes through gsKit.
  Checked by eye in PCSX2 (town: ground, sprites, panel right).
- **The look-ahead's memo** (`overrides/sprite_async.cpp`): a request the look-ahead
  found in the sprite cache is remembered with its hash bucket; while no entry has left
  that bucket (`GFX_UnlinkCacheEntry` and `GFXHASH_InitHashTable` wrapped), the next draw
  of it skips the name, path and header work. 58-78 skipped a frame in the bench and on
  the console (13,000-18,000 in 250 frames); no halt in the bench's fight route.
- **Run 26** (no freeze; a fight of about 10 monsters): 35-48 ms of work a frame,
  frames averaging 43-56 ms, 22-83 frames over 50 ms in 250. Runs 22-24 were 42-55 ms of
  work and 53-69 ms frames, with other fights, so the gain is likely but not proven.
- **Open**: the tile cache sat at 78-98% in these fights (52-74% walking): the tile
  read-ahead takes heap a fight wants. The palette upload can still fail the same way
  as the frame did if a 1.2 KiB request ever finds no room.

## 2026-12-07 (evening): the lock-ups at the start of a fight were overlays loaded to count their frames

In short: putting a spell effect or aura on a unit loads its whole sprite on the game's
thread to learn its frame count (100-450 ms from the stick, again after every
eviction). The count is remembered per overlay id now: slow overlay reads on the
game's thread went from 8 in 8 report windows to 0 in 8.

- **Found** by a backtrace on the main thread's reads of `OVERLAYS\*.dcc`
  (`hs_main_read_note`, dcc_timing.cpp): `GFX_AddOverlayToUnit` ->
  `GFXUTIL_GetOverlayFrameDelay` -> `SPRITECACHE_GetOrLoadSprite`, outside the world
  draw, so the background loader's look-ahead (which only acts inside it) let it by.
  The look-ahead's exits were counted first (`sprite look-ahead: N not put off, why`):
  the only one taken was "bytes in". The owner's report: the first few seconds of a
  fight lock up, then it eases.
- **Fix** (`overrides/overlay_frames.cpp`, a wrap): the first answer for an overlay id is
  kept; later asks return it without touching the sprite, and the draw's own request
  goes through the background loader. The first use of each overlay in a session still
  loads the old way (HolyFreeze: 30 ms header, 88 ms body, once).
- **Run 29**: no overlay among the main thread's slowest reads; its `.dcc` reads in the
  four fight windows 0, 0, 417 ms (7), 0 (run 26: 392-726 ms in each). Fight windows
  41-49 ms of work a frame, frames averaging 48-56 ms.
- **Still read on the game's thread in a fight**: item-drop pictures (`items\flp*.dc6`,
  3-9 a window at 40-150 ms), some of the player's own layers (`CHARS\SO\TR\*.dcc`,
  150-170 ms), `.ds1` presets when new rooms are made (50-200 ms). The trace now
  watches the first two.
- Two runs were wasted by a build that failed to compile and was staged anyway (the
  build's result was not looked at): the staging step now checks a string of the
  change is in the ELF.
- The owner also reports monsters and spells half appearing: units drawn while their
  layers are still arriving, since sprites load in the background (2026-12-04).

## 2026-12-08: item-drop pictures read in the background; an overlay's length kept between sessions

In short: an item dropping no longer reads the stick on the game's thread, and a spell
effect's first use in a session no longer loads it just to count its frames.

- **Item drops.** `items\flp*.dc6` went past the background loader as "not a DCC"
  (run 30: 256-1,602 such requests a window, each new picture a 24-byte header read and
  a 3-7 KiB body read on the game's thread, 30-115 ms each). The game loads them down
  the same path as a DCC (`SPRITECACHE_LoadDCC` reads 24 bytes and a pointer a frame,
  then `SPRITECACHE_LoadCelFileAndCache` reads the direction at line 0x379), so
  `hs_sprite_defer` now takes a DC6 under `\items\`: the file is read whole by the
  loader, the header reads are fed from it (only when all 24 + frames x 4 bytes are
  there), then the body. Other DC6s are left to the game. Console run 31: the one drop
  in it was loaded that way, no `flp` read on the game's thread.
- **Not all of them yet**: in PCSX2 benches one or two item headers were still read on
  the game's thread with no exit counted in the look-ahead, so from a request outside
  the world draw (the look-ahead only acts inside it). Not traced yet.
- **Overlay lengths.** The first ask for each overlay id still loaded the sprite:
  timed in the wrap, 53-185 ms each, 8-11 of them in a bench fight; on the console
  65-122 ms for a header or body (IceCastNew03, Gleam, IceExplode in run 31). The
  answers are now written to `overlay-lengths.bin` in the save folder (4 KiB; by a
  thread of its own, 5 s after a new one) and read at the first ask. Second bench run
  with the file: 11 known at start, 1 loaded. `fopen` could not open the file on
  `host:` where `open` could; not looked into.
- **What a fight on the console still reads on the game's thread** (run 31): monster
  animation tables (`MONSTERS\..\COF\*.COF`, 67-117 ms each), `palshift.dat` (81 ms),
  `.ds1` presets (82 ms), a stray `.dt1`. The long frames there are these waits: e.g.
  363 ms with 283 waiting and the EE idle 257.
- The read trace (`main thread read:`) now watches item pictures, `.ds1` and player
  layers after the character list's.

## 2026-12-08 (later): a monster's sprite files asked for when it comes into range

In short: the files a monster will need are read before it is on screen, not when it
is first drawn; not yet run on the console.

- **Why.** Console run 32, a pack coming on screen: the background loader read 75-187
  files in a 250-frame window (1.7-1.9 MB, 8.4-17 s of reading, about 110 ms a read),
  and the game thread's own reads queued behind them at 130-220 ms each. 44 long frames
  in the fight, 3.1 s of them waiting. The start of a fight is short of stick.
- **What.** The client's own preload is put back in another form
  (`sprite_precache_off.cpp`): when a monster comes into range
  (`ANIM_ResetMonsterFrameCache`), `GFX_AsyncLoadUnitSprites` (globalized) is run for
  modes NU, WL, A1 and GH with `hs_sprite_prefetching` set, and
  `SPRITECACHE_GetOrLoadSprite`'s wrap answers each layer by asking the background
  loader for its file (`hs_sprite_prefetch`) and saying "loaded". Nothing is decoded
  and nothing is read on the game's thread but the mode's COF. Once a class every 4 s.
  Jobs asked for this way are read after everything asked for by the draw. A file
  `monster-wait` beside the ELF turns it off.
- **PCSX2 `slow-stick` bench**: 214 files asked ahead; sprite-frames spent waiting
  1,748 (2,750 and 6,919 in the two runs before it); loader reads 356 (230, 257), so
  some of what is read ahead is not used; long frames 26 (31, 29; the bench varies
  21-55). No halt.
- **Not done**: the COFs are still read on the game's thread, now at range entry;
  a file over 64 KiB gets only its header ahead (its facings need the header first).

## 2026-12-08 (evening): a big fight reads the same sprite files again and again

In short: measured on the console, over half of a heavy fight's sprite reads repeat a
read made within the last minute; the fight needs more than memory holds.

- Run 33 (range-entry prefetch on): the owner felt an improvement; monsters and spells
  still flicker in and out. Fight windows 44-53 ms a frame, the EE idle 12-20%, the
  game thread's own reads 0.2-1.2 s in 10 s; the loader read 2-2.7 MB in every window
  and dropped 117-169 files for room.
- Run 34, a heavier fight (frames 61-78 ms), with a count of repeats
  (`sprite reads: N asked for again within a minute`): by window, 65 of 261, 129 of
  304, 164 of 276, 124 of 209, 32 of 48; most asked by the draw, not the prefetch.
  The sprite cache was full (2,414 of 2,560 KiB, 384 sprites evicted) and the IOP's
  608 KiB of held files turned over (up to 274 dropped a window); 20,000-26,000
  sprite-frames a window spent waiting, which is the flicker.
- So reading earlier is not enough: what a fight shows does not fit in 2.5 MB decoded
  plus 608 KiB of files, and each thing pushed out costs a 50-110 ms read to bring back.
  Memory that could go to sprites, from the same run's owner list: raw data tables
  2,070 KiB (DataTbls.cpp:2095), the tile cache 2,048 KiB, string tables 1,157 KiB, the
  sound table 651 KiB, AnimData 557 KiB.

## 2026-12-08 (night): lvlprest packed, the sprite cache 2,816 KiB; GS uploads counted by kind

In short: 313 KiB of a cold table given to sprites; the GS texture churn in fights is
blended sprites' frames, and a share of their own made it worse.

- **lvlprest.txt's table** (`overrides/lvlprest_compact.cpp`): 1,091 rows of 432
  bytes, 460 KiB, read only through `TXT_LvlPrest_GetLine` and
  `TXT_LvlPrest_FindLineByLevelId`. Packed at the first ask (zero runs counted) into
  147 KiB and the table given back; a row asked for is unpacked into its own block and
  kept (32 rows, 13 KiB, in the bench route). The other raw tables (monstats, skills,
  missiles, objects) are indexed directly all over the generated code: not this way.
- **The sprite cache and its arena are 2,816 KiB** (2,560). PCSX2 bench: no halt,
  heap room at its lowest 1,657 KiB free. Not yet run on the console; Act 4's town is
  the place it ran out before (2026-11-28) and has not been rerun.
- **GS texture pool.** In run 34's fight it took 2,253 uploads in 250 frames. The pool
  holds floor tiles (32 KiB each) and blended sprites (modes 0-3: every frame of a
  spell effect is a texture). Tried: a 448 KiB share for sprites, so they could not
  push the floor out. In the bench the steady set of blended sprites is a little over
  that and it turned over 750 textures in every 250 frames where the shared pool turned
  over 0-4. Taken out; the pool is shared, least recently drawn out, as before. The
  report now counts floor-tile uploads apart, and the console will say whether the
  floor is being pushed out at all.
- `hw_ground` looks for the tile's texture before asking the tile cache for its
  pixels: a floor tile on the GS is no longer touched in main memory. Tile reads on
  the game's thread in the bench are unchanged by it (181 and 23 against 181 and 38).

## 2026-12-10: where the stick's time goes in a fight; the tile cache's memory tried for sprites again

In short: in a big fight the stick is busy 80% of the time, half of it on things that
are not sprites; moving 768 KiB from the tile cache to the sprite cache halted on a
fragmented heap after nine minutes in PCSX2 and is out again.

- **Run 35** (the 2,816 KiB sprite cache, a big fight, frames 74-105 ms): repeats
  132 of 315 and 197 of 314 reads, as before. About 530 different sprite files asked
  for in under a minute, some 5 MB; 3.4 MB is held. GS uploads: 36-65 floor tiles a
  window against up to 1,770 sprite frames: the floor is not being pushed out.
- **The stick, one 18.4 s window of that fight** (from the frame report, no new
  measurement): file reads by all threads 14.7 s. Sprites: 254 reads, 2,904 KiB,
  7.8 s, 30 ms each, which is what the stick does for 11 KiB (stick-test: 12 ms +
  1.35 ms a KiB). The rest: 271 fills of the 16 KiB read windows, 6.9 s: the tile
  read-ahead (59 tiles, 4.2 s), the game thread's own tiles (18, 1.6 s), sounds on
  their first play. So a sprite read is not slow, it waits its turn: the loader's
  57 ms a read is 30 of reading and the rest queueing behind tiles and sounds.
- **The owner's question: the ground is on the GS, why keep its tile cache?** With
  `hw_ground` no longer touching a tile that is on the GS (2026-12-08), tried again:
  `HS_GS_TILE_MEMORY_TO_SPRITES_KIB` 768 (tile LRU 1,280 KiB, sprite cache and arena
  3,584). Act 1 bench: fine, 20 long frames, the LRU at 99%. A longer session
  (14,000 frames): `malloc(82 KiB)` failed with 1,578 KiB free and no piece over
  79 KiB, Fog halt. The same end as on 2026-12-03. The arena is reserved whole while
  the tile LRU only gave up what it was not using (it was at 71-80% of 2,048), so the
  heap lost about 450 KiB. Back to 0.
- The five-act route (`drive.py acts`) did not get past Act 1 in two tries today (it
  could not walk back to the waypoint; once it saw no waypoint at all), so **the
  2,816 KiB sprite cache has still not been run through Act 4**. A long fight soak
  did not run either (the script stayed in town).
- The bench scripts lived in the session's scratch folder and were cleaned away;
  recovered, and kept in `~/.hellstation-bench/` (bench.sh, walk.py, toact1.py).


## 2026-12-10 (later): a sprite pack: a monster's animation cut by facing, one read a facing

In short: with `hellstation.pak` on the stick the PCSX2 bench read 1,255 KiB of
sprites from the stick in 110 reads where it read 1,894 KiB in 139, and nothing twice
that it had read in the last minute where 33 reads were; not yet on the console.

- **What the console's numbers said first.** Run 35's big fight: 254 sprite reads,
  2,904 KiB, 7.8 s. At 12 ms to start a read that is 3.0 s of starting and 4.7 s of
  bytes (1.6 ms a KiB). So putting a monster's files next to each other and reading
  them in one go, as the handover proposed, would save at most the 3 s, and a Fallen
  is 81 files and 1,231 KiB where the IOP holds 608. The bytes are the larger part,
  and most of them are not wanted: the game draws one facing, and a file up to 64 KiB
  is read whole (eight facings) so that the 12 ms is paid once.
- **The pack** (`tools/port/make-packs.py`, `docs/port/packs.md`): an animation (token,
  mode, weapon class: `FANUHTH`) is a head and a run for each facing; a run is that
  facing of every layer and armour variant, side by side. A Fallen standing is 13 KiB a
  facing where its four files are 108 KiB. Every monster in monstats.txt: 207 tokens,
  1,128 animations, 163 MB, written in 15 s from the user's own MPQs; the index held
  in memory is 13 KiB. The tool has its own MPQ reader (PKWARE's implode for the
  COFs; the DCCs are stored as they are).
- **In the loader** (`sprite_async.cpp`, "Sprite packs"): a header request is answered
  from the animation's head; a facing request reads the facing's run and puts each
  file's part in the IOP's ring as the job it would have been, so a monster's other
  layers are in before they are asked for. Job slots 320 to 640. `packs-off` turns it
  off; `pack-check` compares each piece with the archive's bytes.
- **PCSX2, the Act 1 bench at stick speed, one build, pack off then on:**

  | | pack off | pack on |
  |-|-|-|
  | sprite reads from the stick | 139, 1,894 KiB, 4.4 s | 34 + 76 from the pack, 1,255 KiB, 3.1 s |
  | the loader's time on its jobs | 9.4 s | 2.5 s |
  | reads repeating one of the last minute | 33 (21 by the draw) | 10 (5 by the draw) |
  | sprite-frames spent waiting | 549 | 513 |
  | long frames | 17 | 23 (the bench varies 21-55) |
  | pieces checked against the archive | | 4,583, none wrong (a run of its own) |

  The 647 KiB still read from the archives are the player's layers, missiles, overlays
  and objects: not in the pack yet. The bench is a small fight; what a big one does is
  for the console.
- **Monster COFs from the pack** (`hs_pack_cof`, from the whole-file load wrap): one
  read of a KiB or two on the game's thread in place of the archive's 67-220 ms.
  **Not exercised**: the bench's seven COF reads were all the player's
  (`CHARS\SO\COF`), so the line `sprite pack: N COFs` has never printed.
- **Tiles give way to sprites on screen** (`tile_prefetch.cpp`, `hs_sprite_urgent`):
  the read-ahead waits, half a second at most, while a sprite being drawn is queued.
  It waited once in the bench: PCSX2 does not make the queue the console does.
- The Linux build had not compiled since `overlay_frames.cpp` went in (`<unistd.h>`
  against the forced Winsock declarations); it links again. The stock build links.
- For the console: `tools/port/make-packs.py --all`, then copy
  `~/d2data/hellstation.pak` to `mass:/HELLSTATION/` on the stick.
