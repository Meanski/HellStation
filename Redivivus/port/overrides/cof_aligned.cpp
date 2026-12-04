// The COF packs (cmncof_a*.d2, the player COF pack) laid out aligned. A pack is records
// back to back: a 0x18-byte header (D2CofTextureCacheEntryStrc: pNext, dwFlags,
// nFileSize, szName[8], pFileData) and the COF's bytes, so after the first odd-sized COF
// every header and every COF sits at any alignment. The loader stores pNext and
// pFileData in place, and GFX_IsUnitOnScreen and its neighbours read a COF's bounds as
// words, for every unit every frame: on a real EE address errors each, done in software
// (backend/ps2/unaligned.cpp), and the busiest sites in town (PORTING_LOG 2026-12-04).
// Here GFX_LoadAndHashCofArchive (static in Source/D2Client/Engine/Gfx.cpp) loads the
// pack, copies each record to an 8-aligned place in a new buffer, frees the file, and
// then links and hashes the records as the original does. The buffer is the cache's
// pCacheMemory, freed by the game as before (client memory).
//
// Static and reached through its section: its first instruction is patched at start-up
// to jump here (as storm_decrypt.cpp does). MIPS only.
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(__mips__)
extern "C" {
void FlushCache(int operation);
void hs_D2Client_GFX_LoadAndHashCofArchive(void);  // address only (globalized, cmake/port.cmake)
extern uint32_t hs_D2Client_gnCofCacheMemUsage;
void* hs_D2FILE_Load(void* pool, char* path, uint32_t* size, const char* file, int line)
    __asm__("_ZN6D2Hell25D2FILE_AllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i");
void* hs_ReturnZero(void) __asm__("_ZN5D2Win3Src12D2WinArchive10ReturnZeroEv");
uint32_t hs_SStrHash(char*, uint8_t, uint32_t) __asm__("_ZN5Storm6Source4SSTR8SStrHashEPchj");
void* hs_AllocClient(uint32_t n, const char* file, int line, int zero) __asm__("_ZN3Fog6Memory17AllocClientMemoryEjPcii");
int hs_FreeClient(void* p, const char* file, int line, int zero) __asm__("_ZN3Fog6Memory16FreeClientMemoryEPvPcii");
}

namespace {
struct Entry {  // D2CofTextureCacheEntryStrc (D2Client.h), 0x18 bytes before the COF
    Entry* pNext;
    uint32_t dwFlags;
    uint32_t nFileSize;
    char szName[8];
    uint8_t* pFileData;
};
static_assert(sizeof(Entry) == 0x18, "COF record header");
struct Cache {  // D2CofCacheStrc (D2Client.h)
    int32_t nFrameCount;
    void* pCacheMemory;
    int32_t nCacheEntryCount;
    Entry* apBuckets[512];
};

uint32_t rd32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

void load_and_hash(char* szPath, Cache* pCache) {
    if (pCache->nFrameCount) return;
    uint32_t size = 0;
    uint8_t* file = (uint8_t*)hs_D2FILE_Load(hs_ReturnZero(), szPath, &size, ".\\ENGINE\\Gfx.cpp", 0x10b);
    if (!file) hs_fatal("COF pack %s didn't load (as the original's halt at 0x10c)", szPath);
    // Count the records for the padding, then copy each to an 8-aligned place.
    uint32_t records = 0;
    for (uint32_t at = 0; at + 0x18 <= size; records++) at += 0x18 + rd32(file + at + 8);
    uint32_t newSize = size + records * 8 + 8;
    uint8_t* mem = (uint8_t*)hs_AllocClient(newSize, ".\\ENGINE\\Gfx.cpp", 0x10b, 0);
    if (!mem) hs_fatal("COF pack %s: no room for an aligned copy (%u bytes)", szPath, (unsigned)newSize);
    uint8_t* out = (uint8_t*)(((uintptr_t)mem + 7) & ~(uintptr_t)7);  // the game frees mem, the block's start
    uint32_t in = 0;
    while (in + 0x18 <= size) {
        uint32_t n = 0x18 + rd32(file + in + 8);
        if (in + n > size) n = size - in;
        memcpy(out, file + in, n);
        Entry* e = (Entry*)out;
        if (e->dwFlags) e->dwFlags = 0;
        if (out[0x1a] > 0x40) hs_fatal("COF pack %s: bad record (as the original's halt at 0x126)", szPath);
        e->pFileData = out + 0x18;
        if (strnlen(e->szName, 8) >= 8) hs_fatal("COF pack %s: unterminated name (as the original's halt at 0x79)", szPath);
        uint32_t h = hs_SStrHash(e->szName, 1, 0);
        uint32_t bucket = (((h >> 8 ^ h) >> 8 ^ h) >> 8 ^ h) & 0x1ff;
        e->pNext = pCache->apBuckets[bucket];
        pCache->apBuckets[bucket] = e;
        in += n;
        out += (n + 7) & ~7u;
    }
    hs_FreeClient(file, ".\\ENGINE\\Gfx.cpp", 0x10b, 0);
    pCache->pCacheMemory = mem;
    pCache->nCacheEntryCount = (int32_t)size;
    hs_D2Client_gnCofCacheMemUsage += size;
    pCache->nFrameCount = 1;
}

__attribute__((constructor)) void patch_load_and_hash() {
    volatile uint32_t* p = (volatile uint32_t*)(uintptr_t)&hs_D2Client_GFX_LoadAndHashCofArchive;
    uint32_t target = (uint32_t)(uintptr_t)&load_and_hash;
    p[0] = 0x08000000u | ((target >> 2) & 0x03FFFFFFu);  // j load_and_hash
    p[1] = 0;
    FlushCache(0);
    FlushCache(2);
}
}  // namespace
#endif
