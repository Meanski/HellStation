// PS2 backend: process entry and logging.
//
// Every log line goes into a RAM ring first (readable from an emulator with
// tools/port/pine-log.py, and dumped after a crash). Where else it goes is
// decided once, in main(): booted over host: (PCSX2's host file system, or
// ps2client over Ethernet on hardware), to host:hs.log beside the ELF and to
// stdout; booted from a disc (tools/port/make-iso.py, or OPL) with no host, to
// mc0:/HELLSTAT/hs.log in batches. The EE serial
// port gets every line too, unless it stalls (see sio_put).
// Game data is read through host: from a data/ folder beside the ELF; booted
// from a disc, from the disc, with saves and settings on the memory card in
// slot 1.
#include "Redivivus/port/platform.h"
#include "Redivivus/port/backend/ps2/crash.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <debug.h>
#include <kernel.h>
#include <libmc.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <malloc.h>
#define lseek64 lseek  // newlib: off_t is 64-bit here

// Every log line also lands in this ring, so a crash before main() (file I/O
// isn't up during static construction) or a hang can be read back out of
// emulated RAM with tools/port/pine-log.py.
extern "C" {
__attribute__((used)) char hs_log_ring[65536];
__attribute__((used)) volatile unsigned hs_log_ring_pos;
}

namespace {
void ring_append(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++) hs_log_ring[(hs_log_ring_pos + i) % sizeof hs_log_ring] = s[i];
    hs_log_ring_pos += (unsigned)n;
}

// Where lines go besides the ring. Pending until main() picks: file I/O isn't
// up during static construction, and the lines from then wait in the ring.
enum Sink { kPending, kHost, kCard, kRingOnly };
Sink g_sink = kPending;
int g_fd = -1;
unsigned g_flushed;     // ring position written to g_fd so far
bool g_hostWriter;      // the host log is written by its own thread (start_host_writer), not line by line
unsigned g_cardBytes;   // bytes written to the card's log
constexpr unsigned kCardBatch = 8 << 10;    // a card write per 8 KiB of log, not per line
constexpr unsigned kCardLimit = 512 << 10;  // then stop: the card also holds the saves
const char kCardLog[] = "mc0:/HELLSTAT/hs.log";

// A line straight into the ring (for the log's own trouble: hs_log would recurse).
void note(const char* fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
    buf[n] = '\n';
    ring_append(buf, n + 1);
}

void write_ring_to_fd() {
    unsigned end = hs_log_ring_pos;
    unsigned start = end - g_flushed > sizeof hs_log_ring ? end - sizeof hs_log_ring : g_flushed;
    // One device round trip per contiguous run of the ring, not one per byte.
    while (start < end) {
        unsigned off = start % sizeof hs_log_ring, run = end - start;
        if (run > sizeof hs_log_ring - off) run = sizeof hs_log_ring - off;
        if (g_sink == kCard && g_cardBytes + run > kCardLimit) {
            static const char full[] = "(log: the card's log is full; the rest is in the RAM ring only)\n";
            (void)!write(g_fd, full, sizeof full - 1);
            close(g_fd);
            g_fd = -1;
            g_sink = kRingOnly;
            return;
        }
        int w = write(g_fd, &hs_log_ring[off], run);
        if (w != (int)run) note("log: writing %u bytes to the log file returned %d", run, w);
        g_cardBytes += run;
        start += run;
    }
    g_flushed = end;
    if (g_sink == kCard) {
        // A card file's size lives in its directory entry; closing after every
        // batch means a crash or a pulled plug can't leave it at a stale size.
        close(g_fd);
        g_fd = open(kCardLog, O_WRONLY);
        int at = g_fd >= 0 ? (int)lseek(g_fd, 0, SEEK_END) : -1;
        if (g_fd < 0 || at < 0) {
            note("log: reopening the card's log failed (%d, %d); the rest is in the RAM ring only", g_fd, at);
            g_sink = kRingOnly;
        }
    }
}

// The EE's serial port, with a time limit. ps2sdk's sio_putc spins until the
// transmit FIFO has room, forever: on hardware the UART shifts every byte out
// at its baud rate whether or not anything is attached (about 9 ms for a line
// at 115200, which PCSX2 doesn't charge), and a UART nobody set up may never
// drain. A byte that waits over 2 ms turns the serial copy off for good.
constexpr uintptr_t kSioIsr = 0x1000F130, kSioTxFifo = 0x1000F180;
bool g_sioOff;
inline unsigned cycles() {
    unsigned c;
    asm volatile("mfc0 %0, $9" : "=r"(c));
    return c;
}
void sio_put(const char* s) {
    for (; *s && !g_sioOff; s++) {
        for (int pass = 0; pass < 1 + (*s == '\n'); pass++) {
            char c = pass == 0 && *s == '\n' ? '\r' : *s;
            unsigned t0 = cycles();
            while ((*(volatile unsigned*)kSioIsr & 0xF000) == 0x8000) {
                if (cycles() - t0 > 600000) {  // 2 ms at 294.912 MHz
                    g_sioOff = true;
                    static const char off[] = "(log: the serial port stalled; no more serial output)\n";
                    ring_append(off, sizeof off - 1);
                    return;
                }
            }
            *(volatile unsigned char*)kSioTxFifo = (unsigned char)c;
        }
    }
}

void emit(const char* prefix, const char* fmt, va_list ap) {
    char buf[512];
    int n = std::snprintf(buf, sizeof buf, "%s", prefix);
    std::vsnprintf(buf + n, sizeof buf - n - 2, fmt, ap);
    size_t len = __builtin_strlen(buf);
    buf[len] = '\n';
    buf[len + 1] = 0;
    ring_append(buf, len + 1);
    if (g_sink == kHost && !g_hostWriter) write_ring_to_fd();
    else if (g_sink == kCard && hs_log_ring_pos - g_flushed >= kCardBatch) write_ring_to_fd();
    sio_put(buf);
    if (g_sink == kHost && !g_hostWriter) std::fputs(buf, stdout);  // ps2client shows it on hardware
}

// The host log's writer. A line written where it is logged is a round trip to the
// host (and a second for stdout) on the thread that logged it: about 5 ms a line on
// the console, so the frame report every 250 frames was a 170-250 ms hitch in town
// (466 ms every 2,000), and 77 of a quiet stretch's 171 long frames were on report
// frames (2026-12-06). Lines now wait in the ring; this thread, above the main
// thread so it is never starved, writes what has gathered twice a second in one
// write and waits for the host while the game runs. A crash or a fatal error
// writes the rest itself (hs_log_flush).
uint8_t g_writerStack[16384] __attribute__((aligned(16)));
void host_writer(void*) {
    for (;;) {
        usleep(500000);
        if (g_sink == kHost && g_fd >= 0 && hs_log_ring_pos != g_flushed) write_ring_to_fd();
    }
}
void start_host_writer() {
    ee_thread_t t = {};
    t.func = (void*)host_writer;
    t.stack = g_writerStack;
    t.stack_size = sizeof g_writerStack;
    t.gp_reg = &_gp;
    t.initial_priority = 0;
    int id = CreateThread(&t);
    if (id < 0) return;
    g_hostWriter = true;
    StartThread(id, nullptr);
}
}  // namespace

extern "C" int hs_ps2_card_delete(const char* path);  // card.cpp

// Called once from main(), when file I/O works. A disc boot tries host: once
// too: PCSX2 roots it at the image's folder, and on a console without a host
// the open fails at once. A file named log-to-card there sends a disc boot's
// log to the card anyway (to test that path in PCSX2).
static void start_log(bool fromDisc) {
    bool toCard = false;
    if (fromDisc) {
        int probe = open("host:log-to-card", O_RDONLY);
        if (probe >= 0) { close(probe); toCard = true; }
    }
    if (!toCard) {
        g_fd = open("host:hs.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (g_fd >= 0) g_sink = kHost;
        else toCard = fromDisc;
    }
    if (toCard) {
        // The card refuses O_TRUNC: last boot's log is deleted (through libmc,
        // card.cpp: unlink() would leave a folder), then created anew. A folder
        // left by an older build goes the same way.
        mkdir("mc0:/HELLSTAT", 0777);
        hs_ps2_card_delete(kCardLog);
        g_fd = open(kCardLog, O_WRONLY | O_CREAT, 0644);
        if (g_fd < 0) note("log: creating %s failed (%d)", kCardLog, g_fd);
        if (g_fd >= 0) g_sink = kCard;
    }
    if (g_sink == kPending) g_sink = kRingOnly;
    if (g_sink != kRingOnly) write_ring_to_fd();
    hs_log("log: %s", g_sink == kHost ? "host:hs.log" : g_sink == kCard ? kCardLog : "RAM ring only (couldn't open a log file)");
    // A file log-lines beside the ELF keeps the host log line by line (a hang's last
    // lines reach the file; every line costs the thread that logs it a round trip).
    if (g_sink == kHost) {
        int probe = open("host:log-lines", O_RDONLY);
        if (probe >= 0) close(probe);
        else start_host_writer();
    }
}

// Writes what the ring holds beyond the log file (the card's batch, after a
// crash or a fatal error). File I/O must still work.
void hs_log_flush() {
    if (g_fd < 0) return;
    write_ring_to_fd();
}
bool hs_log_on_card() { return g_sink == kCard; }

extern "C" {

void hs_log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    emit("", fmt, ap);
    va_end(ap);
}

void hs_fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    emit("HellStation FATAL: ", fmt, ap);
    va_end(ap);
    hs_crash_halt("fatal error");
}

// hs_backtrace is in crash.cpp.

bool g_fromDisc;  // set by main() from where the ELF was loaded
bool g_fromUsb;   // started from a USB stick (uLaunchELF): data beside the ELF, saves on the card
char g_usbDir[160];  // the data folder on the stick, when the data is there
const char* hs_data_dir(void) { return g_usbDir[0] ? g_usbDir : g_fromDisc ? "cdrom0:" : "host:data"; }
const char* hs_default_root_dir(void) { return g_fromDisc || g_fromUsb ? "mc0:/HELLSTAT" : "host:hsroot"; }

}  // extern "C"

// The earliest point we control: runs before every other static constructor
// (upstream's static-init table runs at priority 200).
__attribute__((constructor(101))) static void hs_early_marker(void) {
    hs_log("HellStation (ps2): static constructors starting");
}

void hs_install_terminate_handler();

void hs_unaligned_selftest(void);  // unaligned.cpp
extern "C" void hs_lwlr_probe();  // lwlr_probe.cpp (temporary)
void hs_memcpy_selftest(void);    // memcpy.cpp

int hs_ps2_load_sio2man();  // pad.cpp
// The disc read cache (disc.cpp): files.cpp only refers to it weakly, which
// wouldn't pull it out of the library.
extern "C" int hs_disc_cache_find(const char* isoName, uint32_t* lsn, uint32_t* size);
__attribute__((used)) static int (*const s_keepDiscCache)(const char*, uint32_t*, uint32_t*) = hs_disc_cache_find;

// Saves and settings live on the memory card in slot 1. A card that has never
// been formatted holds nothing, and nothing can be written to it, so it is
// formatted, as the PS2's browser would; a formatted card is never touched.
static void prepare_memory_card() {
    if (mcInit(MC_TYPE_MC) < 0) { hs_log("memory card: mcInit failed"); return; }
    int type = 0, free = 0, format = 0, ret = 0;
    mcGetInfo(0, 0, &type, &free, &format);
    mcSync(0, nullptr, &ret);
    hs_log("memory card: slot 1 type %d, %s, %d KiB free (result %d)", type, format ? "formatted" : "unformatted", free, ret);
    // Format only a card the driver says is new and unformatted (mcSync's -2). With
    // rom0:MCSERV the format flag is inferred from that result (libmc.h), and a card whose
    // state didn't read right must never be wiped: it holds the player's FreeMcBoot.
    if (type == MC_TYPE_PS2 && ret == -2) {
        mcFormat(0, 0);
        mcSync(0, nullptr, &ret);
        hs_log("memory card: formatted slot 1 (result %d)", ret);
    }
}

// The main thread's priority (1; threads the port starts run at 60).
extern "C" int hs_ps2_main_priority;
extern "C" void hs_ee_paint_main_stack(void);  // backend/posix/threads.cpp
// The BIOS's FILEIO has two faults ps2sdk documents (fileio.h, sbv_patches.h): remove()
// falls through to mkdir(), so a delete leaves a folder of the file's name; and getstat()
// and dread() start their DMA with interrupts on, a race with any other transfer to the
// EE (our sound and cache RPCs run on other threads). ps2sdk's patch fixes both in the
// IOP's copy; it must go in before the first file call. Then a delete is checked for
// real where files are writable without a card (a host: boot).
static int s_fileioPatch = -1;
static void check_delete() {
    const char* path = "host:hsroot/hs-delete-check";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { hs_log("FILEIO check: no writable host: (%d); delete not checked", fd); return; }
    close(fd);
    int r = unlink(path);
    struct stat st;
    bool left = stat(path, &st) == 0;
    hs_log("FILEIO check: patch %s, delete %s%s (remove returned %d)", s_fileioPatch == 0 ? "applied" : "FAILED",
           !left ? "ok" : "WRONG", left ? (S_ISDIR(st.st_mode) ? " (left a folder)" : " (file still there)") : "", r);
    if (left && S_ISDIR(st.st_mode)) rmdir(path);
}

// A boot that isn't over host: (a disc or a loader like OPL) shows its first steps on
// screen, until the game's own display takes over: without a host there is no log until
// the memory card is ready, and an OPL boot stopped before that with a black screen.
static bool g_bootTrace;
static void boot_trace(const char* fmt, ...) {
    if (!g_bootTrace) return;
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    scr_printf("%s\n", buf);
}

extern "C" bool hs_ps2_usb_mount(const char* dir);  // usb.cpp

// What a read from the data's device costs, by size and alignment (a file stick-test
// beside the ELF): 8 reads each at places spread through d2data.mpq, straight to the
// driver, no windows. The one-transfer file reads (files.cpp hs_file_span) came to
// 56 ms for 13 KiB on the console where a 16 KiB window fill is 26 ms (2026-12-05).
static void stick_test(void) {
    char path[300];
    snprintf(path, sizeof path, "%s/d2data.mpq", hs_data_dir());
    int fd = open(path, O_RDONLY);
    if (fd < 0) { hs_log("stick test: can't open %s", path); return; }
    int64_t size = lseek64(fd, 0, SEEK_END);
    uint8_t* base = (uint8_t*)memalign(64, (256u << 10) + 64);
    if (size <= (1 << 20) || !base) { hs_log("stick test: no file or no memory"); close(fd); return; }
    hs_log("stick test: %s, %u KiB", path, (unsigned)(size >> 10));
    static const uint32_t sizes[] = {512, 2048, 4096, 8192, 13000, 16384, 32768, 65536};
    struct Case { const char* name; uint32_t offAlign, offAdd, bufAdd; };
    static const Case cases[] = {
        {"offset on 16 KiB, buffer aligned", 16384, 0, 0}, {"offset on 2 KiB, buffer aligned", 2048, 0, 0},
        {"offset on 512, buffer aligned", 512, 0, 0},      {"offset odd, buffer aligned", 512, 137, 0},
        {"offset on 16 KiB, buffer +4", 16384, 0, 4},      {"offset odd, buffer +4", 512, 137, 4},
    };
    uint32_t seed = 12345;
    for (const Case& c : cases) {
        char line[256];
        int at = snprintf(line, sizeof line, "stick test: %s:", c.name);
        for (uint32_t n : sizes) {
            uint32_t ms = 0, worst = 0;
            for (int i = 0; i < 8; i++) {
                seed = seed * 1103515245u + 12345u;
                int64_t pos = (int64_t)((uint64_t)(seed >> 4) % (uint64_t)(size - (1 << 20)));
                pos = pos / c.offAlign * c.offAlign + c.offAdd;
                uint32_t t0 = hs_ticks_ms();
                lseek64(fd, pos, SEEK_SET);
                uint32_t got = 0;
                while (got < n) {
                    int r = read(fd, base + c.bufAdd + got, n - got);
                    if (r <= 0) break;
                    got += (uint32_t)r;
                }
                uint32_t t = hs_ticks_ms() - t0;
                ms += t;
                if (t > worst) worst = t;
            }
            at += snprintf(line + at, sizeof line - at, " %uK %u (%u)", (unsigned)(n >> 10), (unsigned)(ms / 8), (unsigned)worst);
        }
        hs_log("%s  [ms a read, mean (worst)]", line);
    }
    // In a row, no seek between: 16 reads of 16 KiB, then 256 KiB in one.
    lseek64(fd, 64 << 20, SEEK_SET);
    uint32_t t0 = hs_ticks_ms();
    for (int i = 0; i < 16; i++) read(fd, base, 16384);
    uint32_t t1 = hs_ticks_ms();
    uint32_t got = 0;
    while (got < (256u << 10)) { int r = read(fd, base + got, (256u << 10) - got); if (r <= 0) break; got += (uint32_t)r; }
    uint32_t t2 = hs_ticks_ms();
    hs_log("stick test: in a row, 16 x 16 KiB %u ms; 256 KiB in one read %u ms", (unsigned)(t1 - t0), (unsigned)(t2 - t1));
    free(base);
    close(fd);
}
extern "C" void hs_ps2_usb_check(const char* dir);
extern "C" int hs_storm_budget_kept;
extern "C" int hs_sound_wait;
extern "C" int hs_frame_copy;
extern "C" int hs_tile_prefetch_off;
extern "C" int hs_bg_ration;
extern "C" int hs_live_input_off;  // video.cpp
extern "C" int hs_prefetch_off;  // overrides/sprite_precache_off.cpp
extern "C" int hs_packs_off, hs_pack_check;
extern "C" int hs_keep_background_sprite_loads, hs_sync_sprite_loads, hs_read_trace, hs_sprite_async_off, hs_slow_stick_ms;
extern "C" int hs_gs_renderer, hs_gs_menus;  // video.cpp
int main(int argc, char** argv) {
    g_bootTrace = !(argc > 0 && argv[0] && !__builtin_strncmp(argv[0], "host:", 5));
    if (g_bootTrace) {
        init_scr();
        boot_trace("HellStation: booted from %s", argc > 0 && argv[0] ? argv[0] : "(no argv[0])");
    }
    SifInitRpc(0);
    boot_trace("patching the file module");
    s_fileioPatch = sbv_patch_fileio();
    boot_trace("  done (%d)", s_fileioPatch);
    // Booted from a disc, argv[0] is cdrom0:\HS.ELF;1 (SYSTEM.CNF's BOOT2); from a USB
    // stick by uLaunchELF, mass:/FOLDER/d2.elf (or mass0:), and the data sits beside it.
    g_fromDisc = argc > 0 && argv[0] && !__builtin_strncmp(argv[0], "cdrom0:", 7);
    g_fromUsb = argc > 0 && argv[0] && !__builtin_strncmp(argv[0], "mass", 4);
    if (g_fromUsb) {
        snprintf(g_usbDir, sizeof g_usbDir, "%s", argv[0]);
        // The folder: mass:/HELLSTATION/d2.elf -> mass:/HELLSTATION, mass:/d2.elf -> mass:
        if (char* slash = strrchr(g_usbDir, '/')) *slash = 0;
        else if (char* colon = strchr(g_usbDir, ':')) colon[1] = 0;
    }
    if (g_fromDisc || g_fromUsb) {
        SifInitRpc(0);
        boot_trace("loading SIO2MAN");
        int sio = hs_ps2_load_sio2man();
        boot_trace("  %d; loading MCMAN", sio);
        int mc = SifLoadModule("rom0:MCMAN", 0, nullptr);
        boot_trace("  %d; loading MCSERV", mc);
        int mcs = SifLoadModule("rom0:MCSERV", 0, nullptr);
        boot_trace("  %d; checking the memory card", mcs);
        hs_log("HellStation (ps2): booted from the disc; memory card modules %d %d %d", sio, mc, mcs);
        prepare_memory_card();
    }
    boot_trace("opening the log");
    start_log(g_fromDisc || g_fromUsb);
    boot_trace("  done");
    if (!g_fromDisc && !g_fromUsb) {
        // A host boot reading its game data from a USB stick, to test that path with the
        // log over the network: a file usb-data beside the ELF names the folder.
        int fd = open("host:usb-data", O_RDONLY);
        if (fd >= 0) {
            int n = read(fd, g_usbDir, sizeof g_usbDir - 1);
            close(fd);
            g_usbDir[n > 0 ? n : 0] = 0;
            for (char* c = g_usbDir; *c; c++) if (*c == '\n' || *c == '\r') *c = 0;
        }
    }
    // Live input (tools/port/live.sh) is a file on the host read once a second on the
    // game's thread: nothing in PCSX2, 45-65 ms over ps2link, so the console had a frame
    // of 84-111 ms every second standing still in town (the "small stutters" of
    // 2026-12-06). Not read on a console boot (data from the stick) unless a file
    // live-input is beside the ELF.
    if (g_usbDir[0]) {
        int fd = open("host:live-input", O_RDONLY);
        if (fd >= 0) close(fd);
        else hs_live_input_off = 1;
    }
    if (g_usbDir[0]) {
        boot_trace("starting USB: %s", g_usbDir);
        bool ok = hs_ps2_usb_mount(g_usbDir);
        boot_trace("  %s", ok ? "ready" : "no d2data.mpq there");
    }
    hs_crash_install();
    hs_unaligned_selftest();
    hs_install_terminate_handler();
    hs_lwlr_probe();
    hs_memcpy_selftest();
    hs_log("HellStation (ps2) starting, data dir: %s", hs_data_dir());
    boot_trace("data from %s; looking for d2data.mpq", hs_data_dir());
    if (g_fromDisc || g_fromUsb) hs_log("FILEIO check: patch %s", s_fileioPatch == 0 ? "applied" : "FAILED");
    else check_delete();
    {
        // No data, no game: say so on the screen (the ELF started from a USB stick or a
        // card with no host behind it, or an image built without the archives) instead
        // of the game's own halt somewhere inside Storm.
        static char mpq[64];
        snprintf(mpq, sizeof mpq, "%s/d2data.mpq", hs_data_dir());
        int64_t size = 0;
        if (hs_file_stat(mpq, nullptr, &size, nullptr) != 0) {
            hs_log("no game data: %s not found", mpq);
            hs_crash_halt(g_usbDir[0] ? "no d2data.mpq beside the ELF on the USB stick: copy the game's .mpq files there"
                          : g_fromDisc ? "no d2data.mpq on the disc: rebuild it with make-iso.py"
                                       : "no d2data.mpq at host:data: boot by ps2link or disc image");
        }
    }
    {
        ee_thread_status_t st;  // the game's main thread: threads raised above it run above this
        if (ReferThreadStatus(GetThreadId(), &st) >= 0) hs_ps2_main_priority = st.current_priority;
    }
    boot_trace("starting the game");
    hs_ee_paint_main_stack();
    // The software (GDI) renderer is the one the port presents; it's the game's
    // windowed mode, -w. A loader may pass its own arguments instead.
    static char arg0[] = "d2.elf", argW[] = "-w";
    static char* defaultArgs[16] = {arg0, argW, nullptr};
    if (argc < 2) {
        argc = 2;
        argv = defaultArgs;
        // Booted over host:, extra arguments may sit beside the ELF in
        // hs_args.txt (tests: `-seed N` makes every game the same map and
        // monsters, for a fight benchmark that repeats).
        static char extra[256];
        int fd = g_fromDisc ? -1 : open("host:hs_args.txt", O_RDONLY);
        if (fd >= 0) {
            int n = read(fd, extra, sizeof extra - 1);
            close(fd);
            extra[n > 0 ? n : 0] = 0;
            for (char* p = extra; *p && argc < 15;) {
                while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') *p++ = 0;
                if (!*p) break;
                char* word = p;
                while (*p && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
                if (*p) *p++ = 0;
                defaultArgs[argc++] = word;
            }
            defaultArgs[argc] = nullptr;
            hs_log("arguments from hs_args.txt: %d in all", argc);
        }
    }
    {  // a test switch (overrides/dcc_timing.cpp); with no host the open just fails
        int fd = open("host:sprite-async", O_RDONLY);
        if (fd >= 0) { close(fd); hs_keep_background_sprite_loads = 1; hs_log("test: background sprite loads kept (sprite-async)"); }
        fd = open("host:sprite-wait", O_RDONLY);  // overrides/sprite_async.cpp
        if (fd >= 0) { close(fd); hs_sprite_async_off = 1; hs_log("test: sprites loaded when first drawn, the frame waiting (sprite-wait)"); }
        fd = open("host:monster-wait", O_RDONLY);
        if (fd >= 0) { close(fd); hs_prefetch_off = 1; hs_log("test: a monster's sprite files not asked for until it is drawn (monster-wait)"); }
        fd = open("host:packs-off", O_RDONLY);  // overrides/sprite_async.cpp
        if (fd >= 0) { close(fd); hs_packs_off = 1; hs_log("test: hellstation.pak not used (packs-off)"); }
        fd = open("host:pack-check", O_RDONLY);
        if (fd >= 0) { close(fd); hs_pack_check = 1; hs_log("test: what the sprite pack gives compared with the archive (pack-check)"); }
        fd = open("host:storm-budget", O_RDONLY);  // overrides/storm_stream_pace.cpp
        if (fd >= 0) { close(fd); hs_storm_budget_kept = 1; hs_log("test: Storm's read budget kept (storm-budget)"); }
        fd = open("host:bg-ration", O_RDONLY);  // overrides/storm_decompress.cpp
        if (fd >= 0) { close(fd); hs_bg_ration = 1; hs_log("test: background unpacking rationed by the frame (bg-ration)"); }
        fd = open("host:tile-wait", O_RDONLY);  // overrides/tile_prefetch.cpp
        if (fd >= 0) { close(fd); hs_tile_prefetch_off = 1; hs_log("test: tiles read when they are drawn (tile-wait)"); }
        fd = open("host:frame-copy", O_RDONLY);  // video.cpp
        if (fd >= 0) { close(fd); hs_frame_copy = 1; hs_log("test: the frame copied into its texture before the upload (frame-copy)"); }
        fd = open("host:sound-wait", O_RDONLY);  // overrides/sound_spu_cache.cpp
        if (fd >= 0) { close(fd); hs_sound_wait = 1; hs_log("test: a sound's first play waits for its file (sound-wait)"); }
        fd = open("host:stick-test", O_RDONLY);
        if (fd >= 0) { close(fd); stick_test(); }
        fd = open("host:slow-stick", O_RDONLY);  // backend/posix/files.cpp
        if (fd >= 0) { close(fd); hs_slow_stick_ms = 26; hs_log("test: archives read at a USB stick's speed, 26 ms for 16 KiB (slow-stick)"); }
        fd = open("host:net-data", O_RDONLY);
        if (fd >= 0) { close(fd); hs_slow_stick_ms = -1; hs_log("test: archives read over host: through the 16 KiB windows (net-data)"); }
        fd = open("host:read-trace", O_RDONLY);  // backend/posix/files.cpp
        if (fd >= 0) { close(fd); hs_read_trace = 1; hs_log("test: every file read recorded in read-trace.txt (read-trace)"); }
        fd = open("host:sprite-sync", O_RDONLY);
        if (fd >= 0) { close(fd); hs_sync_sprite_loads = 1; hs_log("test: sprite loads on the asking thread (sprite-sync)"); }
    }
    {  // the hardware renderer (overrides/renderer_ps2.cpp): the ground on the GS by default
        // since 2026-12-04 (the benchmark fight 96-97 s for 111.5); a file "sw-renderer"
        // beside the ELF draws everything in software as before
        hs_gs_renderer = 1;
        int fd = open("host:sw-renderer", O_RDONLY);
        if (fd >= 0) { close(fd); hs_gs_renderer = 0; hs_log("test: everything drawn in software (sw-renderer)"); }
        else hs_log("renderer: the ground drawn on the GS (a file sw-renderer turns it off)");
        fd = open("host:gs-menus", O_RDONLY);
        if (fd >= 0) { close(fd); hs_gs_renderer = hs_gs_menus = 1; hs_log("test: the menus drawn on the GS too (gs-menus)"); }
    }
    return hs_game_main(argc, argv);
}

// abort() and std::terminate are silent on the EE: log who got here (into the
// RAM ring, readable post-mortem) before halting.
#include <exception>
#include <typeinfo>
#include <cxxabi.h>

#include <malloc.h>
extern "C" void abort(void) {
    hs_log("abort() called from %p", __builtin_return_address(0));
    struct mallinfo mi = mallinfo();
    hs_log("  heap: arena %u KiB, in use %u KiB, free %u KiB", (unsigned)(mi.arena >> 10),
           (unsigned)(mi.uordblks >> 10), (unsigned)(mi.fordblks >> 10));
    hs_fatal("abort");
}

namespace {
void on_terminate() {
    const char* what = "(no active exception)";
    if (std::type_info* t = abi::__cxa_current_exception_type()) what = t->name();
    hs_log("std::terminate: uncaught %s", what);
    try {
        if (std::current_exception()) std::rethrow_exception(std::current_exception());
    } catch (const std::exception& e) {
        hs_log("  what(): %s", e.what());
    } catch (...) {
    }
    hs_fatal("terminate");
}
}  // namespace
// Installed from main(): std::set_terminate takes a libstdc++ mutex, and on
// Sony's kernel pthread mutexes aren't usable during static construction
// (EINVAL, pthread_self() == 0), which turned into an endless throw loop.
void hs_install_terminate_handler() { std::set_terminate(on_terminate); }
