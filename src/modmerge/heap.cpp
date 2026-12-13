// SPDX-License-Identifier: GPL-3.0-or-later
// A heap of the plugin's own for every C++ allocation of the PRX. The game's libc heap is about 13 MiB and nearly full
// in a level (lu dans le log, 2026-11-22: "system 13712 KiB (max 13712), in use 12075 KiB (max 13668)" during the EBX
// check): game_textures then got a null malloc and crashed. Once mm_heap_init has run, operator new takes from an
// mspace on flexible memory; before that, and when the mspace is full, from libc. operator delete tells them apart by
// address. libc++.a's operators are weak, so these replace them in the whole PRX.
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

extern "C" {
int sceKernelMapFlexibleMemory(void **addr, size_t len, int prot, int flags);
int sceKernelMunmap(void *addr, size_t len);
void *sceLibcMspaceCreate(const char *name, void *base, size_t capacity, unsigned int flag);
void *sceLibcMspaceMalloc(void *msp, size_t size);
int sceLibcMspaceFree(void *msp, void *ptr);
int sceLibcMspaceMallocStatsFast(void *msp, void *stats);
void scePthreadYield(void); // a waiting thread lets the lock's holder run: it may be on the same core
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}

namespace {
// ponytail: fixed 96 MiB for the small blocks out of the ~227 MiB of flexible memory left in a level (64 MiB ran out on a 27 MB texture,
// 2026-11-22); size it from the mods if a merge ever needs more.
constexpr size_t kHeapSize = 96u << 20;
std::atomic<void *> g_msp{nullptr};
std::atomic<char *> g_base{nullptr};

// Big blocks (a texture's whole data) get a flexible mapping of their own, given back when freed: in the mspace they
// failed beside 29 MiB in use (a 13.6 MB texture, std::bad_alloc with a 74 MiB peak in 96, 2026-11-22).
constexpr size_t kBigBlock = 4u << 20, kPage = 16u << 10, kBigSlots = 96; // 6 merge threads, a few each
struct Big {
    void *p;
    size_t len;
};
Big g_big[kBigSlots];
std::atomic_flag g_big_lock = ATOMIC_FLAG_INIT;

struct BigLock {
    BigLock() { while (g_big_lock.test_and_set(std::memory_order_acquire)) scePthreadYield(); }
    ~BigLock() { g_big_lock.clear(std::memory_order_release); }
};

// The merge's workers (mm::parallel) allocate at once: the mspace is created with flag 0 and its locking is not known, so
// it is taken under a lock of its own.
std::atomic_flag g_msp_lock = ATOMIC_FLAG_INIT;
struct MspLock {
    MspLock() { while (g_msp_lock.test_and_set(std::memory_order_acquire)) scePthreadYield(); }
    ~MspLock() { g_msp_lock.clear(std::memory_order_release); }
};
void *msp_malloc(void *m, size_t n) {
    MspLock lock;
    return sceLibcMspaceMalloc(m, n);
}
void msp_free(void *m, void *p) {
    MspLock lock;
    sceLibcMspaceFree(m, p);
}

void *map_big(size_t n) {
    const size_t len = (n + kPage - 1) & ~(kPage - 1);
    BigLock lock;
    for (auto &b : g_big) {
        if (b.p) continue;
        void *p = nullptr;
        if (sceKernelMapFlexibleMemory(&p, len, 0x03 /* CPU read | write */, 0) != 0 || !p) return nullptr;
        b = {p, len};
        return p;
    }
    return nullptr; // every slot taken: the mspace serves it
}

bool unmap_big(void *p) {
    BigLock lock;
    for (auto &b : g_big)
        if (b.p == p) {
            sceKernelMunmap(b.p, b.len);
            b = {};
            return true;
        }
    return false;
}

// Overflow arenas, mapped when the heap is full and given back by mm_heap_trim once empty: a big custom map peaked past
// the 96 MiB with what the other mods' merge left in use (Skate3Improved, std::bad_alloc, 2026-11-23), and the game
// needs that flexible memory back in a level. Each counts its live blocks, so trim knows it is empty.
constexpr size_t kExtraSize = 64u << 20, kExtraSlots = 2;
struct Extra {
    char *base;
    void *msp;
    size_t live;
};
Extra g_extra[kExtraSlots];

void *extra_malloc(size_t n) {
    BigLock lock;
    for (auto &e : g_extra) {
        if (!e.msp) {
            void *base = nullptr;
            if (sceKernelMapFlexibleMemory(&base, kExtraSize, 0x03 /* CPU read | write */, 0) != 0 || !base) return nullptr;
            void *msp = sceLibcMspaceCreate("OrbiSkate merge+", base, kExtraSize, 0);
            if (!msp) {
                sceKernelMunmap(base, kExtraSize);
                return nullptr;
            }
            e = {static_cast<char *>(base), msp, 0};
            rs_log("OrbiSkate: modmerge: heap full, %zu MiB more at %p", kExtraSize >> 20, base);
        }
        if (void *p = sceLibcMspaceMalloc(e.msp, n)) {
            ++e.live;
            return p;
        }
    }
    return nullptr;
}

bool extra_free(void *p) {
    BigLock lock;
    for (auto &e : g_extra)
        if (e.msp && static_cast<char *>(p) >= e.base && static_cast<char *>(p) < e.base + kExtraSize) {
            sceLibcMspaceFree(e.msp, p);
            --e.live;
            return true;
        }
    return false;
}

// From this heap only (null before mm_heap_init or when it is full).
void *heap_only(size_t n) {
    void *m = g_msp.load(std::memory_order_acquire);
    if (!m) return nullptr;
    if (n >= kBigBlock)
        if (void *p = map_big(n)) return p;
    if (void *p = msp_malloc(m, n)) return p;
    return extra_malloc(n);
}

void *allocate(size_t n) {
    if (!n) n = 1;
    if (void *p = heap_only(n)) return p;
    return std::malloc(n);
}

// Whether p lies in this heap (mspace, an overflow arena or a big block), not libc's.
bool in_heap(const void *p) {
    const char *c = static_cast<const char *>(p), *base = g_base.load(std::memory_order_acquire);
    if (base && c >= base && c < base + kHeapSize) return true;
    BigLock lock;
    for (const auto &e : g_extra)
        if (e.msp && c >= e.base && c < e.base + kExtraSize) return true;
    for (const auto &b : g_big)
        if (b.p && c >= static_cast<const char *>(b.p) && c < static_cast<const char *>(b.p) + b.len) return true;
    return false;
}

void release(void *p) {
    if (!p) return;
    char *base = g_base.load(std::memory_order_acquire);
    if (base && static_cast<char *>(p) >= base && static_cast<char *>(p) < base + kHeapSize)
        msp_free(g_msp.load(std::memory_order_relaxed), p);
    else if (!unmap_big(p) && !extra_free(p))
        std::free(p);
}
} // namespace

// ReSkate's plugin_vm.cpp allocates the Luau VMs with std::realloc / std::free; it is built with -Drealloc=mm_realloc
// -Dfree=mm_free so they live here and not in the game's libc heap. Each block carries its size ahead of it, for the copy
// a move needs. Never libc: a full heap is the VM's out of memory, not the game's. A pointer outside this heap is
// luau_compile's bytecode (libc malloc), given back to libc.
constexpr size_t kHead = 16; // keeps the block 16-aligned
extern "C" void *mm_realloc(void *p, size_t n) {
    if (p && !in_heap(p)) return std::realloc(p, n);
    char *q = static_cast<char *>(heap_only(n + kHead));
    if (!q) return nullptr;
    *reinterpret_cast<size_t *>(q) = n;
    if (p) {
        char *old = static_cast<char *>(p) - kHead;
        const size_t had = *reinterpret_cast<size_t *>(old);
        std::memcpy(q + kHead, p, had < n ? had : n);
        release(old);
    }
    return q + kHead;
}

extern "C" void mm_free(void *p) {
    if (!p) return;
    if (in_heap(p)) release(static_cast<char *>(p) - kHead);
    else std::free(p);
}

// Called once, on the game thread, before the merge starts its own thread.
extern "C" bool mm_heap_init(void) {
    if (g_msp.load()) return true;
    void *base = nullptr;
    const int r = sceKernelMapFlexibleMemory(&base, kHeapSize, 0x03 /* CPU read | write */, 0);
    if (r != 0 || !base) {
        rs_log("OrbiSkate: modmerge: heap: map %zu MiB of flexible memory failed rc 0x%08X, staying on libc",
               kHeapSize >> 20, (unsigned)r);
        return false;
    }
    void *msp = sceLibcMspaceCreate("OrbiSkate merge", base, kHeapSize, 0);
    if (!msp) {
        rs_log("OrbiSkate: modmerge: heap: sceLibcMspaceCreate failed, staying on libc");
        return false;
    }
    g_base.store(static_cast<char *>(base), std::memory_order_release);
    g_msp.store(msp, std::memory_order_release);
    rs_log("OrbiSkate: modmerge: heap: %zu MiB at %p", kHeapSize >> 20, base);
    return true;
}

// Gives back the overflow arenas nothing uses any more. Called when the merge is done.
extern "C" void mm_heap_trim(void) {
    BigLock lock;
    for (auto &e : g_extra) {
        if (!e.msp) continue;
        if (e.live) {
            rs_log("OrbiSkate: modmerge: heap: %zu blocks still in the arena at %p, kept", e.live, e.base);
            continue;
        }
        sceKernelMunmap(e.base, kExtraSize);
        rs_log("OrbiSkate: modmerge: heap: arena at %p given back", e.base);
        e = {};
    }
}

// Same SceLibcMallocManagedSize as malloc_stats_fast: max/current system, max/current in use. False without a heap.
extern "C" bool mm_heap_stats(unsigned long long out[4]) {
    void *m = g_msp.load(std::memory_order_acquire);
    if (!m) return false;
    alignas(8) unsigned char raw[256] = {};
    raw[0] = 40;
    raw[2] = 1;
    if (sceLibcMspaceMallocStatsFast(m, raw) != 0) return false;
    std::memcpy(out, raw + 8, 4 * sizeof *out);
    return true;
}

void *operator new(size_t n) {
    if (void *p = allocate(n)) return p;
    throw std::bad_alloc();
}
void *operator new[](size_t n) { return ::operator new(n); }
void *operator new(size_t n, const std::nothrow_t &) noexcept { return allocate(n); }
void *operator new[](size_t n, const std::nothrow_t &) noexcept { return allocate(n); }
void operator delete(void *p) noexcept { release(p); }
void operator delete[](void *p) noexcept { release(p); }
void operator delete(void *p, size_t) noexcept { release(p); }
void operator delete[](void *p, size_t) noexcept { release(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { release(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { release(p); }
