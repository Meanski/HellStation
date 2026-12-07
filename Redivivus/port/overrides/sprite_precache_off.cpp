// No sprite preloading on a small-RAM target.
//
// The client preloads sprites it isn't drawing yet. When a monster comes into range
// (packet 0xAC -> ANIM_ResetMonsterFrameCache) it loads every animation mode the
// monster has, every layer, in the direction it faces; a periodic sweep of the
// rooms round the player (Gfx_UpdateNearbyUnitGfx) does the same for each monster
// there and for eight of the player's modes. On a PC those loads run in the
// background into an 8 MB cache and save a hitch at the first attack. Here the
// cache is 2.5 MB and a load is a decode on the game's own thread: each arriving
// monster evicted what was on screen to make room for sprites nobody was looking at,
// which were evicted in turn by the next frame's drawing. A finger mage's glow layer
// is 250 KiB a mode: five modes of it were half of all decodes in Act 4's field, 39
// decodes a frame, 2-3 s a frame (PORTING_LOG, 2026-12-03, night, 3).
//
// The preloads are gated by two status tables: a mode marked loaded is skipped. So,
// on a small-RAM target, both tables are filled with "loaded" when they are made
// (GFX_InitCofSystem, wrapped; called from Draw.cpp), and the reset that clears a
// monster's entry and starts its preload (ANIM_ResetMonsterFrameCache, wrapped;
// called from SCmd.cpp) does nothing. A sprite is then loaded when it is first
// drawn, and only then. The monsters' table is also what the client reads to draw
// an 8-direction monster with 4 facings until its preload is done
// (GFXUTIL_GetNumDirectionsForUnit): "loaded" throughout keeps all 8.
//
// What the preload was for is still wanted: a pack coming on screen asked the stick for
// 75-190 sprite files at once (1.7-1.9 MB, 110 ms a read; the console, 2026-12-08). So
// when a monster comes into range, its standing, walking, hit and first attack modes
// are run through the client's own preload (GFX_AsyncLoadUnitSprites, globalized), with
// the sprite cache's answer replaced (sprite_frame_check.cpp, hs_sprite_prefetching):
// each layer's file is asked of the background loader and nothing is decoded.
// Port wraps: see docs/port/overrides.md.
#include <cstdint>
#include <cstring>

#include "Redivivus/port/platform.h"

#if defined(HS_FAKE_I386)
#  define HS_FC
#else
#  define HS_FC __attribute__((__fastcall__))
#endif

struct D2UnitStrc;
#if defined(HS_FAKE_I386)
#  define HS_SC
#else
#  define HS_SC __attribute__((__stdcall__))
#endif
extern "C" HS_SC void* hs_AsyncLoadUnitSprites(int32_t nAsyncBlockId, D2UnitStrc* pUnit, int nAnimMode) __asm__("hs_D2Client_GFX_AsyncLoadUnitSprites");
extern "C" int hs_sprite_prefetching;  // sprite_async.cpp
extern "C" int hs_sprite_async_off;
extern "C" HS_FC void hs_orig_GFX_InitCofSystem(int nCofCacheMemLimit) __asm__("hs_orig__ZN8D2Client6Engine3Gfx17GFX_InitCofSystemEi");
extern "C" HS_FC void hs_orig_ANIM_ResetMonsterFrameCache(D2UnitStrc* pUnit)
    __asm__("hs_orig__ZN8D2Client6Engine3Gfx27ANIM_ResetMonsterFrameCacheEP10D2UnitStrc");

// D2MonsterCofStatusEntryStrc and D2ClientSpriteLoadStatusStrc (D2Client.h, globals.h):
// 20 "loaded" flags by mode, then 20 "preload started" flags.
struct StatusEntry { int32_t loaded[20], started[20]; };
namespace D2Client::Engine::Gfx { extern StatusEntry* g_pMonsterSpriteCofStatusTable __asm__("_ZN8D2Client6Engine3Gfx30g_pMonsterSpriteCofStatusTableE"); }
extern StatusEntry hs_player_status[7] __asm__("hs_D2Client_gaSpriteLoadStatusTable");  // Gfx.cpp's static, globalized by rename
// D2Common's data tables (D2DataTablesStrc): the monstats row count is at 0xA80.
extern uint8_t* hs_pc_data_tables __asm__("_ZN8D2Common5ITEMS5Items13sgptDataTableE");

extern "C" int hs_prefetch_off;  // a file monster-wait beside the ELF (backend/ps2/main.cpp)
int hs_prefetch_off __attribute__((weak));
namespace {
bool small_ram() {
    hs_mem_info mi = {};
    hs_mem_query(&mi);
    return mi.phys_total && mi.phys_total <= (32u << 20);
}
}  // namespace

namespace D2Client::Engine::Gfx {
HS_FC void GFX_InitCofSystem(int nCofCacheMemLimit) {
    hs_orig_GFX_InitCofSystem(nCofCacheMemLimit);
    if (!small_ram()) return;
    int32_t rows = 0;
    if (hs_pc_data_tables) memcpy(&rows, hs_pc_data_tables + 0xA80, sizeof rows);
    for (int32_t i = 0; g_pMonsterSpriteCofStatusTable && i < rows; i++)
        for (int32_t& f : g_pMonsterSpriteCofStatusTable[i].loaded) f = 1;
    for (StatusEntry& e : hs_player_status)
        for (int32_t& f : e.loaded) f = 1;
    hs_log("sprite preloads off: %u monster classes and 7 player classes marked loaded", (unsigned)rows);
}
HS_FC void ANIM_ResetMonsterFrameCache(D2UnitStrc* pUnit) {
    if (!small_ram()) { hs_orig_ANIM_ResetMonsterFrameCache(pUnit); return; }
    if (!pUnit || hs_sprite_async_off || hs_prefetch_off) return;
    int32_t type, cls;
    memcpy(&type, pUnit, sizeof type);                       // D2UnitStrc::eUnitType
    memcpy(&cls, (const uint8_t*)pUnit + 4, sizeof cls);     // D2UnitStrc::nClassId
    if (type != 1 || cls < 0) return;                        // monsters
    // A pack is one class many times over: once every few seconds does for all of it.
    static uint32_t s_when[1024];
    uint32_t now = hs_ticks_ms() | 1;
    if (s_when[cls & 1023] && now - s_when[cls & 1023] < 4000) return;
    s_when[cls & 1023] = now;
    static const int kModes[] = {1, 2, 4, 3};  // NU, WL, A1, GH
    hs_sprite_prefetching = 1;
    for (int mode : kModes) hs_AsyncLoadUnitSprites(1, pUnit, mode);
    hs_sprite_prefetching = 0;
}
}  // namespace D2Client::Engine::Gfx
