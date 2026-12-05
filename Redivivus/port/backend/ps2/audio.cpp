// PS2 audio: the platform's voices (platform.h) on SPU2 hardware voices.
//
// Each voice channel is a ring of ADPCM blocks in SPU2 memory that a hardware
// voice loops over (the first block marks the loop start, the last jumps back
// to it). Appended PCM is encoded here, on the EE, 112 frames (four 16-byte
// blocks: one 64-byte DMA unit) at a time, and written at the ring position of
// its frame number, so the SPU2 plays frame N when it reaches block N/28 of the
// ring. A frame count that hasn't filled four blocks waits in `carry`. The
// played count comes from where each hardware voice is reading (NAX), polled
// through the IOP module (iop/hsaudio.c) at most every few milliseconds. Main
// RAM holds no audio: 16 bytes of SPU2 memory hold 28 frames.
//
// SPU2 memory 0x10000-0x1F0000 is ours (1.9 MB; the cores' input, output and
// effect areas sit outside it). Rings freed by a voice are kept, already
// formatted, for the next voice of the same size: the game recreates a buffer
// for nearly every sound it plays.
#include "Redivivus/port/platform.h"

#include <kernel.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <cstring>

#include "Redivivus/port/backend/ps2/iop/hsaudio_rpc.h"

extern "C" int hs_ps2_main_priority;  // main.cpp: the game's main thread's

extern unsigned char hsaudio_irx[];
extern unsigned int size_hsaudio_irx;

namespace {
constexpr int kVoices = 32;       // platform voices
constexpr int kHwVoices = 48;     // SPU2 voices, 24 per core
constexpr uint32_t kGroupFrames = 112;  // four ADPCM blocks: one 64-byte write
constexpr uint32_t kSpuBase = 0x10000, kSpuEnd = 0x1F0000;
// The top of SPU2 memory keeps converted sounds for replay (hs_audio_store_*);
// the voices' rings get the rest (their peak in a fight: 818 KiB).
constexpr uint32_t kStoreBytes = 640u << 10, kStoreAt = kSpuEnd - kStoreBytes;
constexpr uint32_t kPollTicksMs = 4;

// ---- RPC ---------------------------------------------------------------------
SifRpcClientData_t g_client;
uint32_t g_rpc[HSA_RPC_BUFFER / 4] __attribute__((aligned(64)));
hs_mutex* g_lock;
// The lock runs its holder above the main thread (a priority ceiling). Its
// holder waits on the IOP inside it (every RPC); at the main thread's priority
// it then ran again only when the main thread next waited, up to a frame, while
// Storm's I/O thread (raised, as on Windows) waited on the lock with a stream
// write: four town ambience streams fell behind that way and the SPU2 looped
// stale ring data (PORTING_LOG, 2026-11-27).
int g_ceiling = -1;           // the priority holders run at: above the main thread (set at open)
int g_heldDepth, g_heldPrio;  // the holder's nesting and own priority
void audio_lock() {
    hs_mutex_lock(g_lock);
    if (++g_heldDepth == 1 && g_ceiling >= 0) {
        ee_thread_status_t st;
        int self = GetThreadId();
        g_heldPrio = ReferThreadStatus(self, &st) >= 0 ? st.current_priority : -1;
        if (g_heldPrio > g_ceiling) ChangeThreadPriority(self, g_ceiling);
    }
}
void audio_unlock() {
    if (--g_heldDepth == 0 && g_ceiling >= 0 && g_heldPrio > g_ceiling) ChangeThreadPriority(GetThreadId(), g_heldPrio);
    hs_mutex_unlock(g_lock);
}

void call(int fn, uint32_t sendBytes, uint32_t recvBytes) {
    SifCallRpc(&g_client, fn, 0, g_rpc, (int)sendBytes, g_rpc, (int)recvBytes, nullptr, nullptr);
}

// ---- ADPCM ---------------------------------------------------------------------
const int kFilter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};

struct Encoder {
    int s1, s2;  // the decoder's last two samples
};

// One 28-sample block. Picks the filter with the smallest worst residual and
// the finest shift that holds it, then quantises against what the decoder
// will reconstruct, so errors don't accumulate. The step is a power of two, so
// quantising is a shift (the EE divides slowly). Silent blocks, which the
// game writes plenty of (it pads every short sound to its whole buffer), skip
// the search: in town the encoder was 37% of the EE before both.
// `plain` keeps to filter 0, which predicts nothing: a block the hardware can jump
// to from anywhere (a kept loop's first block, reached from its last).
void encode_block(Encoder& e, const int16_t* x, int stride, uint8_t flags, uint8_t* out, bool plain = false) {
    int any = 0;
    for (int i = 0; i < 28; i++) any |= x[i * stride];
    if (!any && !e.s1 && !e.s2) {
        memset(out, 0, 16);
        out[0] = 12;  // filter 0, shift 12: every sample decodes to 0
        out[1] = flags;
        return;
    }
    // The predictor whose error energy is least, from three correlations of the
    // block (with its history): for x[n] ~ a x[n-1] + b x[n-2], the energy is
    // R0 (1 + a^2 + b^2) - 2a R1 - 2b R2 + 2ab R1 (a, b = the filter / 64).
    // One pass of three multiplies a sample, where trying all five filters
    // cost ten (6,400 cycles a block on the EE). Samples scaled by 1/16 keep
    // the sums in 32 bits.
    int r0 = 0, r1 = 0, r2 = 0;
    {
        int p1 = e.s1 >> 4, p2 = e.s2 >> 4;
        for (int i = 0; i < 28; i++) {
            int v = x[i * stride] >> 4;
            r0 += v * v;
            r1 += v * p1;
            r2 += v * p2;
            p2 = p1;
            p1 = v;
        }
    }
    int best = 0;
    float bestE = (float)r0;
    for (int f = 1; f < 5; f++) {
        float a = kFilter[f][0] / 64.0f, b = kFilter[f][1] / 64.0f;
        float en = (float)r0 * (1.0f + a * a + b * b) - 2.0f * a * (float)r1 - 2.0f * b * (float)r2 + 2.0f * a * b * (float)r1;
        if (en < bestE) { bestE = en; best = f; }
    }
    if (plain) best = 0;
    int worstBest = 0;
    {
        int s1 = e.s1, s2 = e.s2;
        for (int i = 0; i < 28; i++) {
            int v = x[i * stride];
            int r = v - ((s1 * kFilter[best][0] + s2 * kFilter[best][1] + 32) >> 6);
            if (r < 0) r = -r;
            if (r > worstBest) worstBest = r;
            s2 = s1;
            s1 = v;
        }
    }
    int shift = 12;
    while (shift > 0 && worstBest > 7 << (12 - shift)) shift--;
    const int k = 12 - shift, half = (1 << k) >> 1;
    const int c0 = kFilter[best][0], c1 = kFilter[best][1];
    out[0] = (uint8_t)((best << 4) | shift);
    out[1] = flags;
    int s1 = e.s1, s2 = e.s2;
    for (int i = 0; i < 28; i++) {
        int pred = (s1 * c0 + s2 * c1 + 32) >> 6;
        int q = (x[i * stride] - pred + half) >> k;  // round to nearest (arithmetic shift)
        if (q > 7) q = 7;
        if (q < -8) q = -8;
        int d = (q << k) + pred;
        if (d > 32767) d = 32767;
        if (d < -32768) d = -32768;
        s2 = s1;
        s1 = d;
        uint8_t& b = out[2 + i / 2];
        if (i & 1) b = (uint8_t)(b | ((q & 15) << 4));
        else b = (uint8_t)(q & 15);
    }
    e.s1 = s1;
    e.s2 = s2;
}

// ---- SPU2 memory: first fit over a sorted extent list, plus formatted rings ----
struct Extent { uint32_t at, size; };
Extent g_free[128];
int g_freeCount;
struct Ring { uint32_t at, blocks; };
Ring g_spare[32];  // formatted rings no voice is using
int g_spareCount;

uint32_t spu_alloc(uint32_t size) {
    for (int i = 0; i < g_freeCount; i++) {
        if (g_free[i].size < size) continue;
        uint32_t at = g_free[i].at;
        g_free[i].at += size;
        g_free[i].size -= size;
        if (!g_free[i].size) {
            memmove(&g_free[i], &g_free[i + 1], sizeof(Extent) * (size_t)(g_freeCount - i - 1));
            g_freeCount--;
        }
        return at;
    }
    return 0;
}
void spu_free(uint32_t at, uint32_t size) {
    int i = 0;
    while (i < g_freeCount && g_free[i].at < at) i++;
    if (g_freeCount == (int)(sizeof g_free / sizeof g_free[0])) return;  // leak rather than corrupt
    memmove(&g_free[i + 1], &g_free[i], sizeof(Extent) * (size_t)(g_freeCount - i));
    g_free[i] = {at, size};
    g_freeCount++;
    if (i + 1 < g_freeCount && g_free[i].at + g_free[i].size == g_free[i + 1].at) {
        g_free[i].size += g_free[i + 1].size;
        memmove(&g_free[i + 1], &g_free[i + 2], sizeof(Extent) * (size_t)(g_freeCount - i - 2));
        g_freeCount--;
    }
    if (i > 0 && g_free[i - 1].at + g_free[i - 1].size == g_free[i].at) {
        g_free[i - 1].size += g_free[i].size;
        memmove(&g_free[i], &g_free[i + 1], sizeof(Extent) * (size_t)(g_freeCount - i - 1));
        g_freeCount--;
    }
}

uint8_t block_flags(uint32_t block, uint32_t blocks) {
    if (block == 0) return 0x06;            // loop start, keep looping
    if (block == blocks - 1) return 0x03;   // loop end: jump back to the start
    return 0x02;
}

// Writes `bytes` (a multiple of 64, at most 16 KiB) staged in the RPC buffer.
void spu_write(uint32_t at, uint32_t bytes) {
    g_rpc[0] = at;
    g_rpc[1] = bytes;
    call(HSA_WRITE, HSA_HEADER + bytes, 16);
}

// A fresh ring: silent blocks carrying the loop flags.
uint32_t ring_format(uint32_t blocks) {
    uint32_t at = spu_alloc(blocks * 16);
    if (!at) return 0;
    for (uint32_t b = 0; b < blocks;) {
        uint32_t n = blocks - b < 1024 ? blocks - b : 1024;
        uint8_t* p = (uint8_t*)g_rpc + HSA_HEADER;
        memset(p, 0, n * 16);
        for (uint32_t i = 0; i < n; i++) p[i * 16 + 1] = block_flags(b + i, blocks);
        spu_write(at + b * 16, n * 16);
        b += n;
    }
    return at;
}
// SPU2 memory in rings voices are using, now and at most (spare rings count as free).
uint32_t g_ringsInUse, g_ringsPeak;
uint32_t ring_take_raw(uint32_t blocks);
uint32_t ring_take(uint32_t blocks) {
    uint32_t at = ring_take_raw(blocks);
    if (at) {
        g_ringsInUse += blocks * 16;
        if (g_ringsInUse > g_ringsPeak) g_ringsPeak = g_ringsInUse;
    }
    return at;
}
bool loop_drop_one();
uint32_t ring_take_raw(uint32_t blocks) {
    for (int i = 0; i < g_spareCount; i++) {
        if (g_spare[i].blocks != blocks) continue;
        uint32_t at = g_spare[i].at;
        g_spare[i] = g_spare[--g_spareCount];
        return at;
    }
    uint32_t at = ring_format(blocks);
    while (!at && g_spareCount) {  // make room from spares of other sizes
        Ring r = g_spare[--g_spareCount];
        spu_free(r.at, r.blocks * 16);
        at = ring_format(blocks);
    }
    while (!at && loop_drop_one()) at = ring_format(blocks);  // then from kept loops nothing plays
    return at;
}
void ring_give(uint32_t at, uint32_t blocks) {
    g_ringsInUse -= blocks * 16;
    if (g_spareCount < (int)(sizeof g_spare / sizeof g_spare[0])) g_spare[g_spareCount++] = {at, blocks};
    else spu_free(at, blocks * 16);
}

// ---- Voices ------------------------------------------------------------------------
struct Voice {
    bool used, playing;
    int channels;
    uint32_t blocks;          // ring length, a multiple of 4
    uint32_t ring[2];         // SPU2 address of each channel's ring
    int hw[2];                // hardware voice of each channel
    uint64_t appended;        // frames written to the ring (whole groups: always a multiple of 112)
    uint32_t skip;            // incoming frames still to drop (their time has passed)
    uint64_t skipTo;          // the frame the stream resumes at after them (a group boundary)
    uint64_t played;
    uint32_t lastBlock;       // where the hardware voice was at the last poll
    int16_t carry[kGroupFrames * 2];
    uint32_t carried;
    Encoder enc[2];
    int volL, volR;
    uint32_t rate;
    bool replayed;            // filled from the replay store since its last reset
    uint32_t keyOnMs;         // when it was last keyed on
    bool flaggedPast;         // logged as playing past what was written
    int loop;                 // 1 + the kept loop it plays instead of its ring, or 0
    uint32_t ownRing[2], ownBlocks;  // its ring, while it plays a loop or a kept sound
    int shot;                 // 1 + the replay store entry it plays in place of its ring, or 0
    uint32_t shotMs;          // when its play position was last moved on (by the clock)
    // Since the last audio report: blocks converted (silent ones apart), frames that
    // reached the ring and were never played, stream restarts.
    uint32_t statLoud, statSilent, statUnplayed, statResets;
};
Voice g_voices[kVoices];
bool g_hwUsed[kHwVoices];
uint32_t g_nax[kHwVoices];
uint32_t g_lastPoll;
bool g_polled;
int g_state = -1;

Voice* voice(int v) { return v >= 0 && v < kVoices && g_voices[v].used ? &g_voices[v] : nullptr; }

int hw_alloc_pair(int n, int out[2]) {
    for (int core = 0; core < 2; core++) {
        int got = 0;
        for (int v = core * 24; v < core * 24 + 24 && got < n; v++)
            if (!g_hwUsed[v]) out[got++] = v;
        if (got == n) {
            for (int i = 0; i < n; i++) g_hwUsed[out[i]] = true;
            return 1;
        }
    }
    return 0;
}

void push_params(Voice& v) {
    uint32_t pitch = (uint32_t)(((uint64_t)v.rate << 12) / 48000);
    if (pitch > 0x3fff) pitch = 0x3fff;
    g_rpc[0] = (uint32_t)v.channels;
    for (int c = 0; c < v.channels; c++) {
        int l = v.volL >> 1, r = v.volR >> 1;  // 0..32768 -> 0..0x4000
        if (v.channels == 2) { if (c == 0) r = 0; else l = 0; }  // a stereo pair: one side each
        if (l > 0x3fff) l = 0x3fff;
        if (r > 0x3fff) r = 0x3fff;
        g_rpc[1 + c * 3] = (uint32_t)v.hw[c];
        g_rpc[2 + c * 3] = (uint32_t)l | (uint32_t)r << 16;
        g_rpc[3 + c * 3] = pitch;
    }
    call(HSA_PARAMS, 64, 0);
}

void key(Voice& v, bool on) {
    g_rpc[0] = on;
    g_rpc[1] = (uint32_t)v.channels;
    uint32_t block = (uint32_t)((v.played / 28) % v.blocks);
    for (int c = 0; c < v.channels; c++) {
        g_rpc[2 + c * 3] = (uint32_t)v.hw[c];
        g_rpc[3 + c * 3] = v.ring[c] + block * 16;
        g_rpc[4 + c * 3] = v.ring[c];
    }
    call(HSA_KEY, 64, 0);
    v.lastBlock = block;
}

uint64_t g_encodedBlocks, g_encodedResets, g_unplayed;  // for the 30 s report

// Brings every playing voice's played count up to date.

// ---- Kept loops: looping sounds whole in SPU2 memory -------------------------------
// A looping sound the game streams (an area's ambience, a fire) is converted on
// every pass, for as long as it plays: in a fight three of them were 70% of all
// conversion (PORTING_LOG, 2026-12-03). A kept loop is the whole sound, converted
// once into SPU2 memory with the loop flags on its first and last blocks; a voice
// attached to it is pointed there instead of at its ring and the hardware does
// the looping. Its length is cut to whole groups (at most 5 ms off the end), and
// its first block is encoded plain so the jump back from the end decodes cleanly.
// Loops no voice plays are let go, oldest first, when SPU2 memory runs short.
struct Loop {
    uint32_t key, at[2], blocks;
    uint32_t written;         // blocks converted so far
    uint32_t lastUse;
    uint16_t gen;
    uint8_t channels, used;
    Encoder enc[2];
    int16_t carry[kGroupFrames * 2];
    uint32_t carried;
};
constexpr int kLoops = 8;
Loop g_loops[kLoops];
uint16_t g_loopGen;
uint32_t g_loopBytes, g_loopsMade, g_loopsDropped, g_loopAttaches;
Loop* loop_of(int handle) {
    uint32_t h = (uint32_t)handle - 1, i = h & 0xff;
    if (handle <= 0 || i >= (uint32_t)kLoops) return nullptr;
    Loop& l = g_loops[i];
    return l.used && l.gen == (uint16_t)(h >> 8) ? &l : nullptr;
}
int loop_handle(const Loop& l) { return (int)((uint32_t)l.gen << 8 | (uint32_t)(&l - g_loops)) + 1; }
int loop_users(const Loop& l);
// Lets the least recently used loop no voice plays go. False if there is none.
bool loop_drop_one() {
    Loop* pick = nullptr;
    for (Loop& l : g_loops)
        if (l.used && !loop_users(l) && (!pick || (int32_t)(l.lastUse - pick->lastUse) < 0)) pick = &l;
    if (!pick) return false;
    for (int c = 0; c < pick->channels; c++) spu_free(pick->at[c], pick->blocks * 16);
    g_loopBytes -= pick->blocks * 16 * pick->channels;
    g_loopsDropped++;
    pick->used = 0;
    return true;
}

void loop_detach(Voice& v);

// ---- Replay store: converted sounds kept in SPU2 memory ----------------------------
// A sound the game loads whole into a buffer (non-looping, shorter than the
// buffer) is all in its voice's ring, converted, before it plays. Its blocks are
// copied into the store; a later play of it copies them back into a ring
// instead of the game reading and converting the file again, so the game's
// main-RAM copy of the file can go (overrides/sound_spu_cache.cpp). The store
// is filled in order and wraps, overwriting the oldest entries.
struct StoreEntry {
    uint32_t at, blocks;  // SPU2 address; blocks per channel
    uint32_t ringBlocks;  // the ring size it was taken from
    uint16_t gen;
    uint8_t channels, live;
};
constexpr int kStoreEntries = 256;
StoreEntry g_store[kStoreEntries];
uint32_t g_storeNext = kStoreAt;  // where the next entry goes
uint32_t g_storeLive, g_storeTakes, g_storePuts, g_storeMisses;
uint16_t g_storeGen;
unsigned store_count() {
    unsigned n = 0;
    for (const StoreEntry& e : g_store) n += e.live;
    return n;
}
void store_drop_overlapping(uint32_t at, uint32_t bytes) {
    for (StoreEntry& e : g_store) {
        if (!e.live) continue;
        uint32_t len = e.blocks * 16 * e.channels;
        if (e.at < at + bytes && at < e.at + len) {
            e.live = 0;
            g_storeLive -= len;
        }
    }
}
// SPU2 -> SPU2 and silence, done on the IOP (HSA_FILL): ops are gathered three to a
// call. A copy's loop flags are rewritten for the blocks' new ring positions when
// ringBlocks is set (from ring block `first`), cleared when it isn't. Through the
// RPC buffer (a read and a write of the data for each 16 KiB) a replayed sound cost
// the main thread 12.5 ms on the console and 6.7 in PCSX2 (2026-12-05).
uint32_t g_fillOps[12], g_fillCount, g_fillRing, g_fillQuiet;
void fill_flush() {
    if (!g_fillCount) return;
    g_rpc[0] = g_fillCount;
    g_rpc[1] = g_fillRing;
    memcpy(&g_rpc[2], g_fillOps, sizeof g_fillOps);
    g_rpc[14] = g_fillQuiet;
    g_fillQuiet = 0;
    uint64_t t0 = hs_perf_counter();
    call(HSA_FILL, 64, 16);
    // What the IOP says its SPU2 transfers took, against the whole call (every 200th logs).
    static uint64_t s_call;
    static uint32_t s_read, s_write, s_transfers, s_calls;
    s_call += hs_perf_counter() - t0;
    s_read += g_rpc[0]; s_write += g_rpc[1]; s_transfers += g_rpc[2];
    if (++s_calls == 200) {
        hs_log("sound fills on the IOP, 200 calls: %u us a call; %u SPU2 transfers, reads %u us in all, writes %u us",
               (unsigned)(s_call * 5000 / hs_perf_frequency()), (unsigned)s_transfers, (unsigned)s_read, (unsigned)s_write);
        s_call = 0; s_read = s_write = s_transfers = s_calls = 0;
    }
    g_fillCount = 0;
}
void fill_op(uint32_t from, uint32_t to, uint32_t bytes, uint32_t first, uint32_t ringBlocks) {
    if (g_fillCount && g_fillRing != ringBlocks) fill_flush();
    g_fillRing = ringBlocks;
    uint32_t* op = &g_fillOps[g_fillCount++ * 4];
    op[0] = from; op[1] = to; op[2] = bytes; op[3] = first;
    if (g_fillCount == 3) fill_flush();
}
void spu_copy(uint32_t from, uint32_t to, uint32_t bytes, uint32_t first, uint32_t ringBlocks) {
    fill_op(from, to, bytes, first, ringBlocks);
}
}  // namespace

// Keeps the first `frames` of a voice that was reset and filled but hasn't
// played: returns a handle (> 0) for hs_audio_store_put, or 0.
int hs_audio_store_take(int id, uint32_t frames) {
    audio_lock();
    Voice* v = voice(id);
    int handle = 0;
    uint32_t blocks = (frames + kGroupFrames - 1) / kGroupFrames * 4;
    if (v && !v->playing && v->played == 0 && blocks && v->appended >= (uint64_t)blocks * 28 && blocks <= v->blocks) {
        uint32_t bytes = blocks * 16 * (uint32_t)v->channels;
        if (bytes <= kStoreBytes / 4) {
            if (g_storeNext + bytes > kSpuEnd) g_storeNext = kStoreAt;  // wrap to the oldest
            // Not over an entry a voice is pointed at (hs_audio_store_put): past it.
            for (int tries = 0; tries < kVoices + 2; tries++) {
                const StoreEntry* held = nullptr;
                for (const Voice& o : g_voices) {
                    if (!o.used || !o.shot) continue;
                    const StoreEntry& h = g_store[o.shot - 1];
                    uint32_t len = h.blocks * 16 * h.channels;
                    if (h.live && h.at < g_storeNext + bytes && g_storeNext < h.at + len) held = &h;
                }
                if (!held) break;
                g_storeNext = held->at + held->blocks * 16 * held->channels;
                if (g_storeNext + bytes > kSpuEnd) g_storeNext = kStoreAt;
            }
            int slot = -1;
            for (int i = 0; i < kStoreEntries && slot < 0; i++)
                if (!g_store[i].live) slot = i;
            if (slot < 0) {  // the table is full: the entry that comes next in SPU2 order goes
                slot = 0;
                for (int i = 1; i < kStoreEntries; i++)
                    if ((g_store[i].at - g_storeNext) < (g_store[slot].at - g_storeNext)) slot = i;
                g_store[slot].live = 0;
                g_storeLive -= g_store[slot].blocks * 16 * g_store[slot].channels;
            }
            store_drop_overlapping(g_storeNext, bytes);
            StoreEntry& e = g_store[slot];
            e = StoreEntry{g_storeNext, blocks, v->blocks, ++g_storeGen ? g_storeGen : ++g_storeGen, (uint8_t)v->channels, 1};
            for (int c = 0; c < v->channels; c++) spu_copy(v->ring[c], e.at + (uint32_t)c * blocks * 16, blocks * 16, 0, HSA_FILL_ONE_SHOT);
            fill_flush();
            g_storeNext += bytes;
            g_storeLive += bytes;
            g_storeTakes++;
            handle = (int)((uint32_t)e.gen << 8 | (uint32_t)slot) + 1;
        }
    }
    audio_unlock();
    return handle;
}

// Plays a kept sound from a freshly reset voice: the voice is pointed at the sound
// where the store keeps it, as a voice on a kept loop is, and its own ring is left
// alone until its next reset. The sound's last block ends the voice (flag 1: the
// hardware mutes it), so nothing is written after it. Copying it into the ring with
// 0.74 s of silence behind it moved 17 KiB through the SPU2 for a 4 KiB sound: 12.5 ms
// of the main thread a replay on the console, 364 times in 22 s of one fight
// (2026-12-05). 0 if the entry was overwritten or doesn't fit this voice: the caller
// loads the sound as before.
int hs_audio_store_put(int id, int handle, uint32_t frames) {
    (void)frames;
    audio_lock();
    Voice* v = voice(id);
    uint32_t h = (uint32_t)handle - 1, slot = h & 0xff;
    StoreEntry* e = handle > 0 && slot < (uint32_t)kStoreEntries ? &g_store[slot] : nullptr;
    bool ok = v && e && e->live && e->gen == (uint16_t)(h >> 8) && e->channels == v->channels &&
              e->ringBlocks == v->blocks && !v->playing && !v->loop && !v->shot && v->appended == 0 && v->carried == 0 &&
              v->played == 0;
    if (ok) {
        v->ownRing[0] = v->ring[0];
        v->ownRing[1] = v->ring[1];
        v->ownBlocks = v->blocks;
        for (int c = 0; c < v->channels; c++) v->ring[c] = e->at + (uint32_t)c * e->blocks * 16;
        v->blocks = e->blocks;
        v->shot = (int)slot + 1;
        v->appended = (uint64_t)e->blocks * 28;
        v->enc[0] = v->enc[1] = Encoder{};
        v->replayed = true;
        g_storePuts++;
    } else {
        g_storeMisses++;
    }
    audio_unlock();
    return ok;
}
namespace {
}  // namespace
extern "C" void hs_sound_cache_sample(bool report) __attribute__((weak));
extern "C" void hs_sound_replay_report(void) __attribute__((weak));
namespace {
// What appending costs and to whom: time in the encoder and in the SPU2 writes, and
// the longest single append, by the main thread and by the others (Storm's I/O
// thread streams sound from there). Logged with the audio report.
struct AppendCost { uint64_t encode, write, total; uint32_t calls, frames, longestMs; };
AppendCost g_appendCost[2];
uint64_t g_mainAppendTicks;  // never reset: for the report of long frames
uint64_t g_encodeTicks, g_writeTicks;
void poll(bool force) {
    uint32_t now = hs_ticks_ms();
    if (!force && g_polled && now - g_lastPoll < kPollTicksMs) return;
    call(HSA_STATUS, 64, 48 * 8);
    memcpy(g_nax, g_rpc, sizeof g_nax);
    // Every 30 s: how many voices play, and how many of them the SPU2 is
    // sounding (envelope above zero). The only check short of listening.
    static uint32_t s_lastReport, s_lastSample;
    if (hs_sound_cache_sample && now - s_lastSample > 1000) {
        s_lastSample = now;
        hs_sound_cache_sample(false);
    }
    if (now - s_lastReport > 30000) {
        if (hs_sound_cache_sample) hs_sound_cache_sample(true);
        if (hs_sound_replay_report) hs_sound_replay_report();
        s_lastReport = now;
        for (int t = 0; t < 2; t++) {
            AppendCost& c = g_appendCost[t];
            uint64_t f = hs_perf_frequency() / 1000;
            if (c.calls)
                hs_log("audio append, %s: %u calls, %u frames, %u ms in all (encoding %u, SPU2 writes %u), longest %u ms",
                       t ? "other threads" : "main thread", (unsigned)c.calls, (unsigned)c.frames, (unsigned)(c.total / f),
                       (unsigned)(c.encode / f), (unsigned)(c.write / f), (unsigned)c.longestMs);
            c = AppendCost();
        }
        int playing = 0, sounding = 0;
        for (Voice& v : g_voices) {
            if (!v.used || !v.playing) continue;
            playing++;
            if (g_rpc[48 + v.hw[0]]) sounding++;
        }
        hs_log("audio: %d voices playing, %d with an envelope above zero; encoded %u frames/s, %u resets/s (%u frames/s unplayed)",
               playing, sounding, (unsigned)(g_encodedBlocks * 28 / 30), (unsigned)(g_encodedResets / 30),
               (unsigned)(g_unplayed / 30));
        hs_log("audio: SPU2 rings in use %u KiB (peak %u) of %u KiB; replay store %u sounds, %u KiB, %u kept, %u replayed, %u missed",
               (unsigned)(g_ringsInUse >> 10), (unsigned)(g_ringsPeak >> 10), (unsigned)((kStoreAt - kSpuBase) >> 10),
               store_count(), (unsigned)(g_storeLive >> 10), (unsigned)g_storeTakes, (unsigned)g_storePuts,
               (unsigned)g_storeMisses);
        for (Voice& v : g_voices) {
            if (v.used && (v.statLoud || v.statSilent || v.statResets))
                hs_log("audio voice %d: %d ch at %u Hz, ring %u frames, %s; converted %u frames (%u more silent), %u unplayed, %u restarts",
                       (int)(&v - g_voices), v.channels, (unsigned)v.rate, (unsigned)(v.blocks * 28),
                       v.playing ? "playing" : "stopped", (unsigned)(v.statLoud * 28), (unsigned)(v.statSilent * 28),
                       (unsigned)v.statUnplayed, (unsigned)v.statResets);
            v.statLoud = v.statSilent = v.statUnplayed = v.statResets = 0;
        }
        {
            int kept = 0, whole = 0, playing = 0;
            for (Loop& l : g_loops) {
                if (!l.used) continue;
                kept++;
                whole += l.written == l.blocks;
                playing += loop_users(l) != 0;
            }
            if (kept || g_loopsMade)
                hs_log("audio loops: %d kept in %u KiB of SPU2 memory (%d whole, %d playing); %u made, %u let go, %u plays from them",
                       kept, (unsigned)(g_loopBytes >> 10), whole, playing, (unsigned)g_loopsMade, (unsigned)g_loopsDropped,
                       (unsigned)g_loopAttaches);
        }
        g_encodedBlocks = g_encodedResets = g_unplayed = 0;
    }
    g_lastPoll = now;
    g_polled = true;
    for (Voice& v : g_voices) {
        if (!v.used || !v.playing) continue;
        if (v.shot) {
            // A kept sound: its last block ends the voice (muted, by the hardware), so
            // the position is the clock's. The game only asks to learn it has ended.
            uint32_t ms = now - v.shotMs;
            v.played += (uint64_t)ms * v.rate / 1000;
            v.shotMs = now;
            continue;
        }
        uint32_t nax = g_nax[v.hw[0]];
        if (nax < v.ring[0] || nax >= v.ring[0] + v.blocks * 16) continue;  // not on its ring yet
        uint32_t block = (nax - v.ring[0]) / 16;
        uint32_t delta = (block + v.blocks - v.lastBlock) % v.blocks;
        v.played += (uint64_t)delta * 28;
        v.lastBlock = block;
        // A voice sounding ring blocks nothing was written to since its stream
        // restarted plays whatever an earlier sound left there (a stream fed
        // too slowly loops and stutters): logged once a stream, 40 in all.
        // A voice on a kept loop that has played more than the loop holds, and is
        // still inside it, was turned round by the hardware: logged once a stream.
        static int s_roundLogs;
        if (v.loop && !v.flaggedPast && v.played > (uint64_t)v.blocks * 28 && s_roundLogs < 20) {
            s_roundLogs++;
            v.flaggedPast = true;
            hs_log("audio: voice %d went round its kept loop (%u frames) on the hardware", (int)(&v - g_voices),
                   (unsigned)(v.blocks * 28));
        }
        static int s_pastLogs;
        if (!v.loop && !v.flaggedPast && v.played > v.appended + v.carried + kGroupFrames && s_pastLogs < 40) {
            s_pastLogs++;
            v.flaggedPast = true;
            hs_log("audio: voice %d (%s, %d ch, ring %u frames) plays past what was written: played %u, written %u, keyed on %u ms ago",
                   (int)(&v - g_voices), v.replayed ? "replayed" : "converted", v.channels, (unsigned)(v.blocks * 28),
                   (unsigned)v.played, (unsigned)(v.appended + v.carried), (unsigned)(now - v.keyOnMs));
        }
    }
}

// Encodes and writes whole groups of frames starting at v.appended (a group boundary).
void write_groups(Voice& v, const int16_t* frames, uint32_t groups) {
    uint32_t ringFrames = v.blocks * 28;
    while (groups) {
        uint32_t block = (uint32_t)((v.appended / 28) % v.blocks);
        uint32_t n = groups * 4;                         // blocks to write
        if (n > v.blocks - block) n = v.blocks - block;  // up to the ring's end
        if (n > 1024) n = 1024;                          // one RPC
        for (int c = 0; c < v.channels; c++) {
            uint8_t* out = (uint8_t*)g_rpc + HSA_HEADER;
            uint64_t t0 = hs_perf_counter();
            for (uint32_t i = 0; i < n; i++) {
                encode_block(v.enc[c], frames + (size_t)i * 28 * v.channels + c, v.channels,
                             block_flags(block + i, v.blocks), out + i * 16);
                if (out[i * 16] == 12) v.statSilent++;
                else v.statLoud++;
            }
            uint64_t t1 = hs_perf_counter();
            spu_write(v.ring[c] + block * 16, n * 16);
            g_encodeTicks += t1 - t0;
            g_writeTicks += hs_perf_counter() - t1;
            g_encodedBlocks += n;
        }
        frames += (size_t)n * 28 * v.channels;
        v.appended += n * 28;
        groups -= n / 4;
        (void)ringFrames;
    }
}
// The decoder's side of encode_block, for the start-up check.
void decode_block(Encoder& d, const uint8_t* in, int16_t* out) {
    int filter = in[0] >> 4, shift = in[0] & 15;
    if (filter > 4) filter = 0;
    for (int i = 0; i < 28; i++) {
        int nib = (in[2 + i / 2] >> ((i & 1) * 4)) & 15;
        int q = nib >= 8 ? nib - 16 : nib;
        int s = (q << 12 >> shift) + ((d.s1 * kFilter[filter][0] + d.s2 * kFilter[filter][1] + 32) >> 6);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        d.s2 = d.s1;
        d.s1 = s;
        out[i] = (int16_t)s;
    }
}

int16_t test_tone(uint32_t i) {  // 441 Hz at 22050 Hz: 50 frames a period, by table
    static const int16_t quarter[13] = {0, 2054, 4084, 6066, 7975, 9790, 11488, 13049, 14454, 15686, 16729, 17571, 18201};
    uint32_t k = i % 50;
    if (k < 13) return quarter[k];
    if (k < 25) return quarter[25 - k];
    if (k < 38) return (int16_t)-quarter[k - 25];
    return (int16_t)-quarter[50 - k];
}
}  // namespace

// Start-up check: a tone written to SPU2 memory reads back as the tone, and a
// voice playing it (silently) advances at its pitch.
static void self_check() {
    int id = hs_audio_voice_create(1, 22050);
    if (id < 0) { hs_log("audio check: no voice"); return; }
    hs_audio_voice_params(id, 0, 0, 22050);
    static int16_t tone[4480];
    for (uint32_t i = 0; i < 4480; i++) tone[i] = test_tone(i);
    hs_audio_voice_append(id, tone, 4480);
    audio_lock();
    Voice& v = g_voices[id];
    g_rpc[0] = v.ring[0];
    g_rpc[1] = 64 * 20;  // 80 blocks, 2240 frames
    call(HSA_READ, 64, HSA_HEADER + 64 * 20);
    Encoder d = {};
    int16_t dec[28];
    int64_t sig = 0, err = 0;
    int badFlags = 0;
    const uint8_t* in = (const uint8_t*)g_rpc + HSA_HEADER;
    for (uint32_t b = 0; b < 80; b++) {
        decode_block(d, in + b * 16, dec);
        if (in[b * 16 + 1] != block_flags(b, v.blocks)) badFlags++;
        for (int i = 0; i < 28; i++) {
            int32_t want = test_tone(b * 28 + (uint32_t)i), e = dec[i] - want;
            sig += (int64_t)want * want;
            err += (int64_t)e * e;
        }
    }
    audio_unlock();
    int snrTenths = 0;
    for (int64_t r = err ? sig / err : 1000000000; r >= 10 && snrTenths < 990; r /= 10) snrTenths += 100;  // ~dB, in steps of 10
    hs_audio_voice_play(id, 1);
    uint32_t t0 = hs_ticks_ms();
    hs_sleep_ms(100);
    uint64_t played = hs_audio_voice_played(id);
    uint32_t ms = hs_ticks_ms() - t0;
    hs_audio_voice_destroy(id);
    {
        static uint8_t out[16 * 256];
        Encoder e = {};
        uint32_t c0, c1;
        __asm__ volatile("mfc0 %0, $9" : "=r"(c0));
        for (int r = 0; r < 4; r++)
            for (uint32_t b = 0; b < 160; b++) encode_block(e, tone + b * 28, 1, 2, out + (b % 256) * 16);
        __asm__ volatile("mfc0 %0, $9" : "=r"(c1));
        hs_log("audio check: encoder %u cycles a block", (unsigned)((c1 - c0) / 640));
    }
    hs_log("audio check: read back %s (signal/error %lld/%lld, about %d dB), flags %s; played %u frames in %u ms (%u expected)",
           err * 100 < sig ? "ok" : "BAD", (long long)(sig / 2240), (long long)(err / 2240), snrTenths / 10,
           badFlags ? "BAD" : "ok", (unsigned)played, (unsigned)ms, (unsigned)(ms * 2205 / 100));
}

// LIBSD and our IOP module (audio and the disc cache), loaded once: early on a
// disc boot (main.cpp), or by the first audio use.
int hs_ps2_load_iop_module(void) {
    static int state = -1;
    if (state >= 0) return state;
    state = 0;
    SifInitRpc(0);
    sbv_patch_enable_lmb();
    int sd = SifLoadModule("rom0:LIBSD", 0, nullptr);
    int ret = 0;
    int id = SifExecModuleBuffer(hsaudio_irx, size_hsaudio_irx, 0, nullptr, &ret);
    if (sd < 0 || id < 0) {
        hs_log("iop: loading LIBSD/hsaudio failed (%d, %d)", sd, id);
        return 0;
    }
    state = 1;
    return 1;
}

int hs_audio_open(void) {
    if (g_state >= 0) return g_state;
    g_state = 0;
    g_lock = hs_mutex_create();
    if (hs_ps2_main_priority >= 0) g_ceiling = hs_ps2_main_priority > 0 ? hs_ps2_main_priority - 1 : 0;
    if (!hs_ps2_load_iop_module()) return 0;
    for (int tries = 0; tries < 200; tries++) {
        if (SifBindRpc(&g_client, HSA_SID, 0) >= 0 && g_client.server) break;
        hs_sleep_ms(5);
    }
    if (!g_client.server) {
        hs_log("audio: hsaudio RPC didn't bind");
        return 0;
    }
    call(HSA_INIT, 64, 16);
    hs_log("audio: IOP memory free %u KiB (largest block %u KiB)", (unsigned)(g_rpc[1] >> 10), (unsigned)(g_rpc[2] >> 10));
    g_free[0] = {kSpuBase, kStoreAt - kSpuBase};
    g_freeCount = 1;
    hs_log("audio: SPU2 via hsaudio.irx, %u KiB of sound memory (%u KiB of it keeps sounds for replay); lock holders at priority %d",
           (unsigned)((kSpuEnd - kSpuBase) >> 10), (unsigned)(kStoreBytes >> 10), g_ceiling);
    g_state = 1;
    self_check();
    return 1;
}

namespace {
int loop_users(const Loop& l) {
    int n = 0;
    for (const Voice& v : g_voices) n += v.used && v.loop == (int)(&l - g_loops) + 1;
    return n;
}
// A voice goes back to its own ring (stopped by the caller).
void loop_detach(Voice& v) {
    if (v.shot) {  // a kept sound played where it is kept (hs_audio_store_put)
        v.ring[0] = v.ownRing[0];
        v.ring[1] = v.ownRing[1];
        v.blocks = v.ownBlocks;
        v.shot = 0;
    }
    if (!v.loop) return;
    g_loops[v.loop - 1].lastUse = hs_ticks_ms();
    v.ring[0] = v.ownRing[0];
    v.ring[1] = v.ownRing[1];
    v.blocks = v.ownBlocks;
    v.loop = 0;
}
// 0: whole. 1: more to convert. 2: and a voice plays within 0.75 s of where it ends.
int loop_wants(Loop& l) {
    if (l.written == l.blocks) return 0;
    uint64_t most = 0;
    bool any = false;
    for (Voice& v : g_voices) {
        if (!v.used || v.loop != (int)(&l - g_loops) + 1 || !v.playing) continue;
        any = true;
        if (v.played > most) most = v.played;
    }
    return any && most + 16384 > (uint64_t)l.written * 28 ? 2 : 1;
}
}  // namespace

int hs_audio_loop_find(uint32_t key) {
    audio_lock();
    int h = 0;
    for (Loop& l : g_loops)
        if (l.used && l.key == key) h = loop_handle(l);
    audio_unlock();
    return h;
}

int hs_audio_loop_create(uint32_t key, int channels, uint32_t frames) {
    if (g_state != 1 || channels < 1 || channels > 2) return 0;
    uint32_t blocks = frames / kGroupFrames * 4;
    if (blocks < 8) return 0;
    audio_lock();
    int h = 0;
    Loop* l = nullptr;
    for (Loop& x : g_loops)
        if (!x.used && !l) l = &x;
    if (!l && loop_drop_one())
        for (Loop& x : g_loops)
            if (!x.used && !l) l = &x;
    if (l) {
        *l = Loop{};
        bool ok = true;
        for (int c = 0; c < channels && ok; c++) {
            l->at[c] = ring_format(blocks);  // silent, with the loop flags, until it is converted
            while (!l->at[c] && loop_drop_one()) l->at[c] = ring_format(blocks);
            ok = l->at[c] != 0;
        }
        if (ok) {
            l->key = key;
            l->blocks = blocks;
            l->channels = (uint8_t)channels;
            l->gen = ++g_loopGen ? g_loopGen : ++g_loopGen;
            l->lastUse = hs_ticks_ms();
            l->used = 1;
            g_loopBytes += blocks * 16 * (uint32_t)channels;
            g_loopsMade++;
            h = loop_handle(*l);
        } else {
            for (int c = 0; c < channels; c++)
                if (l->at[c]) spu_free(l->at[c], blocks * 16);
        }
    }
    audio_unlock();
    return h;
}

int hs_audio_loop_wants(int handle) {
    audio_lock();
    Loop* l = loop_of(handle);
    int r = l ? loop_wants(*l) : 0;
    audio_unlock();
    return r;
}

int hs_audio_loop_write(int handle, const int16_t* frames, uint32_t count) {
    audio_lock();
    Loop* l = loop_of(handle);
    if (!l) { audio_unlock(); return 0; }
    poll(false);
    const int ch = l->channels;
    while (count && l->written < l->blocks) {
        const int16_t* from = frames;
        uint32_t groups = 0;
        if (l->carried || count < kGroupFrames) {
            uint32_t n = kGroupFrames - l->carried;
            if (n > count) n = count;
            memcpy(&l->carry[l->carried * ch], frames, sizeof(int16_t) * n * ch);
            l->carried += n;
            frames += n * ch;
            count -= n;
            if (l->carried < kGroupFrames) break;
            l->carried = 0;
            from = l->carry;
            groups = 1;
        } else {
            groups = count / kGroupFrames;
            if (groups > 256) groups = 256;  // one RPC
            if (groups > (l->blocks - l->written) / 4) groups = (l->blocks - l->written) / 4;
            frames += (size_t)groups * kGroupFrames * ch;
            count -= groups * kGroupFrames;
        }
        uint32_t n = groups * 4;
        for (int c = 0; c < ch; c++) {
            uint8_t* out = (uint8_t*)g_rpc + HSA_HEADER;
            uint64_t t0 = hs_perf_counter();
            for (uint32_t i = 0; i < n; i++)
                encode_block(l->enc[c], from + (size_t)i * 28 * ch + c, ch, block_flags(l->written + i, l->blocks),
                             out + i * 16, l->written + i == 0);
            uint64_t t1 = hs_perf_counter();
            spu_write(l->at[c] + l->written * 16, n * 16);
            g_encodeTicks += t1 - t0;
            g_writeTicks += hs_perf_counter() - t1;
            g_encodedBlocks += n;
        }
        l->written += n;
        // Whole: its two ends read back (the first 20 loops), where the hardware turns.
        static int s_checks;
        if (l->written == l->blocks && s_checks < 20) {
            s_checks++;
            uint8_t ends[2][2];
            for (int e = 0; e < 2; e++) {
                g_rpc[0] = l->at[0] + (e ? (l->blocks - 4) * 16 : 0);
                g_rpc[1] = 64;
                call(HSA_READ, 64, HSA_HEADER + 64);
                const uint8_t* b = (const uint8_t*)g_rpc + HSA_HEADER + (e ? 48 : 0);
                ends[e][0] = b[0];
                ends[e][1] = b[1];
            }
            hs_log("audio loop whole: %u frames a channel; first block filter %u, flags %02x (want 0, 06); last block flags %02x (want 03)",
                   (unsigned)(l->blocks * 28), (unsigned)(ends[0][0] >> 4), (unsigned)ends[0][1], (unsigned)ends[1][1]);
        }
    }
    int r = loop_wants(*l);
    audio_unlock();
    return r;
}

// Points a voice at a kept loop. A loop still being converted plays from its start;
// a whole one from startFrame.
int hs_audio_voice_attach(int id, int handle, uint32_t startFrame) {
    audio_lock();
    Voice* v = voice(id);
    Loop* l = loop_of(handle);
    int ok = 0;
    if (v && l && l->channels == v->channels) {
        bool was = v->playing;
        if (was) key(*v, false);
        loop_detach(*v);
        v->ownRing[0] = v->ring[0];
        v->ownRing[1] = v->ring[1];
        v->ownBlocks = v->blocks;
        v->ring[0] = l->at[0];
        v->ring[1] = l->at[1];
        v->blocks = l->blocks;
        v->loop = (int)(l - g_loops) + 1;
        v->appended = v->carried = v->skip = 0;
        v->played = l->written == l->blocks ? (uint64_t)startFrame % ((uint64_t)l->blocks * 28) / 28 * 28 : 0;
        l->lastUse = hs_ticks_ms();
        g_loopAttaches++;
        if (was) key(*v, true);
        ok = 1;
    }
    audio_unlock();
    return ok;
}

int hs_audio_voice_create(int channels, uint32_t capacity) {
    if (g_state != 1 || channels < 1 || channels > 2 || !capacity) return -1;
    audio_lock();
    int id = -1;
    for (int i = 0; i < kVoices; i++)
        if (!g_voices[i].used) { id = i; break; }
    int hw[2] = {-1, -1};
    if (id >= 0 && hw_alloc_pair(channels, hw)) {
        Voice& v = g_voices[id];
        v = Voice{};
        v.channels = channels;
        v.blocks = ((capacity + 27) / 28 + 3) & ~3u;
        v.hw[0] = hw[0];
        v.hw[1] = hw[1];
        bool ok = true;
        for (int c = 0; c < channels; c++) {
            v.ring[c] = ring_take(v.blocks);
            if (!v.ring[c]) ok = false;
        }
        if (ok) {
            v.used = true;
            v.volL = v.volR = 32768;
            v.rate = 22050;
            push_params(v);
        } else {
            for (int c = 0; c < channels; c++) {
                if (v.ring[c]) ring_give(v.ring[c], v.blocks);
                g_hwUsed[hw[c]] = false;
            }
            hs_log("audio: out of SPU2 memory for a %u-frame voice", (unsigned)capacity);
            id = -1;
        }
    } else if (id >= 0) {
        hs_log("audio: out of hardware voices");
        id = -1;
    }
    audio_unlock();
    return id;
}

void hs_audio_voice_destroy(int id) {
    audio_lock();
    if (Voice* v = voice(id)) {
        if (v->playing) key(*v, false);
        loop_detach(*v);
        for (int c = 0; c < v->channels; c++) {
            ring_give(v->ring[c], v->blocks);
            g_hwUsed[v->hw[c]] = false;
        }
        *v = Voice{};
    }
    audio_unlock();
}

void hs_audio_voice_reset(int id) {
    audio_lock();
    if (Voice* v = voice(id)) {
        if (v->playing) key(*v, false);
        v->playing = false;
        if (v->loop || v->shot) v->appended = v->played;  // nothing of a kept loop or sound counts as unplayed
        loop_detach(*v);
        g_encodedResets++;
        if (v->appended > v->played) {
            g_unplayed += (v->appended - v->played) * v->channels;
            v->statUnplayed += (uint32_t)(v->appended - v->played) * v->channels;
        }
        v->statResets++;
        v->appended = v->played = 0;
        v->replayed = false;
        v->flaggedPast = false;
        v->carried = 0;
        v->skip = 0;
        v->lastBlock = 0;
        v->enc[0] = v->enc[1] = Encoder{};
    }
    audio_unlock();
}

extern "C" uint32_t hs_audio_main_append_us(void) { return (uint32_t)(g_mainAppendTicks * 1000000 / hs_perf_frequency()); }
extern "C" volatile int hs_sprite_main_thread;
void hs_audio_voice_append(int id, const int16_t* frames, uint32_t count) {
    struct Timed {
        uint64_t t0 = hs_perf_counter(), e0 = g_encodeTicks, w0 = g_writeTicks;
        uint32_t frames;
        ~Timed() {
            AppendCost& c = g_appendCost[hs_sprite_main_thread == (int)hs_thread_id() ? 0 : 1];
            uint64_t dt = hs_perf_counter() - t0;
            c.total += dt;
            if (&c == &g_appendCost[0]) g_mainAppendTicks += dt;
            c.encode += g_encodeTicks - e0;
            c.write += g_writeTicks - w0;
            c.calls++;
            c.frames += frames;
            uint32_t ms = (uint32_t)(dt * 1000 / hs_perf_frequency());
            if (ms > c.longestMs) c.longestMs = ms;
        }
    } timed;
    timed.frames = count;
    audio_lock();
    Voice* v = voice(id);
    if (!v || v->loop) { audio_unlock(); return; }  // a kept loop needs nothing appended
    if (v->shot) {
        // On a kept sound: while it plays, the game's writes are the silence it clears
        // behind the play position. Stopped, a write is a new sound: back to its ring.
        if (v->playing) { audio_unlock(); return; }
        loop_detach(*v);
        v->appended = v->played = 0;
        v->carried = v->skip = v->lastBlock = 0;
        v->replayed = false;
        v->enc[0] = v->enc[1] = Encoder{};
    }
    if (v->playing) poll(false);
    const int ch = v->channels;
    // Frames whose time has passed: drop up to the next group boundary at or
    // after the play position (the ring there already played something else).
    uint64_t next = v->skip ? v->skipTo - v->skip : v->appended + v->carried;  // the next incoming frame
    if (v->playing && next < v->played) {
        v->skipTo = (v->played + kGroupFrames - 1) / kGroupFrames * kGroupFrames;
        v->skip = (uint32_t)(v->skipTo - next);
        v->carried = 0;  // their group was never written: the ring there played old audio
    }
    if (v->skip) {
        uint32_t n = v->skip < count ? v->skip : count;
        frames += (size_t)n * ch;
        count -= n;
        v->skip -= n;
        if (!v->skip) v->appended = v->skipTo;
    }
    uint64_t room = v->played + (uint64_t)v->blocks * 28 - kGroupFrames;  // never lap the play position
    while (count) {
        if (v->carried || count < kGroupFrames) {
            uint32_t n = kGroupFrames - v->carried;
            if (n > count) n = count;
            memcpy(&v->carry[v->carried * ch], frames, sizeof(int16_t) * n * ch);
            v->carried += n;
            frames += n * ch;
            count -= n;
            if (v->carried == kGroupFrames) {
                if (v->appended + kGroupFrames <= room) write_groups(*v, v->carry, 1);
                else v->appended += kGroupFrames;
                v->carried = 0;
            }
            continue;
        }
        uint32_t groups = count / kGroupFrames;
        uint64_t fits = room > v->appended ? (room - v->appended) / kGroupFrames : 0;
        if (groups > fits) groups = (uint32_t)fits;
        if (!groups) {  // no room: these frames are lost (the caller wrote too far ahead)
            v->appended += (uint64_t)(count / kGroupFrames) * kGroupFrames;
            frames += (size_t)(count / kGroupFrames) * kGroupFrames * ch;
            count %= kGroupFrames;
            continue;
        }
        write_groups(*v, frames, groups);
        frames += (size_t)groups * kGroupFrames * ch;
        count -= groups * kGroupFrames;
    }
    audio_unlock();
}

void hs_audio_voice_play(int id, int playing) {
    audio_lock();
    if (Voice* v = voice(id)) {
        if (playing && !v->playing) {
            v->playing = true;
            v->keyOnMs = v->shotMs = hs_ticks_ms();
            key(*v, true);
        } else if (!playing && v->playing) {
            poll(true);
            v->playing = false;
            key(*v, false);
        }
    }
    audio_unlock();
}

uint64_t hs_audio_voice_played(int id) {
    audio_lock();
    uint64_t r = 0;
    if (Voice* v = voice(id)) {
        if (v->playing) poll(false);
        r = v->played;
    }
    audio_unlock();
    return r;
}

void hs_audio_voice_params(int id, int volLeft, int volRight, uint32_t rate) {
    audio_lock();
    if (Voice* v = voice(id)) {
        if (v->volL != volLeft || v->volR != volRight || v->rate != rate) {
            v->volL = volLeft;
            v->volR = volRight;
            v->rate = rate;
            push_params(*v);
        }
    }
    audio_unlock();
}
