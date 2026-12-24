// il2cpp_bridge.cpp — live il2cpp reflection bridge into UnityFramework (MLBB).
// The original Powersoft resolves Unity/il2cpp symbols dynamically and reads
// Assembly-CSharp battle classes and fields. This does the same against the
// running game: every class, method and field is resolved by name at runtime.
#include "il2cpp_bridge.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/ps_runtime.h"

namespace {

// ---- il2cpp ABI types (opaque) --------------------------------------------
struct Il2CppObject;
struct Il2CppClass;
struct Il2CppDomain;
struct Il2CppAssembly;
struct Il2CppImage;
struct Il2CppField;
struct Il2CppMethod;
struct Il2CppType;
struct Il2CppReflectionType;

struct Il2CppArray {
    void* klass;
    void* monitor;
    void* bounds;
    uintptr_t max_length;
    // data follows at offset 32 on 64-bit il2cpp
};

struct Il2CppString {
    void* klass;
    void* monitor;
    int32_t length;
    uint16_t chars[1];
};

struct Vec3 {
    float x, y, z;
};

struct Mat4 {
    float m[16];              // Unity column-major: element(row,col) = m[row + col*4]
};

// ---- resolved exports ------------------------------------------------------
struct Bridge {
    bool tried;
    bool ready;
    void* handle;

    Il2CppDomain* (*domain_get)(void);
    const Il2CppAssembly** (*domain_get_assemblies)(const Il2CppDomain*, size_t*);
    const Il2CppImage* (*assembly_get_image)(const Il2CppAssembly*);
    const char* (*image_get_name)(const Il2CppImage*);
    Il2CppClass* (*class_from_name)(const Il2CppImage*, const char*, const char*);
    size_t (*class_get_field_count)(const Il2CppClass*);
    const Il2CppField* (*class_get_fields)(const Il2CppClass*, void**);
    const char* (*field_get_name)(const Il2CppField*);
    size_t (*field_get_offset)(const Il2CppField*);
    const Il2CppMethod* (*class_get_method_from_name)(Il2CppClass*, const char*, int);
    size_t (*image_get_class_count)(const Il2CppImage*);
    Il2CppClass* (*image_get_class)(const Il2CppImage*, size_t);
    const char* (*class_get_name)(const Il2CppClass*);
    const Il2CppType* (*class_get_type)(Il2CppClass*);
    Il2CppReflectionType* (*type_get_object)(const Il2CppType*);
    Il2CppObject* (*runtime_invoke)(const Il2CppMethod*, void*, void**, void**);
    Il2CppObject* (*object_new)(Il2CppClass*);
};

Bridge g_b = {};

// ---- logging ---------------------------------------------------------------
static char g_log[32768];
static int g_log_len = 0;

void blog(const char* fmt, ...) {
    int room = (int)sizeof(g_log) - g_log_len - 1;
    if (room <= 1) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_log + g_log_len, (size_t)room, fmt, ap);
    va_end(ap);
    if (n > 0) {
        g_log_len += n;
        if (g_log_len >= (int)sizeof(g_log)) g_log_len = (int)sizeof(g_log) - 1;
    }
}

// ---- small helpers ---------------------------------------------------------
static bool str_has(const char* hay, const char* needle) {
    return hay && needle && strstr(hay, needle) != NULL;
}

template <typename T>
static void* sym(const char* name, T* out) {
    *out = (T)dlsym(g_b.handle, name);
    return (void*)*out;
}

static const Il2CppField* class_field(Il2CppClass* k, const char* name, size_t* off) {
    if (!k || !name || !g_b.class_get_field_count || !g_b.class_get_fields ||
        !g_b.field_get_name || !g_b.field_get_offset) return NULL;
    size_t n = g_b.class_get_field_count(k);
    if (n == 0 || n > 256) return NULL;
    const Il2CppField* fields = g_b.class_get_fields(k, NULL);
    if (!fields) return NULL;
    // FieldInfo is 8 bytes on 64-bit il2cpp; stride by pointer size and pass
    // each opaque entry straight back to the il2cpp accessors.
    size_t stride = sizeof(void*);
    for (size_t i = 0; i < n; ++i) {
        const Il2CppField* f = (const Il2CppField*)((const char*)fields + i * stride);
        const char* fn = g_b.field_get_name(f);
        if (fn && strcmp(fn, name) == 0) {
            if (off) *off = g_b.field_get_offset(f);
            return f;
        }
    }
    return NULL;
}

static bool span_read(const void* base, size_t off, void* out, size_t n) {
    if (!base || !out || n == 0) return false;
    memcpy(out, (const char*)base + off, n);
    return true;
}

static bool obj_read(const void* base, size_t off, Il2CppObject** out) {
    Il2CppObject* p = NULL;
    if (!span_read(base, off, &p, sizeof(p))) return false;
    *out = p;
    return p != NULL;
}

// Boxed primitive/struct payload in il2cpp sits right after {klass, monitor}.
static const size_t kBoxHeader = 16;

static bool invoke_vec3(const Il2CppMethod* m, Il2CppObject* obj, Vec3* out) {
    if (!m || !out || !g_b.runtime_invoke) return false;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, NULL, &exc);
    if (exc || !r) return false;
    memcpy(out, (const char*)r + kBoxHeader, sizeof(Vec3));
    return true;
}

static bool invoke_mat4(const Il2CppMethod* m, Il2CppObject* obj, Mat4* out) {
    if (!m || !out || !g_b.runtime_invoke) return false;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, NULL, &exc);
    if (exc || !r) return false;
    memcpy(out, (const char*)r + kBoxHeader, sizeof(Mat4));
    return true;
}

static Il2CppObject* invoke_obj(const Il2CppMethod* m, Il2CppObject* obj, void** args) {
    if (!m || !g_b.runtime_invoke) return NULL;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, args, &exc);
    if (exc) return NULL;
    return r;
}

// ---- bindings discovered at init -------------------------------------------
struct Bindings {
    bool ready;
    const Il2CppImage* asm_csharp;
    const Il2CppImage* core_module;

    Il2CppClass* kCamera;
    Il2CppClass* kTransform;
    Il2CppClass* kComponent;
    Il2CppClass* kObject;
    Il2CppClass* kPlayerClass;
    Il2CppClass* kManagerClass;

    const Il2CppMethod* m_get_main_camera;
    const Il2CppMethod* m_get_proj_matrix;
    const Il2CppMethod* m_get_world_to_cam;
    const Il2CppMethod* m_get_transform;
    const Il2CppMethod* m_get_position;
    const Il2CppMethod* m_find_objects_of_type;

    size_t off_local_player;
    size_t off_hp, off_hp_max, off_hero_id;
    size_t off_hero_name, off_name, off_team_name, off_camp;
    const Il2CppField* f_hp;
    const Il2CppField* f_hp_max;
    const Il2CppField* f_hero_id;
    const Il2CppField* f_hero_name;
    const Il2CppField* f_name;
    const Il2CppField* f_team_name;
    const Il2CppField* f_camp;
    bool has_local_player;
};

Bindings g_k = {};

// ---- init -------------------------------------------------------------------
static bool resolve_exports(void) {
    g_b.handle = dlopen(NULL, RTLD_LAZY);
    if (!g_b.handle) return false;
    void* h2 = dlopen("UnityFramework.framework/UnityFramework", RTLD_LAZY | RTLD_NOLOAD);
    if (h2) g_b.handle = h2;

    if (!sym("il2cpp_domain_get", &g_b.domain_get)) return false;
    if (!sym("il2cpp_domain_get_assemblies", &g_b.domain_get_assemblies)) return false;
    if (!sym("il2cpp_assembly_get_image", &g_b.assembly_get_image)) return false;
    if (!sym("il2cpp_class_from_name", &g_b.class_from_name)) return false;
    if (!sym("il2cpp_class_get_field_count", &g_b.class_get_field_count)) return false;
    if (!sym("il2cpp_class_get_fields", &g_b.class_get_fields)) return false;
    if (!sym("il2cpp_field_get_name", &g_b.field_get_name)) return false;
    if (!sym("il2cpp_field_get_offset", &g_b.field_get_offset)) return false;
    if (!sym("il2cpp_class_get_method_from_name", &g_b.class_get_method_from_name)) return false;
    if (!sym("il2cpp_image_get_class_count", &g_b.image_get_class_count)) return false;
    if (!sym("il2cpp_image_get_class", &g_b.image_get_class)) return false;
    if (!sym("il2cpp_class_get_name", &g_b.class_get_name)) return false;
    if (!sym("il2cpp_class_get_type", &g_b.class_get_type)) return false;
    if (!sym("il2cpp_type_get_object", &g_b.type_get_object)) return false;
    if (!sym("il2cpp_runtime_invoke", &g_b.runtime_invoke)) return false;
    sym("il2cpp_object_new", &g_b.object_new);
    return true;
}

static const Il2CppImage* find_image(const Il2CppDomain* dom, const char* file, const char* shortname) {
    size_t n = 0;
    const Il2CppAssembly** asms = g_b.domain_get_assemblies(dom, &n);
    if (!asms) return NULL;
    for (size_t i = 0; i < n; ++i) {
        const Il2CppImage* img = g_b.assembly_get_image(asms[i]);
        if (!img) continue;
        const char* nm = g_b.image_get_name ? g_b.image_get_name(img) : NULL;
        if (!nm) continue;
        if (strcmp(nm, file) == 0 || strcmp(nm, shortname) == 0) return img;
    }
    return NULL;
}

static bool bind_engine_classes(void) {
    const Il2CppImage* core = g_k.core_module;
    if (!core) return false;
    g_k.kCamera = g_b.class_from_name(core, "UnityEngine", "Camera");
    g_k.kTransform = g_b.class_from_name(core, "UnityEngine", "Transform");
    g_k.kComponent = g_b.class_from_name(core, "UnityEngine", "Component");
    g_k.kObject = g_b.class_from_name(core, "UnityEngine", "Object");
    if (!g_k.kCamera || !g_k.kTransform || !g_k.kComponent || !g_k.kObject) return false;

    g_k.m_get_main_camera = g_b.class_get_method_from_name(g_k.kCamera, "get_main", 0);
    g_k.m_get_proj_matrix = g_b.class_get_method_from_name(g_k.kCamera, "get_projectionMatrix", 0);
    g_k.m_get_world_to_cam = g_b.class_get_method_from_name(g_k.kCamera, "get_worldToCameraMatrix", 0);
    g_k.m_get_position = g_b.class_get_method_from_name(g_k.kTransform, "get_position", 0);
    g_k.m_find_objects_of_type = g_b.class_get_method_from_name(g_k.kObject, "FindObjectsOfType", 1);
    // get_transform is declared on Component; also check Transform itself (it inherits it).
    g_k.m_get_transform = g_b.class_get_method_from_name(g_k.kComponent, "get_transform", 0);
    if (!g_k.m_get_transform)
        g_k.m_get_transform = g_b.class_get_method_from_name(g_k.kTransform, "get_transform", 0);

    blog("unity: Camera=%p Transform=%p Component=%p Object=%p\n",
         (void*)g_k.kCamera, (void*)g_k.kTransform, (void*)g_k.kComponent, (void*)g_k.kObject);
    blog("unity: get_main=%p proj=%p view=%p find=%p get_transform=%p get_pos=%p\n",
         (void*)g_k.m_get_main_camera, (void*)g_k.m_get_proj_matrix,
         (void*)g_k.m_get_world_to_cam, (void*)g_k.m_find_objects_of_type,
         (void*)g_k.m_get_transform, (void*)g_k.m_get_position);
    return g_k.m_get_main_camera && g_k.m_get_proj_matrix && g_k.m_get_world_to_cam &&
           g_k.m_get_transform && g_k.m_get_position && g_k.m_find_objects_of_type;
}

// Scan Assembly-CSharp for fighter/player and battle manager classes.
static bool bind_game_classes(void) {
    if (!g_k.asm_csharp) return false;
    size_t n = g_b.image_get_class_count(g_k.asm_csharp);
    if (n == 0 || n > 40000) return false;
    blog("scan: Assembly-CSharp classes=%zu\n", n);
    Il2CppClass* player = NULL;
    Il2CppClass* manager = NULL;
    int player_score = 0, manager_score = 0;
    for (size_t i = 0; i < n; ++i) {
        Il2CppClass* k = g_b.image_get_class(g_k.asm_csharp, i);
        if (!k) continue;
        const char* cn = g_b.class_get_name(k);
        if (!cn) continue;
        int sc = 0;
        if (strcmp(cn, "LogicFighter") == 0) sc = 100;
        else if (strcmp(cn, "BattlePlayer") == 0) sc = 95;
        else if (str_has(cn, "LogicFighter")) sc = 80;
        else if (str_has(cn, "Fighter") || str_has(cn, "Player")) sc = 20;
        if (sc > 0) {
            size_t o = 0;
            if (class_field(k, "m_Hp", &o) || class_field(k, "m_HpMax", &o)) sc += 40;
            if (class_field(k, "m_Transform", &o) || class_field(k, "m_Obj", &o)) sc += 15;
            if (sc > player_score) { player_score = sc; player = k; }
        }
        if (strcmp(cn, "LogicBattleManager") == 0 || strcmp(cn, "BattleManager") == 0 ||
            str_has(cn, "LogicBattleManager")) {
            size_t o = 0;
            int msc = strcmp(cn, "LogicBattleManager") == 0 ? 90 : 40;
            if (class_field(k, "m_LocalPlayer", &o)) msc = 100;
            if (class_field(k, "m_bSameCampType", &o)) msc += 10;
            if (msc > manager_score) { manager_score = msc; manager = k; }
        }
    }
    if (player) {
        g_k.kPlayerClass = player;
        blog("bound player class=%s score=%d\n", g_b.class_get_name(player), player_score);
    }
    if (manager) {
        g_k.kManagerClass = manager;
        g_k.has_local_player = class_field(manager, "m_LocalPlayer", &g_k.off_local_player) != NULL;
        blog("bound manager class=%s local=%d off=%zu\n", g_b.class_get_name(manager),
             g_k.has_local_player ? 1 : 0, g_k.off_local_player);
    } else {
        blog("manager: no LogicBattleManager with m_LocalPlayer\n");
    }
    if (!player) return false;

    // Field bindings on LogicFighter, names taken from the original dylib's
    // Assembly-CSharp reflection strings (m_Hp, m_HpMax, m_HeroName, m_HeroId,
    // m_szTeamName, m_Name, m_EntityCampType, m_Level, m_bVisible, ...).
    static const char* kHpNames[] = {"m_Hp", "m_iHp", "m_HpNow", "hp", "HP"};
    static const char* kHpMaxNames[] = {"m_HpMax", "m_iHpMax", "m_MaxHp", "mMaxHp", "maxHp"};
    static const char* kHeroIdNames[] = {"m_HeroId", "m_iOriginHeroId", "m_iHeroId", "m_HeroID", "m_uiHeroId"};
    static const char* kHeroNameNames[] = {"m_HeroName", "m_szHeroName", "m_Name", "m_szName", "m_PlayerName"};
    static const char* kTeamNames[] = {"m_szTeamName", "m_TeamName"};
    static const char* kCampNames[] = {"m_EntityCampType", "m_iCampType", "m_CampType", "m_iEntityCampType"};

    for (size_t i = 0; i < sizeof(kHpNames) / sizeof(kHpNames[0]) && !g_k.f_hp; ++i)
        g_k.f_hp = class_field(player, kHpNames[i], &g_k.off_hp);
    for (size_t i = 0; i < sizeof(kHpMaxNames) / sizeof(kHpMaxNames[0]) && !g_k.f_hp_max; ++i)
        g_k.f_hp_max = class_field(player, kHpMaxNames[i], &g_k.off_hp_max);
    for (size_t i = 0; i < sizeof(kHeroIdNames) / sizeof(kHeroIdNames[0]) && !g_k.f_hero_id; ++i)
        g_k.f_hero_id = class_field(player, kHeroIdNames[i], &g_k.off_hero_id);
    for (size_t i = 0; i < sizeof(kHeroNameNames) / sizeof(kHeroNameNames[0]) && !g_k.f_hero_name; ++i)
        g_k.f_hero_name = class_field(player, kHeroNameNames[i], &g_k.off_hero_name);
    for (size_t i = 0; i < sizeof(kTeamNames) / sizeof(kTeamNames[0]) && !g_k.f_team_name; ++i)
        g_k.f_team_name = class_field(player, kTeamNames[i], &g_k.off_team_name);
    for (size_t i = 0; i < sizeof(kCampNames) / sizeof(kCampNames[0]) && !g_k.f_camp; ++i)
        g_k.f_camp = class_field(player, kCampNames[i], &g_k.off_camp);
    g_k.f_name = class_field(player, "m_Name", &g_k.off_name);
    if (!g_k.f_name) g_k.f_name = class_field(player, "m_Na", &g_k.off_name);

    blog("fields: hp=%d(%zu) hpmax=%d(%zu) heroId=%d(%zu) heroName=%d(%zu) team=%d(%zu) camp=%d(%zu)\n",
         g_k.f_hp ? 1 : 0, g_k.off_hp, g_k.f_hp_max ? 1 : 0, g_k.off_hp_max,
         g_k.f_hero_id ? 1 : 0, g_k.off_hero_id, g_k.f_hero_name ? 1 : 0, g_k.off_hero_name,
         g_k.f_team_name ? 1 : 0, g_k.off_team_name, g_k.f_camp ? 1 : 0, g_k.off_camp);

    if (!g_k.f_hp) return false;
    return g_k.m_get_transform != NULL;
}

static void u16_to_utf8(const uint16_t* src, int len, char* dst, int cap) {
    if (!src || !dst || cap <= 0) return;
    int o = 0;
    if (len < 0) len = 0;
    for (int i = 0; i < len && o < cap - 1; ++i) {
        uint16_t c = src[i];
        if (c == 0) break;
        if (c < 0x80) {
            dst[o++] = (char)c;
        } else if (c < 0x800 && o < cap - 2) {
            dst[o++] = (char)(0xC0 | (c >> 6));
            dst[o++] = (char)(0x80 | (c & 0x3F));
        } else if (o < cap - 3) {
            dst[o++] = (char)(0xE0 | (c >> 12));
            dst[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            dst[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    dst[o] = 0;
}

// ---- live camera view-projection -------------------------------------------
static bool camera_vp_into(ps::Engine* eng) {
    Il2CppObject* cam = invoke_obj(g_k.m_get_main_camera, NULL, NULL);
    if (!cam) return false;
    Mat4 proj, view;
    if (!invoke_mat4(g_k.m_get_proj_matrix, cam, &proj)) return false;
    if (!invoke_mat4(g_k.m_get_world_to_cam, cam, &view)) return false;
    // Unity: clip = P * (V * p); both column-major, element(r,c)=m[r + c*4].
    float vp[16];
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k)
                s += proj.m[r + k * 4] * view.m[k + c * 4];
            vp[r + c * 4] = s;
        }
    }
    memcpy(eng->view, vp, sizeof(vp));
    eng->view_layout = ps::MAT_COL_MAJOR_VP;
    return true;
}

static int local_team_camp = -1;

// m_Hp is float in some builds and int in others; pick the sane reading.
static int read_int_field(Il2CppObject* obj, const Il2CppField* f, size_t off) {
    if (!f || !obj) return 0;
    float fv = 0.0f;
    int iv = 0;
    span_read(obj, off, &fv, sizeof(fv));
    if (fv >= 0.0f && fv < 1e6f) return (int)fv;
    span_read(obj, off, &iv, sizeof(iv));
    return iv;
}

static void fill_one_entity(Il2CppObject* obj, const Vec3& pos, bool is_local,
                            int camp, ps::Entity* e) {
    memset(e, 0, sizeof(*e));
    e->valid = true;
    e->hp = read_int_field(obj, g_k.f_hp, g_k.off_hp);
    e->max_hp = g_k.f_hp_max ? read_int_field(obj, g_k.f_hp_max, g_k.off_hp_max) : 0;
    if (e->max_hp <= 0) e->max_hp = e->hp > 0 ? e->hp : 1;
    if (g_k.f_hero_id) span_read(obj, g_k.off_hero_id, &e->hero_id, sizeof(int));
    if (is_local) local_team_camp = camp;
    e->team = is_local ? 0 : (local_team_camp >= 0 && camp == local_team_camp ? 0 : 1);
    e->visible = true;

    e->feet[0] = pos.x;
    e->feet[1] = pos.y;
    e->feet[2] = pos.z;
    e->head[0] = pos.x;
    e->head[1] = pos.y + 1.8f;
    e->head[2] = pos.z;

    if (g_k.f_hero_name) {
        Il2CppString* s = NULL;
        if (obj_read(obj, g_k.off_hero_name, (Il2CppObject**)&s) && s) {
            u16_to_utf8(s->chars, s->length, e->name, ps::ENTITY_NAME_LEN);
        }
    }
    if (e->name[0] == 0 && g_k.f_name) {
        Il2CppString* s = NULL;
        if (obj_read(obj, g_k.off_name, (Il2CppObject**)&s) && s) {
            u16_to_utf8(s->chars, s->length, e->name, ps::ENTITY_NAME_LEN);
        }
    }
}

} // namespace

// ---- public API -------------------------------------------------------------
extern "C" int ts_il2cpp_init(void) {
    if (g_b.ready) return 1;
    bool first = !g_b.tried;
    g_b.tried = true;
    if (!resolve_exports()) {
        if (first) blog("il2cpp: exports not found (UnityFramework not loaded yet)\n");
        return 0;
    }
    Il2CppDomain* dom = g_b.domain_get();
    if (!dom) { blog("il2cpp: domain_get returned null\n"); return 0; }
    g_k.asm_csharp = find_image(dom, "Assembly-CSharp.dll", "Assembly-CSharp");
    g_k.core_module = find_image(dom, "UnityEngine.CoreModule.dll", "UnityEngine.CoreModule");
    blog("images: asm_csharp=%p core=%p\n", (const void*)g_k.asm_csharp, (const void*)g_k.core_module);
    if (!g_k.asm_csharp || !g_k.core_module) return 0;
    bool uni = bind_engine_classes();
    bool game = bind_game_classes();
    g_k.ready = uni && game;
    g_b.ready = g_k.ready;
    blog("ready=%d unity=%d game=%d\n", g_k.ready ? 1 : 0, uni ? 1 : 0, game ? 1 : 0);
    return g_k.ready ? 1 : 0;
}

extern "C" int ts_il2cpp_ready(void) {
    return (g_b.ready && g_k.ready) ? 1 : 0;
}

extern "C" void ts_il2cpp_report(void) {
    const char* home = getenv("HOME");
    if (!home) return;
    char path[1024];
    snprintf(path, sizeof(path), "%s/Documents/tsunde_il2cpp.log", home);
    FILE* fp = fopen(path, "wb");
    if (!fp) return;
    fwrite(g_log, 1, (size_t)g_log_len, fp);
    fclose(fp);
}

extern "C" int ts_il2cpp_update(void* engine_ptr) {
    ps::Engine* eng = (ps::Engine*)engine_ptr;
    if (!eng || !ts_il2cpp_ready()) return 0;

    bool cam_ok = camera_vp_into(eng);

    Il2CppObject* local_player = NULL;
    if (g_k.kManagerClass && g_k.has_local_player) {
        const Il2CppType* mt = g_b.class_get_type(g_k.kManagerClass);
        Il2CppReflectionType* mt_obj = mt ? g_b.type_get_object(mt) : NULL;
        if (mt_obj) {
            void* args[1] = {(void*)mt_obj};
            Il2CppArray* arr = (Il2CppArray*)invoke_obj(g_k.m_find_objects_of_type, NULL, args);
            if (arr && arr->max_length > 0) {
                unsigned char* data = (unsigned char*)arr + 32;
                Il2CppObject** items = (Il2CppObject**)data;
                Il2CppObject* mgr = items[0];
                if (mgr) obj_read(mgr, g_k.off_local_player, &local_player);
            }
        }
    }

    int out_count = 0;
    Il2CppReflectionType* type_obj = NULL;
    if (g_k.kPlayerClass) {
        const Il2CppType* pt = g_b.class_get_type(g_k.kPlayerClass);
        if (pt) type_obj = g_b.type_get_object(pt);
    }
    if (type_obj) {
        void* args[1] = {(void*)type_obj};
        Il2CppArray* arr = (Il2CppArray*)invoke_obj(g_k.m_find_objects_of_type, NULL, args);
        if (arr) {
            uintptr_t n = arr->max_length;
            if (n > (uintptr_t)ps::MAX_ENTITIES) n = (uintptr_t)ps::MAX_ENTITIES;
            Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
            for (uintptr_t i = 0; i < n; ++i) {
                Il2CppObject* o = items[i];
                if (!o) continue;
                Il2CppObject* tr = invoke_obj(g_k.m_get_transform, o, NULL);
                if (!tr) continue;
                Vec3 pos;
                if (!invoke_vec3(g_k.m_get_position, tr, &pos)) continue;
                int camp = 0;
                if (g_k.f_camp) span_read(o, g_k.off_camp, &camp, sizeof(int));
                // If m_LocalPlayer was not resolvable, the first object whose camp
                // is referenced is not trusted; local stays unset and all are enemies.
                bool is_local = (local_player != NULL && o == local_player);
                if (is_local) {
                    eng->local[0] = pos.x;
                    eng->local[1] = pos.y;
                    eng->local[2] = pos.z;
                    local_team_camp = camp;
                }
                ps::Entity ent;
                fill_one_entity(o, pos, is_local, camp, &ent);
                if (is_local) continue;
                if (ent.hp <= 0) continue;
                if (out_count < ps::MAX_ENTITIES) eng->ents[out_count++] = ent;
            }
        }
    }
    eng->ent_count = out_count;
    eng->game_ready = cam_ok && out_count > 0;
    return cam_ok ? 1 : 0;
}
