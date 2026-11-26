// The act-change loading screen, with fewer frames on a small-RAM target.
//
// D2Client's LoadingsScreen() loads DATA\GLOBAL\UI\Loading\Loadingscreen.dc6
// (651 KiB) whole each time an act is built, while the old act is still in
// memory: on the all-acts route that allocation was the one that ran the
// retail heap out (PORTING_LOG, 2026-11-26). Draw_UI_LoadGame shows frame N on
// its Nth draw, clamped to the file's last frame, so a file with fewer frames
// draws fine; it just reaches its last frame sooner.
//
// hs_load_trimmed_dc6 builds that file in memory from the archive without
// reading it whole: the header and frame offsets, then only the frames kept
// (evenly spaced, always the first and the last), each copied unchanged with
// a new offset. CELCMP_FixupPointersAndPrepare then treats it as any DC6.
// Called from the D2FILE_AllocAndLoadD2File wrapper (fog_exact_alloc.cpp);
// null means "load it as before". The block comes from AllocClientMemory, as
// the game's own load does, so DC6_FreeAndDelete frees it.
#include <cstdint>
#include <cstring>
#include "Source/D2Hell/D2HellRoot.h"
#include "Source/Fog/Memory.h"
#include "Redivivus/port/platform.h"

namespace {
// What the trimmed file may take, frames and all.
#ifndef HS_LOADING_SCREEN_KIB
#  define HS_LOADING_SCREEN_KIB 128
#endif
constexpr uint32_t kBudget = HS_LOADING_SCREEN_KIB << 10;
constexpr uint32_t kMaxFrames = 256;

struct Dc6Header {
    uint32_t version, flags, format, term, directions, frames;
};
}  // namespace

extern "C" void* hs_load_trimmed_dc6(D2PoolManagerStrc* m, char* name, uint32_t* sizeOut) {
    using namespace D2Hell;
    D2MPQFileStrc* f = nullptr;
    if (!CheckIfFileExists(m, name, &f, 1) || !f) return nullptr;
    DWORD fileSize = D2FILE_GetFileSize(m, f, nullptr);
    Dc6Header h = {};
    uint32_t offs[kMaxFrames];
    void* out = nullptr;
    do {
        if (fileSize < sizeof h) break;
        D2FILE_ReadFile(m, f, &h, sizeof h);
        uint32_t n = h.directions * h.frames;
        if (h.version != 6 || h.directions != 1 || n < 2 || n > kMaxFrames) break;
        D2FILE_ReadFile(m, f, offs, n * 4);
        // Frame i runs to the next frame's offset (the last to the end of the file).
        auto frame_len = [&](uint32_t i) { return (i + 1 < n ? offs[i + 1] : fileSize) - offs[i]; };
        bool sane = true;
        for (uint32_t i = 0; i < n && sane; i++)
            sane = offs[i] >= sizeof h + n * 4 && offs[i] < fileSize && (i + 1 == n || offs[i + 1] > offs[i]);
        if (!sane) break;
        uint32_t biggest = 0;
        for (uint32_t i = 0; i < n; i++) biggest = frame_len(i) > biggest ? frame_len(i) : biggest;
        uint32_t keep = biggest ? (kBudget - sizeof h) / (biggest + 4) : 0;
        if (keep >= n) break;  // the whole file fits: nothing to save
        if (keep < 2) keep = 2;
        uint32_t pick[kMaxFrames];
        for (uint32_t k = 0; k < keep; k++) pick[k] = (uint32_t)((uint64_t)k * (n - 1) / (keep - 1));
        uint32_t total = sizeof h + keep * 4;
        for (uint32_t k = 0; k < keep; k++) total += frame_len(pick[k]);
        // The game's own load allocates the file size plus 800 bytes.
        uint8_t* b = (uint8_t*)Fog::Memory::AllocClientMemory(total + 800, (char*)".\\SRC\\Archive.cpp", 0xcf, 0);
        if (!b) break;
        Dc6Header t = h;
        t.frames = keep;
        memcpy(b, &t, sizeof t);
        uint32_t at = sizeof h + keep * 4;
        for (uint32_t k = 0; k < keep; k++) {
            uint32_t len = frame_len(pick[k]);
            memcpy(b + sizeof h + k * 4, &at, 4);
            D2FILE_SeekFile(m, f, (int32_t)offs[pick[k]], nullptr, 0 /* FILE_BEGIN */);
            D2FILE_ReadFile(m, f, b + at, len);
            at += len;
        }
        hs_log("loading screen: %u of %u frames kept, %u KiB instead of %u KiB", keep, n, total >> 10,
               (unsigned)(fileSize >> 10));
        *sizeOut = total;
        out = b;
    } while (false);
    D2FILE_CloseFile(m, f);
    if (!out) hs_log("loading screen: not trimmed (%u KiB, %u frames); loaded whole", (unsigned)(fileSize >> 10),
                     (unsigned)(h.directions * h.frames));
    return out;
}
