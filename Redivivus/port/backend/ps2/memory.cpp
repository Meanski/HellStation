// EE memory: one heap for malloc and the Win32 VirtualAlloc regions, without an MMU.
//
// RAM from _end to the top (EndOfHeap(), read once on the main thread during C
// library start-up) is a single pool, managed here in the TLSF style: blocks
// carry an 8-byte header (previous block, size and two flags) so payloads are
// 16-byte aligned; free blocks sit on segregated lists, 16 classes per power of
// two, found through two bitmaps in constant time; a freed block merges with
// free neighbours at once. malloc and its family (the whole newlib set, so no
// libc member is linked) and the region calls (hs_vm_reserve: memalign plus
// zeroing) share it.
//
// History: newlib's malloc in one heap with the regions left the town unable to
// load with 11 MB free in pieces (2026-11-18); splitting the RAM between malloc
// growing up and regions carved down fixed that, but then neither side could use
// the other's free memory, and fights died with 1.25 MB free in 25 gaps on one
// side and malloc's free lists on the other (PORTING_LOG, 2026-11-19).
//
// Without HS_PS2_EXTENDED_RAM the top is held to a retail 32 MB even when
// PCSX2's Extended RAM offers more. -DHS_PS2_HEAP_LIMIT_KB caps it lower still.
// Threads aren't time-sliced, but an interrupt that wakes a higher-priority
// thread (the vertical-blank handler does) pre-empts whoever is running, so the
// pool is changed only with interrupts off (Locked). Logging happens after.
#include <kernel.h>
#include <malloc.h>
#include <reent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "Redivivus/port/platform.h"

extern "C" char _ftext[], _end[];
extern "C" void hs_ee_stack_usage(size_t* total, size_t* deepest);
extern "C" size_t hs_ee_main_stack_deepest(void);  // backend/posix/threads.cpp

namespace {
constexpr uintptr_t kRetailTop = 0x02000000 - 0x20000;  // 32 MB less the main stack (128 KiB)

constexpr size_t kHdr = 8;        // prevPhys + sizeFlags; blocks start at 8 mod 16
constexpr size_t kMinBlock = 16;  // a header and the two free-list links
constexpr unsigned kSlLog = 4, kSlCount = 1u << kSlLog;
constexpr unsigned kSmallLog = 8;  // blocks under 256 bytes: one class per 16 bytes
constexpr unsigned kFlCount = 20;  // first level 0 (small), 1 (256 B) ... 17 (16 MB) and spare
constexpr uint32_t kFree = 1, kPrevFree = 2;

struct Block {
    Block* prevPhys;     // the block below; valid while it is free (kPrevFree)
    uint32_t sizeFlags;  // whole block size, a multiple of 16, | kFree | kPrevFree
    Block* nextFree;     // the payload's first words, while this block is free
    Block* prevFree;
    size_t size() const { return sizeFlags & ~(uint32_t)15; }
    bool isFree() const { return sizeFlags & kFree; }
    Block* next() { return (Block*)((char*)this + size()); }
    void* payload() { return (char*)this + kHdr; }
};
static_assert(offsetof(Block, nextFree) == kHdr, "the payload starts after the header");

char* g_base;  // the pool: [g_base, g_top)
char* g_top;
Block* g_sentinel;  // a used block of size 0 at the top: nothing merges past it
Block* g_heads[kFlCount][kSlCount];
uint32_t g_flMap, g_slMap[kFlCount];
size_t g_used, g_peak, g_vmLive;

struct Locked {  // interrupts off: no pre-emption, and nesting is harmless
    int was = DIntr();
    ~Locked() { if (was) EIntr(); }
};

Block* from_payload(void* p) { return (Block*)((char*)p - kHdr); }
unsigned fls(uint32_t x) { return 31u - (unsigned)__builtin_clz(x); }

void mapping(size_t s, unsigned& fl, unsigned& sl) {
    if (s < (1u << kSmallLog)) {
        fl = 0;
        sl = (unsigned)(s >> 4);
    } else {
        unsigned f = fls((uint32_t)s);
        sl = (unsigned)(s >> (f - kSlLog)) ^ kSlCount;
        fl = f - (kSmallLog - 1);
    }
}
void insert(Block* b) {
    unsigned fl, sl;
    mapping(b->size(), fl, sl);
    Block* head = g_heads[fl][sl];
    b->nextFree = head;
    b->prevFree = nullptr;
    if (head) head->prevFree = b;
    g_heads[fl][sl] = b;
    g_flMap |= 1u << fl;
    g_slMap[fl] |= 1u << sl;
}
void remove(Block* b) {
    unsigned fl, sl;
    mapping(b->size(), fl, sl);
    if (b->nextFree) b->nextFree->prevFree = b->prevFree;
    if (b->prevFree) b->prevFree->nextFree = b->nextFree;
    else {
        g_heads[fl][sl] = b->nextFree;
        if (!b->nextFree) {
            g_slMap[fl] &= ~(1u << sl);
            if (!g_slMap[fl]) g_flMap &= ~(1u << fl);
        }
    }
}
// A free block of at least s bytes, or null. Above the small sizes, the best
// fit in s's own class first (a short scan: big free blocks are few), then the
// first non-empty class above it, whose blocks all fit (TLSF's good fit alone
// passes over same-class blocks that fit and splits bigger ones instead).
Block* find(size_t s) {
    if (s >= (1u << kSmallLog)) {
        unsigned fl0, sl0;
        mapping(s, fl0, sl0);
        Block* best = nullptr;
        int scanned = 0;
        for (Block* b = fl0 < kFlCount ? g_heads[fl0][sl0] : nullptr; b && scanned < 64; b = b->nextFree, scanned++)
            if (b->size() >= s && (!best || b->size() < best->size())) best = b;
        if (best) return best;
    }
    if (s >= (1u << kSmallLog)) s += (1u << (fls((uint32_t)s) - kSlLog)) - 1;
    unsigned fl, sl;
    mapping(s, fl, sl);
    if (fl >= kFlCount) return nullptr;
    uint32_t slMap = g_slMap[fl] & (~0u << sl);
    if (!slMap) {
        uint32_t flMap = fl + 1 < 32 ? g_flMap & (~0u << (fl + 1)) : 0;
        if (!flMap) return nullptr;
        fl = (unsigned)__builtin_ctz(flMap);
        slMap = g_slMap[fl];
    }
    return g_heads[fl][(unsigned)__builtin_ctz(slMap)];
}

void init() {
    if (g_top) return;
    char* top = (char*)EndOfHeap();
#if !defined(HS_PS2_EXTENDED_RAM)
    if ((uintptr_t)top > kRetailTop) top = (char*)kRetailTop;
#endif
#if defined(HS_PS2_HEAP_LIMIT_KB)
    if (top > _end + ((size_t)HS_PS2_HEAP_LIMIT_KB << 10)) top = _end + ((size_t)HS_PS2_HEAP_LIMIT_KB << 10);
#endif
    g_base = (char*)(((uintptr_t)_end + 15) & ~(uintptr_t)15);
    g_top = (char*)((uintptr_t)top & ~(uintptr_t)15);
    Block* first = (Block*)(g_base + kHdr);
    g_sentinel = (Block*)(g_top - kHdr);
    first->prevPhys = nullptr;
    first->sizeFlags = (uint32_t)((char*)g_sentinel - (char*)first) | kFree;
    g_sentinel->prevPhys = first;
    g_sentinel->sizeFlags = kPrevFree;  // size 0, in use
    insert(first);
}

size_t block_size(size_t n) {
    size_t bs = (n + kHdr + 15) & ~(size_t)15;
    return bs < kMinBlock ? kMinBlock : bs;
}
// The largest free block: what the next big request can get.
size_t largest_free() {
    if (!g_flMap) return 0;
    unsigned fl = fls(g_flMap);
    size_t best = 0;
    for (Block* b = g_heads[fl][fls(g_slMap[fl])]; b; b = b->nextFree)
        if (b->size() > best) best = b->size();
    return best > kHdr ? best - kHdr : 0;
}
size_t pool_size() { return (size_t)(g_top - g_base); }
size_t taken() { return pool_size() - largest_free(); }  // all but the biggest hole: fragmentation shows here

void* g_caller;  // who called the allocator last (for the failure log)
extern "C" int hs_fog_owner(const void* payload, char* out, size_t n) __attribute__((weak));

// A check of the heap's own bookkeeping, for an act change (the moment the
// placement rules and the held block do their carving): every block's size is
// a multiple of 16 and at least the minimum, the walk ends exactly at the top
// sentinel, each block's "previous is free" flag matches the block below it,
// no two free blocks touch, a free block's successor points back at it, and the
// free lists hold exactly the free blocks found. Built with interrupts off,
// logged after.
void heap_check(const char* when) {
    char what[160] = "";
    unsigned used = 0, freeN = 0, listed = 0;
    size_t freeBytes = 0, listedBytes = 0;
    {
        Locked l;
        Block* prev = nullptr;
        Block* b = (Block*)(g_base + kHdr);
        while (b != g_sentinel && !what[0]) {
            size_t sz = b->size();
            if (sz < kMinBlock || (sz & 15)) { snprintf(what, sizeof what, "block @%06x has size %u", (unsigned)((char*)b - g_base), (unsigned)sz); break; }
            Block* n = b->next();
            if ((char*)n > (char*)g_sentinel) { snprintf(what, sizeof what, "block @%06x runs past the top", (unsigned)((char*)b - g_base)); break; }
            if (prev && prev->isFree() != !!(b->sizeFlags & kPrevFree)) { snprintf(what, sizeof what, "block @%06x: previous-free flag wrong", (unsigned)((char*)b - g_base)); break; }
            if (prev && prev->isFree() && b->isFree()) { snprintf(what, sizeof what, "free blocks touch at @%06x", (unsigned)((char*)b - g_base)); break; }
            if (b->isFree()) {
                freeN++, freeBytes += sz;
                if (n != g_sentinel && n->prevPhys != b) { snprintf(what, sizeof what, "block @%06x: successor's back pointer wrong", (unsigned)((char*)b - g_base)); break; }
            } else used++;
            prev = b;
            b = n;
        }
        if (!what[0] && b != g_sentinel) snprintf(what, sizeof what, "the walk missed the sentinel");
        if (!what[0]) {
            for (unsigned fl = 0; fl < kFlCount; fl++)
                for (unsigned sl = 0; sl < kSlCount; sl++)
                    for (Block* f = g_heads[fl][sl]; f; f = f->nextFree) {
                        if (!f->isFree()) { snprintf(what, sizeof what, "a used block is on a free list"); fl = kFlCount; break; }
                        listed++, listedBytes += f->size();
                    }
            if (!what[0] && (listed != freeN || listedBytes != freeBytes))
                snprintf(what, sizeof what, "free lists hold %u blocks (%u KiB), the walk found %u (%u KiB)", listed,
                         (unsigned)(listedBytes >> 10), freeN, (unsigned)(freeBytes >> 10));
        }
    }
    if (what[0]) hs_log("heap check (%s): CORRUPT: %s", when, what);
    else hs_log("heap check (%s): ok, %u used and %u free blocks, %u KiB free", when, used, freeN, (unsigned)(freeBytes >> 10));
}

// What bounds a free gap (or a held block): the six used blocks below it and
// three above, with Fog's owner tag where there is one. target null: the largest
// free block. Built with interrupts off, logged after.
void gap_report(Block* target, const char* why) {
    static char text[700];
    int len = 0;
    {
        Locked l;
        if (!target) {
            for (Block* b = (Block*)(g_base + kHdr); b != g_sentinel; b = b->next())
                if (b->isFree() && (!target || b->size() > target->size())) target = b;
        }
        Block* ring[6] = {};
        unsigned seen = 0;
        for (Block* b = (Block*)(g_base + kHdr); b != g_sentinel; b = b->next()) {
            if (b == target) break;
            if (!b->isFree()) ring[seen++ % 6] = b;
        }
        auto one = [&](Block* b) {
            char who[48] = "not Fog's";
            if (hs_fog_owner) hs_fog_owner(b->payload(), who, sizeof who);
            len += snprintf(text + len, sizeof text - len, " %uK %s,", (unsigned)(b->size() >> 10), who);
        };
        len += snprintf(text + len, sizeof text - len, "gap (%s) @%06x %u KiB%s; below:", why,
                        target ? (unsigned)((char*)target - g_base) : 0u, target ? (unsigned)(target->size() >> 10) : 0u,
                        target && target->isFree() ? " free" : " held");
        for (unsigned i = seen > 6 ? seen - 6 : 0; i < seen; i++) one(ring[i % 6]);
        len += snprintf(text + len, sizeof text - len, " above:");
        Block* a = target ? target->next() : nullptr;
        for (int i = 0; a && a != g_sentinel && i < 3; i++, a = a->next()) {
            if (a->isFree()) len += snprintf(text + len, sizeof text - len, " free %uK,", (unsigned)(a->size() >> 10));
            else one(a);
        }
    }
    hs_log("heap: %s", text);
}

extern "C" void hs_mem_report_owners(void) __attribute__((weak));  // overrides/fog_exact_alloc.cpp
extern "C" int hs_fog_owner(const void* payload, char* out, size_t n) __attribute__((weak));
// Before a request fails: the game's caches that can give memory back at once
// (overrides/d2cmp.cpp: tile libraries no room uses, cached tiles). Nonzero when
// something was freed and the request is worth trying again; it frees nothing the
// second time, so the retry ends.
extern "C" int hs_heap_last_resort(size_t n) __attribute__((weak));
bool last_resort(size_t n) { return hs_heap_last_resort && hs_heap_last_resort(n); }
void out_of_memory(const char* who, size_t n) {
    // Every failure up to 20, then every 100th: a caller that retries shows up.
    static unsigned s_count;
    if (++s_count > 20 && s_count % 100) return;
    size_t used, largest;
    {
        Locked l;
        used = g_used;
        largest = largest_free();
    }
    hs_log("heap: failure %u: %s(%u KiB) from %p failed: %u KiB in use, %u KiB free, largest free block %u KiB, %u KiB in all",
           s_count, who, (unsigned)(n >> 10), g_caller, (unsigned)(used >> 10), (unsigned)((pool_size() - used) >> 10),
           (unsigned)(largest >> 10), (unsigned)(pool_size() >> 10));
    if (s_count == 1) {  // who asked: the allocator's caller is often only operator new
        hs_log("heap: failure 1 asked for %u bytes", (unsigned)n);
        hs_backtrace("heap failure");
    }
    if (s_count == 1 && hs_mem_report_owners) hs_mem_report_owners();  // who holds the heap
    if (s_count == 1) gap_report(nullptr, "largest free at the failure");
    if (s_count == 1) {
        // The heap's map, bottom to top: free runs of 64 KiB and up, and how
        // much is used between them (in how many blocks, the biggest). Built
        // with interrupts off, logged after.
        static char map[1600];
        int len = 0;
        {
            Locked l;
            size_t usedRun = 0, usedBig = 0;
            unsigned usedCount = 0;
            Block* lastUsed = nullptr;
            for (Block* b = (Block*)(g_base + kHdr); b != g_sentinel && len < (int)sizeof map - 160; b = b->next()) {
                if (b->isFree() && b->size() >= (64u << 10)) {
                    len += snprintf(map + len, sizeof map - len, " [%u KiB in %u, max %u] FREE@%06x %u KiB\n",
                                    (unsigned)(usedRun >> 10), usedCount, (unsigned)(usedBig >> 10),
                                    (unsigned)((char*)b - g_base), (unsigned)(b->size() >> 10));
                    if (b->size() >= (512u << 10) && hs_fog_owner) {  // a gap that matters: who is on either side
                        Block* above = b->next();
                        char lo[48] = "?", hi[48] = "?";
                        if (lastUsed) { if (!hs_fog_owner(lastUsed->payload(), lo, sizeof lo)) snprintf(lo, sizeof lo, "not Fog's"); }
                        if (above != g_sentinel && !above->isFree())
                            if (!hs_fog_owner(above->payload(), hi, sizeof hi)) snprintf(hi, sizeof hi, "not Fog's");
                        len += snprintf(map + len, sizeof map - len, "   below: %u KiB %s; above: %u KiB %s\n",
                                        lastUsed ? (unsigned)(lastUsed->size() >> 10) : 0u, lo,
                                        (unsigned)(above->size() >> 10), hi);
                    }
                    usedRun = usedBig = 0;
                    usedCount = 0;
                } else if (!b->isFree()) {
                    usedRun += b->size();
                    usedCount++;
                    if (b->size() > usedBig) usedBig = b->size();
                    lastUsed = b;
                }
            }
            snprintf(map + len, sizeof map - len, " [%u KiB in %u, max %u] top\n", (unsigned)(usedRun >> 10), usedCount,
                     (unsigned)(usedBig >> 10));
        }
        for (char* line = map; *line;) {
            char* end = strchr(line, '\n');
            if (end) *end = 0;
            hs_log("heap map:%s", line);
            if (!end) break;
            line = end + 1;
        }
    }
}

// Give the tail of used block b past bs bytes back, merging it with a free
// block above.
void trim(Block* b, size_t bs) {
    size_t rest = b->size() - bs;
    if (rest < kMinBlock) return;
    b->sizeFlags = (uint32_t)bs | (b->sizeFlags & kPrevFree);
    g_used -= rest;
    Block* r = (Block*)((char*)b + bs);
    r->sizeFlags = (uint32_t)rest | kFree;
    Block* n = r->next();
    if (n->isFree()) {
        remove(n);
        r->sizeFlags += (uint32_t)n->size();
        n = r->next();
    }
    n->prevPhys = r;
    n->sizeFlags |= kPrevFree;
    insert(r);
}
// Take free block b off its list and mark it used.
void take(Block* b) {
    remove(b);
    b->sizeFlags &= ~kFree;
    b->next()->sizeFlags &= ~kPrevFree;
    g_used += b->size();
    if (g_used > g_peak) g_peak = g_used;
}

// Big blocks from the top, small ones from the bottom. A request of kBig or
// more takes the highest free block that fits and is carved from that block's
// top end; smaller ones take the low end of whatever block find() gives (trim
// hands back the tail). Small churn then stays out of the space big files need:
// after an act change emptied the caches, Act 4's town (Tyrael's sprites, two
// files of 789 and 825 KiB) found 3.9 MB free but no piece over 637 KiB
// (PORTING_LOG, 2026-11-26).
constexpr size_t kBig = 256u << 10;  // what the act-change hold and its remainder are for
// Blocks of this size and up come from the highest free block that fits, carved
// from its top end; smaller ones from the bottom: the free space stays in the
// middle in one piece. At 256 KiB (kBig) the middle was chopped up by the
// 4-256 KiB blocks (file buffers, decoded sprites, UI images): 2.5 MB free in
// pieces of 88 KiB at Act 4's town (PORTING_LOG, 2026-11-27).
constexpr size_t kTop = 256u << 10;  // 4 KiB was tried: the largest piece at Act 4 went from 88 to 139 KiB, no more
Block* find_highest(size_t s) {
    unsigned fl0, sl0;
    mapping(s, fl0, sl0);
    Block* best = nullptr;
    for (unsigned fl = fl0; fl < kFlCount; fl++) {
        if (!(g_flMap & (1u << fl))) continue;
        for (unsigned sl = fl == fl0 ? sl0 : 0; sl < kSlCount; sl++)
            for (Block* b = g_heads[fl][sl]; b; b = b->nextFree)
                if (b->size() >= s && b > best) best = b;
    }
    return best;
}
// The lowest free block of kSpan or more that holds s bytes (s < kSpan).
constexpr size_t kSpan = 64u << 10;
Block* find_lowest(size_t s) {
    unsigned fl0, sl0;
    mapping(kSpan, fl0, sl0);
    Block* best = nullptr;
    for (unsigned fl = fl0; fl < kFlCount; fl++) {
        if (!(g_flMap & (1u << fl))) continue;
        for (unsigned sl = fl == fl0 ? sl0 : 0; sl < kSlCount; sl++)
            for (Block* b = g_heads[fl][sl]; b; b = b->nextFree)
                if (b->size() >= s && b->size() >= kSpan && (!best || b < best)) best = b;
    }
    return best;
}
// Free block b becomes a free low part and a used top part of bs bytes.
void* carve_top(Block* b, size_t bs) {
    take(b);
    size_t rest = b->size() - bs;
    if (rest < kMinBlock) return b->payload();
    Block* nb = (Block*)((char*)b + rest);
    nb->sizeFlags = (uint32_t)bs | kPrevFree;  // used; the low part below it is free
    nb->prevPhys = b;
    b->sizeFlags = (uint32_t)rest | kFree | (b->sizeFlags & kPrevFree);
    g_used -= rest;
    insert(b);
    return nb->payload();
}

// A block held for an act's big loads (hs_heap_hold_big): set aside right
// after an act change has emptied the caches, when the heap is least broken
// up, and given back for the first request of kHoldRelease or more (which then
// lands in it), for any request that would fail without it, or when its time
// runs out.
constexpr size_t kHoldRelease = 700u << 10;  // above Fog's 512 KiB pool blocks, below Tyrael's 789 KiB
constexpr uint32_t kHoldMs = 90000;           // an act's load is slow under emulation
void* g_hold;
uint32_t g_holdUntil;
void heap_free(void* p);
// Why it ended, for the log: 1 a big request, 2 a request that would fail, 3 time.
void release_hold(size_t n, bool failed = false) {
    if (!g_hold) return;
    bool big = n >= kHoldRelease, late = (int32_t)(hs_ticks_ms() - g_holdUntil) >= 0;
    if (!failed && !big && !late) return;
    void* h;
    {
        Locked l;
        h = g_hold;
        g_hold = nullptr;
    }
    heap_free(h);
    hs_log("heap: the held block given back: %s (request %u KiB)", failed ? "a request would have failed" : big ? "a big request" : "time ran out",
           (unsigned)(n >> 10));
}

// n bytes from the low end of the held block; the rest stays the hold. Null when
// the block would be left too small to matter.
void* hold_take(size_t n) {
    static unsigned s_taken;
    void* out = nullptr;
    size_t bs = block_size(n), left = 0;
    {
        Locked l;
        if (!g_hold) return nullptr;
        Block* b = from_payload(g_hold);
        size_t total = b->size();
        if (total < bs + kBig) return nullptr;
        Block* r = (Block*)((char*)b + bs);
        r->sizeFlags = (uint32_t)(total - bs);  // used, and so is the block below it
        b->sizeFlags = (uint32_t)bs | (b->sizeFlags & kPrevFree);
        g_hold = r->payload();
        out = b->payload();
        left = total - bs;
    }
    if (++s_taken <= 12) {
        size_t big;
        uint32_t fm;
        {
            Locked l;
            big = largest_free();
            fm = g_flMap;
        }
        hs_log("heap: %u bytes served from the held block (%u KiB left held); free: largest %u KiB, flMap %08x, need class from %u bytes",
               (unsigned)n, (unsigned)(left >> 10), (unsigned)(big >> 10), (unsigned)fm, (unsigned)bs);
    }
    return out;
}

void* heap_alloc(size_t n) {
    release_hold(n);
    {
        Locked l;
        init();
        size_t bs = block_size(n);
        if (n >= kTop && n <= pool_size()) {
            if (Block* b = find_highest(bs)) return carve_top(b, bs);
        }
        Block* b = n <= pool_size() ? find(bs) : nullptr;
        // A smaller request that would split a big free block splits the
        // lowest one instead, so small blocks fill from the bottom and don't
        // pin the big spans above: the Act 4 failure's heap map had 64-250 KiB
        // gaps parted by two to seven blocks of a few KiB.
        if (b && b->size() >= kSpan) b = find_lowest(bs);
        if (b) {
            take(b);
            trim(b, bs);
            return b->payload();
        }
    }
    if (g_hold) {
        // A request that fits nowhere else is served from inside the held block
        // (at its low end), which stays held for the big loads: releasing it at
        // the first such request, the loading palette's 433 KiB, let ordinary
        // loads cut the whole block up (PORTING_LOG, 2026-11-27).
        if (void* p = hold_take(n)) return p;
        release_hold(n, true);
        return heap_alloc(n);
    }
    if (last_resort(n)) return heap_alloc(n);
    out_of_memory("malloc", n);
    return nullptr;
}
void heap_free(void* p) {
    if (!p) return;
    Locked l;
    Block* b = from_payload(p);
    g_used -= b->size();
    b->sizeFlags |= kFree;
    if (b->sizeFlags & kPrevFree) {
        Block* below = b->prevPhys;
        remove(below);
        below->sizeFlags += (uint32_t)b->size();
        b = below;
    }
    Block* n = b->next();
    if (n->isFree()) {
        remove(n);
        b->sizeFlags += (uint32_t)n->size();
        n = b->next();
    }
    n->prevPhys = b;
    n->sizeFlags |= kPrevFree;
    insert(b);
}
void* carve_aligned(Block* b, size_t align, size_t bs);
void* heap_memalign(size_t align, size_t n) {
    if (align <= 16) return heap_alloc(n);
    release_hold(n);
    if (align & (align - 1)) return nullptr;
    {
        Locked l;
        init();
        // No placement rules here: the Win32 regions come through memalign, and
        // sending them to the top or the lowest big block made the heap worse
        // (PORTING_LOG, 2026-11-26: holds of 1.1-1.5 MB, not 1.6, and the largest
        // free piece at Act 4 400 KiB, not 776).
        Block* b = n <= pool_size() ? find(block_size(n) + align + kMinBlock) : nullptr;  // room for a leading gap
        if (b) return carve_aligned(b, align, block_size(n));
    }
    if (g_hold) {
        release_hold(n, true);
        return heap_memalign(align, n);
    }
    if (last_resort(n)) return heap_memalign(align, n);
    out_of_memory("memalign", n);
    return nullptr;
}
void* carve_aligned(Block* b, size_t align, size_t bs) {
    take(b);
    uintptr_t p = (uintptr_t)b->payload();
    uintptr_t a = (p + align - 1) & ~(uintptr_t)(align - 1);
    if (a != p && a - p < kMinBlock) a += align;
    if (a != p) {  // the gap below becomes a free block of its own
        size_t gap = a - p;
        Block* nb = (Block*)(a - kHdr);
        nb->sizeFlags = (uint32_t)(b->size() - gap);  // used, and the block below it is free
        b->sizeFlags = (uint32_t)gap | kFree | (b->sizeFlags & kPrevFree);
        nb->prevPhys = b;
        nb->sizeFlags |= kPrevFree;
        g_used -= gap;
        insert(b);
        b = nb;
    }
    trim(b, bs);
    return b->payload();
}
void* heap_realloc(void* p, size_t n) {
    if (!p) return heap_alloc(n);
    if (!n) { heap_free(p); return nullptr; }
    Block* b = from_payload(p);
    size_t bs = block_size(n), cur;
    {
        Locked l;
        cur = b->size();
        if (bs <= cur) { trim(b, bs); return p; }
        Block* nx = b->next();
        if (nx->isFree() && cur + nx->size() >= bs) {  // grow into the free block above
            remove(nx);
            b->sizeFlags += (uint32_t)nx->size();
            b->next()->sizeFlags &= ~kPrevFree;
            g_used += nx->size();
            if (g_used > g_peak) g_peak = g_used;
            trim(b, bs);
            return p;
        }
    }
    void* q = heap_alloc(n);
    if (!q) return nullptr;
    memcpy(q, p, cur - kHdr);
    heap_free(p);
    return q;
}
size_t heap_usable(void* p) { return p ? from_payload(p)->size() - kHdr : 0; }
}  // namespace

// ---- The newlib allocator interface, all of it ----------------------------------
extern "C" {
void* malloc(size_t n) {
    g_caller = __builtin_return_address(0);
    return heap_alloc(n);
}
void free(void* p) { heap_free(p); }
void* realloc(void* p, size_t n) { return heap_realloc(p, n); }
void* calloc(size_t count, size_t size) {
    if (size && count > (size_t)-1 / size) return nullptr;
    void* p = heap_alloc(count * size);
    if (p) memset(p, 0, count * size);
    return p;
}
void* memalign(size_t align, size_t n) {
    g_caller = __builtin_return_address(0);
    return heap_memalign(align, n);
}
void* aligned_alloc(size_t align, size_t n) { return heap_memalign(align, n); }
int posix_memalign(void** out, size_t align, size_t n) {
    void* p = heap_memalign(align, n);
    if (!p) return 12;  // ENOMEM
    *out = p;
    return 0;
}
void* valloc(size_t n) { return heap_memalign(4096, n); }
void* pvalloc(size_t n) { return heap_memalign(4096, (n + 4095) & ~(size_t)4095); }
size_t malloc_usable_size(void* p) { return heap_usable(p); }
struct mallinfo mallinfo(void) {
    Locked l;
    init();
    struct mallinfo mi = {};
    mi.arena = pool_size();
    mi.uordblks = g_used;
    mi.fordblks = pool_size() - g_used;
    mi.usmblks = g_peak;
    return mi;
}
void malloc_stats(void) {}
int mallopt(int, int) { return 0; }
int malloc_trim(size_t) { return 0; }

void* _malloc_r(struct _reent*, size_t n) { return heap_alloc(n); }
void _free_r(struct _reent*, void* p) { heap_free(p); }
void* _realloc_r(struct _reent*, void* p, size_t n) { return heap_realloc(p, n); }
void* _calloc_r(struct _reent*, size_t count, size_t size) { return calloc(count, size); }
void* _memalign_r(struct _reent*, size_t align, size_t n) { return heap_memalign(align, n); }
void* _valloc_r(struct _reent*, size_t n) { return valloc(n); }
void* _pvalloc_r(struct _reent*, size_t n) { return pvalloc(n); }
size_t _malloc_usable_size_r(struct _reent*, void* p) { return heap_usable(p); }
struct mallinfo _mallinfo_r(struct _reent*) { return mallinfo(); }
void _malloc_stats_r(struct _reent*) {}
int _mallopt_r(struct _reent*, int, int) { return 0; }
int _malloc_trim_r(struct _reent*, size_t) { return 0; }

// Nothing should grow a program break any more: everything is in the pool.
void* _sbrk(ptrdiff_t incr) {
    if (incr == 0) return _end;
    out_of_memory("sbrk", (size_t)incr);
    return (void*)-1;
}
}  // extern "C"

// ---- Regions (VirtualAlloc) -------------------------------------------------------
extern "C" void* hs_vm_reserve(size_t size, size_t align) {
    g_caller = __builtin_return_address(0);
    size = (size + 15) & ~(size_t)15;
    void* p = heap_memalign(align < 16 ? 16 : align, size);
    if (!p) return nullptr;
    g_vmLive += size;
    if (size >= (1u << 20)) hs_log("hs_vm_reserve(%u KiB) -> %p", (unsigned)(size >> 10), p);
    return memset(p, 0, size);
}

extern "C" void hs_vm_decommit(void* p, size_t size) { memset(p, 0, size); }

extern "C" void hs_vm_release(void* p, size_t size) {
    size = (size + 15) & ~(size_t)15;
    g_vmLive -= size;
    heap_free(p);
}

// How much room the heap has now: bytes free in all and the largest free block.
// 0 while a block is held for an act's loads (its bytes are spare, and it is given
// back the moment a request would fail), else 1.
extern "C" int hs_heap_room(size_t* freeBytes, size_t* largest) {
    Locked l;
    init();
    if (g_hold) return 0;
    *freeBytes = pool_size() - g_used;
    *largest = largest_free();
    return 1;
}

// Whether the block held for an act's big loads would take a request of n bytes
// (one of kHoldRelease or more releases it and lands in it). For the sprite arena
// (overrides/fog_exact_alloc.cpp), whose big files otherwise never ask the heap
// and so never got the block held for them.
extern "C" int hs_heap_holds_for(size_t n) {
    Locked l;
    init();
    return g_hold && n >= kHoldRelease && from_payload(g_hold)->size() >= block_size(n);
}

extern "C" // Set aside n bytes at the top of the heap for up to ms milliseconds, for the
// big loads of an act just changed to (overrides/act_change_flush.cpp).
// Up to n bytes: the largest free block, if smaller, is held whole. Quietly:
// not finding n isn't a failure.
extern "C" void hs_heap_hold_big(size_t n, uint32_t ms) {
    heap_check("at an act change");
    if (g_hold) {  // the last act's hold: back to the heap, so this one is the biggest piece there is
        void* h;
        {
            Locked l;
            h = g_hold;
            g_hold = nullptr;
        }
        heap_free(h);
        hs_log("heap: the held block given back: a new act change");
    }
    size_t got;
    {
        Locked l;
        init();
        size_t largest = largest_free();
        if (largest < kBig) return;
        got = block_size(n < largest ? n : largest);
        if (got > largest + kHdr) got = (largest + kHdr) & ~(size_t)15;  // the block itself
        Block* b = find_highest(got);
        if (!b) return;
        g_hold = carve_top(b, got);
        g_holdUntil = hs_ticks_ms() + (ms > kHoldMs ? ms : kHoldMs);
    }
    hs_log("heap: %u KiB held for the act's big loads", (unsigned)(got >> 10));
    gap_report(from_payload(g_hold), "the held block");
}

void hs_mem_query(hs_mem_info* out) {
    {
        Locked l;
        init();
        out->heap_taken = taken();
        out->heap_in_use = g_used;
        out->heap_limit = pool_size();
    }
    out->image = (size_t)(_end - _ftext);
    static size_t s_takenPeak;
    if (out->heap_taken > s_takenPeak) s_takenPeak = out->heap_taken;
    out->heap_peak = s_takenPeak;
    // A retail PS2, even when PCSX2's Extended RAM is lending more: the game sizes
    // its sprite, tile and sound caches from this (D2Client UI/Draw.cpp).
    out->phys_total = 32u << 20;
    // The stack scan reads every thread's stack byte by byte: at most once a second.
    // Overrides call this on hot paths only to ask for phys_total (3.3% of a fight
    // was this scan; PORTING_LOG, 2026-12-04).
    static uint32_t s_scanned;
    static size_t s_stacks, s_deepest;
    static bool s_once;
    uint32_t now = hs_ticks_ms();
    if (!s_once || now - s_scanned >= 1000) {
        s_once = true;
        s_scanned = now;
        hs_ee_stack_usage(&s_stacks, &s_deepest);
    }
    out->stacks = s_stacks;
    out->stack_deepest = s_deepest;
    out->main_stack_deepest = hs_ee_main_stack_deepest();
}
