// Fog's pool allocator, exact-size above 256 bytes on a small-RAM target.
//
// Fog rounds every request up to a power of two and carves slots from 64 KiB
// and 512 KiB blocks that it keeps while any slot in them lives. In the Rogue
// Encampment that was 3.5 MB of the Client pool's committed blocks unused, plus
// the rounding (PORTING_LOG, 2026-11-18). On the PS2 (the game is told 32 MB),
// requests over kExactAbove bytes skip the pools and get exactly their size
// behind a 16-byte header: from malloc, or from 64 KiB the region allocator.
// Smaller ones, which pack densely, stay in Fog's pools.
//
// Each header sits on its manager's list, so the manager's teardown
// (FreeMemoryPool, e.g. at the end of a game) frees them as Fog frees its own.
// Frees and reallocs recognise a header by a check word tied to its address;
// anything else goes to Fog unchanged. Fog's own malloc "overflow" (managers
// with a pool id, AsyncData's buffers, growth inside Fog's ReAlloc) stays Fog's.
//
// Wrapped entry points: every call from outside Fog/Memory.cpp (the game's
// FOG_* imports). Calls inside that object reach Fog's originals, which is
// what Fog's internals need. Off on Linux and Windows (they report more RAM).
// The EE never pre-empts a thread, so the lists need no lock there.
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Source/Fog/D2MemoryManagerStrc.h"
#include "Source/Fog/D2PoolManagerStrc.h"
#include "Source/Fog/Memory.data.h"
#include "Redivivus/port/platform.h"
#include "Redivivus/port/win32/memstats.h"

#if defined(HS_FAKE_I386)
#  define HS_FOG_CC
#else
#  define HS_FOG_CC __attribute__((__fastcall__))
#endif

#define HS_FOG_ORIG(sym) __asm__("hs_orig_" #sym)
extern "C" {
HS_FOG_CC void* hs_orig_Alloc(D2PoolManagerStrc*, size_t, char*, int32_t)
    HS_FOG_ORIG(_ZN3Fog6Memory5AllocEP17D2PoolManagerStrcjPci);
HS_FOG_CC void* hs_orig_AllocClient(size_t, char*, int32_t, int32_t)
    HS_FOG_ORIG(_ZN3Fog6Memory17AllocClientMemoryEjPcii);
HS_FOG_CC void* hs_orig_AllocServer(D2PoolManagerStrc*, size_t, char*, int32_t, int32_t)
    HS_FOG_ORIG(_ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcjPcii);
HS_FOG_CC void* hs_orig_ReAllocServer(D2PoolManagerStrc*, void*, size_t, char*, int, int)
    HS_FOG_ORIG(_ZN3Fog6Memory19ReAllocServerMemoryEP17D2PoolManagerStrcPvjPcii);
HS_FOG_CC int hs_orig_FreeClient(void*, char*, int32_t, int32_t)
    HS_FOG_ORIG(_ZN3Fog6Memory16FreeClientMemoryEPvPcii);
HS_FOG_CC int hs_orig_FreeServer(D2PoolManagerStrc*, void*, char*, int32_t, int32_t)
    HS_FOG_ORIG(_ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii);
void hs_orig_FreeMemoryPool(D2PoolManagerStrc*) HS_FOG_ORIG(_ZN3Fog6Memory14FreeMemoryPoolEP17D2PoolManagerStrc);
HS_FOG_CC void* hs_orig_AllocAndLoad(D2PoolManagerStrc*, char*, uint32_t*, char*, int32_t)
    HS_FOG_ORIG(_ZN6D2Hell25D2FILE_AllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i);
}

extern "C" int hs_sprite_make_room(int line) __attribute__((weak));
extern "C" int hs_heap_holds_for(size_t n) __attribute__((weak));  // backend/ps2/memory.cpp
extern "C" int hs_gs_enabled(void) __attribute__((weak));  // backend/ps2/video.cpp
#ifndef HS_GS_TILE_MEMORY_TO_SPRITES_KIB  // sprite_cache_cap.cpp has the why
#  define HS_GS_TILE_MEMORY_TO_SPRITES_KIB 0
#endif  // d2cmp.cpp
extern "C" int hs_heap_room(size_t* freeBytes, size_t* largest) __attribute__((weak));  // backend/ps2/memory.cpp
// The file asking, while take() is in raw_alloc: for the heap's last resort (d2cmp.cpp).
extern "C" { extern const char* volatile hs_fog_request_file; }

namespace {
constexpr size_t kExactAbove = 256;  // Fog's 512-byte class and up
constexpr size_t kRegionFrom = 64u << 10;  // and up: the region allocator (see raw_alloc)
constexpr uint32_t kCheck = 0x46E6A11Cu;
constexpr int kManagers = 8;

struct Hdr {  // 16 bytes, so the user block keeps malloc's alignment
    Hdr* next;
    Hdr* prev;
    uint32_t check;  // (uintptr_t)this ^ kCheck
    uint32_t size : 24;  // requests of 16 MB and up stay Fog's
    uint32_t site : 8;   // index into g_sites: who asked
};
static_assert(sizeof(Hdr) == 16 || sizeof(void*) == 8, "header must be 16 bytes on 32-bit targets");

Hdr g_lists[kManagers];  // circular, one sentinel per pool manager
size_t g_live, g_peak, g_count, g_under16;  // g_under16: blocks malloc placed below 16-byte alignment

// Live bytes per call site (the file and line the game passes Fog), for the
// memory report: which tables and caches own the exact-size heap. Slot 0
// collects sites past the table's 255.
struct Site {
    const char* file;
    int32_t line;
    uint32_t count;
    size_t live, peak;
};
Site g_sites[256];
unsigned g_reports;

uint8_t site_of(const char* file, int32_t line) {
    unsigned h = ((unsigned)(uintptr_t)file ^ (unsigned)line * 2654435761u) >> 24;
    for (unsigned i = 0; i < 255; i++) {
        unsigned k = 1 + (h + i) % 255;
        Site& s = g_sites[k];
        if (s.file == file && s.line == line) return (uint8_t)k;
        if (!s.file && !s.line) {
            s.file = file ? file : "?";
            s.line = line;
            return (uint8_t)k;
        }
    }
    return 0;
}
// Whole-file buffers of 32 KiB and up still live, by name (D2FILE_AllocAndLoadD2File below).
struct BigFile {
    Hdr* h;
    char name[40];
};
BigFile g_files[96];
void file_forget(Hdr* h) {
    for (BigFile& f : g_files)
        if (f.h == h) f.h = nullptr;
}

void site_add(Hdr* h, size_t n) {
    Site& s = g_sites[h->site];
    s.live += n;
    s.count++;
    if (s.live > s.peak) s.peak = s.live;
}
void site_sub(Hdr* h, size_t n) {
    Site& s = g_sites[h->site];
    s.live -= n;
    s.count--;
}

int g_on = -1;  // decided at the first call: a small-RAM target
bool on() {
    if (g_on < 0) {
        hs_mem_info mi = {};
        hs_mem_query(&mi);
        g_on = mi.phys_total && mi.phys_total <= (32u << 20);
        for (Hdr& h : g_lists) h.next = h.prev = &h;
        if (g_on) hs_log("fog: exact-size allocations above %u bytes", (unsigned)kExactAbove);
    }
    return g_on;
}

D2MemoryManagerStrc& sys() { return Fog::Memory::pGlobalPoolSystem; }
int manager_index(D2PoolManagerStrc* m) {
    if (!m) return 0;
    ptrdiff_t i = m - sys().pManagers;
    return i >= 0 && i < kManagers ? (int)i : -1;
}
uint32_t check_of(Hdr* h) { return (uint32_t)(uintptr_t)h ^ kCheck; }

void link(Hdr* h, int list) {
    Hdr* head = &g_lists[list];
    h->next = head->next;
    h->prev = head;
    head->next->prev = h;
    head->next = h;
    h->check = check_of(h);
}
void unlink(Hdr* h) {
    h->prev->next = h->next;
    h->next->prev = h->prev;
    h->check = ~check_of(h);  // freed: a second free of it can be told from a stranger's block
}

// A block of ours, or null. Reads the 16 bytes before p: on the EE all RAM is
// readable, and the check word ties the header to its own address.
Hdr* ours(void* p) {
    if (!p || g_on != 1 || ((uintptr_t)p & 3)) return nullptr;
    Hdr* h = (Hdr*)p - 1;
#if !defined(_EE)
    // Off the EE the page before a block may not be mapped (a pooled block at the
    // start of Fog's own mapping: the all-acts sweep faulted freeing one at an act
    // change): a header that would start in the page before is ours only if that
    // page can be read (mincore says yes for a reserved, unreadable one).
    if (((uintptr_t)p & 4095) < sizeof(Hdr) && !hs_mem_readable(h, sizeof(Hdr))) {
        static int s_logged;
        if (s_logged++ < 4) hs_log("fog exact-size: the page before %p can't be read: not one of ours", p);
        return nullptr;
    }
#endif
    return h->check == check_of(h) && h->next->prev == h && h->prev->next == h ? h : nullptr;
}

// Big blocks (whole-file reads, sprite decodes: up to 575 KiB, mostly short-
// lived) come from the region allocator at the top of RAM, which coalesces its
// gaps; left in malloc's heap they cut it into holes the small objects
// couldn't use (1 MB at the first retail-cap run). Zeroed there by the backend.
bool in_region(size_t n) { return n >= kRegionFrom; }

// Arenas: memory reserved once and never given back, first fit with
// coalescing, for owners whose churn would otherwise break up the shared heap.
// When an arena is full its owner's blocks go to the heap as before.
//
// The client's sound samples (whole WAVs, 30-650 KiB, loaded and evicted all
// the time under its cache budget, overrides/sprite_cache_cap.cpp): in the
// shared heap their churn left 1.3 MB free in pieces of 73 KiB or less, and a
// fight's next big block failed (PORTING_LOG, 2026-11-20). Reserved at the
// first sound.
//
// The sprite cache (the decoded frames, Codec.cpp:0x561; the compressed files
// read for decoding, SpriteCache.cpp:0x3da/0x369; sprites kept as their raw
// file, SpriteCache.cpp:0x379, like Act 4's Tyrael, 789 + 825 KiB; the cache's
// own blocks, SpriteCache.cpp:0x517/0x96d): 20-800 KiB blocks evicted
// least-recently-used under its budget. 2.5 MB, with the cache's budget 2.5 MB
// (sprite_cache_cap.cpp): the fight benchmark 19% faster than a 2 MB cache in
// the shared heap. In the shared heap a 2.5 MB cache left it in pieces and Act
// 4's town ran out; with the arena but Tyrael's raw files in the heap it missed
// by 18 KiB; with them in the arena (emptied at every act change) the route
// reached Act 5 in 4 runs of 5 (PORTING_LOG, 2026-11-28).
#ifndef HS_SPRITE_ARENA_KIB  // compile definition; 0: no sprite arena
#  define HS_SPRITE_ARENA_KIB 2816  // 2560 until lvlprest was packed (lvlprest_compact.cpp, 313 KiB back; 2026-12-08)
#endif
struct Span { uint32_t at, size; };
struct Arena {
    const char* what;
    size_t bytes;
    int cap;  // free spans it can track
    Span* free;
    uint8_t* base;
    int spans;
    size_t used, peak, misses;
};
Span g_soundSpans[64];
Span g_spriteSpans[1024];  // one per cached block at worst, and the cache holds hundreds
// The client's sound files (sprite_cache_cap.cpp's HS_SOUND_CACHE_KIB, plus room
// for its pieces). With sounds replayed from SPU2 (sound_spu_cache.cpp) a file
// stays only until its first play, unless it loops.
#ifndef HS_SOUND_ARENA_KIB
#  define HS_SOUND_ARENA_KIB 288
#endif
Arena g_sound = {"sound sample", (size_t)HS_SOUND_ARENA_KIB << 10, 64, g_soundSpans};
Arena g_sprite = {"sprite cache", (size_t)HS_SPRITE_ARENA_KIB << 10, 1024, g_spriteSpans};
Arena* g_next;  // the arena for the next raw_alloc: set by take() and the sound-load wrapper

bool in(const Arena& a, const void* p) { return a.base && (const uint8_t*)p >= a.base && (const uint8_t*)p < a.base + a.bytes; }
bool in_arena(const void* p) { return in(g_sound, p) || in(g_sprite, p); }
void* arena_alloc(Arena& a, size_t bytes) {
    if (!a.bytes) return nullptr;
    if (!a.base) {
        // The sprite arena takes the 1,280 KiB the tile cache gives up when the GS draws
        // the ground (sprite_cache_cap.cpp).
        if (&a == &g_sprite && hs_gs_enabled && hs_gs_enabled()) a.bytes += (size_t)HS_GS_TILE_MEMORY_TO_SPRITES_KIB << 10;
        a.base = (uint8_t*)hs_vm_reserve(a.bytes, 64);
        if (!a.base) { a.bytes = 0; return nullptr; }
        a.free[0] = {0, (uint32_t)a.bytes};
        a.spans = 1;
        hs_log("fog: %u KiB %s arena", (unsigned)(a.bytes >> 10), a.what);
    }
    bytes = (bytes + 15) & ~(size_t)15;
    for (int i = 0; i < a.spans; i++) {
        if (a.free[i].size < bytes) continue;
        uint32_t at = a.free[i].at;
        a.free[i].at += (uint32_t)bytes;
        a.free[i].size -= (uint32_t)bytes;
        if (!a.free[i].size) {
            memmove(&a.free[i], &a.free[i + 1], sizeof(Span) * (size_t)(a.spans - i - 1));
            a.spans--;
        }
        a.used += bytes;
        if (a.used > a.peak) a.peak = a.used;
        return a.base + at;
    }
    a.misses++;
    return nullptr;
}
void arena_free(Arena& a, void* p, size_t bytes) {
    bytes = (bytes + 15) & ~(size_t)15;
    uint32_t at = (uint32_t)((uint8_t*)p - a.base);
    int i = 0;
    while (i < a.spans && a.free[i].at < at) i++;
    a.used -= bytes;
    // Joins the span before and/or after it when they touch; a new span only
    // when neither does. Out of spans: leak the block rather than corrupt.
    bool joinPrev = i > 0 && a.free[i - 1].at + a.free[i - 1].size == at;
    bool joinNext = i < a.spans && at + bytes == a.free[i].at;
    if (joinPrev && joinNext) {
        a.free[i - 1].size += (uint32_t)bytes + a.free[i].size;
        memmove(&a.free[i], &a.free[i + 1], sizeof(Span) * (size_t)(a.spans - i - 1));
        a.spans--;
    } else if (joinPrev) {
        a.free[i - 1].size += (uint32_t)bytes;
    } else if (joinNext) {
        a.free[i].at = at;
        a.free[i].size += (uint32_t)bytes;
    } else if (a.spans < a.cap) {
        memmove(&a.free[i + 1], &a.free[i], sizeof(Span) * (size_t)(a.spans - i));
        a.free[i] = {at, (uint32_t)bytes};
        a.spans++;
    }
}
size_t arena_largest(const Arena& a) {
    size_t m = 0;
    for (int i = 0; i < a.spans; i++) if (a.free[i].size > m) m = a.free[i].size;
    return m;
}
// The sprite cache's allocation sites (file and line as the game passes them).
bool sprite_site(const char* file, int32_t line) {
    if (!file) return false;
    if (line == 0x561) return strstr(file, "Codec.cpp") != nullptr;
    if (line == 0x517 || line == 0x96d || line == 0x3da || line == 0x369 || line == 0x379)
        return strstr(file, "SpriteCache.cpp") != nullptr;
    return false;
}

// The PS2 heap with room to spare for a block of n bytes: 1 MB free, and a piece that
// holds the block with 256 KiB over. (A flat "1.5 MB free and a piece of 512 KiB" sent
// Act 4's town into evicting Tyrael's 1.8 MB of files and the town's sprites in turn,
// 70 MB of reads in 250 frames, with 1.7 MB free in pieces up to 455 KiB: room for
// the small ones, which is all it takes to leave the big ones in the arena.)
int32_t g_requestLine;  // the line of the request take() is serving
[[maybe_unused]] bool heap_roomy(size_t n) {  // the rule before one direction a block; heap_spare replaced it
    size_t freeBytes = 0, largest = 0;
    return &hs_heap_room && hs_heap_room(&freeBytes, &largest) && freeBytes >= (1024u << 10) && largest >= n + (256u << 10);
}
// For a sprite block that overflows the arena, more is asked: 1.5 MB free and a piece
// left over of 768 KiB. Since a block is one direction (10-100 KiB, not 100-400), the
// rule above let nearly every one through: 1,953 in a session, scattered through the
// heap until a 512 KiB pool block had nowhere to go (PORTING_LOG, 2026-12-04).
bool heap_spare(size_t n) {
    size_t freeBytes = 0, largest = 0;
    return &hs_heap_room && hs_heap_room(&freeBytes, &largest) && freeBytes >= (1536u << 10) && largest >= n + (768u << 10);
}
// The sprite arena's blocks in use, by address, each with the sprite cache entry it
// belongs to when that is known (d2cmp.cpp says, at the allocation). With it, room
// for a block is made where it costs least: the run of neighbouring blocks and gaps,
// long enough, whose most recently drawn owner was drawn longest ago. Evicting "the
// oldest few" instead freed scattered pieces, and one block could cost the whole
// cache (Act 3, 2026-12-03: 176 MB read from disc in 250 frames).
struct UsedBlock { uint32_t at, size; void* owner; };
UsedBlock g_spriteUsed[1024];
int g_spriteUsedCount;
bool g_spriteUsedLost;  // the table overflowed once: its picture of the arena has holes
unsigned g_windowEvictions, g_windowSprites;
extern "C" {
void* hs_sprite_alloc_owner(int line) __attribute__((weak));        // d2cmp.cpp
void* hs_sprite_entry_of_data(const void* pData) __attribute__((weak));
int hs_sprite_entry_age(void* entry, uint32_t* lastAccess) __attribute__((weak));
int hs_sprite_evict(void* entry) __attribute__((weak));
}
void sprite_used_add(void* p, size_t bytes, void* owner) {
    bytes = (bytes + 15) & ~(size_t)15;
    if (g_spriteUsedCount >= 1024) { g_spriteUsedLost = true; return; }
    uint32_t at = (uint32_t)((uint8_t*)p - g_sprite.base);
    int i = g_spriteUsedCount;
    while (i > 0 && g_spriteUsed[i - 1].at > at) i--;
    memmove(&g_spriteUsed[i + 1], &g_spriteUsed[i], sizeof(UsedBlock) * (size_t)(g_spriteUsedCount - i));
    g_spriteUsed[i] = {at, (uint32_t)bytes, owner};
    g_spriteUsedCount++;
}
void sprite_used_remove(void* p) {
    uint32_t at = (uint32_t)((uint8_t*)p - g_sprite.base);
    for (int i = 0; i < g_spriteUsedCount; i++)
        if (g_spriteUsed[i].at == at) {
            memmove(&g_spriteUsed[i], &g_spriteUsed[i + 1], sizeof(UsedBlock) * (size_t)(g_spriteUsedCount - i - 1));
            g_spriteUsedCount--;
            return;
        }
}
// Evicts the owners of the cheapest run of `bytes`. False: no such run (blocks whose
// owner isn't known or is in use stand in every one), or nothing could be evicted.
// `anyAge` false: only a run nothing in which was drawn in the last second.
bool sprite_window_evict(size_t bytes, bool anyAge) {
    if (g_spriteUsedLost || !hs_sprite_evict || !hs_sprite_entry_age) return false;
    bytes = (bytes + 15) & ~(size_t)15;
    struct Seg { uint32_t at, size; void* owner; uint32_t age; bool ok; };
    static Seg seg[2100];
    int n = 0, u = 0, f = 0;
    while ((u < g_spriteUsedCount || f < g_sprite.spans) && n < 2100) {
        bool takeFree = u >= g_spriteUsedCount || (f < g_sprite.spans && g_sprite.free[f].at < g_spriteUsed[u].at);
        if (takeFree) {
            seg[n++] = {g_sprite.free[f].at, g_sprite.free[f].size, nullptr, 0, true};
            f++;
        } else {
            UsedBlock& b = g_spriteUsed[u++];
            if (!b.owner && hs_sprite_entry_of_data) b.owner = hs_sprite_entry_of_data(g_sprite.base + b.at + sizeof(Hdr));
            uint32_t age = 0;
            bool ok = b.owner && hs_sprite_entry_age(b.owner, &age);
            seg[n++] = {b.at, b.size, b.owner, age, ok};
        }
    }
    int bestI = -1, bestJ = -1;
    uint32_t bestCost = 0xFFFFFFFFu;
    for (int i = 0; i < n; i++) {
        size_t sum = 0;
        uint32_t newest = 0;
        for (int j = i; j < n; j++) {
            if (!seg[j].ok || (j > i && seg[j].at != seg[j - 1].at + seg[j - 1].size)) break;
            sum += seg[j].size;
            if (seg[j].owner && seg[j].age > newest) newest = seg[j].age;
            if (sum >= bytes) {
                if (newest < bestCost) { bestCost = newest; bestI = i; bestJ = j; }
                break;
            }
        }
    }
    if (bestI < 0) return false;
    // A run whose newest sprite was drawn within the last second is on screen now:
    // evicting it means loading it again this frame, and with two big ones (Tyrael's
    // 789 and 825 KiB files) each then evicts the other, every frame: 438 MB read in
    // 250 frames of 1.9 s. The caller tries the heap before coming back for such a run.
    if (!anyAge && bestCost && (uint32_t)(hs_ticks_ms() - bestCost) < 1000) return false;
    void* owners[96];
    int count = 0;
    for (int j = bestI; j <= bestJ; j++) {
        if (!seg[j].owner) continue;
        bool seen = false;
        for (int k = 0; k < count; k++) seen = seen || owners[k] == seg[j].owner;
        if (!seen && count < 96) owners[count++] = seg[j].owner;
    }
    int evicted = 0;
    for (int k = 0; k < count; k++) evicted += hs_sprite_evict(owners[k]) ? 1 : 0;  // frees come back through raw_free
    g_windowEvictions++;
    g_windowSprites += (unsigned)evicted;
    if (!(g_windowEvictions & (g_windowEvictions - 1)))
        hs_log("sprite cache: room made in the arena %u times, %u sprites evicted for it (this time %d for %u KiB)", g_windowEvictions,
               g_windowSprites, evicted, (unsigned)(bytes >> 10));
    return count == 0 || evicted > 0;
}
Hdr* raw_alloc(size_t n) {
    if (Arena* a = g_next) {
        g_next = nullptr;
        // A whole file the heap holds a block for goes there, not to the arena: after
        // an act change the heap sets its largest piece aside for the act's big files
        // (Tyrael's wings in Act 4's town: 789 and 825 KiB, drawn every frame). In the
        // arena the two evicted each other every frame for the 90 s the block sat
        // unused: 383 ms frames (PORTING_LOG, 2026-12-03, night).
        bool toHold = a == &g_sprite && &hs_heap_holds_for && hs_heap_holds_for(sizeof(Hdr) + n);
        Hdr* h = toHold ? nullptr : (Hdr*)arena_alloc(*a, sizeof(Hdr) + n);
        // A decoded sprite the arena has no room for. With the heap roomy it goes there
        // (the cache may hold more than the arena while there is memory to spare);
        // otherwise the cache's oldest sprites make room for it here (d2cmp.cpp).
        if (!h && a == &g_sprite && &hs_sprite_make_room && !toHold && !heap_spare(n)) {
            // Room made where it is cheapest; then, if that can't be done (owners not
            // known), the cache's oldest entries, a few; then the heap.
            for (int round = 0; round < 4 && !h; round++) {
                if (!sprite_window_evict(sizeof(Hdr) + n, false)) break;
                h = (Hdr*)arena_alloc(*a, sizeof(Hdr) + n);
            }
            // Nothing old enough to go: the heap, if it can hold the block; only when it
            // can't, sprites that are on screen.
            size_t freeBytes = 0, largest = 0;
            bool heapCan = heap_spare(sizeof(Hdr) + n);
            (void)freeBytes; (void)largest;
            for (int round = 0; round < 4 && !h && !heapCan; round++) {
                if (!sprite_window_evict(sizeof(Hdr) + n, true)) break;
                h = (Hdr*)arena_alloc(*a, sizeof(Hdr) + n);
            }
            // Last, as before there was a map: the oldest, until it fits or none are left
            // (a file of 800 KiB right after an act change, among blocks whose owners
            // aren't known, has no run to itself).
            // Until it fits only for a file of 512 KiB and up; for an ordinary block that
            // emptied the cache again (Act 1's field at 1.2 s a frame): eight rounds.
            for (int round = 0; round < (n >= (512u << 10) ? 200 : 8) && !h && !heapCan; round++) {
                if (!hs_sprite_make_room(g_requestLine)) break;
                h = (Hdr*)arena_alloc(*a, sizeof(Hdr) + n);
            }
        }
        if (h && a == &g_sprite) sprite_used_add(h, sizeof(Hdr) + n, hs_sprite_alloc_owner ? hs_sprite_alloc_owner(g_requestLine) : nullptr);
        if (h) {
            memset(h + 1, 0, n);
            return h;
        }
    }
    if (in_region(n)) return (Hdr*)hs_vm_reserve(sizeof(Hdr) + n, 16);
    Hdr* h = (Hdr*)malloc(sizeof(Hdr) + n);
    // Fog served most objects from fresh, zeroed blocks; malloc reuses freed
    // memory, so objects are zeroed as a precaution.
    if (h) memset(h + 1, 0, n);
    return h;
}
void raw_free(Hdr* h) {
    if (in(g_sound, h)) arena_free(g_sound, h, sizeof(Hdr) + h->size);
    else if (in(g_sprite, h)) { sprite_used_remove(h); arena_free(g_sprite, h, sizeof(Hdr) + h->size); }
    else if (in_region(h->size)) hs_vm_release(h, sizeof(Hdr) + h->size);
    else free(h);
}
// The free watch (hs_fog_watch_frees): while it is armed, the exact-size
// blocks freed and allocated, in order, so a caller can ask whether a pointer
// it holds is in a block freed since (and not handed out again).
int g_watching;
unsigned g_watchCount;
struct Watched { uintptr_t at, end; bool freed; } g_watched[256];
void watch_note(Hdr* h, bool freed) {
    g_watched[g_watchCount++ % 256] = {(uintptr_t)(h + 1), (uintptr_t)(h + 1) + h->size, freed};
}
void counted(Hdr* h, size_t n, uint8_t site) {
    h->size = (uint32_t)n;
    h->site = site;
    site_add(h, n);
    g_live += n;
    g_count++;
    if ((uintptr_t)(h + 1) & 15) g_under16++;
    if (g_live > g_peak) g_peak = g_live;
    if (g_watching) watch_note(h, false);
}

// Takes a request when it's ours to serve; null means "Fog's".
void* take(D2PoolManagerStrc* m, size_t n, const char* file, int32_t line) {
    if (!on() || n <= kExactAbove || n >= (16u << 20) || !sys().bInit) return nullptr;
    int list = manager_index(m);
    if (list < 0) return nullptr;
    // A manager with a pool id (the global one while a game loads) sends
    // everything to malloc itself, exact-size already; only its big blocks are
    // taken, to keep them out of malloc's heap.
    if (((m && m->nPoolId) || (!m && sys().pManagers[0].nPoolId)) && !in_region(n)) return nullptr;
    if (!g_next && sprite_site(file, line)) g_next = &g_sprite;
    g_requestLine = line;
    hs_fog_request_file = file;  // for the heap's last resort (d2cmp.cpp), should this fail
    Hdr* h = raw_alloc(n);
    hs_fog_request_file = nullptr;
    if (!h) return nullptr;  // let Fog try (and report) instead
    counted(h, n, site_of(file, line));
    link(h, list);
    return h + 1;
}
void give_back(Hdr* h) {
    if (g_watching) watch_note(h, true);
    g_live -= h->size;
    g_count--;
    site_sub(h, h->size);
    if (h->size >= (32u << 10)) file_forget(h);
    unlink(h);
    raw_free(h);
}
// The slot size of a block in one of manager m's pools (Fog's
// FindBlockContainingAddress over its sorted block table), or 0.
size_t pool_slot_size(D2PoolManagerStrc* m, void* p) {
    if (!m) m = sys().pManagers;
    int lo = 0, hi = (int)m->nBlocks;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((char*)p >= (char*)m->pBlocks[mid].pCommit) lo = mid + 1; else hi = mid;
    }
    if (lo == 0) return 0;
    D2PoolBlockStrc* block = m->pBlocks[lo - 1].pBlock;
    if (!block || !block->pPool || (char*)p >= (char*)block->pCommit + block->pPool->nSize) return 0;
    return block->pPool->nBlockSize;
}
D2PoolManagerStrc* server_manager(D2PoolManagerStrc* m) { return Fog::Memory::gpServerMemHeap ? m : nullptr; }
}  // namespace

// Who asked for the heap block whose payload starts at p, if it's one of ours
// (a Hdr with its check word; sites are indexes into g_sites). For the heap map
// the PS2 heap prints at its first failure (backend/ps2/memory.cpp).
extern "C" int hs_fog_owner(const void* payload, char* out, size_t n) {
    const Hdr* h = (const Hdr*)payload;
    if (g_on != 1 || h->check != check_of(const_cast<Hdr*>(h))) return 0;
    const Site& st = g_sites[h->site];
    const char* f = st.file ? st.file : "?";
    for (const char* c = f; *c; c++)
        if (*c == '/' || *c == '\\') f = c + 1;
    snprintf(out, n, "%s:%d", f, (int)st.line);
    return 1;
}

// Arm the free watch (forgetting what it saw), or disarm it.
extern "C" void hs_fog_watch_frees(int on) {
    g_watching = on;
    if (on) g_watchCount = 0;
}
// Since the watch was armed: is p in a block freed and not allocated again
// (the newest of the last 256 events covering it is a free)? 1 yes, 0 no, -1
// not covered but more than 256 events went by, so an older one was forgotten.
extern "C" int hs_fog_freed_while_watched(const void* p) {
    unsigned n = g_watchCount < 256 ? g_watchCount : 256;
    for (unsigned k = 1; k <= n; k++) {
        const Watched& w = g_watched[(g_watchCount - k) % 256];
        if ((uintptr_t)p >= w.at && (uintptr_t)p < w.end) return w.freed ? 1 : 0;
    }
    return g_watchCount > 256 ? -1 : 0;
}

extern "C" void* hs_load_trimmed_dc6(D2PoolManagerStrc* m, char* name, uint32_t* sizeOut);
namespace {
// DATA\GLOBAL\UI\Loading\Loadingscreen.dc6, or DATA\LOCAL\UI\LoadingScreen.dc6.
bool is_loading_screen(const char* name) {
    if (!name) return false;
    const char* b = name;
    for (const char* c = name; *c; c++)
        if (*c == '\\' || *c == '/') b = c + 1;
    const char want[] = "loadingscreen.";
    for (size_t i = 0; i < sizeof want - 1; i++)
        if (!b[i] || (char)tolower((unsigned char)b[i]) != want[i]) return false;
    return true;
}
}  // namespace

// The owners, now: the first heap failure prints them (backend/ps2/memory.cpp).
extern "C" void hs_mem_report_owners(void) {
    g_reports = 0;
    hs_mem_report_fog_exact();
}

void hs_mem_report_fog_exact(void) {
    if (g_on == 1)
        hs_log("  fog exact-size: %u allocs, %u KiB live, %u KiB peak, %u ever under 16-byte aligned", (unsigned)g_count,
               (unsigned)(g_live >> 10), (unsigned)(g_peak >> 10), (unsigned)g_under16);
    const Arena* arenas[] = {&g_sound, &g_sprite};
    for (const Arena* a : arenas)
        if (g_on == 1 && a->base)
            hs_log("  fog %s arena: %u/%u KiB used (peak %u), largest free %u KiB in %d spans, %u blocks sent to the heap",
                   a->what, (unsigned)(a->used >> 10), (unsigned)(a->bytes >> 10), (unsigned)(a->peak >> 10),
                   (unsigned)(arena_largest(*a) >> 10), a->spans, (unsigned)a->misses);
    // The biggest owners, every fourth report: live KiB, blocks, peak KiB.
    if (g_on != 1 || g_reports++ % 4) return;
    int top[48];
    int ntop = 0;
    for (int k = 0; k < 256; k++) {
        if (!g_sites[k].live) continue;
        int i = ntop;
        if (ntop < 48) ntop++;
        else if (g_sites[top[47]].live >= g_sites[k].live) continue;
        else i = 47;
        while (i > 0 && g_sites[top[i - 1]].live < g_sites[k].live) { top[i] = top[i - 1]; i--; }
        top[i] = k;
    }
    for (int i = 0; i < ntop; i++) {
        const Site& s = g_sites[top[i]];
        const char* f = s.file ? s.file : "(sites past 255)";
        for (const char* c = f; *c; c++)
            if (*c == '/' || *c == '\\') f = c + 1;
        hs_log("    %6u KiB in %4u from %s:%d (peak %u KiB)", (unsigned)(s.live >> 10), (unsigned)s.count, f, (int)s.line,
               (unsigned)(s.peak >> 10));
    }
    char line[200];
    int len = 0;
    for (const BigFile& b : g_files) {
        if (!b.h) continue;
        len += snprintf(line + len, sizeof line - len, " %s %u", b.name, (unsigned)(b.h->size >> 10));
        if (len > 150) { hs_log("    files:%s", line); len = 0; }
    }
    if (len) hs_log("    files:%s", line);
}

// Fog's small-object pools (16-256 byte blocks; everything bigger is exact-size
// here) take their memory in 64 KiB regions, and the last region of each size
// class is mostly empty: in Act 1's town the global and client pools held 1,344
// KiB committed for 818 KiB of live slots. Regions of 16 KiB, set before a
// class has any region (a pool's size and block count are read from the pool
// each time a region is made, and a region's own address range comes from them
// later, so a class with a region keeps its size), cut that slack to a quarter.
// Done once per manager at its first wrapped allocation, and again after
// FreeMemoryPool resets it.
bool g_poolsShrunk[kManagers];
void shrink_pools(D2PoolManagerStrc* m) {
    if (g_on != 1 || !sys().bInit) return;
    int idx = manager_index(m);
    if (idx < 0 || g_poolsShrunk[idx] || !m || !m->nPools) return;
    g_poolsShrunk[idx] = true;
    constexpr uint32_t kRegion = 16u << 10;
    unsigned shrunk = 0;
    for (int i = 0; i < (int)m->nPools; i++) {
        D2PoolStrc& p = m->pPools[i];
        if (p.pBlocks || p.nBlockSize == 0 || p.nBlockSize > 256 || p.nSize <= kRegion) continue;
        p.nSize = kRegion;
        p.nBlocks = kRegion / p.nBlockSize;
        shrunk++;
    }
    static unsigned s_logged;
    if (shrunk && ++s_logged <= 6) hs_log("fog: manager %d: %u small-object pools use 16 KiB regions", idx, shrunk);
}

namespace Fog::Memory {
HS_FOG_CC void* Alloc(D2PoolManagerStrc* m, size_t n, char* file, int32_t line) {
    shrink_pools(m ? m : sys().bInit ? sys().pManagers : nullptr);
    if (void* p = take(m, n, file, line)) return p;
    return hs_orig_Alloc(m, n, file, line);
}
HS_FOG_CC void* AllocClientMemory(size_t n, char* file, int32_t line, int32_t z) {
    shrink_pools(sys().bInit ? sys().pManagers : nullptr);
    if (void* p = take(nullptr, n, file, line)) return p;
    return hs_orig_AllocClient(n, file, line, z);
}
HS_FOG_CC void* AllocServerMemory(D2PoolManagerStrc* m, size_t n, char* file, int32_t line, int32_t z) {
    shrink_pools(server_manager(m));
    if (void* p = take(server_manager(m), n, file, line)) return p;
    return hs_orig_AllocServer(m, n, file, line, z);
}
HS_FOG_CC void* ReAllocServerMemory(D2PoolManagerStrc* m, void* p, size_t n, char* file, int line, int z) {
    if (!p) {  // as Fog: a null block is an allocation
        if (void* q = take(server_manager(m), n, file, line)) return q;
        return hs_orig_ReAllocServer(m, p, n, file, line, z);
    }
    Hdr* h = ours(p);
    if (!h) {
        // A pooled block outgrowing its slot: Fog would move it to a bigger size
        // class, whose blocks are 512 KiB from 1 KiB up. Move it to an exact one.
        if (g_on == 1 && n > kExactAbove) {
            D2PoolManagerStrc* pm = server_manager(m);
            size_t slot = pool_slot_size(pm, p);
            if (slot && n > slot) {
                if (void* q = take(pm, n, file, line)) {
                    memcpy(q, p, slot);
                    hs_orig_FreeServer(m, p, file, line, z);
                    return q;
                }
            }
        }
        return hs_orig_ReAllocServer(m, p, n, file, line, z);
    }
    if (n <= h->size && !in_region(h->size) && !in_arena(h)) {  // a malloc block shrinks in place (a region's size must stay whole)
        g_live -= h->size - n;
        site_sub(h, h->size);
        h->size = (uint32_t)n;
        site_add(h, n);
        return p;
    }
    if (n >= (16u << 20)) return nullptr;
    Hdr* r = raw_alloc(n);
    if (!r) return nullptr;  // the old block is untouched, as Fog would leave it
    counted(r, n, site_of(file, line));
    r->next = h->next;  // into the old block's list, just after it
    r->prev = h;
    h->next->prev = r;
    h->next = r;
    r->check = check_of(r);
    memcpy(r + 1, h + 1, h->size < n ? h->size : n);
    give_back(h);
    return r + 1;
}
HS_FOG_CC int FreeClientMemory(void* p, char* file, int32_t line, int32_t z) {
    if (Hdr* h = ours(p)) { give_back(h); return 1; }
    return hs_orig_FreeClient(p, file, line, z);
}
HS_FOG_CC int FreeServerMemory(D2PoolManagerStrc* m, void* p, char* file, int32_t line, int32_t z) {
    if (Hdr* h = ours(p)) { give_back(h); return 1; }
    // Not ours. If the header before it carries the mark of a block this allocator
    // already gave back (and nothing has reused the memory since), this is a second
    // free of it: say who, then let Fog have it as before.
    if (g_on == 1 && p && !((uintptr_t)p & 3)) {
        Hdr* h = (Hdr*)p - 1;
#if !defined(_EE)
        bool can = ((uintptr_t)p & 4095) >= sizeof(Hdr) || hs_mem_readable(h, sizeof(Hdr));
#else
        bool can = true;
#endif
        static int s_logged;
        if (can && h->check == ~check_of(h) && s_logged < 8) {
            s_logged++;
            const Site& st = g_sites[h->site];
            hs_log("fog exact-size: block %p (%u bytes, from %s:%d) freed again from %s:%d", p, (unsigned)h->size,
                   st.file ? st.file : "?", (int)st.line, file ? file : "?", (int)line);
            hs_backtrace("second free");
        }
    }
    return hs_orig_FreeServer(m, p, file, line, z);
}
void FreeMemoryPool(D2PoolManagerStrc* m) {
    int list = g_on == 1 && sys().bInit ? manager_index(m) : -1;
    if (list >= 0) g_poolsShrunk[list] = false;
    if (list >= 0) {
        Hdr* head = &g_lists[list];
        while (head->next != head) give_back(head->next);
    }
    hs_orig_FreeMemoryPool(m);
}
}  // namespace Fog::Memory

// D2Hell's whole-file loader allocates every buffer from one line of its own
// (Archive.cpp:207) and drops its caller's file and line; the wrapper puts the
// caller's on the block, and logs the first big loads by name.
extern "C" uint8_t* hs_pack_cof(const char* path, uint32_t* size);  // sprite_async.cpp
extern "C" void hs_file_feed(const void* buf, uint32_t size);          // dcc_timing.cpp
namespace D2Hell {
HS_FOG_CC void* D2FILE_AllocAndLoadD2File(D2PoolManagerStrc* m, char* name, uint32_t* size, char* file, int32_t line) {
    uint32_t n = 0;
    // The act-change loading screen: a few of its frames, not all 651 KiB
    // (overrides/loading_screen_trim.cpp).
    void* p = g_on == 1 && is_loading_screen(name) ? hs_load_trimmed_dc6(m, name, &n) : nullptr;
    if (!p) {
        g_next = g_on == 1 && file && strstr(file, "SoundHdr") ? &g_sound : nullptr;
        // A monster's COF from the sprite pack when there is one (overrides/sprite_async.cpp):
        // the game's own load, its one read handed the bytes.
        uint32_t cofSize = 0;
        uint8_t* cof = name ? hs_pack_cof(name, &cofSize) : nullptr;
        if (cof) hs_file_feed(cof, cofSize);
        p = hs_orig_AllocAndLoad(m, name, &n, file, line);
        if (cof) { hs_file_feed(nullptr, 0); free(cof); }
        g_next = nullptr;
    }
    if (size) memcpy(size, &n, sizeof n);  // the caller's size can be misaligned (UBSan build)
    if (Hdr* h = ours(p)) {
        site_sub(h, h->size);
        h->site = site_of(file, line);
        site_add(h, h->size);
        if (h->size >= (32u << 10))
            for (BigFile& f : g_files)
                if (!f.h) {
                    const char* b = name ? name : "?";
                    for (const char* c = b; *c; c++)
                        if (*c == '\\' || *c == '/') b = c + 1;
                    f.h = h;
                    snprintf(f.name, sizeof f.name, "%s", b);
                    break;
                }
    }
    static unsigned logged;
    if (p && n >= (32u << 10) && logged < 400) {
        logged++;
        hs_log("file: %u KiB %s for %s:%d", (unsigned)(n >> 10), name ? name : "?", file ? file : "?", (int)line);
    }
    return p;
}
}  // namespace D2Hell

extern "C" { const char* volatile hs_fog_request_file = nullptr; }

// What the sprite arena holds now (the cache flush logs it: act_change_flush.cpp).
extern "C" size_t hs_fog_sprite_arena_used(void) { return g_sprite.used; }

