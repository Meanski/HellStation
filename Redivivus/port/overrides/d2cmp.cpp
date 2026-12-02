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
extern "C" void hs_tile_cache_give_way(void) {
    constexpr size_t kTightFree = 640u << 10;                               // trigger: less than this free
    constexpr int kFloor = 768 << 10, kStep = 384 << 10;                    // keep at least this; free this much a time
    static unsigned s_frame, s_times, s_bytes;
    if (!hs_heap_room || (++s_frame & 3)) return;
    D2LRUCacheStrc* c = &hs_D2CMP_gSpriteCacheLru;
    if (!c->pNodeBuffer) return;
    size_t freeBytes = 0, largest = 0;
    if (!hs_heap_room(&freeBytes, &largest)) return;
    // How broken up the heap is, beside the frame report: what is free, and its largest piece.
    if (!(s_frame & 255)) hs_log("heap room: %u KiB free, largest piece %u KiB", (unsigned)(freeBytes >> 10), (unsigned)(largest >> 10));
    // By bytes free alone: tiles are 9 KiB blocks, and freeing them doesn't mend a heap
    // that has room in small pieces (tried with "or no free piece of 160 KiB": it ran
    // every fourth frame with 1.2 MB free and held the cache at its floor).
    (void)largest;
    if (freeBytes >= kTightFree) return;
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
extern "C" int hs_heap_last_resort(size_t n) {
    static bool s_in;
    static unsigned s_times;
    if (s_in || !hs_sprite_main_thread || hs_sprite_main_thread != (int)hs_thread_id()) return 0;
    const char* file = hs_fog_request_file;
    // The tile cache's own request (LRUCACHE_GetOrAlloc, line 0x84): the entry it is
    // filling is already the newest in the list, with no buffer yet. It stays.
    int keep = file && strstr(file, "LRUCache") ? 1 : 0;
    s_in = true;
    unsigned libs = hs_tile_libraries_trim(1);
    D2LRUCacheStrc* c = &hs_D2CMP_gSpriteCacheLru;
    int before = c->pNodeBuffer ? c->nBytesUsed : 0, guard = 0;
    if (c->pNodeBuffer)
        while (c->nCount > keep && guard++ < 8192) D2CMP::SRC::LRUCache::LRUCACHE_FreeEntry(c, nullptr);
    int tiles = c->pNodeBuffer ? before - c->nBytesUsed : 0;
    s_in = false;
    if (!libs && tiles <= 0) return 0;
    if (s_times++ < 12 || s_times % 50 == 0)
        hs_log("heap: a %u KiB request (%s) found no room: %u unused tile libraries and %d KiB of cached tiles freed, "
               "trying again (%u times)", (unsigned)(n >> 10), file ? file : "not Fog's", libs, tiles >> 10, s_times);
    return 1;
}

