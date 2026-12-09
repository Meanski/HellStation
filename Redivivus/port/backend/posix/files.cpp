// POSIX backend (Linux and the PS2's newlib): files with Windows-style case-insensitive lookup, and
// the game folder as an overlay of a writable root over the read-only data dir.
#include "Redivivus/port/platform.h"

#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <malloc.h>

#if !defined(__linux__)  // newlib: off_t is already 64-bit where it matters
#  define lseek64 lseek
#  define fstat64 fstat
#  define stat64 stat
#  define off64_t off_t
#endif

namespace {
thread_local int t_err;

int map_errno(int e) {
    switch (e) {
    case ENOENT: return HS_ERR_NOT_FOUND;
    case ENOTDIR: return HS_ERR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EROFS: return HS_ERR_ACCESS;
    case EEXIST: return HS_ERR_EXISTS;
    default: return HS_ERR_OTHER;
    }
}
int fail() { t_err = map_errno(errno); return -1; }

// The PS2 disc (tools/port/make-iso.py): every file sits in the root under its
// 8.3 name in upper case, with ISO9660's ";1". A path below cdrom0: is a file
// name, maybe with separators in front; anything in a subdirectory isn't there.
bool on_disc(const std::string& path) { return path.compare(0, 7, "cdrom0:") == 0; }
// A USB stick (backend/ps2/usb.cpp): its read-only files go through the same windows, as
// every read is a round trip to the IOP and the USB driver (2 FPS in town, reading the
// game's sector-sized reads one by one).
bool on_usb(const std::string& path) { return path.compare(0, 4, "mass") == 0; }
}  // namespace
// A test bench for the stick's speed where there is no stick (PCSX2, whose host: answers
// at once): with a file slow-stick beside the ELF (backend/ps2/main.cpp) the archives are
// read through the USB windows and every fill sleeps this many ms, the console's measured
// 26 ms for 16 KiB (PORTING_LOG, 2026-12-04 (late)).
// -1 (a file net-data): the same windows with no sleep, for the console reading its data
// over ps2link's host: (16 KiB a round trip instead of the game's sector-sized reads): how
// the game plays from something faster than the stick.
extern "C" { int hs_slow_stick_ms; }
namespace {
bool like_usb(const std::string& path) {
    if (on_usb(path)) return true;
    if (!hs_slow_stick_ms || path.size() < 4) return false;
    return !strcasecmp(path.c_str() + path.size() - 4, ".mpq");
}
std::string disc_name(const std::string& path) {
    std::string name = path.substr(7);
    while (!name.empty() && (name[0] == '/' || name[0] == '\\')) name.erase(0, 1);
    if (name.empty()) return "cdrom0:\\";
    if (name.find_first_of("/\\") != std::string::npos) return "cdrom0:\\NOT-ON-THE-DISC;1";
    for (char& c : name) c = (char)toupper((unsigned char)c);
    return "cdrom0:\\" + name + ";1";
}
// The CD driver's getstat is unreliable: a file's size comes from seeking to its end.
int disc_stat(const std::string& path, int64_t* size) {
    if (path == "cdrom0:\\") { if (size) *size = 0; return 1; }  // the root: a directory
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) { errno = ENOENT; return -1; }
    off64_t end = lseek64(fd, 0, SEEK_END);
    close(fd);
    if (size) *size = end < 0 ? 0 : end;
    return 0;
}

// Reading from the disc. A drive spends its time seeking, and the game reads
// archives a 4 KiB sector at a time: loading town was 33,500 reads (PCSX2,
// emulating DVD seeks: still loading after ten minutes). Disc files read
// through four 32 KiB windows, least recently used out: in the same load that
// would have been 3,200 reads. Positions are kept here, so a seek costs nothing
// until data is needed.
// A USB stick has its own windows, more and bigger: the PS2's USB answers a read in
// about 10 ms whatever its size, and the music stream and the sprite loads, reading
// different archives at once, kept evicting each other's 4 x 32 KiB (160 KB/s, 49 s of
// reads entering town on the console, 2026-12-04).
struct Window;
struct Pool { uint32_t size; int count; Window* windows; uint32_t hits, fills, fillMs, seekMs; };
struct DiscFile { bool on; int64_t pos, size; uint32_t lsn; Pool* pool; };  // lsn: served by the IOP's cache (0: windows here)
// The PS2's IOP-side cache (backend/ps2/disc.cpp): 1 MB of the IOP's memory
// instead of these windows, when it's there.
#if defined(_EE)
extern "C" int hs_disc_cache_find(const char* isoName, uint32_t* lsn, uint32_t* size) __attribute__((weak));
extern "C" int64_t hs_disc_cache_read(uint32_t lsn, int64_t offset, void* buf, uint32_t n) __attribute__((weak));
#else
constexpr int (*hs_disc_cache_find)(const char*, uint32_t*, uint32_t*) = nullptr;
int64_t hs_disc_cache_read(uint32_t, int64_t, void*, uint32_t) { return -1; }
#endif
DiscFile g_discFiles[64];
struct Window { int fd; int64_t block; uint32_t bytes; uint32_t used; uint8_t* data; };
Window g_discWindows[4], g_usbWindows[16];
Pool g_discPool = {32u << 10, 4, g_discWindows, 0, 0, 0, 0}, g_usbPool = {16u << 10, 16, g_usbWindows, 0, 0, 0, 0};
uint32_t g_windowClock;
// Several threads read archives (the main thread, Storm's I/O thread), and a
// read blocks in an IOP call, which lets the others run: one lock for all of it.
hs_mutex* disc_lock() {
    static hs_mutex* m = hs_mutex_create();
    return m;
}
struct DiscGuard {
    DiscGuard() { hs_mutex_lock(disc_lock()); }
    ~DiscGuard() { hs_mutex_unlock(disc_lock()); }
};
DiscFile* disc_file(int fd) { return fd >= 0 && fd < 64 && g_discFiles[fd].on ? &g_discFiles[fd] : nullptr; }
Window* window_for(Pool& pool, int fd, int64_t block) {
    Window* lru = &pool.windows[0];
    for (int i = 0; i < pool.count; i++) {
        Window& w = pool.windows[i];
        if (w.data && w.fd == fd && w.block == block) { w.used = ++g_windowClock; pool.hits++; return &w; }
        if (!w.data || w.used < lru->used) lru = &w;
    }
    if (!lru->data && !(lru->data = (uint8_t*)malloc(pool.size))) return nullptr;
    lru->fd = -1;
    uint32_t t0 = hs_ticks_ms();
    if (lseek64(fd, (off64_t)(block * pool.size), SEEK_SET) < 0) return nullptr;
    pool.seekMs += hs_ticks_ms() - t0;
    uint32_t got = 0;
    while (got < pool.size) {
        ssize_t r = read(fd, lru->data + got, pool.size - got);
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    if (hs_slow_stick_ms > 0 && &pool == &g_usbPool) hs_sleep_ms((uint32_t)hs_slow_stick_ms);
    pool.fills++;
    pool.fillMs += hs_ticks_ms() - t0;
    lru->fd = fd;
    lru->block = block;
    lru->bytes = got;
    lru->used = ++g_windowClock;
    return lru;
}
// One file of an archive read in a single transfer of exactly its bytes. A sprite file
// is 13 KiB on average and sits anywhere in its archive: through the windows that was
// usually two 16 KiB fills, 58-87 ms a file on the console (2026-12-05). The sprite
// loader (overrides/sprite_async.cpp) says where the file it is about to read lies
// (hs_file_span); the first read that lands there fetches all of it into a buffer that
// lives until the loader says it is done, and the rest of the file's reads copy from it.
struct Span { bool armed, each; int64_t arcSize, start; uint32_t bytes; int fd; uint8_t* data; int64_t at; uint32_t got; } g_span;
uint32_t g_spans, g_spanBytes, g_spanMs;
extern "C" int hs_heap_room(size_t* freeBytes, size_t* largest) __attribute__((weak));  // backend/ps2/memory.cpp
// With the lock held. The bytes at pos if the span has (or can fetch) them; want: how
// many the caller is after. each: every read that lands in the span and isn't in what
// was last fetched is its own transfer of just those bytes (a packed file's sector
// table, then its sectors, as Storm asks for them).
const uint8_t* span_at(DiscFile& f, int fd, int64_t pos, uint32_t want, uint32_t* avail) {
    if (!g_span.armed || f.pool != &g_usbPool) return nullptr;
    bool have = g_span.data && fd == g_span.fd && pos >= g_span.at && pos < g_span.at + g_span.got;
    if (!have && (!g_span.data || g_span.each)) {
        if (f.size != g_span.arcSize || pos < g_span.start || pos >= g_span.start + g_span.bytes) return nullptr;
        // On sector and cache-line boundaries: the console's stick answers 13 KiB at an
        // odd offset or into an unaligned buffer in 43-45 ms, aligned in 31-35
        // (stick-test, 2026-12-05).
        int64_t from = g_span.each ? pos : g_span.start;
        int64_t end = g_span.each ? pos + want : g_span.start + g_span.bytes;
        if (end > g_span.start + g_span.bytes) end = g_span.start + g_span.bytes;
        from &= ~(int64_t)511;
        end = (end + 511) & ~(int64_t)511;
        if (end > f.size) end = f.size;
        uint32_t n = (uint32_t)(end - from);
        // Only with memory to spare: a failing malloc off the main thread halts the game.
        size_t freeBytes = 0, largest = 0;
        if (g_span.data) { free(g_span.data); g_span.data = nullptr; }
        if (!&hs_heap_room || (hs_heap_room(&freeBytes, &largest) && largest < n + (192u << 10))) {
            g_span.armed = false;
            return nullptr;
        }
        uint8_t* data = (uint8_t*)memalign(64, (n + 63) & ~63u);
        if (!data) { g_span.armed = false; return nullptr; }
        uint32_t t0 = hs_ticks_ms(), got = 0;
        if (lseek64(fd, (off64_t)from, SEEK_SET) >= 0) {
            while (got < n) {
                ssize_t r = read(fd, data + got, n - got);
                if (r <= 0) break;
                got += (uint32_t)r;
            }
        }
        if (hs_slow_stick_ms > 0) hs_sleep_ms(12 + (n * 11 >> 13));  // the console's stick: 12 ms + 1.35 ms a KiB
        g_spans++;
        g_spanBytes += got;
        g_spanMs += hs_ticks_ms() - t0;
        g_span.data = data;
        g_span.at = from;
        g_span.got = got;
        g_span.fd = fd;
        have = pos >= from && pos < from + got;
    }
    if (!have) return nullptr;
    *avail = (uint32_t)(g_span.at + g_span.got - pos);
    return g_span.data + (pos - g_span.at);
}
}  // namespace
// bytes 0: done with it. arcSize: the archive file's size (which file is meant).
extern "C" void hs_file_span(int64_t arcSize, int64_t start, uint32_t bytes, int each) {
    DiscGuard g;
    if (g_span.data) free(g_span.data);
    g_span = {bytes != 0, each != 0, arcSize, start, bytes, -1, nullptr, 0, 0};
}
// A sprite pack (tools/port/make-packs.py, overrides/sprite_async.cpp): a file of its
// own beside the archives, read a piece at a time outside the windows, each read one
// transfer. In turn with every other read of the stick (the lock), and at the stick's
// speed in the slow-stick bench.
uint32_t g_packReads, g_packBytes, g_packMs;
extern "C" int hs_pack_open(const char* path) { return open(path, O_RDONLY); }
extern "C" int64_t hs_pack_read(int fd, int64_t at, void* buf, uint32_t n) {
    DiscGuard g;
    uint32_t t0 = hs_ticks_ms(), got = 0;
    if (lseek64(fd, (off64_t)at, SEEK_SET) < 0) return -1;
    while (got < n) {
        ssize_t r = read(fd, (char*)buf + got, n - got);
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    if (hs_slow_stick_ms > 0) hs_sleep_ms(12 + (n * 11 >> 13));  // as a span above
    g_packReads++;
    g_packBytes += got;
    g_packMs += hs_ticks_ms() - t0;
    return got;
}
namespace {
void forget_windows(Pool* pool, int fd) {
    if (!pool) return;
    for (int i = 0; i < pool->count; i++)
        if (pool->windows[i].fd == fd) pool->windows[i].fd = -1;
}
}  // namespace
// From the frame log: the read windows' hits and fills since the last call.
extern "C" void hs_file_windows_report(void) {
    for (Pool* p : {&g_discPool, &g_usbPool}) {
        if (!p->hits && !p->fills) continue;
        hs_log("read windows (%s, %u x %u KiB): %u hits, %u fills taking %u ms (%u of it seeking; %u KiB/s)",
               p == &g_discPool ? "disc" : "USB", (unsigned)p->count, (unsigned)(p->size >> 10), (unsigned)p->hits,
               (unsigned)p->fills, (unsigned)p->fillMs, (unsigned)p->seekMs,
               p->fillMs ? (unsigned)((uint64_t)p->fills * (p->size >> 10) * 1000 / p->fillMs) : 0u);
        p->hits = p->fills = p->fillMs = p->seekMs = 0;
    }
    if (g_spans) {
        hs_log("sprite reads of exactly their bytes: %u, %u KiB, %u ms (%u ms each, %u KiB/s)", (unsigned)g_spans,
               (unsigned)(g_spanBytes >> 10), (unsigned)g_spanMs, (unsigned)(g_spanMs / g_spans),
               g_spanMs ? (unsigned)((uint64_t)g_spanBytes * 1000 / 1024 / g_spanMs) : 0u);
        g_spans = g_spanBytes = g_spanMs = 0;
    }
    if (g_packReads) {
        hs_log("sprite pack reads: %u, %u KiB, %u ms (%u ms each)", (unsigned)g_packReads, (unsigned)(g_packBytes >> 10),
               (unsigned)g_packMs, (unsigned)(g_packMs / g_packReads));
        g_packReads = g_packBytes = g_packMs = 0;
    }
}
namespace {
int64_t disc_read(DiscFile& f, int fd, void* buf, uint32_t n) {
    if (f.lsn) {
        int64_t want = f.size - f.pos < (int64_t)n ? f.size - f.pos : (int64_t)n;
        if (want <= 0) return 0;
        int64_t got = hs_disc_cache_read(f.lsn, f.pos, buf, (uint32_t)want);
        if (got > 0) f.pos += got;
        return got;
    }
    uint32_t done = 0;
    while (done < n && f.pos < f.size) {
        uint32_t avail = 0;
        if (const uint8_t* sp = span_at(f, fd, f.pos, n - done, &avail)) {
            if (avail > n - done) avail = n - done;
            memcpy((char*)buf + done, sp, avail);
            done += avail;
            f.pos += avail;
            continue;
        }
        Window* w = window_for(*f.pool, fd, f.pos / f.pool->size);
        if (!w) return done ? (int64_t)done : -1;
        uint32_t off = (uint32_t)(f.pos % f.pool->size);
        if (off >= w->bytes) break;
        uint32_t take = w->bytes - off;
        if (take > n - done) take = n - done;
        memcpy((char*)buf + done, w->data + off, take);
        done += take;
        f.pos += take;
    }
    return done;
}

// The memory card's getstat answers for paths that don't exist: whether a file
// or a folder is there comes from opening it.
bool on_card(const std::string& path) { return path.compare(0, 4, "mc0:") == 0; }
#if defined(_EE)
// unlink() through ps2sdk's FILEIO client makes a folder on the card: unlink()
// of a file leaves an empty folder of that name, unlink() of a missing path
// makes one, and both report success (PORTING_LOG, 2026-11-25). Card deletes
// go to MCSERV through libmc instead (backend/ps2/card.cpp).
extern "C" int hs_ps2_card_delete(const char* path);
#else
static int hs_ps2_card_delete(const char* path) { return unlink(path); }
#endif
int card_stat(const std::string& path, int* isDir, int64_t* size) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd >= 0) {
        off64_t end = lseek64(fd, 0, SEEK_END);
        close(fd);
        if (isDir) *isDir = 0;
        if (size) *size = end < 0 ? 0 : end;
        return 0;
    }
    if (DIR* d = opendir(path.c_str())) {
        closedir(d);
        if (isDir) *isDir = 1;
        if (size) *size = 0;
        return 0;
    }
    errno = ENOENT;
    return -1;
}

// Walk `path` component by component, matching each case-insensitively when
// the exact spelling doesn't exist. Components that don't exist at all are
// kept as given (so creating a new file works).
std::string resolve(const std::string& path) {
    if (path.size() > 4096) {  // a garbage length: once an abort in an act change (PORTING_LOG, 2026-11-28); say where
        const uint32_t* w = (const uint32_t*)&path;
        hs_log("files: resolve of a %u-byte path: string at %p words %08x %08x %08x %08x %08x %08x", (unsigned)path.size(),
               (const void*)&path, (unsigned)w[0], (unsigned)w[1], (unsigned)w[2], (unsigned)w[3], (unsigned)w[4],
               (unsigned)w[5]);
        hs_backtrace("garbage path");
    }
    if (on_disc(path)) return disc_name(path);
    struct stat st;
    if (on_card(path)) {  // case-insensitive lookups need a working stat: take the path as given
        return path;
    }
    if (path.empty() || stat(path.c_str(), &st) == 0) return path;
    std::string out = path[0] == '/' ? "/" : "";
    size_t i = path[0] == '/' ? 1 : 0;
    bool missing = false;
    while (i <= path.size()) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        std::string comp = path.substr(i, j - i);
        i = j + 1;
        if (comp.empty()) continue;
        std::string dir = out.empty() ? "." : out;
        std::string candidate = out + (out.empty() || out.back() == '/' ? "" : "/") + comp;
        if (!missing && stat(candidate.c_str(), &st) != 0) {
            bool found = false;
            if (DIR* d = opendir(dir.c_str())) {
                while (dirent* e = readdir(d)) {
                    if (strcasecmp(e->d_name, comp.c_str()) == 0) {
                        candidate = out + (out.empty() || out.back() == '/' ? "" : "/") + e->d_name;
                        found = true;
                        break;
                    }
                }
                closedir(d);
            }
            if (!found) missing = true;
        }
        out = candidate;
    }
    return out;
}

std::string env_or(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v && *v ? v : fallback;
}
}  // namespace
extern "C" const char* hs_default_root_dir(void);  // per backend
namespace {
}  // namespace

extern "C" {

const char* hs_root_dir(void) {
    static std::string root = [] {
        std::string r = env_or("HS_ROOT", hs_default_root_dir());
        std::string acc;
        for (size_t i = 0; i <= r.size(); i++) {  // mkdir -p
            if (i == r.size() || r[i] == '/') { if (!acc.empty()) mkdir(acc.c_str(), 0755); }
            if (i < r.size()) acc += r[i];
        }
        return r;
    }();
    return root.c_str();
}

const char* hs_game_dir(void) {
    static std::string dir = [] {
        std::string d = std::string(hs_root_dir()) + "/Diablo II";
        mkdir(d.c_str(), 0755);
        return d;
    }();
    return dir.c_str();
}

int hs_errno(void) { return t_err; }

int hs_path_resolve(const char* path, char* out, size_t outSize) {
    std::string r = resolve(path);
    if (r.size() + 1 > outSize) return -1;
    std::memcpy(out, r.c_str(), r.size() + 1);
    return 0;
}

// A record of every read, for replaying against cache designs off line
// (tools/port/readtrace-sim.py): a file read-trace beside the ELF turns it on
// (backend/ps2/main.cpp) and the lines go to read-trace.txt there: "o fd size path" for
// an open, "r ms thread fd offset bytes" for a read. Positions are tracked here.
extern "C" { int hs_read_trace; }
namespace {
int64_t g_tracePos[64];
int g_traceFd = -1;
char g_traceBuf[8192];
uint32_t g_traceLen;
void trace_line(const char* fmt, ...) {
    if (g_traceFd < 0) g_traceFd = open("host:read-trace.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (g_traceLen > sizeof g_traceBuf - 320) {
        if (g_traceFd >= 0) write(g_traceFd, g_traceBuf, g_traceLen);
        g_traceLen = 0;
    }
    va_list ap;
    va_start(ap, fmt);
    g_traceLen += (uint32_t)vsnprintf(g_traceBuf + g_traceLen, 300, fmt, ap);
    va_end(ap);
}
}  // namespace
int hs_file_open(const char* path, int access, int disposition) {
    if (path && std::strlen(path) > 1024) {  // as in resolve
        hs_log("files: open of a %u-byte path at %p", (unsigned)std::strlen(path), (const void*)path);
        hs_backtrace("garbage path");
    }
    std::string p = resolve(path);
    int flags = (access & HS_OPEN_WRITE) ? ((access & HS_OPEN_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disposition) {
    case HS_CREATE_NEW: flags |= O_CREAT | O_EXCL; break;
    case HS_CREATE_ALWAYS: flags |= O_CREAT | O_TRUNC; break;
    case HS_OPEN_ALWAYS: flags |= O_CREAT; break;
    case HS_TRUNCATE_EXISTING: flags |= O_TRUNC; break;
    default: break;
    }
#ifndef O_CLOEXEC
#  define O_CLOEXEC 0
#endif
    int fd = open(p.c_str(), flags | O_CLOEXEC, 0644);
#if defined(_EE)
    // Creating a file in a folder that isn't there: make the folders. Windows
    // always has the user's Documents tree the game logs and saves under; a
    // fresh memory card has nothing.
    if (fd < 0 && (flags & O_CREAT)) {
        for (size_t i = p.find('/'); i != std::string::npos; i = p.find('/', i + 1))
            if (i > 0 && p[i - 1] != ':') mkdir(p.substr(0, i).c_str(), 0755);
        fd = open(p.c_str(), flags | O_CLOEXEC, 0644);
    }
    // The memory card (mc0:) refuses O_TRUNC, even with O_CREAT on a new file:
    // replace the file instead.
    // This also clears the empty folder unlink() used to leave where the file
    // belongs (see on_card): card_stat takes it for a file, and the card won't
    // delete a folder that holds anything. The automap's .ma0 was one.
    if (fd < 0 && (flags & O_TRUNC) && on_card(p)) {
        int dir = 0;
        if (card_stat(p, &dir, nullptr) == 0 && !dir) hs_ps2_card_delete(p.c_str());
        fd = open(p.c_str(), (flags & ~O_TRUNC) | O_CREAT | O_CLOEXEC, 0644);
    }
#endif
    if (fd < 0) return fail();
    struct stat st;
    if (!on_card(p) && !on_disc(p) && fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) { close(fd); t_err = HS_ERR_ACCESS; return -1; }
    if ((on_disc(p) || (like_usb(p) && (flags & O_ACCMODE) == O_RDONLY)) && fd < 64) {  // read through the windows (above)
        DiscGuard g;
        off64_t end = lseek64(fd, 0, SEEK_END);
        lseek64(fd, 0, SEEK_SET);
        g_discFiles[fd] = {true, 0, end < 0 ? 0 : (int64_t)end, 0, on_disc(p) ? &g_discPool : &g_usbPool};
        uint32_t lsn = 0, size = 0;
        if (on_disc(p) && hs_disc_cache_find && hs_disc_cache_find(p.c_str() + 7, &lsn, &size) && size == (uint32_t)g_discFiles[fd].size)
            g_discFiles[fd].lsn = lsn;
        forget_windows(g_discFiles[fd].pool, fd);
    }
    if (hs_read_trace && fd < 64 && (flags & O_ACCMODE) == O_RDONLY) {
        g_tracePos[fd] = 0;
        DiscGuard g;
        trace_line("o %d %lld %s\n", fd, (long long)hs_file_size(fd), p.c_str());
    }
    t_err = 0;
    return fd;
}

int hs_file_close(int fd) {
    if (DiscFile* f = disc_file(fd)) {
        DiscGuard g;
        f->on = false;
        forget_windows(f->pool, fd);
    }
    return close(fd) == 0 ? 0 : fail();
}

static int64_t file_read_impl(int fd, void* buf, uint32_t n);
int64_t hs_file_read(int fd, void* buf, uint32_t n) {
    uint32_t t0 = hs_ticks_ms();
    int64_t r = file_read_impl(fd, buf, n);
    hs_block_note(0, hs_ticks_ms() - t0, r > 0 ? (uint32_t)r : 0);
    if (hs_read_trace && fd >= 0 && fd < 64) {
        DiscFile* f = disc_file(fd);
        int64_t at = f ? f->pos - (r > 0 ? r : 0) : g_tracePos[fd];
        if (!f && r > 0) g_tracePos[fd] += r;
        DiscGuard g;
        trace_line("r %u %d %d %lld %u\n", (unsigned)t0, (int)hs_thread_id(), fd, (long long)at, (unsigned)n);
    }
    return r;
}
static int64_t file_read_impl(int fd, void* buf, uint32_t n) {
    if (DiscFile* f = disc_file(fd)) {
        DiscGuard g;
        int64_t r = disc_read(*f, fd, buf, n);
        if (r < 0) { errno = EIO; return fail(); }
        return r;
    }
    uint32_t done = 0;
    while (done < n) {
        ssize_t r = read(fd, (char*)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; return fail(); }
        if (r == 0) break;
        done += (uint32_t)r;
    }
    return done;
}

int64_t hs_file_write(int fd, const void* buf, uint32_t n) {
    uint32_t done = 0;
    while (done < n) {
        ssize_t r = write(fd, (const char*)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; return fail(); }
        done += (uint32_t)r;
    }
    return done;
}

int64_t hs_file_seek(int fd, int64_t offset, int whence) {
    if (DiscFile* f = disc_file(fd)) {
        DiscGuard g;
        int64_t to = whence == 0 ? offset : whence == 1 ? f->pos + offset : f->size + offset;
        if (to < 0) { errno = EINVAL; return fail(); }
        f->pos = to;
        return to;
    }
    off64_t r = lseek64(fd, offset, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END);
    if (r >= 0 && fd >= 0 && fd < 64) g_tracePos[fd] = r;
    return r < 0 ? fail() : r;
}

int64_t hs_file_size(int fd) {
    if (DiscFile* f = disc_file(fd)) return f->size;
#if defined(_EE)
    // fstat on a file open on the disc (cdrom0:) reports nothing useful: Storm
    // read every archive there as empty. Seeking to the end works everywhere.
    off64_t cur = lseek64(fd, 0, SEEK_CUR);
    off64_t end = cur < 0 ? -1 : lseek64(fd, 0, SEEK_END);
    if (end < 0) return fail();
    lseek64(fd, cur, SEEK_SET);
    return (int64_t)end;
#else
    struct stat64 st;
    return fstat64(fd, &st) == 0 ? (int64_t)st.st_size : fail();
#endif
}

int hs_file_stat(const char* path, int* isDir, int64_t* size, int64_t* mtime) {
    if (on_disc(path)) {
        int r = disc_stat(disc_name(path), size);
        if (r < 0) return fail();
        if (isDir) *isDir = r == 1;
        if (mtime) *mtime = 0;
        return 0;
    }
    if (on_card(path)) {
        int dir = 0;
        if (card_stat(path, &dir, size) < 0) return fail();
        if (isDir) *isDir = dir;
        if (mtime) *mtime = 0;
        return 0;
    }
    struct stat64 st;
    if (stat64(resolve(path).c_str(), &st) != 0) return fail();
    if (isDir) *isDir = S_ISDIR(st.st_mode);
    if (size) *size = st.st_size;
    if (mtime) *mtime = st.st_mtime;
    return 0;
}

// A missing file is reported without calling unlink: on the PS2, FILEIO's remove makes a
// directory of that name (see on_card), which then blocked the file (the automap's
// "<char>.ma0".."ma3", deleted before they're first written). On the card, deleting goes
// through libmc; through host: there's nothing else to call, so check first.
int hs_file_delete(const char* path) {
    std::string p = resolve(path);
    if (on_card(p)) {
        int dir = 0;
        if (card_stat(p, &dir, nullptr) < 0) return fail();
        if (dir) { t_err = HS_ERR_ACCESS; return -1; }
        return hs_ps2_card_delete(p.c_str()) == 0 ? 0 : fail();
    }
    struct stat st;
    if (stat(p.c_str(), &st) != 0) return fail();
    if (S_ISDIR(st.st_mode)) { t_err = HS_ERR_ACCESS; return -1; }  // DeleteFile on a directory fails
#if defined(_EE)
    // What remove returns isn't trusted on the EE (the BIOS's FILEIO returned its
    // fall-through mkdir's result; PCSX2's host: reports a failure for a delete that
    // worked): the file being gone is the result. A folder left by an unpatched FILEIO goes.
    unlink(p.c_str());
    if (stat(p.c_str(), &st) != 0) return 0;
    if (S_ISDIR(st.st_mode) && rmdir(p.c_str()) == 0 && stat(p.c_str(), &st) != 0) return 0;
    t_err = HS_ERR_ACCESS;
    return -1;
#else
    return unlink(p.c_str()) == 0 ? 0 : fail();
#endif
}
#if !defined(_EE)
// Asked of the kernel: a write from unreadable memory into a pipe fails with EFAULT
// instead of faulting (mincore says yes for a reserved page that can't be read).
int hs_mem_readable(const void* p, size_t n) {
    static int fds[2] = {-1, -1};
    if (fds[0] < 0 && pipe(fds) != 0) return 1;
    char sink[64];
    if (n > sizeof sink) n = sizeof sink;
    ssize_t w = write(fds[1], p, n);
    if (w > 0) (void)!read(fds[0], sink, (size_t)w);
    return w == (ssize_t)n;
}
#endif
int hs_file_mkdir(const char* path) { return mkdir(resolve(path).c_str(), 0755) == 0 ? 0 : fail(); }
int hs_file_rename(const char* from, const char* to) {
    return rename(resolve(from).c_str(), resolve(to).c_str()) == 0 ? 0 : fail();
}

int hs_dir_list(const char* dir, void (*fn)(void*, const char*, int, int64_t), void* ctx) {
    std::string d = resolve(dir);
    DIR* h = opendir(d.c_str());
    if (!h) return fail();
    while (dirent* e = readdir(h)) {
        struct stat64 st;
        std::string full = d + "/" + e->d_name;
        if (stat64(full.c_str(), &st) != 0) continue;
        fn(ctx, e->d_name, S_ISDIR(st.st_mode), st.st_size);
    }
    closedir(h);
    return 0;
}

// ---- Time ---------------------------------------------------------------------
#ifndef CLOCK_MONOTONIC
#  define CLOCK_MONOTONIC CLOCK_REALTIME
#endif
#if defined(_EE)
// The EE has no 64-bit divide: ps2sdk's clock_gettime (gettimeofday, the bus clock to
// microseconds, the RTC offset) did several in software, and the game asks the time
// constantly: __udivmoddi4 was 4.4% of a fight (PORTING_LOG, 2026-12-04). The bus
// clock's tick count is read as it is; milliseconds are ticks / 147,456 = (ticks >> 14)
// / 9, a 32-bit divide, good for the first 132 hours of a session.
}  // extern "C"
#include <timer.h>
extern "C" {
uint32_t hs_ticks_ms(void) { return (uint32_t)(GetTimerSystemTime() >> 14) / 9u; }
uint64_t hs_perf_counter(void) { return GetTimerSystemTime(); }
uint64_t hs_perf_frequency(void) { return kBUSCLK; }
#else
uint32_t hs_ticks_ms(void) {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}
uint64_t hs_perf_counter(void) {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
uint64_t hs_perf_frequency(void) { return 1000000000ull; }
#endif
void hs_sleep_ms(uint32_t ms) {
    timespec ts{(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
}
// A yield must let every other thread run, as Windows' Sleep(0) does for the
// game's equal-priority threads. On the EE a yield only rotates the caller's
// own priority level, and the game's threads run below the main thread: the
// main menu's "wait until the menu sounds stop" loop (D2Launch, Sleep(0) until
// the sound thread clears the flag) spun forever. A short sleep lets them in.
#if defined(_EE)
void hs_yield(void) { usleep(100); }
#else
void hs_yield(void) { std::this_thread::yield(); }
#endif
int64_t hs_time_now(void) { return (int64_t)std::time(nullptr); }

}  // extern "C"
