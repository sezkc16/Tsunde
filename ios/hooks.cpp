// hooks.cpp — memory access, pattern scan, inline patch helpers (arm64 iOS).
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <libkern/OSCacheControl.h>
#include <string.h>
#include <stdint.h>

#include "../core/ps_pattern.h"
#include "offsets.h"
#include "ts_api.h"

extern "C" unsigned long long ts_find_image_base(const char* image_name) {
    if (!image_name || !image_name[0]) return 0;
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; ++i) {
        const char* nm = _dyld_get_image_name(i);
        if (!nm) continue;
        const char* base = strrchr(nm, '/');
        base = base ? base + 1 : nm;
        if (strcmp(base, image_name) == 0) {
            return (unsigned long long)(uintptr_t)_dyld_get_image_header(i);
        }
    }
    return 0;
}

extern "C" void ts_invalidate_icache(void* addr, unsigned long size) {
    sys_icache_invalidate(addr, (size_t)size);
}

extern "C" long ts_read_mem(unsigned long long addr, void* out, unsigned long size) {
    if (!out || size == 0 || addr == 0) return -1;
    vm_size_t got = 0;
    kern_return_t kr = vm_read_overwrite(
        mach_task_self(), (vm_address_t)addr, (vm_size_t)size,
        (vm_address_t)(uintptr_t)out, &got);
    if (kr != KERN_SUCCESS || got != size) return -2;
    return (long)size;
}

extern "C" long ts_write_mem(unsigned long long addr, const void* src, unsigned long size) {
    if (!src || size == 0 || addr == 0) return -1;
    vm_address_t page = (vm_address_t)(addr & ~(unsigned long long)0x3FFF);
    kern_return_t kr = vm_protect(mach_task_self(), page, (vm_size_t)size, FALSE,
                                  VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
    if (kr != KERN_SUCCESS) return -2;
    memcpy((void*)(uintptr_t)addr, src, size);
    ts_invalidate_icache((void*)(uintptr_t)addr, size);
    return (long)size;
}

// Chunked pattern scan over a mapped region. Chunk buffer is static so the
// scan does not allocate on the hook thread.
static const unsigned long kScanChunk = 1u << 20;
static unsigned char g_scan_buf[kScanChunk + 256];

extern "C" long ts_scan_pattern(unsigned long long base, unsigned long size, const char* pattern) {
    if (!base || size == 0 || !pattern || !pattern[0]) return 0;
    ps::Pattern p = ps::pattern_parse(pattern);
    if (!p.ok) return 0;
    unsigned long step = kScanChunk - (unsigned long)p.len;
    if (step == 0) return 0;
    for (unsigned long off = 0; off + (unsigned long)p.len <= size; ) {
        unsigned long n = size - off;
        if (n > kScanChunk) n = kScanChunk;
        if (ts_read_mem(base + off, g_scan_buf, n) == (long)n) {
            int idx = ps::pattern_scan(p, g_scan_buf, (int)n, 0);
            if (idx >= 0) return (long)(base + off + (unsigned long)idx);
        }
        if (off + n >= size) break;
        off += step;
    }
    return 0;
}

// Inline patch record: original bytes are saved before the first write and
// restore() is the only function that puts them back.
struct TsPatch {
    unsigned long long addr;
    unsigned char orig[16];
    unsigned char patched[16];
    int len;
    int applied;
};

extern "C" int ts_patch_restore(TsPatch* p);

extern "C" int ts_patch_apply(TsPatch* p, unsigned long long addr, const void* bytes, int len) {
    if (!p || !bytes || len <= 0 || len > 16 || addr == 0) return 0;
    if (p->applied) ts_patch_restore(p);
    if (ts_read_mem(addr, p->orig, (unsigned long)len) != (long)len) return 0;
    memcpy(p->patched, bytes, (size_t)len);
    if (ts_write_mem(addr, p->patched, (unsigned long)len) != (long)len) return 0;
    p->addr = addr;
    p->len = len;
    p->applied = 1;
    // readback audit: patched bytes must match what we wrote
    unsigned char check[16];
    if (ts_read_mem(addr, check, (unsigned long)len) != (long)len) return 0;
    if (memcmp(check, p->patched, (size_t)len) != 0) { p->applied = 0; return 0; }
    return 1;
}

extern "C" int ts_patch_restore(TsPatch* p) {
    if (!p || !p->applied || p->len <= 0 || p->len > 16) return 0;
    if (ts_write_mem(p->addr, p->orig, (unsigned long)p->len) != (long)p->len) return 0;
    p->applied = 0;
    return 1;
}
