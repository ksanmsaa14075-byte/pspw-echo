// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Main module (eboot.bin): base = address of its first segment (PT_LOAD vaddr 0).
uintptr_t g_base;
uintptr_t g_seg_end; // end of the highest segment
uint64_t g_t0_us;    // sceKernelGetProcessTime() at plugin_load
int find_main_module(void) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, sizeof(handles) / sizeof(handles[0]), &count) != 0) {
        rs_log("OrbiSkate: sceKernelGetModuleList failed");
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0)
            continue;
        rs_log("OrbiSkate: module %zu '%s' seg0=%p", i, info.name, info.segmentInfo[0].address);
        if (strcmp(info.name, "eboot.bin") != 0)
            continue;
        g_base = (uintptr_t)info.segmentInfo[0].address;
        for (uint32_t s = 0; s < info.segmentCount && s < 4; s++) {
            uintptr_t end = (uintptr_t)info.segmentInfo[s].address + info.segmentInfo[s].size;
            rs_log("OrbiSkate:   segment %u: %p size 0x%x prot 0x%x", s, info.segmentInfo[s].address,
                   info.segmentInfo[s].size, info.segmentInfo[s].prot);
            if (end > g_seg_end)
                g_seg_end = end;
        }
        return 1;
    }
    return 0;
}

// True if [addr, addr+len) lies in one mapped, readable region. Never dereferences addr.
// ponytail: check-then-read race (region unmapped in between), fine for module/heap data that stays mapped.
int readable(uintptr_t addr, size_t len, void **start, void **end) {
    void *s = NULL, *e = NULL;
    int32_t prot = 0;
    if (addr == 0 || sceKernelQueryMemoryProtection((void *)addr, &s, &e, &prot) != 0)
        return 0;
    if (!(prot & ORBIS_KERNEL_PROT_CPU_READ) || addr + len > (uintptr_t)e)
        return 0;
    if (start)
        *start = s;
    if (end)
        *end = e;
    return 1;
}

int read_u64(uintptr_t addr, uint64_t *out) {
    if (!readable(addr, sizeof(*out), NULL, NULL))
        return 0;
    *out = *(const volatile uint64_t *)addr;
    return 1;
}

unsigned long elapsed_ms(void) {
    return (unsigned long)((sceKernelGetProcessTime() - g_t0_us) / 1000);
}

// Hex dump of up to n bytes at addr into the log (guarded read).
void dump_bytes(const char *label, uintptr_t addr, size_t n) {
    void *end = NULL;
    if (!readable(addr, 8, NULL, &end)) {
        rs_log("OrbiSkate:   %s 0x%lx: not readable", label, (unsigned long)addr);
        return;
    }
    if (addr + n > (uintptr_t)end)
        n = (uintptr_t)end - addr;
    char hex[128 * 3 + 1];
    if (n > 128)
        n = 128;
    for (size_t k = 0; k < n; k++)
        snprintf(&hex[k * 3], 4, "%02x ", ((const volatile uint8_t *)addr)[k]);
    uint64_t first = *(const volatile uint64_t *)addr;
    rs_log("OrbiSkate:   %s 0x%lx (first word 0x%lx%s): %s", label, (unsigned long)addr, (unsigned long)first,
           (first >= g_base && first < g_seg_end) ? " = IN MAIN MODULE" : "", hex);
}

// Copies the C string at p (guarded) into out; "" when unreadable.
void read_cstr(uint64_t p, char *out, size_t n) {
    void *end = NULL;
    out[0] = 0;
    if (!p || !readable(p, 1, NULL, &end))
        return;
    size_t max = (uintptr_t)end - p < n - 1 ? (uintptr_t)end - p : n - 1;
    size_t i = 0;
    for (; i < max && ((const volatile char *)p)[i]; i++)
        out[i] = ((const volatile char *)p)[i];
    out[i] = 0;
}

uint64_t stall_u8(uint64_t addr) {
    return readable(addr, 1, NULL, NULL) ? *(const volatile uint8_t *)addr : ~0ull;
}
uint64_t stall_u32(uint64_t addr) {
    return readable(addr, 4, NULL, NULL) ? *(const volatile uint32_t *)addr : ~0ull;
}
uint64_t stall_u64(uint64_t addr) {
    uint64_t v = ~0ull;
    read_u64(addr, &v);
    return v;
}

// Count of a native array (u32 at p-4, bit 31 masked), -1 if unreadable or above limit.
int64_t native_count(uint64_t p, uint32_t elem, uint32_t limit) {
    if (!p || !readable(p - 4, 4, NULL, NULL))
        return -1;
    int64_t n = stall_u32(p - 4) & 0x7fffffffu;
    return n <= limit && (!n || readable(p, (size_t)n * elem, NULL, NULL)) ? n : -1;
}

uint64_t ghidra(uint64_t p) { // module pointers shown as Ghidra addresses
    return p >= g_base && p < g_seg_end ? p - g_base + 0x1000000 : p;
}
