// POSIX backend: pthreads (glibc on Linux, ps2sdk's pthread glue on the PS2).
#include <cstdlib>
#include "Redivivus/port/platform.h"

#include <atomic>
#include <cerrno>
#include <ctime>
#include <pthread.h>
#if defined(__linux__)
#  include <sys/mman.h>
#  include <malloc.h>
#else
#  include <cstdint>
#  include <malloc.h>
#  include <cstring>
#endif
#include <csignal>

#if !defined(__linux__)
// EE: no kernel semaphores for locks. The kernel has a hard limit of 256
// semaphores and ps2sdk's pthread mutexes each take one; the game creates
// hundreds of critical sections at start-up (Storm alone keeps 256), which
// exhausted the pool and broke libkernel's own helper thread. These locks are
// an owner id plus compare-and-swap; a waiter sleeps a little (usleep),
// which also lets lower-priority threads run, since the EE never time-slices.
#include <kernel.h>
#include <unistd.h>
struct hs_mutex { volatile int owner; int depth; volatile int waiter; };  // waiter: a thread asleep for it (id + 1)
// A condition is the list of threads waiting on it; a waiter sleeps
// (SleepThread) until a broadcast wakes it (WakeupThread) or its timeout's
// alarm does. Waiting used to be polling in 2 ms sleeps with the broadcast a
// no-op: a woken thread noticed only at its next poll, and a busy fight's
// main thread waits on other threads about 150 times a frame (PORTING_LOG,
// 2026-11-27, "the waits").
constexpr int kCondWaiters = 32;
struct hs_cond { int waiters[kCondWaiters]; int n; };

extern "C" { static int ee_tid(); }  // GetThreadId without the system call (below)
static int self_id() { return ee_tid() + 1; }  // 0 means "free"

extern "C" {
hs_mutex* hs_mutex_create(void) { return new hs_mutex{0, 0, 0}; }
void hs_mutex_destroy(hs_mutex* m) { delete m; }
int hs_mutex_trylock(hs_mutex* m) {
    int me = self_id();
    if (m->owner == me) { m->depth++; return 1; }
    if (__sync_bool_compare_and_swap(&m->owner, 0, me)) { m->depth = 1; return 1; }
    return 0;
}
void hs_mutex_lock(hs_mutex* m);  // below: it sleeps through the timekeeper
void hs_mutex_unlock(hs_mutex* m) {
    if (m->owner != self_id()) return;
    if (--m->depth != 0) return;
    __sync_lock_test_and_set(&m->owner, 0);
    // A thread asleep for this lock is woken now, not at its next poll.
    int w = m->waiter;
    if (w && __sync_bool_compare_and_swap(&m->waiter, w, 0)) WakeupThread(w - 1);
}

hs_cond* hs_cond_create(void) { return new hs_cond{}; }
void hs_cond_destroy(hs_cond* c) { delete c; }

namespace {
// Timeouts: one timekeeper thread, above every game thread, wakes each
// millisecond and wakes the sleepers whose deadline has passed. (An alarm per
// wait, about 80 a second in a fight, ran the kernel's 64 alarms out within a
// minute: every thread then slept for good.) Slots are claimed and read with
// interrupts off; the timekeeper runs only this.
constexpr int kSleepers = 32;
struct Sleeper { volatile int thread; volatile uint32_t deadline; volatile int fired; };
Sleeper g_sleepers[kSleepers];
uint8_t g_keeperStack[4096] __attribute__((aligned(16)));
void timekeeper(void*) {
    for (;;) {
        usleep(1000);
        uint32_t now = hs_ticks_ms();
        int wake[kSleepers], n = 0;
        DIntr();
        for (Sleeper& s : g_sleepers)
            if (s.thread && !s.fired && (int32_t)(now - s.deadline) >= 0) {
                s.fired = 1;
                wake[n++] = s.thread;
            }
        EIntr();
        for (int i = 0; i < n; i++) WakeupThread(wake[i]);
    }
}
void start_timekeeper() {
    static volatile int started;
    if (started || __sync_lock_test_and_set(&started, 1)) return;
    ee_thread_t t = {};
    t.func = (void*)timekeeper;
    t.stack = g_keeperStack;
    t.stack_size = sizeof g_keeperStack;
    t.gp_reg = &_gp;
    t.initial_priority = 0;
    int id = CreateThread(&t);
    if (id >= 0) StartThread(id, nullptr);
}
int claim_sleeper(int self, uint32_t deadline) {
    DIntr();
    for (int i = 0; i < kSleepers; i++)
        if (!g_sleepers[i].thread) {
            g_sleepers[i].fired = 0;
            g_sleepers[i].deadline = deadline;
            g_sleepers[i].thread = self;
            EIntr();
            return i;
        }
    EIntr();
    return -1;
}
}  // namespace

// A held lock: the first waiter registers and sleeps until the unlock wakes it (or
// the timekeeper does, 2 ms on: a missed wake-up costs that, never a hang); further
// waiters poll as before. Polling alone cost the main thread about 7 ms each time it
// met Storm's stream lock held by the I/O thread, 360 times in a bad 250 frames:
// 17.5 s of a 120 s fight (PORTING_LOG, 2026-12-03).
static void lock_slow(hs_mutex* m);
extern "C" void hs_mutex_lock(hs_mutex* m) {
    if (hs_mutex_trylock(m)) return;
    uint64_t t0 = hs_perf_counter();
    lock_slow(m);
    hs_block_note_held(__builtin_return_address(0), (uint32_t)((hs_perf_counter() - t0) * 1000000 / hs_perf_frequency()), 0);
}
static void lock_slow(hs_mutex* m) {
    start_timekeeper();
    int self = ee_tid(), me = self + 1;
    for (;;) {
        if (!__sync_bool_compare_and_swap(&m->waiter, 0, me)) {  // someone else is the registered waiter
            usleep(100);
            if (hs_mutex_trylock(m)) return;
            continue;
        }
        if (hs_mutex_trylock(m)) {  // freed between the first try and registering
            __sync_bool_compare_and_swap(&m->waiter, me, 0);
            return;
        }
        int slot = claim_sleeper(self, hs_ticks_ms() + 2);
        if (slot >= 0) {
            SleepThread();
            DIntr();
            g_sleepers[slot].thread = 0;
            EIntr();
            CancelWakeupThread(self);
        } else {
            usleep(100);
        }
        __sync_bool_compare_and_swap(&m->waiter, me, 0);
        if (hs_mutex_trylock(m)) return;
    }
}

// Callers hold `m` and re-check their condition after every return (spurious
// wake-ups are part of the contract). Broadcasts are made holding `m` too, so
// the waiter list needs no lock of its own. A wake-up that arrives between
// releasing `m` and sleeping is counted by the kernel, so SleepThread returns
// at once: none is lost.
int hs_cond_wait(hs_cond* c, hs_mutex* m, uint32_t timeoutMs) {
    int depth = m->depth;
    if (!timeoutMs) {
        m->depth = 1;
        hs_mutex_unlock(m);
        RotateThreadReadyQueue(0);
        hs_mutex_lock(m);
        m->depth = depth;
        return 1;
    }
    start_timekeeper();
    int self = GetThreadId();
    int slot = c->n < kCondWaiters ? claim_sleeper(self, hs_ticks_ms() + timeoutMs) : -1;
    if (slot >= 0) c->waiters[c->n++] = self;
    m->depth = 1;
    hs_mutex_unlock(m);
    int fired = 0;
    if (slot >= 0) {
        SleepThread();
        DIntr();
        fired = g_sleepers[slot].fired;
        g_sleepers[slot].thread = 0;
        EIntr();
        CancelWakeupThread(self);  // a broadcast and the timekeeper can both have woken it
    } else {
        usleep(2000);  // no slot (never seen): poll, as before
    }
    hs_mutex_lock(m);
    m->depth = depth;
    if (slot >= 0)
        for (int i = 0; i < c->n; i++)
            if (c->waiters[i] == self) {
                c->waiters[i] = c->waiters[--c->n];
                break;
            }
    return fired;
}
void hs_cond_broadcast(hs_cond* c) {
    for (int i = 0; i < c->n; i++) WakeupThread(c->waiters[i]);
}
}  // extern "C"
#else
struct hs_mutex { pthread_mutex_t m; };
struct hs_cond { pthread_cond_t c; };
#endif
struct hs_thread { pthread_t t; void (*fn)(void*); void* arg; };

extern "C" {

#if defined(__linux__)
void* hs_vm_reserve(size_t size, size_t align) {
    if (align < 4096) align = 4096;
    size_t span = size + align;
    void* p = mmap(nullptr, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return nullptr;
    uintptr_t base = (uintptr_t)p, aligned = (base + align - 1) & ~(uintptr_t)(align - 1);
    if (aligned > base) munmap(p, aligned - base);                       // trim the head
    if (base + span > aligned + size) munmap((void*)(aligned + size), base + span - aligned - size);  // and tail
    return (void*)aligned;
}
void hs_vm_decommit(void* p, size_t size) { madvise(p, size, MADV_DONTNEED); }
void hs_vm_release(void* p, size_t size) { munmap(p, size); }
// Linux: reservations are mmap'd, outside malloc's arena; the image isn't the EE's.
void hs_mem_query(hs_mem_info* out) {
#if __GLIBC_PREREQ(2, 33)
    struct mallinfo2 mi = mallinfo2();
#else
    struct mallinfo mi = mallinfo();
#endif
    static size_t peak;
    out->image = 0;
    out->heap_taken = (size_t)mi.arena + (size_t)mi.hblkhd;
    if (out->heap_taken > peak) peak = out->heap_taken;
    out->heap_peak = peak;
    out->heap_in_use = (size_t)mi.uordblks + (size_t)mi.hblkhd;
    out->heap_limit = 0;
    // The shim's PC default, unless HS_PHYS_MB says otherwise: HS_PHYS_MB=32
    // gives a Linux run the PS2's 640x480 and small-RAM policies (system.cpp),
    // so tools written for the PS2 (drive.py) and sanitizer runs see its paths.
    static const size_t phys = [] {
        const char* e = std::getenv("HS_PHYS_MB");
        return e && *e ? (size_t)std::strtoul(e, nullptr, 10) << 20 : (size_t)0;
    }();
    out->phys_total = phys;
}
#endif  // the EE's hs_vm_* and hs_mem_query are in backend/ps2/memory.cpp

#if defined(__linux__)
hs_mutex* hs_mutex_create(void) {
    hs_mutex* m = new hs_mutex;
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    int rc = pthread_mutex_init(&m->m, &a);
    pthread_mutexattr_destroy(&a);
    static unsigned count;
    ++count;
    if (rc != 0 || count % 64 == 0) hs_log("hs_mutex_create #%u rc=%d", count, rc);
    return m;
}
void hs_mutex_destroy(hs_mutex* m) { pthread_mutex_destroy(&m->m); delete m; }
void hs_mutex_lock(hs_mutex* m) { pthread_mutex_lock(&m->m); }
int hs_mutex_trylock(hs_mutex* m) { return pthread_mutex_trylock(&m->m) == 0; }
void hs_mutex_unlock(hs_mutex* m) { pthread_mutex_unlock(&m->m); }

hs_cond* hs_cond_create(void) {
    hs_cond* c = new hs_cond;
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    int rc = pthread_cond_init(&c->c, &a);
    pthread_condattr_destroy(&a);
    static unsigned count;
    if (++count, rc != 0) hs_log("hs_cond_create #%u rc=%d", count, rc);
    return c;
}
void hs_cond_destroy(hs_cond* c) { pthread_cond_destroy(&c->c); delete c; }
int hs_cond_wait(hs_cond* c, hs_mutex* m, uint32_t timeoutMs) {
    if (timeoutMs == 0xFFFFFFFFu) { pthread_cond_wait(&c->c, &m->m); return 0; }
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += timeoutMs / 1000;
    ts.tv_nsec += (long)(timeoutMs % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    return pthread_cond_timedwait(&c->c, &m->m, &ts) == ETIMEDOUT ? 1 : 0;
}
void hs_cond_broadcast(hs_cond* c) { pthread_cond_broadcast(&c->c); }
#endif  // __linux__

// Every thread registers itself so a stall can be sampled (hs_dump_all_threads).
static pthread_mutex_t g_regLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_threads[64];
static int g_threadCount;
static thread_local uintptr_t t_stackTop;
uintptr_t hs_current_stack_top(void) { return t_stackTop; }
void hs_register_current_thread(void) {
#if defined(__linux__)
    pthread_attr_t a;
    if (pthread_getattr_np(pthread_self(), &a) == 0) {
        void* lo;
        size_t size;
        if (pthread_attr_getstack(&a, &lo, &size) == 0) t_stackTop = (uintptr_t)lo + size;
        pthread_attr_destroy(&a);
    }
#endif
    pthread_mutex_lock(&g_regLock);
    if (g_threadCount < 64) g_threads[g_threadCount++] = pthread_self();
    pthread_mutex_unlock(&g_regLock);
}
void hs_dump_all_threads(int sig) {
#if defined(__linux__)
    for (int i = 0; i < g_threadCount; i++)
        if (!pthread_equal(g_threads[i], pthread_self())) pthread_kill(g_threads[i], sig);
#else
    (void)sig;
#endif
}

#if !defined(__linux__)
// Game thread stacks on the EE: real RAM, one fixed size. ps2sdk's pthread glue
// allocates the stack itself (it ignores pthread_attr_setstack), so each thread
// paints the unused part of its own stack below where it starts, and the memory
// report scans for how deep it has gone. Entries outlive their threads (the
// game's three threads live as long as the process).
constexpr size_t kEeThreadStack = 64 * 1024;  // both towns: deepest use 16 KiB, the painting margin (PORTING_LOG)
constexpr uint8_t kStackFill = 0xA5;
constexpr int kMaxStacks = 16;
constexpr size_t kPaintMargin = 16 * 1024;  // unpainted: below the start, the glue's own frames
struct EeStack { uint8_t* base; size_t size, painted; int tid; };
EeStack g_stacks[kMaxStacks];
int g_nStacks;
int g_mainStack = -1;
size_t g_mainDeepest;

// Total bytes in game thread stacks, and the deepest any of them has been used.
void hs_ee_stack_usage(size_t* total, size_t* deepest) {
    *total = *deepest = 0;
    for (int i = 0; i < g_nStacks; i++) {
        size_t untouched = 0;  // stacks grow down: count the pattern from the bottom
        while (untouched < g_stacks[i].painted && g_stacks[i].base[untouched] == kStackFill) untouched++;
        if (i == g_mainStack) {  // the main thread's: reported on its own (it is not one of the game's threads)
            g_mainDeepest = g_stacks[i].size - untouched;
            continue;
        }
        *total += g_stacks[i].size;
        size_t used = g_stacks[i].size - untouched;  // includes the unpainted margin: a slight overestimate
        if (used > *deepest) *deepest = used;
    }
}

// Runs first on the new thread: the kernel knows its stack's bounds; everything
// from the bottom up to a margin below here is unused, so paint it.
static void paint_own_stack();
// The main thread's stack: its bounds come from the kernel as for any thread.
// Measured because it sits right above the heap's top (backend/ps2/memory.cpp,
// kRetailTop): past its 128 KiB it would write into the heap.
extern "C" void hs_ee_paint_main_stack(void) {
    int before = g_nStacks;
    paint_own_stack();
    if (g_nStacks > before) {
        g_mainStack = before;
        hs_log("main thread stack: %u KiB at %p", (unsigned)(g_stacks[before].size >> 10), g_stacks[before].base);
    }
}
extern "C" size_t hs_ee_main_stack_deepest(void) { return g_mainDeepest; }
// The calling thread's kernel id, found by its stack pointer in the stacks painted
// at each thread's start: GetThreadId is a system call, and every lock, critical
// section and thread-id check made one (3% of a fight, with the C library's
// thread-local lookup over it; PORTING_LOG, 2026-12-04). A thread whose stack isn't
// listed asks the kernel.
static int ee_tid() {
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    for (int i = 0, n = g_nStacks; i < n; i++)
        if (sp - (uintptr_t)g_stacks[i].base < g_stacks[i].size) return g_stacks[i].tid;
    return GetThreadId();
}
static void paint_own_stack() {
    ee_thread_status_t st;
    if (ReferThreadStatus(GetThreadId(), &st) < 0 || !st.stack || st.stack_size <= 0) return;
    volatile uint8_t here;
    uint8_t* base = (uint8_t*)st.stack;
    uint8_t* top = (uint8_t*)&here - kPaintMargin;
    if (top <= base || top > base + st.stack_size || g_nStacks >= kMaxStacks) return;
    memset(base, kStackFill, (size_t)(top - base));
    // A dead thread's stack can be handed to a new one: its entry is reused, emptied
    // first (size 0 matches nothing) so ee_tid never sees it half written.
    for (int i = 0; i < g_nStacks; i++)
        if (base < g_stacks[i].base + g_stacks[i].size && g_stacks[i].base < base + st.stack_size) {
            g_stacks[i].size = 0;
            g_stacks[i].base = base;
            g_stacks[i].painted = (size_t)(top - base);
            g_stacks[i].tid = GetThreadId();
            g_stacks[i].size = (size_t)st.stack_size;
            return;
        }
    g_stacks[g_nStacks] = {base, (size_t)st.stack_size, (size_t)(top - base), GetThreadId()};
    g_nStacks++;
}
#endif
static void* trampoline(void* p) {
#if !defined(__linux__)
    paint_own_stack();
#endif
    hs_register_current_thread();
    hs_thread* t = (hs_thread*)p;
    t->fn(t->arg);
    return nullptr;
}

hs_thread* hs_thread_start(void (*fn)(void*), void* arg, uint32_t stackSize) {
    hs_thread* t = new hs_thread{{}, fn, arg};
    pthread_attr_t a;
    pthread_attr_init(&a);
#if defined(__linux__)
    if (stackSize) pthread_attr_setstacksize(&a, stackSize < 65536 ? 65536 : stackSize);
#else
    // Windows stack sizes are virtual reservations the game asks for freely
    // (megabytes); on the EE a stack is real RAM, so every thread gets the same
    // fixed size (kEeThreadStack; its use is measured by paint_own_stack).
    (void)stackSize;
    pthread_attr_setstacksize(&a, kEeThreadStack);
#endif
    int rc = pthread_create(&t->t, &a, trampoline, t);
    pthread_attr_destroy(&a);
    if (rc != 0) { delete t; return nullptr; }
    return t;
}
void hs_thread_detach(hs_thread* t) { pthread_detach(t->t); }
void hs_thread_exit(void) { pthread_exit(nullptr); }

#if defined(__linux__)
int hs_thread_native_self(void) { return -1; }
void hs_thread_raise(int, int) {}
#else
int hs_thread_native_self(void) { return GetThreadId(); }
// The game's main thread runs at priority 1 (main.cpp records it) and every
// thread the port starts at 60, below it: those run only while the main thread
// waits. A raised thread goes above the main thread (Windows' above-normal
// over a normal main thread): 1 - levels, at most 0, the top.
extern "C" { int hs_ps2_main_priority = -1; }
void hs_thread_raise(int native, int levels) {
    int base = hs_ps2_main_priority;
    if (native < 0 || levels <= 0 || base < 0) return;
    int prio = base - levels;
    if (prio < 0) prio = 0;
    ChangeThreadPriority(native, prio);
    hs_log("thread %d raised to priority %d (main thread %d)", native, prio, base);
}
#endif

#if !defined(__linux__)
uint32_t hs_thread_id(void) { return (uint32_t)(ee_tid() + 1) * 4; }  // Windows thread ids are multiples of 4
#else
uint32_t hs_thread_id(void) {
    static std::atomic<uint32_t> next{1};
    thread_local uint32_t id = 0;
    if (!id) id = next++ * 4;  // Windows thread ids are multiples of 4
    return id;
}
#endif

}  // extern "C"
