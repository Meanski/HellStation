// The EE side of the sprite decode cache in the IOP's memory (iop/l2.c).
#include "Redivivus/port/platform.h"

#include <kernel.h>
#include <sifrpc.h>
#include <cstring>

#include "Redivivus/port/backend/ps2/iop/hsaudio_rpc.h"

int hs_ps2_load_iop_module(void);  // audio.cpp

extern "C" int hs_slow_stick_ms;  // backend/posix/files.cpp: PCSX2 standing in for the console
namespace {
SifRpcClientData_t g_client;
uint32_t g_rpc[HSL_RPC_BUFFER / 4] __attribute__((aligned(64)));
hs_mutex* g_lock;
int g_state = -1;
bool g_filesOnly;      // the ring holds raw sprite files (USB), not decodes
uint32_t g_filesPool;
constexpr uint32_t kChunk = HSL_RPC_BUFFER - HSL_HEADER;
constexpr uint32_t kMaxEntry = 256u << 10;
// Each stored entry's size, so a fetch asks for no more than it will get (a
// reply's size is part of what the SIF transfer costs). Direct-mapped by key
// hash; a wrong guess only costs a bigger or a second transfer.
struct SizeHint { uint32_t tag, size; };
SizeHint g_hints[1024];
uint32_t key_hash(const uint32_t key[8]) {
    uint32_t h = 0;
    for (int i = 0; i < 8; i++) h = (h ^ key[i]) * 16777619u;
    return h | 1;
}

bool ready() {
    if (g_state >= 0) return g_state == 1;
    g_state = 0;
    g_lock = hs_mutex_create();
    if (!hs_ps2_load_iop_module()) return false;
    for (int tries = 0; tries < 200; tries++) {
        if (SifBindRpc(&g_client, HSL_SID, 0) >= 0 && g_client.server) break;
        hs_sleep_ms(5);
    }
    if (!g_client.server) return false;
    // Game data on a USB stick: the ring is smaller (the USB drivers allocate as they
    // go: with all but 192 KiB of the IOP taken, a sprite decoded from the stick came
    // back with a garbage size, 2026-12-04) and holds sprite files as they are in the
    // archive (overrides/sprite_async.cpp), not decodes: reading is what is slow there.
    if (!__builtin_strncmp(hs_data_dir(), "mass", 4) || hs_slow_stick_ms) {
        // Left free: 320 KiB. With 512 the console's ring was 417 KiB and 531 KiB stayed
        // free through a session (2026-12-05); the PCSX2 bench gets the same ring.
        g_rpc[8] = 320u << 10;
        g_rpc[9] = 608u << 10;
        SifCallRpc(&g_client, HSL_CONFIG, 0, g_rpc, HSL_HEADER, g_rpc, 16, nullptr, nullptr);
        g_filesPool = g_rpc[0];
        g_filesOnly = true;
        hs_log("l2: game data on USB: %u KiB of the IOP holds sprite files (largest free piece left %u KiB, %u KiB free in all)",
               g_filesPool >> 10, g_rpc[1] >> 10, g_rpc[2] >> 10);
        g_state = g_filesPool ? 1 : 0;
        return g_state == 1;
    }
    g_state = 1;
    return true;
}

// A store that fits one call is sent without waiting for the IOP; the next
// call waits for it (the buffer is in use until then).
void wait_idle() {
    while (SifCheckStatRpc(&g_client)) hs_yield();
}

// One PUT of bytes at off, gathered from the two parts. async: don't wait for
// the answer (and don't learn it).
bool put(const uint32_t key[8], uint32_t total, uint32_t off, const void* a, uint32_t na, const void* b, uint32_t nb,
         uint32_t bytes, bool async) {
    wait_idle();
    memcpy(g_rpc, key, HSL_KEY_WORDS * 4);
    g_rpc[8] = total;
    g_rpc[9] = off;
    g_rpc[10] = bytes;
    uint8_t* out = (uint8_t*)g_rpc + HSL_HEADER;
    for (uint32_t i = 0; i < bytes;) {  // copy [off, off+bytes) of a ++ b
        uint32_t at = off + i;
        if (at < na) {
            uint32_t n = na - at < bytes - i ? na - at : bytes - i;
            memcpy(out + i, (const uint8_t*)a + at, n);
            i += n;
        } else {
            uint32_t n = bytes - i;
            memcpy(out + i, (const uint8_t*)b + (at - na), n);
            i += n;
        }
    }
    SifCallRpc(&g_client, HSL_PUT, async ? SIF_RPC_M_NOWAIT : 0, g_rpc, HSL_HEADER + ((bytes + 63) & ~63u), g_rpc, 16,
               nullptr, nullptr);
    return async || g_rpc[0] == 1;
}
}  // namespace

namespace {
int store(const uint32_t key[8], const void* a, uint32_t na, const void* b, uint32_t nb);
}
int hs_l2_store(const uint32_t key[8], const void* a, uint32_t na, const void* b, uint32_t nb) {
    if (!ready() || g_filesOnly) return 0;
    return store(key, a, na, b, nb);
}
// Raw files (USB boots): the pool's size, 0 when there is none; a file in; a file out
// into dst, which has room for the n bytes that were stored (1: done).
uint32_t hs_l2_files(void) { return ready() && g_filesOnly ? g_filesPool : 0; }
int hs_l2_file_store(const uint32_t key[8], const void* p, uint32_t n) {
    if (!hs_l2_files()) return 0;
    return store(key, p, n, nullptr, 0);
}
namespace {
int store(const uint32_t key[8], const void* a, uint32_t na, const void* b, uint32_t nb) {
    uint32_t total = na + nb;
    if (!total || total > kMaxEntry) return 0;
    uint32_t h = key_hash(key);
    g_hints[h % 1024] = {h, total};
    hs_mutex_lock(g_lock);
    bool ok = true;
    for (uint32_t off = 0; ok && off < total; off += kChunk) {
        uint32_t bytes = total - off < kChunk ? total - off : kChunk;
        ok = put(key, total, off, a, na, b, nb, bytes, total <= kChunk);
    }
    hs_mutex_unlock(g_lock);
    return ok;
}
}  // namespace

namespace {
// The chunked copy (an entry through the RPC buffer, 32 KiB a call) into dst,
// which has room for total bytes.
bool fetch_chunks(const uint32_t key[8], uint8_t* dst, uint32_t total) {
    for (uint32_t off = 0; off < total;) {
        wait_idle();
        memcpy(g_rpc, key, HSL_KEY_WORDS * 4);
        g_rpc[9] = off;
        uint32_t want = total - off > kChunk ? kChunk : total - off;
        g_rpc[10] = want;
        SifCallRpc(&g_client, HSL_GET, 0, g_rpc, HSL_HEADER, g_rpc, HSL_HEADER + ((want + 63) & ~63u), nullptr, nullptr);
        uint32_t t = g_rpc[0], n = g_rpc[1];
        if (t != total || !n) return false;  // a miss, or overwritten while we read
        memcpy(dst + off, (uint8_t*)g_rpc + HSL_HEADER, n);
        off += n;
    }
    return true;
}

// The whole entry in one call: the IOP DMAs its 64-byte-aligned middle
// straight into dst and sends the ragged head and tail in the reply. No copy
// through the RPC buffers on either side, and one round trip whatever the size.
// 0: a miss; 1: done; -1: not possible here (use the chunks).
int fetch_direct(const uint32_t key[8], uint8_t* dst, uint32_t total) {
    uintptr_t d = (uintptr_t)dst, a = (d + 63) & ~(uintptr_t)63, b = (d + total) & ~(uintptr_t)63;
    if (b <= a || ((a - d) & 3)) return -1;
    uint32_t head = (uint32_t)(a - d), dma = (uint32_t)(b - a), tail = total - head - dma;
    wait_idle();
    SyncDCache((void*)a, (void*)(b - 1));  // nothing of ours in those lines to be written over the DMA later
    memcpy(g_rpc, key, HSL_KEY_WORDS * 4);
    g_rpc[8] = total;
    g_rpc[9] = head;
    g_rpc[10] = dma;
    g_rpc[11] = (uint32_t)a;
    SifCallRpc(&g_client, HSL_GET_DIRECT, 0, g_rpc, HSL_HEADER, g_rpc, HSL_HEADER + 128, nullptr, nullptr);
    if (g_rpc[0] != total) return 0;
    if (g_rpc[1] != 1) return -1;
    InvalidDCache((void*)a, (void*)(b - 1));
    memcpy(dst, (uint8_t*)g_rpc + HSL_HEADER, head);
    memcpy(dst + head + dma, (uint8_t*)g_rpc + HSL_HEADER + head, tail);
    return 1;
}
}  // namespace

int hs_l2_file_fetch(const uint32_t key[8], void* dst, uint32_t n) {
    if (!hs_l2_files()) return 0;
    hs_mutex_lock(g_lock);
    int got = fetch_direct(key, (uint8_t*)dst, n);
    if (got < 0) got = fetch_chunks(key, (uint8_t*)dst, n) ? 1 : 0;
    hs_mutex_unlock(g_lock);
    return got == 1;
}

int hs_l2_fetch(const uint32_t key[8], void* (*alloc)(void* ctx, uint32_t size), void* ctx) {
    if (!ready() || g_filesOnly) return 0;
    uint32_t h = key_hash(key);
    SizeHint& hint = g_hints[h % 1024];
    if (hint.tag != h) return 0;  // never stored (or its hint was replaced): most likely a miss
    // The hint is the stored size, so the buffer is allocated before asking.
    // A miss after all (the ring moved on) costs an allocation, once: the hint goes.
    uint32_t total = hint.size;
    uint8_t* dst = (uint8_t*)alloc(ctx, total);
    if (!dst) return 0;
    hs_mutex_lock(g_lock);
    int got = fetch_direct(key, dst, total);
    if (got < 0) got = fetch_chunks(key, dst, total) ? 1 : 0;
    hs_mutex_unlock(g_lock);
    if (got != 1) hint.tag = 0;
    return got == 1 ? 1 : -1;  // -1: allocated but not filled
}
