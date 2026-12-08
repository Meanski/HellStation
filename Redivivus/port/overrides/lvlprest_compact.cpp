// lvlprest.txt's table kept packed.
//
// The compiled table is 1,068 rows of 432 bytes (461 KiB): a few numbers and six file
// names of 60 bytes each, most of them empty. It is read only through
// TXT_LvlPrest_GetLine and TXT_LvlPrest_FindLineByLevelId (and the loader and Free in
// the same file), when a level is laid out; a map keeps the row's pointer.
//
// At the first ask after a load the rows are packed (runs of zero bytes counted, the
// rest as they are) and the table is given back to the heap. A row asked for is
// unpacked into a block of its own that stays until the next load, so the pointers the
// maps keep stay good; a session asks for a few dozen.
// Port overrides: see docs/port/overrides.md.
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#  define HS_SC
#else
#  define HS_FC __attribute__((__fastcall__))
#  define HS_SC __attribute__((__stdcall__))
#endif

extern "C" {
extern uint8_t hs_lp_tables[] __asm__("_ZN8D2Common8DATATBLS11MonsterTbls12sgtDataTableE");  // D2DataTablesStrc
HS_SC void hs_lp_UnloadBin(void*) __asm__("_ZN8D2Common8DATATBLS8DataTbls9UnloadBinEPv");
HS_SC void* hs_wrap_LvlPrest_GetLine(int32_t) __asm__("_ZN8D2Common8DATATBLS7LvlTbls20TXT_LvlPrest_GetLineEi");
HS_FC void* hs_wrap_LvlPrest_FindLine(uint32_t) __asm__("_ZN8D2Common8DATATBLS7LvlTbls30TXT_LvlPrest_FindLineByLevelIdEj");
}

namespace {
constexpr uint32_t kRow = 0x1b0;          // sizeof(D2LvlPrestTxt)
constexpr uint32_t kTablePtr = 0xC64;     // D2DataTablesStrc::pTxtLvlPrest
constexpr uint32_t kTableCount = 0xC68;   // D2DataTablesStrc::nTxtLvlPrestSize
constexpr uint32_t kLevelId = 4;          // D2LvlPrestTxt::LevelId

uint8_t* g_packed;       // every row: (literal count, the literals, zero count) over and over
uint32_t* g_at;          // where each row starts in g_packed
uint32_t* g_levelId;     // each row's LevelId, for the search
uint8_t** g_row;         // the rows unpacked so far
int32_t g_rows;
uint32_t g_unpacked;

void* table() { void* p; memcpy(&p, hs_lp_tables + kTablePtr, sizeof p); return p; }
int32_t count() { int32_t n; memcpy(&n, hs_lp_tables + kTableCount, sizeof n); return n; }

uint32_t pack_row(const uint8_t* in, uint8_t* out) {
    uint32_t o = 0, i = 0;
    while (i < kRow) {
        uint32_t lit = 0;
        while (i + lit < kRow && lit < 255 && !(in[i + lit] == 0 && i + lit + 1 < kRow && in[i + lit + 1] == 0)) lit++;
        out[o++] = (uint8_t)lit;
        memcpy(out + o, in + i, lit);
        o += lit; i += lit;
        uint32_t zero = 0;
        while (i + zero < kRow && zero < 255 && in[i + zero] == 0) zero++;
        out[o++] = (uint8_t)zero;
        i += zero;
    }
    return o;
}
void unpack_row(const uint8_t* in, uint8_t* out) {
    uint32_t i = 0;
    while (i < kRow) {
        uint32_t lit = *in++;
        memcpy(out + i, in, lit);
        in += lit; i += lit;
        uint32_t zero = *in++;
        memset(out + i, 0, zero);
        i += zero;
    }
}
void drop() {
    for (int32_t i = 0; g_row && i < g_rows; i++) free(g_row[i]);
    free(g_row); free(g_packed); free(g_at); free(g_levelId);
    g_row = nullptr; g_packed = nullptr; g_at = nullptr; g_levelId = nullptr;
    g_rows = 0; g_unpacked = 0;
}
// A table has been loaded since the last ask: packed, and given back. False: it stays
// as it is (no memory for the packed copy) and the asks below read it directly.
bool pack() {
    const uint8_t* t = (const uint8_t*)table();
    int32_t n = count();
    drop();
    if (!t || n <= 0) return false;
    // A row packs to at most its size and two bytes for each run: sized by a first pass.
    static uint8_t scratch[kRow * 2 + 8];
    uint32_t total = 0;
    for (int32_t i = 0; i < n; i++) total += pack_row(t + (size_t)i * kRow, scratch);
    g_packed = (uint8_t*)malloc(total);
    g_at = (uint32_t*)malloc(sizeof(uint32_t) * (size_t)n);
    g_levelId = (uint32_t*)malloc(sizeof(uint32_t) * (size_t)n);
    g_row = (uint8_t**)calloc((size_t)n, sizeof(uint8_t*));
    if (!g_packed || !g_at || !g_levelId || !g_row) { drop(); return false; }
    uint32_t o = 0;
    for (int32_t i = 0; i < n; i++) {
        g_at[i] = o;
        o += pack_row(t + (size_t)i * kRow, g_packed + o);
        memcpy(&g_levelId[i], t + (size_t)i * kRow + kLevelId, sizeof(uint32_t));
    }
    g_rows = n;
    hs_lp_UnloadBin((void*)t);
    void* none = nullptr;
    memcpy(hs_lp_tables + kTablePtr, &none, sizeof none);  // TXT_LvlTbls_Free then has nothing of it to free
    hs_log("lvlprest: %d rows packed into %u KiB (%u KiB as loaded, given back)", (int)n,
           (unsigned)((total + (uint32_t)n * 12) >> 10), (unsigned)(((uint32_t)n * kRow) >> 10));
    return true;
}
void* row(int32_t i) {
    if (!g_row[i]) {
        uint8_t* r = (uint8_t*)malloc(kRow);
        if (!r) { hs_log("lvlprest: no memory for row %d", (int)i); return nullptr; }
        unpack_row(g_packed + g_at[i], r);
        g_row[i] = r;
        if (++g_unpacked % 32 == 0) hs_log("lvlprest: %u rows in use (%u KiB)", (unsigned)g_unpacked, (unsigned)((g_unpacked * kRow) >> 10));
    }
    return g_row[i];
}
bool packed() { return table() ? pack() : g_rows > 0; }
}  // namespace

HS_SC void* hs_wrap_LvlPrest_GetLine(int32_t id) {
    if (!packed()) {  // as the game's
        const uint8_t* t = (const uint8_t*)table();
        return t && id >= 0 && id < count() ? (void*)(t + (size_t)id * kRow) : nullptr;
    }
    return id >= 0 && id < g_rows ? row(id) : nullptr;
}
HS_FC void* hs_wrap_LvlPrest_FindLine(uint32_t level) {
    if (!packed()) {
        const uint8_t* t = (const uint8_t*)table();
        for (int32_t i = 0; t && i < count(); i++) {
            uint32_t id;
            memcpy(&id, t + (size_t)i * kRow + kLevelId, sizeof id);
            if (id == level) return (void*)(t + (size_t)i * kRow);
        }
        return nullptr;
    }
    for (int32_t i = 0; i < g_rows; i++)
        if (g_levelId[i] == level) return row(i);
    return nullptr;
}
