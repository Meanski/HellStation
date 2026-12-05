// PS2 backend: misaligned loads and stores done in software, as Linux does for MIPS.
//
// The generated code is full of x86 habits that a real EE faults on: words read and
// written through casts at odd addresses (string copies four bytes at a time, packed
// file structures, 32-bit fields at odd offsets in pack(1) structs, DC6 frames that
// start wherever the previous one ended). PCSX2 performs them quietly, so they only
// showed on the first console boots (PORTING_LOG 2026-12-04): each a stop, and dozens
// of sites of the commonest form alone. The address-error exception (cause 4 on load,
// 5 on store) comes here first, through the crash handler (crash.cpp): the faulting
// instruction is decoded, done a byte at a time, and the thread resumes after it. A
// fault in a branch's delay slot also does the branch's work (its link register, its
// target). What isn't a data access we can do (an instruction fetch, an address
// outside RAM, an opcode not listed) goes on to the crash report as before.
//
// Each emulated access costs an exception round trip, so the sites are tallied by
// address and the report names new ones (hs_unaligned_report, from the frame log): a
// hot one deserves a proper fix in hand-written code.
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <ps2_debug.h>

#include "Redivivus/port/platform.h"

extern "C" char _ftext[], _etext[];

namespace {
uint32_t* reg(EE_RegFrame* f, unsigned r) { return (uint32_t*)f + r * 4; }  // 128 bits each; [0] the low word
int64_t get64(EE_RegFrame* f, unsigned r) {
    const uint32_t* p = reg(f, r);
    return (int64_t)(((uint64_t)p[1] << 32) | p[0]);
}
void set64(EE_RegFrame* f, unsigned r, int64_t v) {
    if (!r) return;
    uint32_t* p = reg(f, r);
    p[0] = (uint32_t)v;
    p[1] = (uint32_t)((uint64_t)v >> 32);
}
bool text_word(uint32_t a) { return a >= (uint32_t)(uintptr_t)_ftext && a < (uint32_t)(uintptr_t)_etext && !(a & 3); }
bool data_range(uint32_t a, unsigned n) {
    // Main RAM through its cached, uncached and accelerated windows, and the scratchpad.
    uint32_t lo = a & 0x0FFFFFFF;
    if ((a >> 28) == 0 || (a >> 28) == 2 || (a >> 28) == 3) return lo >= 0x00080000 && lo + n <= 0x02000000;
    return a >= 0x70000000 && a + n <= 0x70004000;
}

#define HS_FPR(op) \
    op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) op(8) op(9) op(10) op(11) op(12) op(13) op(14) op(15) \
    op(16) op(17) op(18) op(19) op(20) op(21) op(22) op(23) op(24) op(25) op(26) op(27) op(28) op(29) op(30) op(31)
uint32_t get_fpr(unsigned r) {
    uint32_t v = 0;
    switch (r) {
#define HS_GET(n) case n: asm volatile("mfc1 %0, $f" #n : "=r"(v)); break;
        HS_FPR(HS_GET)
#undef HS_GET
    }
    return v;
}
void set_fpr(unsigned r, uint32_t v) {
    switch (r) {
#define HS_SET(n) case n: asm volatile("mtc1 %0, $f" #n : : "r"(v)); break;
        HS_FPR(HS_SET)
#undef HS_SET
    }
}
#undef HS_FPR
bool fp_condition() {
    uint32_t fcr31;
    asm volatile("cfc1 %0, $31" : "=r"(fcr31));
    return (fcr31 >> 23) & 1;
}

// Where the branch at bpc goes (its delay slot just done), doing its link. False: not a branch we know.
bool branch_next(EE_RegFrame* f, uint32_t bpc, uint32_t* next) {
    uint32_t b = *(const uint32_t*)(uintptr_t)bpc;
    unsigned op = b >> 26, rs = (b >> 21) & 31, rt = (b >> 16) & 31;
    uint32_t taken = bpc + 4 + ((uint32_t)(int32_t)(int16_t)(b & 0xFFFF) << 2), fall = bpc + 8;
    int64_t s = get64(f, rs), t = get64(f, rt);
    auto link = [&](unsigned r) { set64(f, r, (int64_t)(int32_t)(bpc + 8)); };
    switch (op) {
    case 0x00:
        if ((b & 63) == 8) { *next = (uint32_t)s; return true; }                          // jr
        if ((b & 63) == 9) { *next = (uint32_t)s; link((b >> 11) & 31); return true; }    // jalr
        return false;
    case 0x01:
        switch (rt) {
        case 0x00: case 0x02: *next = s < 0 ? taken : fall; return true;                  // bltz(l)
        case 0x01: case 0x03: *next = s >= 0 ? taken : fall; return true;                 // bgez(l)
        case 0x10: case 0x12: link(31); *next = s < 0 ? taken : fall; return true;        // bltzal(l)
        case 0x11: case 0x13: link(31); *next = s >= 0 ? taken : fall; return true;       // bgezal(l)
        }
        return false;
    case 0x02: case 0x03:                                                                 // j, jal
        if (op == 3) link(31);
        *next = ((bpc + 4) & 0xF0000000u) | ((b & 0x03FFFFFFu) << 2);
        return true;
    case 0x04: case 0x14: *next = s == t ? taken : fall; return true;                     // beq(l)
    case 0x05: case 0x15: *next = s != t ? taken : fall; return true;                     // bne(l)
    case 0x06: case 0x16: *next = s <= 0 ? taken : fall; return true;                     // blez(l)
    case 0x07: case 0x17: *next = s > 0 ? taken : fall; return true;                      // bgtz(l)
    case 0x11:
        if (rs == 8) { *next = fp_condition() == (bool)(rt & 1) ? taken : fall; return true; }  // bc1f(l), bc1t(l)
        return false;
    }
    return false;
}

struct Site { uint32_t epc, count, logged; bool reported; };
Site g_sites[512];
volatile uint32_t g_total, g_overflow;
void tally(uint32_t pc) {
    g_total++;
    // Open addressing on the address: the handler runs at exception level, so no scan of all.
    uint32_t h = (pc >> 2) * 2654435761u;
    for (uint32_t i = 0; i < 512; i++) {
        Site& s = g_sites[(h + i) & 511];
        if (s.epc == pc) { s.count++; return; }
        if (!s.epc) { s.epc = pc; s.count = 1; return; }
    }
    g_overflow++;
}
}  // namespace

// From crash.cpp's exception handler, for causes 4 and 5: true when the access was
// done and the thread can go on.
bool hs_unaligned_fix(EE_RegFrame* f) {
    bool bd = f->cause >> 31;
    uint32_t pc = f->epc + (bd ? 4 : 0);
    if (!text_word(pc) || (bd && !text_word(f->epc))) return false;  // a fetch, or code outside the ELF
    uint32_t insn = *(const uint32_t*)(uintptr_t)pc;
    unsigned op = insn >> 26, rs = (insn >> 21) & 31, rt = (insn >> 16) & 31;
    uint32_t addr = (uint32_t)get64(f, rs) + (uint32_t)(int32_t)(int16_t)(insn & 0xFFFF);
    unsigned size;
    switch (op) {
    case 0x21: case 0x25: case 0x29: size = 2; break;                       // lh, lhu, sh
    case 0x23: case 0x27: case 0x2B: case 0x31: case 0x39: size = 4; break; // lw, lwu, sw, lwc1, swc1
    case 0x37: case 0x3F: size = 8; break;                                  // ld, sd
    default: return false;
    }
    if (addr != f->badvaddr || !data_range(addr, size)) return false;
    // The branch first: it read its registers before the delay slot ran.
    uint32_t next = pc + 4;
    if (bd && !branch_next(f, f->epc, &next)) return false;
    volatile uint8_t* p = (volatile uint8_t*)(uintptr_t)addr;
    uint64_t v = 0;
    switch (op) {
    case 0x21: case 0x25: case 0x23: case 0x27: case 0x37: case 0x31:
        for (unsigned i = 0; i < size; i++) v |= (uint64_t)p[i] << (8 * i);
        if (op == 0x21) set64(f, rt, (int16_t)v);
        if (op == 0x25) set64(f, rt, (uint16_t)v);
        if (op == 0x23) set64(f, rt, (int32_t)v);
        if (op == 0x27) set64(f, rt, (uint32_t)v);
        if (op == 0x37) set64(f, rt, (int64_t)v);
        if (op == 0x31) set_fpr(rt, (uint32_t)v);
        break;
    default:
        v = op == 0x39 ? get_fpr(rt) : (uint64_t)get64(f, rt);
        for (unsigned i = 0; i < size; i++) p[i] = (uint8_t)(v >> (8 * i));
        break;
    }
    tally(pc);
    f->epc = next;
    return true;
}

// From the frame log: how many were done since the last report, and the busiest sites
// in that time (for symbolize: tools/port/ps2.sh mips64r5900el-ps2-elf-addr2line).
void hs_unaligned_report(void) {
    static uint32_t s_last;
    uint32_t total = g_total;
    if (total == s_last) return;
    struct Top { uint32_t epc, n; } top[10] = {};
    int sites = 0;
    for (Site& s : g_sites) {
        if (!s.epc) continue;
        sites++;
        uint32_t n = s.count - s.logged;
        s.logged = s.count;
        for (int i = 0; i < 10; i++) {
            if (n <= top[i].n) continue;
            for (int j = 9; j > i; j--) top[j] = top[j - 1];
            top[i] = {s.epc, n};
            break;
        }
    }
    hs_log("unaligned: %u accesses done in software (%u since the last report), %d sites%s", (unsigned)total,
           (unsigned)(total - s_last), sites, g_overflow ? ", more not tallied" : "");
    char line[200];
    int at = snprintf(line, sizeof line, "unaligned: busiest");
    for (int i = 0; i < 10 && top[i].n; i++) at += snprintf(line + at, sizeof line - at, " %08x:%u", (unsigned)top[i].epc, (unsigned)top[i].n);
    hs_log("%s", line);
    s_last = total;
}

// What one of them costs, timed at boot: 2,000 word loads from an odd address (a
// handful of microseconds each would make the fight's few hundred a frame matter).
// PCSX2 does them without a fault, so its figure is the loop alone.
void hs_unaligned_selftest(void) {
    static uint8_t buf[16] = {1, 2, 3, 4, 5, 6, 7, 8};
    volatile uint32_t* p = (volatile uint32_t*)(buf + 1);
    asm volatile("" : "+r"(p));  // an address the compiler can't see is odd
    uint32_t before = g_total, sum = 0;
    uint64_t t0 = hs_perf_counter();
    for (int i = 0; i < 2000; i++) sum += *p;
    uint32_t us = (uint32_t)((hs_perf_counter() - t0) * 1000000 / hs_perf_frequency());
    hs_log("unaligned: 2000 loads from an odd address took %u us (%u faulted, sum %08x): %u.%u us each", (unsigned)us,
           (unsigned)(g_total - before), (unsigned)sum, (unsigned)(us / 2000), (unsigned)(us % 2000 / 200));
}
