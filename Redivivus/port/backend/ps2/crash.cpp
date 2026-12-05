// PS2 backend: a crash report for hardware.
//
// PCSX2 reads misaligned words quietly and logs a null read as a "TLB Miss"
// and carries on; a real EE raises an exception for both, and with nothing
// installed the game just stops, with nothing on screen and nothing in the
// log. Booted through ps2link its exception screen shows the registers; booted
// from a disc or OPL there's no such screen. This catches the faults through
// ps2sdk's libeedebug, which runs our handler at exception level on its own
// stack. The handler copies the registers and points the faulting thread at
// crash_report(), which runs as ordinary code: it logs the registers and the
// return addresses on the stack (as HS-FRAME lines for tools/port/symbolize.sh),
// writes the log out (host:hs.log, or mc0:/HELLSTAT/hs.log on a disc boot) and
// puts the report on screen.
//
// Hooked: TLB modified/load/store (1-3; a null pointer), address error on
// load/store (4, 5; a misaligned access), bus errors (6, 7), breakpoint (9),
// reserved instruction (10), overflow (12), trap (13). Not syscall (8), and not
// coprocessor unusable (11), in case the kernel switches FPU/VU0 state lazily.
//
// Testing it: put a file named crash-test in the run folder (host: boots only)
// holding "trap", "break", "halt" (the game giving up, as a Fog halt does),
// "fetch" (a jump to a misaligned address) or "load" (a misaligned word load): main() crashes on purpose right after installing
// this. In PCSX2 only trap and break reach the handler: a misaligned load reads
// quietly, and a misaligned jump stops the emulator with "Jump to unaligned
// address". fetch and load are for the console.
#include "Redivivus/port/platform.h"
#include "Redivivus/port/backend/ps2/crash.h"

#include <debug.h>
#include <ee_debug.h>
#include <fcntl.h>
#include <kernel.h>
#include <sifrpc.h>
#include <unistd.h>

extern "C" char _ftext[], _etext[];
bool hs_unaligned_fix(EE_RegFrame* f);  // unaligned.cpp
void hs_unaligned_report(void);

namespace {
EE_RegFrame g_regs;
volatile int g_crashed;  // 1 once a fault was taken, 2 once a second one was
const char* g_reportedWhy;

const char* cause_name(unsigned code) {
    switch (code) {
        case 1: return "TLB modified";
        case 2: return "TLB miss on load (null or wild pointer)";
        case 3: return "TLB miss on store (null or wild pointer)";
        case 4: return "address error on load or fetch (misaligned)";
        case 5: return "address error on store (misaligned)";
        case 6: return "bus error on fetch";
        case 7: return "bus error on data";
        case 9: return "breakpoint";
        case 10: return "reserved instruction";
        case 12: return "integer overflow";
        case 13: return "trap";
        default: return "exception";
    }
}

[[noreturn]] void halt_quietly() {
    ChangeThreadPriority(GetThreadId(), 1);
    for (;;) {}
}

bool in_text(uint32_t a) { return a >= (uint32_t)_ftext && a < (uint32_t)_etext && !(a & 3); }
// A return address follows a jal/jalr and its delay slot.
bool after_call(uint32_t ra) {
    if (!in_text(ra) || ra < (uint32_t)_ftext + 8) return false;
    uint32_t call = *(const uint32_t*)(ra - 8);
    return (call >> 26) == 3 || (call & 0xFC1F07FF) == 0x00000009;
}

// HS-FRAME lines for every word in the 4 KiB above sp that is a return address
// (some will be stale), skipping `skip` (already logged as RA).
void stack_frames(uint32_t sp, uint32_t skip) {
    if (sp < 0x00100000 || sp >= 0x02000000 || (sp & 3)) return;
    int found = 0;
    for (uint32_t a = sp; a < sp + 4096 && a < 0x02000000 && found < 24; a += 4) {
        uint32_t w = *(const uint32_t*)a;
        if (w != skip && after_call(w)) { hs_log("HS-FRAME %08x", (unsigned)(w - 8)); found++; }
    }
}

[[noreturn]] void crash_report() {
    const EE_RegFrame& r = g_regs;
    unsigned code = (r.cause >> 2) & 31;
    hs_log("HellStation CRASH: %s (cause %u) in thread %d", cause_name(code), code, (int)GetThreadId());
    hs_log("  EPC %08x  BadVAddr %08x  RA %08x  SP %08x  Cause %08x  Status %08x", r.epc, r.badvaddr,
           r.ra[0], r.sp[0], r.cause, r.status);
    hs_log("  v0 %08x v1 %08x a0 %08x a1 %08x a2 %08x a3 %08x t0 %08x t1 %08x", r.v0[0], r.v1[0], r.a0[0],
           r.a1[0], r.a2[0], r.a3[0], r.t0[0], r.t1[0]);
    hs_log("  s0 %08x s1 %08x s2 %08x s3 %08x s4 %08x s5 %08x s6 %08x s7 %08x fp %08x gp %08x", r.s0[0],
           r.s1[0], r.s2[0], r.s3[0], r.s4[0], r.s5[0], r.s6[0], r.s7[0], r.fp[0], r.gp[0]);
    // Frames for symbolize.sh: where it stopped, its caller, then every word
    // on the stack that is a return address (some will be stale).
    hs_unaligned_report();
    hs_log("HellStation backtrace (%s)", cause_name(code));
    hs_log("HS-FRAME %08x", r.epc);
    if (in_text(r.ra[0])) hs_log("HS-FRAME %08x", r.ra[0] - 8);
    stack_frames(r.sp[0], r.ra[0]);
    hs_crash_halt(cause_name(code));
}

int on_exception(EE_RegFrame* f) {
    // A misaligned load or store: done in software, and the thread goes on (unaligned.cpp).
    unsigned code = (f->cause >> 2) & 31;
    if ((code == 4 || code == 5) && !g_crashed && hs_unaligned_fix(f)) return 0;
    if (g_crashed) {
        // A fault while reporting one: stop where we are.
        g_crashed = 2;
        f->epc = (uintptr_t)&halt_quietly;
        return 0;
    }
    g_crashed = 1;
    const uint32_t* from = (const uint32_t*)f;
    uint32_t* to = (uint32_t*)&g_regs;
    for (unsigned i = 0; i < sizeof g_regs / 4; i++) to[i] = from[i];
    // Resume the thread in crash_report() on a stack of its own: the thread's
    // own may be what broke.
    static uint64_t stack[1024] __attribute__((aligned(16)));  // 8 KiB: hs_log, file I/O, scr_printf
    f->epc = (uintptr_t)&crash_report;
    for (int i = 0; i < 4; i++) f->sp[i] = 0, f->ra[i] = 0;
    f->sp[0] = (uintptr_t)&stack[1024 - 4];
    return 0;
}

void crash_test() {
    int fd = open("host:crash-test", O_RDONLY);
    if (fd < 0) return;
    char kind[16] = {};
    (void)!read(fd, kind, sizeof kind - 1);
    close(fd);
    for (char* c = kind; *c; c++) if (*c == '\n' || *c == '\r') *c = 0;
    hs_log("crash test: %s", kind);
    if (!__builtin_strncmp(kind, "trap", 4)) asm volatile("teq $0, $0");
    if (!__builtin_strncmp(kind, "break", 5)) asm volatile("break");
    if (!__builtin_strncmp(kind, "halt", 4)) hs_backtrace("Fog halt");  // as D2CRASH_ReportHalt
    if (!__builtin_strncmp(kind, "fetch", 5)) {
        void (*f)() = (void (*)())((uintptr_t)&halt_quietly + 2);
        f();
    }
    if (!__builtin_strncmp(kind, "load", 4)) {
        static char bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        volatile uint32_t v = *(volatile uint32_t*)(bytes + 1);
        hs_log("crash test: the misaligned load read %08x and didn't fault", (unsigned)v);
    }
}
}  // namespace

// The port's hs_backtrace on the EE: the return addresses on this thread's
// stack. A Fog halt or a RaiseException is the game giving up (it exits next,
// which on a console leaves a frozen frame), so those go on to the crash screen.
void hs_backtrace(const char* why) {
    hs_log("HellStation backtrace (%s)", why ? why : "");
    uint32_t sp = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    uint32_t ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
    if (in_text(ra)) hs_log("HS-FRAME %08x", (unsigned)(ra - 8));
    stack_frames(sp, ra);
    if (why && (!__builtin_strcmp(why, "Fog halt") || !__builtin_strcmp(why, "RaiseException"))) hs_crash_halt(why);
}

void hs_crash_install() {
    if (ee_dbg_install(1) != 0) {
        hs_log("crash report: libeedebug wouldn't install");
        return;
    }
    static const int kCauses[] = {1, 2, 3, 4, 5, 6, 7, 9, 10, 12, 13};
    for (int c : kCauses) ee_dbg_set_level1_handler(c, on_exception);
    hs_log("crash report: installed (text %p-%p)", _ftext, _etext);
    crash_test();
}

void hs_crash_halt(const char* why) {
    if (g_reportedWhy) halt_quietly();  // hs_fatal from inside a report
    g_reportedWhy = why;
    hs_log("HellStation stopped: %s", why);
    hs_log_flush();
    // The screen: ps2sdk's debug text, which resets the GS to its own mode.
    init_scr();
    scr_setbgcolor(0x00200000);
    scr_printf("\n\n\n\n  HellStation stopped: %s\n\n", why);  // clear of overscan
    if (g_crashed) {
        const EE_RegFrame& r = g_regs;
        scr_printf("  EPC %08x   BadVAddr %08x\n  RA  %08x   SP       %08x\n\n", r.epc, r.badvaddr, r.ra[0],
                   r.sp[0]);
    }
    scr_printf("  The log is in %s.\n", hs_log_on_card() ? "mc0:/HELLSTAT/hs.log" : "hs.log beside the ELF");
    halt_quietly();
}

// ReferThreadStatus with a status pointer outside RAM sends the EE kernel into
// an endless TLB-miss loop with interrupts off: the whole machine freezes, no
// thread logs, no crash report (seen 2026-11-28: a call with the pointer 2, in
// a load, about one route run in four). Every call goes through here
// (-Wl,--wrap=ReferThreadStatus, cmake/port.cmake): a bad pointer is logged
// with the caller and refused.
extern "C" s32 __real_ReferThreadStatus(s32 thread_id, ee_thread_status_t* info);
extern "C" s32 __wrap_ReferThreadStatus(s32 thread_id, ee_thread_status_t* info) {
    uint32_t p = (uint32_t)(uintptr_t)info;
    uint32_t ram = p & 0x0fffffff;  // the cached, uncached and accelerated views of RAM
    bool ok = !(p & 3) && (((p >> 28) <= 3 && ram >= 0x00080000 && ram + sizeof *info <= 0x02000000) ||
                           (p >> 24) == 0x70);  // or the scratchpad
    if (!ok) {
        static unsigned s_bad;
        if (++s_bad <= 20)
            hs_log("ReferThreadStatus(%d, %p) from %p: not a status pointer; refused (%u so far)", (int)thread_id,
                   (void*)info, __builtin_return_address(0), s_bad);
        return -1;
    }
    return __real_ReferThreadStatus(thread_id, info);
}

// Every call to the IOP, timed for the main thread by its call site (the frame
// report's "held at an IOP call"): linked with -Wl,--wrap=SifCallRpc (cmake/port.cmake),
// so ps2sdk's own libraries' calls are in it.
extern "C" int __real_SifCallRpc(SifRpcClientData_t* client, int rpc_number, int mode, void* send, int ssize, void* receive,
                                 int rsize, SifRpcEndFunc_t end_function, void* end_param);
extern "C" int __wrap_SifCallRpc(SifRpcClientData_t* client, int rpc_number, int mode, void* send, int ssize, void* receive,
                                 int rsize, SifRpcEndFunc_t end_function, void* end_param) {
    uint64_t t0 = hs_perf_counter();
    int r = __real_SifCallRpc(client, rpc_number, mode, send, ssize, receive, rsize, end_function, end_param);
    hs_block_note_held(__builtin_return_address(0), (uint32_t)((hs_perf_counter() - t0) * 1000000 / hs_perf_frequency()), 2);
    return r;
}
