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
void *sceLibcMspaceCreate(const char *name, void *base, size_t capacity, unsigned int flag);
void *sceLibcMspaceMalloc(void *msp, size_t size);
int sceLibcMspaceFree(void *msp, void *ptr);
int sceLibcMspaceMallocStatsFast(void *msp, void *stats);
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}

namespace {
// ponytail: fixed 96 MiB out of the ~227 MiB of flexible memory left in a level (64 MiB ran out on a 27 MB texture,
// 2026-11-22); size it from the mods if a merge ever needs more.
constexpr size_t kHeapSize = 96u << 20;
std::atomic<void *> g_msp{nullptr};
std::atomic<char *> g_base{nullptr};

void *allocate(size_t n) {
    if (!n) n = 1;
    if (void *m = g_msp.load(std::memory_order_acquire))
        if (void *p = sceLibcMspaceMalloc(m, n)) return p;
    return std::malloc(n);
}

void release(void *p) {
    if (!p) return;
    char *base = g_base.load(std::memory_order_acquire);
    if (base && static_cast<char *>(p) >= base && static_cast<char *>(p) < base + kHeapSize)
        sceLibcMspaceFree(g_msp.load(std::memory_order_relaxed), p);
    else
        std::free(p);
}
} // namespace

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
