// harvest.mm — runtime string harvester (no jailbreak needed).
// When Powersoft.dylib runs in the same process, its encrypted strings are
// decrypted into heap memory at runtime. This scanner walks the app's own
// readable memory regions (vm_region + vm_read_overwrite, fail-skip on any
// unreadable page), extracts printable ASCII runs, and keeps the ones that
// look like game/reflection identifiers. Results go to
// Documents/tsunde_harvest.log — read them with Filza / file sharing, or
// watch the PC panel once it is re-enabled.
#import <Foundation/Foundation.h>
#include <mach/mach.h>
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>

static const char* kKeys[] = {
    "ShowEntity", "ShowMonster", "LogicFighter", "LogicBattleManager", "BattleManager",
    "m_dic", "m_Dic", "m_Hp", "m_HP", "m_LocalPlayer", "m_EntityCamp", "m_bSameCamp",
    "m_vCachePosition", "m_bCanSight", "m_SkillComp", "m_CoolDown", "m_HeroName",
    "WorldToScreen", "WorldToViewport", "get_mainCamera", "allCameras", "fieldOfView",
    "Assembly-CSharp", "UnityFramework", "startAntiCheat", "Camera", "Transform",
    "get_Instance", "Instance", "m_Local", "Monster", "HeroId", "CoolTime",
    "http://", "https://", "ws://", "wss://", "://", ".com", ".gg", ".net", ".io",
    "/api", "validate", "license", "device_id", "accountId", "zoneId",
};
static const int kKeyCount = (int)(sizeof(kKeys) / sizeof(kKeys[0]));

static bool key_match(const char* s, int len) {
    for (int i = 0; i < kKeyCount; ++i) {
        int kl = (int)strlen(kKeys[i]);
        if (kl > len) continue;
        for (int j = 0; j + kl <= len; ++j) {
            if (memcmp(s + j, kKeys[i], (size_t)kl) == 0) return true;
        }
    }
    return false;
}

static bool printable(char c) { return c >= 0x20 && c < 0x7f; }

static FILE* harvest_fp(void) {
    static FILE* fp = NULL;
    if (fp) return fp;
    NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    NSString* path = (dirs.count > 0)
        ? [dirs[0] stringByAppendingPathComponent:@"tsunde_harvest.log"]
        : @"/tmp/tsunde_harvest.log";
    fp = fopen([path UTF8String], "a");
    return fp;
}

static char g_seen[8192][96];
static int g_seen_n = 0;

static void emit(const char* s, int len, unsigned long long at) {
    if (len < 6 || len >= 95) return;
    char buf[96];
    memcpy(buf, s, (size_t)len);
    buf[len] = 0;
    for (int i = 0; i < g_seen_n; ++i) if (strcmp(g_seen[i], buf) == 0) return;
    if (g_seen_n >= 8192) return;
    strcpy(g_seen[g_seen_n++], buf);
    FILE* fp = harvest_fp();
    if (fp) { fprintf(fp, "HARVEST 0x%llx %s\n", at, buf); fflush(fp); }
}

static void scan_buffer(const unsigned char* buf, size_t len, unsigned long long base) {
    size_t run_start = 0;
    bool in_run = false;
    for (size_t i = 0; i <= len; ++i) {
        bool p = (i < len) && printable((char)buf[i]);
        if (p && !in_run) { run_start = i; in_run = true; }
        if (!p && in_run) {
            size_t rl = i - run_start;
            if (rl >= 6 && rl <= 94 && key_match((const char*)buf + run_start, (int)rl))
                emit((const char*)buf + run_start, (int)rl, base + run_start);
            in_run = false;
        }
    }
}

static void harvest_once(void) {
    FILE* fp = harvest_fp();
    if (fp) { fprintf(fp, "=== harvest scan pid=%d ===\n", (int)getpid()); fflush(fp); }
    vm_address_t addr = 0;
    static unsigned char chunk[1 << 20];
    long budget = 256L * 1024 * 1024;  // total bytes cap per scan
    int regions = 0;
    while (budget > 0 && regions++ < 4096) {
        mach_msg_type_number_t icount = VM_REGION_BASIC_INFO_COUNT_64;
        vm_region_basic_info_data_64_t info;
        vm_size_t size = 0;
        mach_port_t obj_name = MACH_PORT_NULL;
        kern_return_t kr = vm_region_64(mach_task_self(), &addr, &size, VM_REGION_BASIC_INFO_64,
                                        (vm_region_info_t)&info, &icount, &obj_name);
        if (kr != KERN_SUCCESS || size == 0) break;
        bool readable = (info.protection & VM_PROT_READ) != 0;
        if (readable) {
            vm_address_t off = 0;
            while (off < size && budget > 0) {
                vm_size_t want = size - off;
                if (want > sizeof(chunk)) want = sizeof(chunk);
                vm_size_t got = 0;
                kern_return_t r = vm_read_overwrite(mach_task_self(), addr + off, want,
                                                    (vm_address_t)chunk, &got);
                if (r == KERN_SUCCESS && got > 0) {
                    scan_buffer(chunk, (size_t)got, (unsigned long long)(addr + off));
                    budget -= (long)got;
                    off += got;
                } else {
                    break;  // unreadable page: skip rest of region (fail-closed)
                }
            }
        }
        addr += size;
    }
    if (fp) { fprintf(fp, "=== harvest done total=%d ===\n", g_seen_n); fflush(fp); }
}

static void* harvest_thread(void* arg) {
    (void)arg;
    sleep(12);  // let the other dylib decrypt its strings first
    harvest_once();
    for (;;) {
        sleep(120);
        harvest_once();
    }
    return NULL;
}

extern "C" void ts_harvest_start(void) {
    static int started = 0;
    if (started) return;
    started = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, harvest_thread, NULL) == 0) pthread_detach(th);
}
