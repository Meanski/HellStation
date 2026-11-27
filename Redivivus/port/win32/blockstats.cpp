// Counters for where the game's main thread blocks (platform.h, hs_block_stats):
// profiling for the frame report, to tell file reads from waits on other threads.
// Only the main thread writes them and only the main thread (the frame present)
// reads them, so there is nothing to lock.
#include <windows.h>
#include "Redivivus/port/platform.h"

namespace {
DWORD g_mainTid;
hs_block_stats g_stats;
}  // namespace

void hs_mark_main_thread(void) { g_mainTid = GetCurrentThreadId(); }
void hs_block_note(int kind, uint32_t ms, uint32_t n) {
    // Reads by any thread (unlocked: a lost count now and then is only noise).
    if (kind == 0) { g_stats.allReadMs += ms; g_stats.allReads++; g_stats.allReadKiB += n >> 10; }
    else if (kind == 1) { g_stats.allWaitMs += ms; g_stats.allWaits++; }
    else { g_stats.allSleepMs += ms; g_stats.allSleeps++; }
    if (!g_mainTid || GetCurrentThreadId() != g_mainTid) return;
    switch (kind) {
        case 0: g_stats.readMs += ms; g_stats.reads++; g_stats.readKiB += n >> 10; break;
        case 1: g_stats.waitMs += ms; g_stats.waits++; break;
        default: g_stats.sleepMs += ms; g_stats.sleeps++; break;
    }
}
void hs_block_stats_take(hs_block_stats* out) {
    *out = g_stats;
    g_stats = hs_block_stats();
}

// The main thread's waits by the game's call site (return address of the
// Wait* call), for the frame report: what the main thread waits on.
namespace {
struct WaitSite { uint32_t ra, ms, n; };
WaitSite g_sites[64];
}  // namespace
void hs_block_note_site(void* ra, uint32_t ms) {
    if (!g_mainTid || GetCurrentThreadId() != g_mainTid) return;
    uint32_t a = (uint32_t)(uintptr_t)ra;
    for (WaitSite& w : g_sites)
        if (w.ra == a || !w.n) { w.ra = a; w.ms += ms; w.n++; return; }
}
void hs_block_sites_report(void) {
    for (int k = 0; k < 5; k++) {
        int best = -1;
        for (int i = 0; i < 64; i++)
            if (g_sites[i].n && (best < 0 || g_sites[i].ms > g_sites[best].ms)) best = i;
        if (best < 0 || !g_sites[best].ms) break;
        hs_log("  main thread waits from %08x: %u ms (%u)", (unsigned)g_sites[best].ra, (unsigned)g_sites[best].ms,
               (unsigned)g_sites[best].n);
        g_sites[best].ms = 0;
    }
    for (WaitSite& w : g_sites) w = WaitSite();
}
