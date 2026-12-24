// hooks.cpp — memory access, pattern scan, inline patch helpers (arm64 iOS).
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <libkern/OSCacheControl.h>
#include <string.h>
#include <stdint.h>

#include "../core/ps_pattern.h"
#include "offsets.h"
#include "ts_api.h"
#include "il2cpp_bridge.h"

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

// ---------------------------------------------------------------------------
// Game bridge. Offsets are FILL values from ios/offsets.h; while they are zero
// the engine stays not-ready and nothing touches the game.
// ---------------------------------------------------------------------------
#include "../core/ps_runtime.h"

namespace {

template <typename T>
inline bool rd(unsigned long long addr, T* out) {
    if (!addr || !out) return false;
    return ts_read_mem(addr, out, sizeof(T)) == (long)sizeof(T);
}

inline bool bridge_ready() {
    // Explicit returns keep the check readable while offsets are still FILL zeros.
    if (!ts::off::kOffViewMatrix) return false;
    if (!ts::off::kOffEntityList) return false;
    if (!ts::off::kOffEntityCount) return false;
    if (!ts::off::kOffEntStride) return false;
    if (!ts::off::kOffEntPosX) return false;
    if (!ts::off::kOffEntHp) return false;
    if (!ts::off::kOffEntTeam) return false;
    if (!ts::off::kOffLocalHero) return false;
    return true;
}

void bridge_fill_entities(unsigned long long base, ps::Engine* eng) {
    unsigned long long list_addr = 0;
    int count = 0;
    if (!rd(base + ts::off::kOffEntityList, &list_addr) || !list_addr) return;
    if (!rd(base + ts::off::kOffEntityCount, &count) || count <= 0) return;
    if (count > ps::MAX_ENTITIES) count = ps::MAX_ENTITIES;
    int out = 0;
    for (int i = 0; i < count; ++i) {
        unsigned long long ent = list_addr + (unsigned long long)i * ts::off::kOffEntStride;
        ps::Entity e;
        memset(&e, 0, sizeof(e));
        if (!rd(ent + ts::off::kOffEntPosX, &e.feet[0])) continue;
        if (!rd(ent + ts::off::kOffEntPosY, &e.feet[1])) continue;
        if (!rd(ent + ts::off::kOffEntPosZ, &e.feet[2])) continue;
        if (!rd(ent + ts::off::kOffEntHp, &e.hp)) continue;
        if (!rd(ent + ts::off::kOffEntTeam, &e.team)) continue;
        if (ts::off::kOffEntMaxHp) rd(ent + ts::off::kOffEntMaxHp, &e.max_hp);
        if (ts::off::kOffEntHeroId) rd(ent + ts::off::kOffEntHeroId, &e.hero_id);
        if (ts::off::kOffEntVisible) {
            unsigned char vis = 0;
            if (rd(ent + ts::off::kOffEntVisible, &vis)) e.visible = vis != 0;
        }
        float head_h = 1.8f;
        if (ts::off::kOffEntHeadZ) {
            float h = 0.0f;
            if (rd(ent + ts::off::kOffEntHeadZ, &h) && h > 0.1f && h < 10.0f) head_h = h;
        }
        e.head[0] = e.feet[0];
        e.head[1] = e.feet[1];
        e.head[2] = e.feet[2] + head_h;
        e.valid = true;
        if (!e.max_hp) e.max_hp = e.hp > 0 ? e.hp : 1;
        if (e.hero_id > 0 && e.hero_id <= ps::HERO_COUNT) {
            const char* nm = ps::hero_defs()[e.hero_id - 1].name;
            strncpy(e.name, nm, ps::ENTITY_NAME_LEN - 1);
        }
        eng->ents[out++] = e;
    }
    eng->ent_count = out;
}

} // namespace

extern "C" void ts_assist_start(void) {
    // Arm live il2cpp reflection; falls back to static offsets when filled.
    if (ts_il2cpp_init()) {
        ps::runtime()->eng.image_base = ts_find_image_base(ts::off::kGameImage);
        ts_il2cpp_report();
    }
}

extern "C" void ts_game_update(float dt) {
    (void)dt;
    ps::Runtime* rt = ps::runtime();
    // Live path: UnityFramework exports resolve as soon as Unity loads the game.
    if (!ts_il2cpp_ready() && ts_il2cpp_init())
        ts_il2cpp_report();
    if (ts_il2cpp_ready()) {
        ts_il2cpp_update(&rt->eng);
        return;
    }
    if (!bridge_ready()) { rt->eng.game_ready = false; return; }
    unsigned long long base = rt->eng.image_base;
    if (!base) base = ts_find_image_base(ts::off::kGameImage);
    if (!base) { rt->eng.game_ready = false; return; }
    rt->eng.image_base = base;

    float view[16];
    if (!rd(base + ts::off::kOffViewMatrix, view)) { rt->eng.game_ready = false; return; }
    memcpy(rt->eng.view, view, sizeof(view));
    rt->eng.view_layout = ts::off::kViewMatrixLayout;

    unsigned long long local = 0;
    if (rd(base + ts::off::kOffLocalHero, &local) && local) {
        float lx = 0.0f, ly = 0.0f, lz = 0.0f;
        if (rd(local + ts::off::kOffLocalPosX, &lx) &&
            rd(local + ts::off::kOffLocalPosY, &ly) &&
            rd(local + ts::off::kOffLocalPosZ, &lz)) {
            rt->eng.local[0] = lx;
            rt->eng.local[1] = ly;
            rt->eng.local[2] = lz;
        }
    }
    bridge_fill_entities(base, &rt->eng);
    rt->eng.game_ready = rt->eng.ent_count > 0;
}
