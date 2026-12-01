// Tile libraries no room uses are freed at an act change, on a small-RAM target.
//
// D2CMP keeps every tile library (a DT1's headers and lookup table) it has loaded
// until the game ends (TileProjects::Free). On the retail heap that is 0.3-0.4 MB an
// act visited. Who points at a library: a room's slots (pRoomEx->apTiles, filled by
// DRLGROOMEX_InitTileData and read whenever the room is tiled), on the client and on
// the game server alike (single player runs both in this process), and each act's
// pDrlg->apTileProjects (one town file for Acts 1-3). Freeing every library at an
// act change pulled them out from under the server (PORTING_LOG, 2026-12-02).
//
// So the rooms are counted. Two wraps keep a list of the rooms whose slots are
// filled: DRLGROOMEX_InitTileData adds one, DRLGROOMEX_FreeDrlgRoomEx (the only place
// a room's memory is freed) takes it off. hs_tile_libraries_trim, called from the
// act-change flush once the old client act is gone, frees each library that no
// listed room has in a slot and that isn't one of the town files a pDrlg holds,
// with the game's own calls (as TileProjects::Free does for all of them). A room
// that is merely untiled keeps its slots, so it keeps its libraries.
// Port wraps: see docs/port/overrides.md.
#include <cstdint>
#include <cstring>
#include <strings.h>
#include "Source/D2CMP/SRC/TileProjects.h"
#include "Source/Fog/Fog.h"
#include "Redivivus/port/platform.h"

struct D2RoomExStrc;

extern "C" void __fastcall hs_orig_InitTileData(D2RoomExStrc*) __asm__("hs_orig__ZN8D2Common4Drlg23DRLGROOMEX_InitTileDataEP12D2RoomExStrc");
extern "C" void __fastcall hs_orig_FreeDrlgRoomEx(D2RoomExStrc*)
    __asm__("hs_orig__ZN8D2Common4Drlg8DrlgRoom25DRLGROOMEX_FreeDrlgRoomExEP12D2RoomExStrc");
namespace D2CMP::SRC {
namespace TileProjects { extern D2TileProjectStrc* gpTileProjectListHead; }
namespace Tilecmp { void __stdcall TILECMP_FreeTileCache(D2TileLibraryHeaderStrc* pTileLibrary, int32_t nUnused); }
namespace FindTiles { void __fastcall FINDTILE_FreeHashTable(D2TileLibraryHashStrc* pHashTable); }
}  // namespace D2CMP::SRC

namespace {
constexpr int kSlots = 32;          // pRoomEx->apTiles[32]
constexpr size_t kSlotsAt = 0x68;   // its offset (Source/D2Common/D2RoomExStrc.h)

// The rooms whose slots are filled: an open-addressed set of pointers.
constexpr unsigned kCap = 8192;     // a power of two; an act's server and client rooms are hundreds
D2RoomExStrc* g_rooms[kCap];
D2RoomExStrc* const kGone = (D2RoomExStrc*)1;
unsigned g_count, g_dropped;

unsigned slot_of(D2RoomExStrc* p) { return (unsigned)(((uintptr_t)p >> 4) * 2654435761u) & (kCap - 1); }
void add(D2RoomExStrc* p) {
    int spare = -1;
    for (unsigned i = slot_of(p), n = 0; n < kCap; i = (i + 1) & (kCap - 1), n++) {
        if (g_rooms[i] == p) return;
        if (g_rooms[i] == kGone) { if (spare < 0) spare = (int)i; continue; }
        if (!g_rooms[i]) { g_rooms[spare < 0 ? i : (unsigned)spare] = p; g_count++; return; }
    }
    if (spare >= 0) { g_rooms[spare] = p; g_count++; return; }
    // Full: nothing can be judged unused any more.
    if (!g_dropped++) hs_log("tile libraries: over %u rooms hold tiles; no library is freed from here on", kCap);
}
void remove(D2RoomExStrc* p) {
    for (unsigned i = slot_of(p), n = 0; n < kCap && g_rooms[i]; i = (i + 1) & (kCap - 1), n++)
        if (g_rooms[i] == p) { g_rooms[i] = kGone; g_count--; return; }
}
bool in_use(const void* hash) {
    for (unsigned i = 0; i < kCap; i++) {
        D2RoomExStrc* r = g_rooms[i];
        if (!r || r == kGone) continue;
        void* slots[kSlots];
        memcpy(slots, (const char*)r + kSlotsAt, sizeof slots);
        for (int k = 0; k < kSlots; k++)
            if (slots[k] == hash) return true;
    }
    return false;
}
// The town files a pDrlg keeps in apTileProjects (Drlg.cpp, DRLGACT_LoadTownTileProject).
bool held_by_an_act(const char* name) {
    static const char* const kTown[] = {"\\Tiles\\Act1\\Town\\Floor.dt1", "\\Tiles\\Act2\\Town\\Ground.dt1",
                                        "\\Tiles\\ACT3\\Kurast\\sets.dt1"};
    size_t n = strlen(name);
    for (const char* t : kTown) {
        size_t m = strlen(t);
        if (n >= m && !strcasecmp(name + n - m, t)) return true;
    }
    return false;
}
}  // namespace

namespace D2Common::Drlg {
void __fastcall DRLGROOMEX_InitTileData(D2RoomExStrc* pRoomEx) {
    add(pRoomEx);
    hs_orig_InitTileData(pRoomEx);
}
namespace DrlgRoom {
void __fastcall DRLGROOMEX_FreeDrlgRoomEx(D2RoomExStrc* pRoomEx) {
    remove(pRoomEx);
    hs_orig_FreeDrlgRoomEx(pRoomEx);
}
}  // namespace DrlgRoom
}  // namespace D2Common::Drlg

// Frees the libraries no room uses (bFree), or only counts them. Returns how many.
extern "C" unsigned hs_tile_libraries_trim(int bFree) {
    using namespace D2CMP::SRC;
    unsigned all = 0, unused = 0;
    if (g_dropped) return 0;
    D2TileProjectStrc** link = &TileProjects::gpTileProjectListHead;
    while (D2TileProjectStrc* p = *link) {
        all++;
        if (in_use(p->pHash) || held_by_an_act(p->szFilename)) { link = &p->pNext; continue; }
        unused++;
        if (!bFree) { link = &p->pNext; continue; }
        *link = p->pNext;
        Tilecmp::TILECMP_FreeTileCache(p->pTileLibrary, 0);
        FindTiles::FINDTILE_FreeHashTable(p->pHash);
        Fog::Memory::FreeClientMemory(p, (char*)"tile_library_trim.cpp", __LINE__, 0);
    }
    if (unused)
        hs_log("tile libraries: %u loaded, %u used by no room%s (%u rooms hold tiles)", all, unused, bFree ? ", freed" : "", g_count);
    return unused;
}
