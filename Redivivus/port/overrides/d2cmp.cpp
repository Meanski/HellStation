// Overrides for D2CMP (see docs/port/overrides.md). Each replaces a generated
// function whose definition cmake/port.cmake weakens in libD2CMP.a.
#include "Source/D2CMP/Pallete.h"
#include "Source/D2CMP/SRC/LRUCache.h"
#include "Source/D2Hell/D2Hell.h"
#include "Source/Fog/Fog.h"
#include "Redivivus/port/platform.h"

#include <cstdio>
#include <cstring>

// D2CMP and D2Win each keep a 236 KiB item palette table (nine sets of 105
// rows of 256 bytes) and fill it from the same eight files into the same sets,
// 21 rows each (D2Win's D2COMP_LoadAllItemPalettes, D2CMP's
// PALETTE_InitItemPalettes); nothing else writes either. D2CMP reads only those
// rows, so it shares D2Win's table, and with nothing left referring to D2CMP's
// own (file-static in Source/D2CMP/Pallete.cpp) --gc-sections drops it.
extern uint8_t gaItemPaletteTransformData[241920];  // Source/D2Win/Src/D2Comp.cpp
// LRUCACHE_PopOldest is `static` in Source/D2CMP/SRC/LRUCache.cpp; globalized likewise.
extern D2LRUCacheNodeStrc* hs_D2CMP_LRUCACHE_PopOldest(D2LRUCacheStrc* pCache) __asm__("hs_D2CMP_LRUCACHE_PopOldest");

namespace D2CMP::Pallete {

// Generated body builds "Data\Global\Items\Palette\<name>.dat" but finds the end
// of the string from `&szInlineNameBuf + 3`, a stack-frame artefact that only
// lands on the path buffer with VC8's frame layout; under GCC the ".dat" goes
// astray and the lookup halts. Same behaviour, string built directly.
void __fastcall PALETTE_LoadFromFile(char* szPaletteName, int32_t nPaletteSet) {
    char szPath[260];
    std::snprintf(szPath, sizeof szPath, "Data\\Global\\Items\\Palette\\%s.dat", szPaletteName);
    const uint32_t nPaletteDataSize = 0x1500;
    D2MPQFileStrc* pFile = nullptr;
    if (!D2Hell::CheckIfFileExists(nullptr, szPath, &pFile, 1)) {
        Fog::Src::ErrorManager::ERROR_UnrecoverableInternalError_Halt("", Fog::Src::ErrorManager::GetInstructionPointer(), 0x39);
        exit(-1);
    }
    D2Hell::D2FILE_ReadFile(nullptr, pFile, gaItemPaletteTransformData + nPaletteSet * 0x6900, nPaletteDataSize);
    D2Hell::D2FILE_CloseFile(nullptr, pFile);
}

// As generated, on the shared table.
uint8_t* __stdcall PALETTE_GetItemPalette(int32_t nPaletteSet, int32_t nRow) {
    if (nPaletteSet < 9 && nRow < 0x15 && nPaletteSet && (nPaletteSet <= 2 || nPaletteSet > 4))
        return gaItemPaletteTransformData + (nPaletteSet * 0x69 + nRow) * 0x100;
    return nullptr;
}

}  // namespace D2CMP::Pallete

namespace D2CMP::SRC::LRUCache {

// Blizzard's bug, carried over from upstream's Redivivus/d2_patch.cpp (which
// fixes it by rewriting x86 CALLs, impossible on MIPS): unlinking the only node
// of a list takes the tail branch and writes through its null pPrev (address
// 0x0C). D2BS ships the same fix as GameCrashFix. Otherwise the original body.
void LRUCACHE_Unlink(D2LRUCacheNodeStrc* pNode, D2LRUCacheStrc* pCache) {
    if (!pCache->pLRUHead) return;
    if (!pNode) {
        Fog::Src::ErrorManager::ERROR_UnrecoverableInternalError_Halt("", Fog::Src::ErrorManager::GetInstructionPointer(), 0x172);
        exit(-1);
    }
    if (pNode == pCache->pLRUHead) {
        hs_D2CMP_LRUCACHE_PopOldest(pCache);
        return;
    }
    if (pNode == pCache->pLRUTail) {
        if (!pNode->pPrev) {  // the fix: the only node in the list
            pCache->pLRUHead = nullptr;
            pCache->pLRUTail = nullptr;
        } else {
            pCache->pLRUTail = pNode->pPrev;
            pCache->pLRUTail->pNext = nullptr;
        }
    } else {
        pNode->pPrev->pNext = pNode->pNext;
        pNode->pNext->pPrev = pNode->pPrev;
    }
    pNode->pNext = nullptr;
    pNode->pPrev = nullptr;
}

}  // namespace D2CMP::SRC::LRUCache

// The tile cache gives way when the heap is tight (PS2 only: hs_heap_room is the PS2
// heap's). The game sizes the cache once (2 MB under the port's cap) and it fills as
// the player explores; with it and the sprite cache both full, a fight in Act 3's
// jungle ran the retail heap out (24,604 of 24,814 KiB in use, largest free block
// 33 KiB; PORTING_LOG, 2026-12-01). Between frames, when little is free, the oldest
// tiles are freed through the cache's own LRUCACHE_FreeEntry(cache, null), exactly
// what it does itself when an entry doesn't fit: a tile freed is decoded again the
// next time it is drawn. Never below a floor, so what is on screen stays.
// gSpriteCacheLru (SpriteCache.cpp, the tile cache despite its name) is globalized
// by rename.
extern D2LRUCacheStrc hs_D2CMP_gSpriteCacheLru __asm__("hs_D2CMP_gSpriteCacheLru");
extern "C" int hs_heap_room(size_t* freeBytes, size_t* largest) __attribute__((weak));

// Frees every cached tile (each tile's library entry is told, so the libraries can
// stay loaded) and the cache's node table, ready for GFX_InitLRUCache to set it up
// again (overrides/act_change_flush.cpp).
extern "C" void hs_tile_cache_empty(void) {
    D2LRUCacheStrc* c = &hs_D2CMP_gSpriteCacheLru;
    if (!c->pNodeBuffer) return;
    D2CMP::SRC::LRUCache::LRUCACHE_FreeAll(c);
    Fog::Memory::FreeServerMemory((D2PoolManagerStrc*)c->pAllocator, c->pNodeBuffer, (char*)"d2cmp.cpp", __LINE__, 0);
    c->pNodeBuffer = nullptr;
}

extern "C" unsigned hs_tile_libraries_trim(int);

// The sprite cache's cap grows while sprites are being decoded over and over and the
// heap has room. A fight's working set (the player's and the mercenary's layers, a
// pack's bodies in every direction and mode they are in) can pass the cap; then each
// frame evicts blocks the next one draws, and frames took 665 ms in the Spider Forest
// with 1.4-3.3 MB of heap free (PORTING_LOG, 2026-12-02). Checked every 48 frames:
// kStormDecodes or more decodes in that time with the cache at its cap, and at least
// kNeedFree free with a piece of kNeedPiece, raise the cap by kStep, up to kMostExtra
// over what the game set. Never lowered here: a cap under what the cache holds stalls
// the game's next sprite allocation. hs_sprite_cap_reset puts it back once an act
// change has emptied the cache.
extern uint8_t hs_D2CMP_GfxMemory[0x50];  // pMaxMemory at +4, nUsedMemory at +8
extern "C" unsigned hs_dcc_decodes(void);
extern "C" int hs_gs_enabled(void) __attribute__((weak));  // backend/ps2/video.cpp
#ifndef HS_GS_TILE_MEMORY_TO_SPRITES_KIB  // sprite_cache_cap.cpp has the why
#  define HS_GS_TILE_MEMORY_TO_SPRITES_KIB 0
#endif
namespace {
uint32_t g_capBase;
constexpr uint32_t kStep = 256u << 10, kMostExtra = 1280u << 10;
constexpr size_t kNeedFree = 1536u << 10, kNeedPiece = 512u << 10;
constexpr unsigned kStormDecodes = 24;
void sprite_cap_grow(size_t freeBytes, size_t largest, unsigned frame) {
    static unsigned s_lastFrame, s_lastDecodes;
    if (frame - s_lastFrame < 48) return;
    // Not with the GS drawing the ground: the cache and its arena already have the tile
    // cache's 1,280 KiB then, and growing past the arena puts sprites in the heap, which
    // by then has no piece left for a 235 KiB file buffer (a halt in Act 1's field).
    if (HS_GS_TILE_MEMORY_TO_SPRITES_KIB && hs_gs_enabled && hs_gs_enabled()) return;
    unsigned decodes = hs_dcc_decodes(), burst = decodes - s_lastDecodes;
    s_lastFrame = frame;
    s_lastDecodes = decodes;
    uint32_t cap, used;
    memcpy(&cap, hs_D2CMP_GfxMemory + 4, 4);
    memcpy(&used, hs_D2CMP_GfxMemory + 8, 4);
    if (!cap) return;
    if (!g_capBase) g_capBase = cap;
    if (burst < kStormDecodes || used + (192u << 10) < cap || cap >= g_capBase + kMostExtra) return;
    if (freeBytes < kNeedFree || largest < kNeedPiece) return;
    uint32_t next = cap + kStep;
    memcpy(hs_D2CMP_GfxMemory + 4, &next, 4);
    hs_log("sprite cache: %u decodes in 48 frames at the cap: cap %u -> %u KiB (heap %u KiB free, largest piece %u KiB)", burst,
           (unsigned)(cap >> 10), (unsigned)(next >> 10), (unsigned)(freeBytes >> 10), (unsigned)(largest >> 10));
}
}  // namespace
extern "C" void hs_sprite_cap_reset(void) {
    uint32_t cap, used;
    memcpy(&cap, hs_D2CMP_GfxMemory + 4, 4);
    memcpy(&used, hs_D2CMP_GfxMemory + 8, 4);
    if (!g_capBase || cap == g_capBase || used > g_capBase) return;
    memcpy(hs_D2CMP_GfxMemory + 4, &g_capBase, 4);
    hs_log("sprite cache: cap back to %u KiB (was %u)", (unsigned)(g_capBase >> 10), (unsigned)(cap >> 10));
}

// Room for a sprite block the sprite arena can't hold (fog_exact_alloc.cpp asks until
// it fits): the cache's oldest entries go, three at a time, through the
// game's own eviction. The entry being decoded is marked in use for the while, as
// SPRITECACHE_FreeMemory marks it before it evicts, so it isn't picked. Returns how
// many went; 0 off the main thread or with nothing left to evict.
// Without this a sprite that didn't fit went to the heap, and with the heap cut up
// the game halted with megabytes free (PORTING_LOG, 2026-12-02 and 12-03).
extern "C" { extern void* volatile hs_sprite_decoding_entry; extern volatile int hs_sprite_main_thread; }
struct D2GfxMemoryStrc;
struct D2SpriteCacheEntryStrc;
extern "C" __fastcall D2SpriteCacheEntryStrc* hs_d2cmp_EvictEntry(D2GfxMemoryStrc*, D2SpriteCacheEntryStrc*, uint32_t)
    __asm__("_ZN5D2CMP3SRC11SpriteCache22SPRITECACHE_EvictEntryEP15D2GfxMemoryStrcP22D2SpriteCacheEntryStrcj");
namespace {
unsigned g_madeRoom, g_madeRoomCalls;
unsigned evict_oldest(unsigned most) {
    unsigned n = 0;
    while (n < most && hs_d2cmp_EvictEntry((D2GfxMemoryStrc*)hs_D2CMP_GfxMemory, nullptr, 1)) n++;
    return n;
}
}  // namespace
namespace {
// The cache's two queues (D2GfxMemoryStrc: pLruHead +0x14, pLruTail +0x18, and the
// priority queue's at +0x1c and +0x20).
void* gfx_ptr(size_t off) {
    void* p;
    memcpy(&p, hs_D2CMP_GfxMemory + off, sizeof p);
    return p;
}
// Whether the entry the game's EvictEntry would pick next is free to go. With both
// queues in use it takes the candidate off its queue before it looks at the in-use
// mark, and a marked one is then in neither queue for good; so the pick is predicted
// here (the older head of the two) and eviction stops when that one is marked.
bool can_evict() {
    void *h = gfx_ptr(0x14), *ph = gfx_ptr(0x1c);
    void* pick = !ph ? h : !h ? ph : nullptr;
    if (h && ph) {
        uint32_t th, tp;
        memcpy(&th, (char*)h + 0x10, 4);   // dwLastAccess
        memcpy(&tp, (char*)ph + 0x10, 4);
        pick = tp < th ? ph : h;
    }
    if (!pick) return false;
    uint32_t flags;
    memcpy(&flags, (char*)pick + 0x0c, 4);
    return !(flags & 2);
}
struct InUse {  // an entry marked in use (D2SpriteCacheEntryStrc::dwFlags at +0x0c, bit 1) for a while
    void* e;
    uint32_t was;
    explicit InUse(void* entry) : e(entry), was(0) {
        if (!e) return;
        memcpy(&was, (char*)e + 0x0c, 4);
        uint32_t f = was | 2;
        memcpy((char*)e + 0x0c, &f, 4);
    }
    ~InUse() {
        if (!e) return;
        uint32_t f;
        memcpy(&f, (char*)e + 0x0c, 4);
        f = (f & ~2u) | (was & 2u);
        memcpy((char*)e + 0x0c, &f, 4);
    }
};
}  // namespace
extern "C" int hs_sprite_make_room(int line) {
    if (!hs_sprite_main_thread || hs_sprite_main_thread != (int)hs_thread_id()) return 0;
    // The entry being filled is left alone: the decode's own when this is a decode; for a
    // sprite file read whole (SpriteCache.cpp lines 0x379 and 0x369, from
    // SPRITECACHE_LoadDCCAndCache) the newest of the ordinary queue, where AllocEntry2
    // has just put it. Other requests don't say which entry they are for: no eviction.
    void* entry = hs_sprite_decoding_entry;
    if (!entry && (line == 0x379 || line == 0x369)) entry = gfx_ptr(0x18);
    if (!entry) return 0;
    unsigned n = 0;
    {
        InUse mark(entry);
        while (n < 3 && can_evict() && evict_oldest(1)) n++;
    }
    g_madeRoom += n;
    if (n && (!(g_madeRoomCalls & g_madeRoomCalls++) || !(g_madeRoomCalls & 255)))
        hs_log("sprite cache: no room in the arena for a decode: %u of the oldest sprites evicted so far, in %u goes", g_madeRoom,
               g_madeRoomCalls);
    return (int)n;
}
// For the sprite arena's bookkeeping (fog_exact_alloc.cpp, sprite_window_evict).
// Which entry a block being allocated belongs to: the decode's, or for a sprite file
// read whole the ordinary queue's newest; null when it isn't known here (an entry's
// own block, found later by hs_sprite_entry_of_data).
extern "C" void* hs_sprite_alloc_owner(int line) {
    if (!hs_sprite_main_thread || hs_sprite_main_thread != (int)hs_thread_id()) return nullptr;
    void* e = hs_sprite_decoding_entry;
    if (e || !(line == 0x379 || line == 0x369 || line == 0x3da || line == 0x517)) return e;
    // A file read whole or a frame table (0x517, SPRITECACHE_LoadAndCacheDC6): the game
    // has just made or touched the entry, so it is the newest of its queue; of the two
    // queues' newest, the one touched last.
    void *a = gfx_ptr(0x18), *b = gfx_ptr(0x20);
    if (!a || !b) return a ? a : b;
    uint32_t ta, tb;
    memcpy(&ta, (char*)a + 0x10, 4);
    memcpy(&tb, (char*)b + 0x10, 4);
    return tb > ta ? b : a;
}
extern "C" void* hs_sprite_entry_of_data(const void* pData) {
    static const size_t kHeads[2] = {0x14, 0x1c};
    for (size_t head : kHeads) {
        void* e = gfx_ptr(head);
        for (int n = 0; e && n < 5200; n++) {
            void* d;
            memcpy(&d, e, sizeof d);
            if (d == pData) return e;
            memcpy(&e, (char*)e + 0x14, sizeof e);  // pNext
        }
    }
    return nullptr;
}
// When the entry was last drawn; 0 when it can't go (in use, being filled, or no longer an entry with data).
extern "C" int hs_sprite_entry_age(void* entry, uint32_t* lastAccess) {
    void* d;
    uint32_t flags;
    memcpy(&d, entry, sizeof d);
    memcpy(&flags, (char*)entry + 0x0c, 4);
    if (!d || (flags & 2) || entry == hs_sprite_decoding_entry) return 0;
    memcpy(lastAccess, (char*)entry + 0x10, 4);
    return 1;
}
extern "C" int hs_sprite_evict(void* entry) {
    uint32_t age;
    if (!hs_sprite_main_thread || hs_sprite_main_thread != (int)hs_thread_id() || !hs_sprite_entry_age(entry, &age)) return 0;
    return hs_d2cmp_EvictEntry((D2GfxMemoryStrc*)hs_D2CMP_GfxMemory, (D2SpriteCacheEntryStrc*)entry, 1) != nullptr;
}

// Between frames, with the heap tight and the cap raised: the oldest sprites go until
// the cache is back under what the game set, and the cap follows it down.
namespace {
void sprite_cap_shrink(size_t freeBytes) {
    uint32_t cap, used;
    memcpy(&cap, hs_D2CMP_GfxMemory + 4, 4);
    memcpy(&used, hs_D2CMP_GfxMemory + 8, 4);
    if (!g_capBase || cap <= g_capBase) return;
    unsigned n = 0;
    while (used > g_capBase && n < 96 && evict_oldest(1)) {
        n++;
        memcpy(&used, hs_D2CMP_GfxMemory + 8, 4);
    }
    uint32_t next = used > g_capBase ? used : g_capBase;
    memcpy(hs_D2CMP_GfxMemory + 4, &next, 4);
    hs_log("sprite cache: the heap is tight (%u KiB free): %u of the oldest sprites evicted, cap %u -> %u KiB", (unsigned)(freeBytes >> 10),
           n, (unsigned)(cap >> 10), (unsigned)(next >> 10));
}
}  // namespace

extern "C" void hs_tile_cache_give_way(void) {
    constexpr size_t kTightFree = 640u << 10;                               // trigger: less than this free
    constexpr int kFloor = 768 << 10, kStep = 384 << 10;                    // keep at least this; free this much a time
    static unsigned s_frame, s_times, s_bytes;
    if (!hs_heap_room || (++s_frame & 3)) return;
    D2LRUCacheStrc* c = &hs_D2CMP_gSpriteCacheLru;
    if (!c->pNodeBuffer) return;
    size_t freeBytes = 0, largest = 0;
    if (!hs_heap_room(&freeBytes, &largest)) return;
    sprite_cap_grow(freeBytes, largest, s_frame);
    // How broken up the heap is, beside the frame report: what is free, and its largest piece.
    if (!(s_frame & 255)) hs_log("heap room: %u KiB free, largest piece %u KiB", (unsigned)(freeBytes >> 10), (unsigned)(largest >> 10));
    // By bytes free alone: tiles are 9 KiB blocks, and freeing them doesn't mend a heap
    // that has room in small pieces (tried with "or no free piece of 160 KiB": it ran
    // every fourth frame with 1.2 MB free and held the cache at its floor).
    (void)largest;
    if (freeBytes >= kTightFree) return;
    sprite_cap_shrink(freeBytes);
    // First the tile libraries no room uses (the client loads an act's whole set ahead;
    // a room that wants one later loads it again): at most once every 256 frames.
    static unsigned s_trimmed;
    if (s_frame - s_trimmed >= 256 || !s_trimmed) {
        s_trimmed = s_frame;
        if (hs_tile_libraries_trim(1)) return;
    }
    if (c->nBytesUsed <= kFloor) return;
    int before = c->nBytesUsed, guard = 0;
    while (c->nCount > 0 && c->nBytesUsed > kFloor && before - c->nBytesUsed < kStep && guard++ < 4096)
        D2CMP::SRC::LRUCache::LRUCACHE_FreeEntry(c, nullptr);
    s_bytes += (unsigned)(before - c->nBytesUsed);
    if (s_times++ < 12 || s_times % 50 == 0)
        hs_log("tile cache: the heap is tight (%u KiB free, largest %u KiB): %u KiB of the oldest tiles freed, %u KiB kept "
               "(%u times, %u KiB in all)", (unsigned)(freeBytes >> 10), (unsigned)(largest >> 10),
               (unsigned)((before - c->nBytesUsed) >> 10), (unsigned)(c->nBytesUsed >> 10), s_times, s_bytes >> 10);
}

// The heap's last resort (backend/ps2/memory.cpp calls this when a request is about
// to fail): the tile libraries no room uses and every cached tile are freed, and the
// request is tried again. A level load is where the heap runs out, and no frame ends
// during one, so the valve above never gets its turn there. Only on the main thread
// (another thread's request can land while the main thread is drawing a tile).
// A freed tile is decoded again when next drawn; a freed library is loaded again by
// the room that wants it.
extern "C" { extern const char* volatile hs_fog_request_file; extern volatile int hs_sprite_main_thread; }
extern "C" uint32_t hs_sprite_async_trim(void);
extern "C" int hs_heap_last_resort(size_t n) {
    static bool s_in;
    static unsigned s_times;
    if (s_in || !hs_sprite_main_thread || hs_sprite_main_thread != (int)hs_thread_id()) return 0;
    const char* file = hs_fog_request_file;
    // The tile cache's own request (LRUCACHE_GetOrAlloc, line 0x84): the entry it is
    // filling is already the newest in the list, with no buffer yet. It stays.
    int keep = file && strstr(file, "LRUCache") ? 1 : 0;
    s_in = true;
    // First the sprite files held for the background loads (sprite_async.cpp): nothing
    // is decoded again for losing them, they are only read again.
    if (uint32_t held = hs_sprite_async_trim()) {
        static unsigned s_held;
        if (s_held++ < 12 || s_held % 50 == 0)
            hs_log("heap: a %u KiB request (%s) found no room: %u KiB of sprite files held for background loads given back, "
                   "trying again (%u times)", (unsigned)(n >> 10), file ? file : "not Fog's", (unsigned)(held >> 10), s_held);
        s_in = false;
        return 1;
    }
    unsigned libs = hs_tile_libraries_trim(1);
    D2LRUCacheStrc* c = &hs_D2CMP_gSpriteCacheLru;
    int before = c->pNodeBuffer ? c->nBytesUsed : 0, guard = 0;
    if (c->pNodeBuffer)
        while (c->nCount > keep && guard++ < 8192) D2CMP::SRC::LRUCache::LRUCACHE_FreeEntry(c, nullptr);
    int tiles = c->pNodeBuffer ? before - c->nBytesUsed : 0;
    // Then, with nothing of those left to free, the sprite cache: every sprite that
    // isn't in use. Sprite blocks that overflow the arena live in this heap, and in
    // pieces small enough to leave no room between them (Act 4's field after fights
    // in three acts: a 512 KiB request failed with 1.6 MB free, the largest piece
    // 56 KiB; PORTING_LOG, 2026-12-04). They are decoded again when next drawn.
    unsigned sprites = 0;
    if (!libs && tiles <= 0) {
        InUse mark(hs_sprite_decoding_entry);
        while (sprites < 4096 && can_evict() && evict_oldest(1)) sprites++;
        static unsigned s_sprites;
        if (sprites && (s_sprites++ < 12 || s_sprites % 50 == 0))
            hs_log("heap: a %u KiB request (%s) found no room: %u sprites evicted, trying again (%u times)", (unsigned)(n >> 10),
                   file ? file : "not Fog's", sprites, s_sprites);
    }
    s_in = false;
    if (sprites) return 1;
    if (!libs && tiles <= 0) return 0;
    if (s_times++ < 12 || s_times % 50 == 0)
        hs_log("heap: a %u KiB request (%s) found no room: %u unused tile libraries and %d KiB of cached tiles freed, "
               "trying again (%u times)", (unsigned)(n >> 10), file ? file : "not Fog's", libs, tiles >> 10, s_times);
    return 1;
}

