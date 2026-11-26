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
