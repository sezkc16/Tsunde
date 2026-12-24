// il2cpp_bridge.cpp — live il2cpp reflection bridge into UnityFramework (MLBB).
// Follows the data path the original Powersoft dylib uses (recovered from its
// il2cpp export + reflection string table and the ShowEntity / SDK field names):
//   Assembly-CSharp: LogicBattleManager.Instance (static) ->
//     m_dicPlayerShow / m_dicMonsterShow (Dictionary<long long, ShowEntity*>)
//     m_LocalPlayerShow (ShowEntity*)
//   ShowEntity fields: m_vCachePosition, m_Hp, m_HpMax, m_EntityCampType,
//     m_bSameCampType, m_bDeath, m_bOffline, m_bCanSight, m_ID, m_HeroName,
//     m_RoleName, m_Name (and ShowEntityBase/role-name fallbacks)
//   Camera: allCameras / get_main, WorldToScreenPoint / WorldToViewportPoint,
//     get_projectionMatrix * get_worldToCameraMatrix fallback, and
//     get_fieldOfView / set_fieldOfView for the zoom slider.
// Every class, method and field is resolved by name at runtime. A capability +
// per-second status report goes to Documents/tsunde_il2cpp.log.
#include "il2cpp_bridge.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/ps_runtime.h"

#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT ((void*)-2)
#endif
#ifndef RTLD_NOLOAD
#define RTLD_NOLOAD 0x10
#endif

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
    // element data follows at offset 32 on 64-bit il2cpp
};

struct Il2CppString {
    void* klass;
    void* monitor;
    int32_t length;
    uint16_t chars[1];
};

struct Vec3 { float x, y, z; };

struct Mat4 {
    float m[16];              // Unity column-major: element(row,col) = m[row + col*4]
};

// ---- symbol resolution across dyld images --------------------------------
static void* g_sym_handles[8];
static int g_sym_handle_count = 0;

static void collect_symbol_handles(void) {
    g_sym_handle_count = 0;
    uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n && g_sym_handle_count < 7; ++i) {
        const char* nm = _dyld_get_image_name(i);
        if (!nm) continue;
        if (!strstr(nm, "UnityFramework") && !strstr(nm, "MobileLegends") &&
            !strstr(nm, "Unity.framework")) continue;
        void* h = dlopen(nm, RTLD_LAZY | RTLD_NOLOAD);
        if (!h) continue;
        bool dup = false;
        for (int j = 0; j < g_sym_handle_count; ++j)
            if (g_sym_handles[j] == h) { dup = true; break; }
        if (!dup) g_sym_handles[g_sym_handle_count++] = h;
    }
    void* main_h = dlopen(NULL, RTLD_LAZY);
    if (main_h) g_sym_handles[g_sym_handle_count++] = main_h;
}

static void* dlsym_any(const char* name) {
    void* p = dlsym(RTLD_DEFAULT, name);
    if (p) return p;
    for (int i = 0; i < g_sym_handle_count; ++i) {
        p = dlsym(g_sym_handles[i], name);
        if (p) return p;
    }
    void* h = dlopen("UnityFramework.framework/UnityFramework", RTLD_LAZY | RTLD_NOLOAD);
    if (h) {
        void* s = dlsym(h, name);
        if (s) return s;
    }
    return NULL;
}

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
    const char* (*class_get_namespace)(const Il2CppClass*);
    const Il2CppType* (*class_get_type)(const Il2CppClass*);
    const Il2CppType* (*field_get_type)(const Il2CppField*);
    char* (*type_get_name)(const Il2CppType*, const Il2CppAssembly**);
    int (*type_get_type)(const Il2CppType*);
    Il2CppReflectionType* (*type_get_object)(const Il2CppType*);
    Il2CppObject* (*runtime_invoke)(const Il2CppMethod*, Il2CppObject*, void**, void**);
    Il2CppClass* (*object_get_class)(Il2CppObject*);

    // optional exports (newer il2cpp builds)
    const Il2CppField* (*class_get_field_from_name)(Il2CppClass*, const char*);
    Il2CppClass* (*class_get_parent)(Il2CppClass*);
    void (*field_static_get_value)(const Il2CppField*, void*);
};

Bridge g_b = {};

static char g_log[65536];
static int g_log_len = 0;
static int g_stat_ticks = 0;
static int g_stat_ents = 0;
static int g_stat_cam = 0;
static int g_stat_local = 0;
static int g_stat_objs = 0;
static int g_stat_hpzero = 0;
static int g_stat_updates = 0;

static void blog(const char* fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    int room = (int)sizeof(g_log) - 1 - g_log_len;
    if (room <= 0) return;
    if (n > room) n = room;
    memcpy(g_log + g_log_len, tmp, (size_t)n);
    g_log_len += n;
    g_log[g_log_len] = 0;
}

// ---- small helpers ---------------------------------------------------------
static bool str_has(const char* hay, const char* needle) {
    return hay && needle && strstr(hay, needle) != NULL;
}

template <typename T>
static bool sym(const char* name, T* out) {
    void* p = dlsym_any(name);
    *out = (T)p;
    if (!p) blog("il2cpp: missing export %s\n", name);
    return p != NULL;
}

template <typename T>
static bool sym_opt(const char* name, T* out) {
    void* p = dlsym_any(name);
    *out = (T)p;
    return p != NULL;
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

static bool finite3(const Vec3& v) {
    return v.x == v.x && v.y == v.y && v.z == v.z &&
           v.x > -1.0e6f && v.x < 1.0e6f &&
           v.y > -1.0e6f && v.y < 1.0e6f &&
           v.z > -1.0e6f && v.z < 1.0e6f;
}

static const Il2CppField* class_field_direct(Il2CppClass* k, const char* name, size_t* off) {
    if (!k || !name) return NULL;
    if (g_b.class_get_field_from_name) {
        const Il2CppField* f = g_b.class_get_field_from_name(k, name);
        if (f) {
            if (off) *off = g_b.field_get_offset ? g_b.field_get_offset(f) : 0;
            return f;
        }
        return NULL;
    }
    if (!g_b.class_get_fields || !g_b.field_get_name || !g_b.field_get_offset) return NULL;
    void* iter = NULL;
    for (int guard = 0; guard < 512; ++guard) {
        const Il2CppField* f = g_b.class_get_fields(k, &iter);
        if (!f) break;
        const char* fn = g_b.field_get_name(f);
        if (fn && strcmp(fn, name) == 0) {
            if (off) *off = g_b.field_get_offset(f);
            return f;
        }
    }
    return NULL;
}

// Walk the class -> parent chain so inherited fields resolve.
static const Il2CppField* class_field(Il2CppClass* k, const char* name, size_t* off) {
    for (int depth = 0; k && depth < 8; ++depth) {
        const Il2CppField* f = class_field_direct(k, name, off);
        if (f) return f;
        k = g_b.class_get_parent ? g_b.class_get_parent(k) : NULL;
    }
    return NULL;
}

static const Il2CppMethod* class_method(Il2CppClass* k, const char* name, int argc) {
    if (!k || !name || !g_b.class_get_method_from_name) return NULL;
    for (int depth = 0; k && depth < 8; ++depth) {
        const Il2CppMethod* m = g_b.class_get_method_from_name(k, name, argc);
        if (m) return m;
        k = g_b.class_get_parent ? g_b.class_get_parent(k) : NULL;
    }
    return NULL;
}

static Il2CppClass* class_of_obj(Il2CppObject* o) {
    if (!o || !g_b.object_get_class) return NULL;
    return g_b.object_get_class(o);
}

// 0 unknown, 1 integer, 2 float, 3 string, 4 bool
static int field_kind(const Il2CppField* f) {
    if (!f || !g_b.field_get_type) return 0;
    const Il2CppType* t = g_b.field_get_type(f);
    if (!t) return 0;
    if (g_b.type_get_name) {
        const Il2CppAssembly* a = NULL;
        char* nm = g_b.type_get_name(t, &a);
        if (nm) {
            int k = 0;
            if (strcmp(nm, "System.String") == 0) k = 3;
            else if (strcmp(nm, "System.Single") == 0) k = 2;
            else if (strcmp(nm, "System.Boolean") == 0) k = 4;
            else if (strcmp(nm, "System.Int32") == 0 || strcmp(nm, "System.UInt32") == 0 ||
                     strcmp(nm, "System.Int16") == 0 || strcmp(nm, "System.UInt16") == 0 ||
                     strcmp(nm, "System.Byte") == 0 || strcmp(nm, "System.SByte") == 0)
                k = 1;
            return k;
        }
    }
    if (g_b.type_get_type) {
        // Il2CppTypeEnum: BOOLEAN=2, I1=3, U1=4, I2=5, U2=6, I4=7, U4=8, I8=9, U8=10,
        // R4=12, R8=13, STRING=14
        switch (g_b.type_get_type(t)) {
            case 2: return 4;
            case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: return 1;
            case 12: case 13: return 2;
            case 14: return 3;
            default: return 0;
        }
    }
    return 0;
}

// ---- boxing / invoke helpers ----------------------------------------------
// il2cpp_runtime_invoke boxes value-type returns: [klass, monitor, payload...].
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

static bool invoke_float0(const Il2CppMethod* m, Il2CppObject* obj, float* out) {
    if (!m || !out || !g_b.runtime_invoke) return false;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, NULL, &exc);
    if (exc || !r) return false;
    memcpy(out, (const char*)r + kBoxHeader, sizeof(float));
    return true;
}

static bool invoke_float1(const Il2CppMethod* m, Il2CppObject* obj, float arg) {
    if (!m || !g_b.runtime_invoke) return false;
    void* a0 = &arg;
    void* args[1] = {a0};
    void* exc = NULL;
    g_b.runtime_invoke(m, obj, args, &exc);
    return exc == NULL;
}

static bool invoke_vec3_arg1(const Il2CppMethod* m, Il2CppObject* obj, Vec3 arg, Vec3* out) {
    if (!m || !out || !g_b.runtime_invoke) return false;
    void* a0 = &arg;
    void* args[1] = {a0};
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, args, &exc);
    if (exc || !r) return false;
    memcpy(out, (const char*)r + kBoxHeader, sizeof(Vec3));
    return true;
}

static Il2CppObject* invoke_obj(const Il2CppMethod* m, Il2CppObject* obj, void** args) {
    if (!m || !g_b.runtime_invoke) return NULL;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, args, &exc);
    if (exc) return NULL;
    return r;
}

static bool invoke_bool0(const Il2CppMethod* m, Il2CppObject* obj, bool* out) {
    if (!m || !out || !g_b.runtime_invoke) return false;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, NULL, &exc);
    if (exc || !r) return false;
    unsigned char b = 0;
    memcpy(&b, (const char*)r + kBoxHeader, 1);
    *out = b != 0;
    return true;
}

static bool invoke_int0(const Il2CppMethod* m, Il2CppObject* obj, int* out) {
    if (!m || !out || !g_b.runtime_invoke) return false;
    void* exc = NULL;
    Il2CppObject* r = g_b.runtime_invoke(m, obj, NULL, &exc);
    if (exc || !r) return false;
    int32_t v = 0;
    memcpy(&v, (const char*)r + kBoxHeader, sizeof(v));
    *out = v;
    return true;
}

// ---- bindings discovered at init -------------------------------------------
struct Bindings {
    bool ready;
    const Il2CppImage* asm_csharp;
    const Il2CppImage* core_module;

    Il2CppClass* kCamera;
    Il2CppClass* kScreen;
    Il2CppClass* kTransform;
    Il2CppClass* kComponent;
    Il2CppClass* kObject;
    Il2CppClass* kPlayerClass;
    Il2CppClass* kManagerClass;

    const Il2CppMethod* m_screen_width;
    const Il2CppMethod* m_screen_height;

    const Il2CppMethod* m_get_main_camera;
    const Il2CppMethod* m_get_all_cameras;
    const Il2CppMethod* m_get_proj_matrix;
    const Il2CppMethod* m_get_world_to_cam;
    const Il2CppMethod* m_world_to_screen;
    const Il2CppMethod* m_world_to_viewport;
    const Il2CppMethod* m_get_fov;
    const Il2CppMethod* m_set_fov;
    const Il2CppMethod* m_get_transform;       // Component.get_transform
    const Il2CppMethod* m_get_position;        // Transform.get_position
    const Il2CppMethod* m_find_objects_of_type;      // 1-arg (Type)
    const Il2CppMethod* m_find_objects_of_type2;     // 2-arg (Type, bool)
    const Il2CppMethod* m_find_objects_by_type1;     // Unity 2022+: 1-arg
    const Il2CppMethod* m_find_objects_by_type2;     // Unity 2022+: 2-arg

    // legacy LogicFighter bindings (used only when ShowEntity dictionaries fail)
    const Il2CppMethod* m_player_get_transform;
    const Il2CppMethod* m_player_get_main;
    size_t off_hp, off_hp_max, off_hero_id, off_camp;
    size_t off_hero_name, off_name, off_team_name;
    size_t off_visible, off_death;
    size_t off_hp_kind, off_hp_max_kind;
    size_t off_transform_field, off_main_field, off_pos_field;
    bool has_transform_field;
    bool has_main_field;
    bool has_pos_field;

    Il2CppField* f_mgr_instance;
    Il2CppField* f_mgr_instance_fallback;
    Il2CppField* f_player_instance;
};

Bindings g_k = {};

// Unity exposed FindObjectsOfType(Type[, includeInactive]) through 2021 and
// renamed it to FindObjectsByType(Type, FindObjectsSortMode) from 2022.2 on.
static Il2CppObject* invoke_find(Il2CppReflectionType* type_obj) {
    if (!type_obj) return NULL;
    void* args[2] = {(void*)type_obj, NULL};
    Il2CppObject* r = NULL;
    if (g_k.m_find_objects_of_type)
        r = invoke_obj(g_k.m_find_objects_of_type, NULL, args);
    if (!r && g_k.m_find_objects_of_type2) {
        unsigned char inc = 1;
        args[1] = &inc;
        r = invoke_obj(g_k.m_find_objects_of_type2, NULL, args);
    }
    if (!r && g_k.m_find_objects_by_type1) {
        args[1] = NULL;
        r = invoke_obj(g_k.m_find_objects_by_type1, NULL, args);
    }
    if (!r && g_k.m_find_objects_by_type2) {
        int sort_mode = 0;
        args[1] = &sort_mode;
        r = invoke_obj(g_k.m_find_objects_by_type2, NULL, args);
    }
    return r;
}

// ---- init -------------------------------------------------------------------
static bool resolve_exports(void) {
    collect_symbol_handles();
    g_b.handle = g_sym_handle_count > 0 ? g_sym_handles[0] : dlopen(NULL, RTLD_LAZY);
    blog("il2cpp: symbol handles=%d\n", g_sym_handle_count);

    if (!sym("il2cpp_domain_get", &g_b.domain_get)) return false;
    if (!sym("il2cpp_domain_get_assemblies", &g_b.domain_get_assemblies)) return false;
    if (!sym("il2cpp_assembly_get_image", &g_b.assembly_get_image)) return false;
    if (!sym("il2cpp_class_from_name", &g_b.class_from_name)) return false;
    sym_opt("il2cpp_class_get_method_from_name", &g_b.class_get_method_from_name);
    sym_opt("il2cpp_image_get_class_count", &g_b.image_get_class_count);
    sym_opt("il2cpp_image_get_class", &g_b.image_get_class);
    sym_opt("il2cpp_class_get_name", &g_b.class_get_name);
    if (!sym("il2cpp_class_get_type", &g_b.class_get_type)) return false;
    if (!sym("il2cpp_type_get_object", &g_b.type_get_object)) return false;
    if (!sym("il2cpp_runtime_invoke", &g_b.runtime_invoke)) return false;
    sym_opt("il2cpp_image_get_name", &g_b.image_get_name);
    sym_opt("il2cpp_class_get_parent", &g_b.class_get_parent);
    sym_opt("il2cpp_class_get_namespace", &g_b.class_get_namespace);
    sym_opt("il2cpp_field_get_type", &g_b.field_get_type);
    sym_opt("il2cpp_type_get_name", &g_b.type_get_name);
    sym_opt("il2cpp_type_get_type", &g_b.type_get_type);
    sym_opt("il2cpp_object_get_class", &g_b.object_get_class);
    sym_opt("il2cpp_field_static_get_value", &g_b.field_static_get_value);
    if (!sym("il2cpp_class_get_field_from_name", &g_b.class_get_field_from_name)) {
        if (!sym_opt("il2cpp_class_get_field_count", &g_b.class_get_field_count) ||
            !sym_opt("il2cpp_class_get_fields", &g_b.class_get_fields) ||
            !sym_opt("il2cpp_field_get_name", &g_b.field_get_name) ||
            !sym_opt("il2cpp_field_get_offset", &g_b.field_get_offset)) {
            blog("il2cpp: no field lookup exports\n");
            return false;
        }
    }
    blog("il2cpp: exports domain=%p assemble=%p image=%p class=%p method=%p invoke=%p static=%d\n",
         (const void*)g_b.domain_get, (const void*)g_b.domain_get_assemblies,
         (const void*)g_b.assembly_get_image, (const void*)g_b.class_from_name,
         (const void*)g_b.class_get_method_from_name, (const void*)g_b.runtime_invoke,
         g_b.field_static_get_value ? 1 : 0);
    return true;
}

static const Il2CppImage* find_image(const Il2CppDomain* dom, const char* file, const char* shortname) {
    size_t n = 0;
    const Il2CppAssembly** asms = g_b.domain_get_assemblies(dom, &n);
    if (!asms) return NULL;
    for (size_t i = 0; i < n; ++i) {
        if (!asms[i]) continue;
        const Il2CppImage* img = g_b.assembly_get_image(asms[i]);
        if (!img) continue;
        const char* nm = g_b.image_get_name ? g_b.image_get_name(img) : NULL;
        if (!nm) continue;
        if (strcmp(nm, file) == 0 || strcmp(nm, shortname) == 0) return img;
    }
    return NULL;
}

static Il2CppClass* class_any(const char* ns, const char* name) {
    if (!ns || !name) return NULL;
    const Il2CppImage* imgs[2] = {g_k.core_module, g_k.asm_csharp};
    for (int i = 0; i < 2; ++i) {
        if (!imgs[i]) continue;
        Il2CppClass* k = g_b.class_from_name(imgs[i], ns, name);
        if (k) return k;
    }
    return NULL;
}

static Il2CppClass* class_asm(const char* name) {
    if (!g_k.asm_csharp || !name) return NULL;
    Il2CppClass* k = g_b.class_from_name(g_k.asm_csharp, "", name);
    if (!k) k = g_b.class_from_name(g_k.asm_csharp, "Assembly-CSharp", name);
    return k;
}

static bool bind_engine_classes(void) {
    g_k.kCamera = class_any("UnityEngine", "Camera");
    g_k.kTransform = class_any("UnityEngine", "Transform");
    g_k.kComponent = class_any("UnityEngine", "Component");
    g_k.kObject = class_any("UnityEngine", "Object");
    if (!g_k.kCamera || !g_k.kTransform || !g_k.kComponent || !g_k.kObject) {
        blog("unity: class missing Camera=%d Transform=%d Component=%d Object=%d\n",
             g_k.kCamera ? 1 : 0, g_k.kTransform ? 1 : 0,
             g_k.kComponent ? 1 : 0, g_k.kObject ? 1 : 0);
        return false;
    }

    g_k.kScreen = class_any("UnityEngine", "Screen");
    if (g_k.kScreen) {
        g_k.m_screen_width = class_method(g_k.kScreen, "get_width", 0);
        g_k.m_screen_height = class_method(g_k.kScreen, "get_height", 0);
    }
    g_k.m_get_main_camera = class_method(g_k.kCamera, "get_main", 0);
    g_k.m_get_all_cameras = class_method(g_k.kCamera, "get_allCameras", 0);
    g_k.m_get_proj_matrix = class_method(g_k.kCamera, "get_projectionMatrix", 0);
    g_k.m_get_world_to_cam = class_method(g_k.kCamera, "get_worldToCameraMatrix", 0);
    g_k.m_world_to_screen = class_method(g_k.kCamera, "WorldToScreenPoint", 1);
    g_k.m_world_to_viewport = class_method(g_k.kCamera, "WorldToViewportPoint", 1);
    g_k.m_get_fov = class_method(g_k.kCamera, "get_fieldOfView", 0);
    g_k.m_set_fov = class_method(g_k.kCamera, "set_fieldOfView", 1);
    g_k.m_get_transform = class_method(g_k.kComponent, "get_transform", 0);
    g_k.m_get_position = class_method(g_k.kTransform, "get_position", 0);

    g_k.m_find_objects_of_type = class_method(g_k.kObject, "FindObjectsOfType", 1);
    g_k.m_find_objects_of_type2 = class_method(g_k.kObject, "FindObjectsOfType", 2);
    g_k.m_find_objects_by_type1 = class_method(g_k.kObject, "FindObjectsByType", 1);
    g_k.m_find_objects_by_type2 = class_method(g_k.kObject, "FindObjectsByType", 2);
    if (!g_k.m_find_objects_of_type && !g_k.m_find_objects_of_type2 &&
        !g_k.m_find_objects_by_type1 && !g_k.m_find_objects_by_type2) {
        g_k.m_find_objects_of_type = class_method(g_k.kObject, "FindObjectsOfTypeInternal", 1);
    }

    blog("unity: main=%d all=%d w2s=%d w2vp=%d proj=%d view=%d fov=%d/%d find=%d/%d bytype=%d/%d\n",
         g_k.m_get_main_camera ? 1 : 0, g_k.m_get_all_cameras ? 1 : 0,
         g_k.m_world_to_screen ? 1 : 0, g_k.m_world_to_viewport ? 1 : 0,
         g_k.m_get_proj_matrix ? 1 : 0, g_k.m_get_world_to_cam ? 1 : 0,
         g_k.m_get_fov ? 1 : 0, g_k.m_set_fov ? 1 : 0,
         g_k.m_find_objects_of_type ? 1 : 0, g_k.m_find_objects_of_type2 ? 1 : 0,
         g_k.m_find_objects_by_type1 ? 1 : 0, g_k.m_find_objects_by_type2 ? 1 : 0);
    bool cam = (g_k.m_get_main_camera || g_k.m_get_all_cameras) &&
               (g_k.m_world_to_screen || g_k.m_world_to_viewport ||
                (g_k.m_get_proj_matrix && g_k.m_get_world_to_cam));
    bool tr = g_k.m_get_transform && g_k.m_get_position;
    bool find = g_k.m_find_objects_of_type || g_k.m_find_objects_of_type2 ||
                g_k.m_find_objects_by_type1 || g_k.m_find_objects_by_type2;
    return cam && tr && find;
}

static const char* kHpNames[] = {"m_Hp", "m_iHp", "m_HpNow", "hp", "HP"};
static const char* kHpMaxNames[] = {"m_HpMax", "m_iHpMax", "m_MaxHp", "mMaxHp"};
static const char* kHeroIdNames[] = {"m_ID", "m_HeroId", "m_iOriginHeroId", "m_iHeroId"};
static const char* kHeroNameNames[] = {"m_HeroName", "m_RoleName", "m_Name"};
static const char* kTeamNames[] = {"m_szTeamName", "m_TeamName"};
static const char* kCampNames[] = {"m_EntityCampType", "m_iCampType", "m_CampType"};
static const char* kVisibleNames[] = {"m_bCanSight", "m_bVisible"};
static const char* kDeathNames[] = {"m_bDeath", "m_bDead"};
static const char* kTransformFieldNames[] = {"m_Transform", "m_CachedTransform"};
static const char* kMainFieldNames[] = {"m_mainComponent", "m_MainComponent", "m_Obj"};
static const char* kPosFieldNames[] = {"m_vCachePosition", "m_Pos", "m_Position", "m_vPos"};

static Il2CppClass* find_manager_class_scan(void) {
    if (!g_b.image_get_class_count || !g_b.image_get_class || !g_b.class_get_name) return NULL;
    size_t n = g_b.image_get_class_count(g_k.asm_csharp);
    if (n > 60000) n = 60000;
    Il2CppClass* best = NULL;
    int best_score = 0;
    for (size_t i = 0; i < n; ++i) {
        Il2CppClass* k = g_b.image_get_class(g_k.asm_csharp, i);
        if (!k) continue;
        const char* cn = g_b.class_get_name(k);
        if (!cn) continue;
        if (!str_has(cn, "BattleManager") && !str_has(cn, "BattleData")) continue;
        int sc = 10;
        if (strcmp(cn, "LogicBattleManager") == 0) sc = 90;
        else if (strcmp(cn, "BattleManager") == 0) sc = 70;
        else if (str_has(cn, "LogicBattleManager")) sc = 60;
        size_t o = 0;
        if (class_field(k, "m_dicPlayerShow", &o)) sc += 100;
        if (class_field(k, "m_LocalPlayerShow", &o)) sc += 30;
        if (class_field(k, "m_dicMonsterShow", &o)) sc += 20;
        if (sc > best_score) { best_score = sc; best = k; }
    }
    return best;
}

static Il2CppClass* find_player_class_scan(void) {
    if (!g_b.image_get_class_count || !g_b.image_get_class || !g_b.class_get_name) return NULL;
    size_t n = g_b.image_get_class_count(g_k.asm_csharp);
    if (n > 60000) n = 60000;
    Il2CppClass* best = NULL;
    int best_score = 0;
    for (size_t i = 0; i < n; ++i) {
        Il2CppClass* k = g_b.image_get_class(g_k.asm_csharp, i);
        if (!k) continue;
        const char* cn = g_b.class_get_name(k);
        if (!cn) continue;
        if (!str_has(cn, "LogicFighter") && !str_has(cn, "ShowEntity") &&
            strcmp(cn, "BattlePlayer") != 0) continue;
        int sc = str_has(cn, "LogicFighter") ? 60 : (str_has(cn, "ShowEntity") ? 40 : 30);
        if (strcmp(cn, "LogicFighter") == 0) sc = 100;
        size_t o = 0;
        if (class_field(k, "m_Hp", &o)) sc += 40;
        if (class_field(k, "m_vCachePosition", &o)) sc += 30;
        if (class_field(k, "m_EntityCampType", &o)) sc += 10;
        if (sc > best_score) { best_score = sc; best = k; }
    }
    return best;
}

static Il2CppField* find_static_field(Il2CppClass* k, const char* name) {
    size_t o = 0;
    const Il2CppField* f = class_field(k, name, &o);
    return (Il2CppField*)f;
}

static bool bind_game_classes(void) {
    if (!g_k.asm_csharp) return false;

    static const char* kManagerNames[] = {"LogicBattleManager", "BattleManager", "BattleManagerBase"};
    for (size_t i = 0; i < sizeof(kManagerNames) / sizeof(kManagerNames[0]) && !g_k.kManagerClass; ++i) {
        Il2CppClass* k = class_asm(kManagerNames[i]);
        if (k) g_k.kManagerClass = k;
    }
    if (!g_k.kManagerClass) {
        g_k.kManagerClass = find_manager_class_scan();
        if (g_k.kManagerClass)
            blog("manager: scan found %s\n", g_b.class_get_name(g_k.kManagerClass));
    }
    if (g_k.kManagerClass) {
        static const char* kInstNames[] = {"Instance", "m_Instance", "s_Instance", "get_Instance"};
        for (size_t i = 0; i < sizeof(kInstNames) / sizeof(kInstNames[0]) && !g_k.f_mgr_instance; ++i) {
            g_k.f_mgr_instance = find_static_field(g_k.kManagerClass, kInstNames[i]);
            if (g_k.f_mgr_instance) blog("manager: static %s found\n", kInstNames[i]);
        }
        size_t o = 0;
        if (!class_field(g_k.kManagerClass, "m_dicPlayerShow", &o))
            blog("manager: %s has no m_dicPlayerShow\n", g_b.class_get_name(g_k.kManagerClass));
    } else {
        blog("manager: LogicBattleManager not found\n");
    }

    static const char* kDataNames[] = {"BattleData", "BattleInstance", "BattleManager"};
    for (size_t i = 0; i < sizeof(kDataNames) / sizeof(kDataNames[0]) && !g_k.f_mgr_instance_fallback; ++i) {
        Il2CppClass* k = class_asm(kDataNames[i]);
        if (!k) continue;
        g_k.f_mgr_instance_fallback = find_static_field(k, "Instance");
        if (!g_k.f_mgr_instance_fallback) g_k.f_mgr_instance_fallback = find_static_field(k, "m_BattleData");
    }

    static const char* kPlayerNames[] = {"LogicFighter", "BattlePlayer", "ShowEntity"};
    for (size_t i = 0; i < sizeof(kPlayerNames) / sizeof(kPlayerNames[0]) && !g_k.kPlayerClass; ++i) {
        Il2CppClass* k = class_asm(kPlayerNames[i]);
        if (k) g_k.kPlayerClass = k;
    }
    if (!g_k.kPlayerClass) {
        g_k.kPlayerClass = find_player_class_scan();
        if (g_k.kPlayerClass)
            blog("player: scan found %s\n", g_b.class_get_name(g_k.kPlayerClass));
    }

    Il2CppClass* player = g_k.kPlayerClass;
    if (player) {
        for (size_t i = 0; i < sizeof(kHpNames) / sizeof(kHpNames[0]) && !g_k.off_hp; ++i) {
            const Il2CppField* f = class_field(player, kHpNames[i], &g_k.off_hp);
            if (f) g_k.off_hp_kind = (size_t)field_kind(f);
        }
        for (size_t i = 0; i < sizeof(kHpMaxNames) / sizeof(kHpMaxNames[0]) && !g_k.off_hp_max; ++i) {
            const Il2CppField* f = class_field(player, kHpMaxNames[i], &g_k.off_hp_max);
            if (f) g_k.off_hp_max_kind = (size_t)field_kind(f);
        }
        for (size_t i = 0; i < sizeof(kHeroIdNames) / sizeof(kHeroIdNames[0]) && !g_k.off_hero_id; ++i)
            class_field(player, kHeroIdNames[i], &g_k.off_hero_id);
        for (size_t i = 0; i < sizeof(kCampNames) / sizeof(kCampNames[0]) && !g_k.off_camp; ++i)
            class_field(player, kCampNames[i], &g_k.off_camp);
        for (size_t i = 0; i < sizeof(kVisibleNames) / sizeof(kVisibleNames[0]) && !g_k.off_visible; ++i) {
            const Il2CppField* f = class_field(player, kVisibleNames[i], &g_k.off_visible);
            if (f) break;
        }
        for (size_t i = 0; i < sizeof(kDeathNames) / sizeof(kDeathNames[0]) && !g_k.off_death; ++i) {
            const Il2CppField* f = class_field(player, kDeathNames[i], &g_k.off_death);
            if (f) break;
        }
        for (size_t i = 0; i < sizeof(kHeroNameNames) / sizeof(kHeroNameNames[0]) && !g_k.off_hero_name; ++i) {
            size_t o = 0;
            const Il2CppField* f = class_field(player, kHeroNameNames[i], &o);
            if (!f) continue;
            int kind = field_kind(f);
            if (kind == 0 || kind == 3) g_k.off_hero_name = o;
        }
        for (size_t i = 0; i < sizeof(kTeamNames) / sizeof(kTeamNames[0]) && !g_k.off_team_name; ++i)
            class_field(player, kTeamNames[i], &g_k.off_team_name);
        g_k.off_name = g_k.off_hero_name;
        g_k.m_player_get_transform = class_method(player, "get_transform", 0);
        g_k.m_player_get_main = class_method(player, "get_mainComponent", 0);
        for (size_t i = 0; i < sizeof(kTransformFieldNames) / sizeof(kTransformFieldNames[0]) && !g_k.has_transform_field; ++i) {
            size_t o = 0;
            if (class_field(player, kTransformFieldNames[i], &o)) {
                g_k.off_transform_field = o;
                g_k.has_transform_field = true;
            }
        }
        for (size_t i = 0; i < sizeof(kMainFieldNames) / sizeof(kMainFieldNames[0]) && !g_k.has_main_field; ++i) {
            size_t o = 0;
            if (class_field(player, kMainFieldNames[i], &o)) {
                g_k.off_main_field = o;
                g_k.has_main_field = true;
            }
        }
        for (size_t i = 0; i < sizeof(kPosFieldNames) / sizeof(kPosFieldNames[0]) && !g_k.has_pos_field; ++i) {
            size_t o = 0;
            if (class_field(player, kPosFieldNames[i], &o)) {
                g_k.off_pos_field = o;
                g_k.has_pos_field = true;
            }
        }
    }

    blog("game: manager=%s instField=%p fb=%p player=%s\n",
         g_k.kManagerClass ? g_b.class_get_name(g_k.kManagerClass) : "none",
         (const void*)g_k.f_mgr_instance, (const void*)g_k.f_mgr_instance_fallback,
         player ? g_b.class_get_name(player) : "none");
    blog("game: hp=%d(%zu kind=%zu) hpmax=%d(%zu kind=%zu) heroId=%d(%zu) camp=%d(%zu) vis=%d(%zu) death=%d(%zu)\n",
         g_k.off_hp ? 1 : 0, g_k.off_hp, g_k.off_hp_kind,
         g_k.off_hp_max ? 1 : 0, g_k.off_hp_max, g_k.off_hp_max_kind,
         g_k.off_hero_id ? 1 : 0, g_k.off_hero_id,
         g_k.off_camp ? 1 : 0, g_k.off_camp,
         g_k.off_visible ? 1 : 0, g_k.off_visible,
         g_k.off_death ? 1 : 0, g_k.off_death);
    blog("game: nameOff=%zu posField=%d(%zu) getTransform=%d gameObjectGetTransform=%d\n",
         g_k.off_hero_name, g_k.has_pos_field ? 1 : 0, g_k.off_pos_field,
         g_k.m_player_get_transform ? 1 : 0,
         g_b.class_get_method_from_name ? (class_method(player, "get_transform", 0) ? 1 : 0) : 0);

    bool have_mgr = g_k.f_mgr_instance != NULL || g_k.f_mgr_instance_fallback != NULL ||
                    (g_k.kManagerClass != NULL && g_b.field_static_get_value != NULL);
    return have_mgr || player != NULL;
}

// ---- per-class ShowEntity field cache --------------------------------------
struct EntFields {
    Il2CppClass* k;
    bool ready;
    size_t off_hp, off_hp_max, off_id, off_camp, off_pos;
    size_t off_dead, off_same_camp, off_vis, off_offline;
    size_t off_hero_name, off_role_name, off_name, off_team_name;
    int hp_kind, hp_max_kind;
    const Il2CppMethod* m_pos;
    const Il2CppMethod* m_visible;
    bool vis_is_method;
    const Il2CppMethod* m_death;
    size_t off_skill_comp;
};

static EntFields g_ef[32];
static int g_ef_n = 0;

static const Il2CppField* pick_field(Il2CppClass* k, const char* const* names, size_t count,
                                     size_t* off, int* kind) {
    for (size_t i = 0; i < count; ++i) {
        size_t o = 0;
        const Il2CppField* f = class_field(k, names[i], &o);
        if (!f) continue;
        if (off) *off = o;
        if (kind) *kind = field_kind(f);
        return f;
    }
    return NULL;
}

static EntFields* ent_fields(Il2CppClass* k) {
    if (!k) return NULL;
    for (int i = 0; i < g_ef_n; ++i)
        if (g_ef[i].k == k) return &g_ef[i];
    if (g_ef_n >= 32) return &g_ef[0];
    EntFields* f = &g_ef[g_ef_n++];
    memset(f, 0, sizeof(*f));
    f->k = k;
    pick_field(k, kHpNames, sizeof(kHpNames) / sizeof(kHpNames[0]), &f->off_hp, &f->hp_kind);
    pick_field(k, kHpMaxNames, sizeof(kHpMaxNames) / sizeof(kHpMaxNames[0]), &f->off_hp_max, &f->hp_max_kind);
    pick_field(k, kHeroIdNames, sizeof(kHeroIdNames) / sizeof(kHeroIdNames[0]), &f->off_id, NULL);
    pick_field(k, kCampNames, sizeof(kCampNames) / sizeof(kCampNames[0]), &f->off_camp, NULL);
    pick_field(k, kDeathNames, sizeof(kDeathNames) / sizeof(kDeathNames[0]), &f->off_dead, NULL);
    pick_field(k, kVisibleNames, sizeof(kVisibleNames) / sizeof(kVisibleNames[0]), &f->off_vis, NULL);
    static const char* kPosNames[] = {"m_vCachePosition", "m_Pos", "m_Position", "m_vPos"};
    pick_field(k, kPosNames, sizeof(kPosNames) / sizeof(kPosNames[0]), &f->off_pos, NULL);
    static const char* kSameNames[] = {"m_bSameCampType", "m_bSameCamp"};
    pick_field(k, kSameNames, sizeof(kSameNames) / sizeof(kSameNames[0]), &f->off_same_camp, NULL);
    static const char* kOffNames[] = {"m_bOffline"};
    pick_field(k, kOffNames, sizeof(kOffNames) / sizeof(kOffNames[0]), &f->off_offline, NULL);
    static const char* kHeroNames[] = {"m_HeroName", "m_szHeroName"};
    pick_field(k, kHeroNames, sizeof(kHeroNames) / sizeof(kHeroNames[0]), &f->off_hero_name, NULL);
    static const char* kRoleNames[] = {"m_RoleName", "m_szRoleName", "m_NAME"};
    pick_field(k, kRoleNames, sizeof(kRoleNames) / sizeof(kRoleNames[0]), &f->off_role_name, NULL);
    static const char* kPlainNames[] = {"m_Name", "m_szName", "m_PlayerName"};
    pick_field(k, kPlainNames, sizeof(kPlainNames) / sizeof(kPlainNames[0]), &f->off_name, NULL);
    static const char* kTeamNames2[] = {"m_szTeamName", "m_TeamName"};
    pick_field(k, kTeamNames2, sizeof(kTeamNames2) / sizeof(kTeamNames2[0]), &f->off_team_name, NULL);
    static const char* kSkillCompNames[] = {"m_SkillComp"};
    pick_field(k, kSkillCompNames, sizeof(kSkillCompNames) / sizeof(kSkillCompNames[0]), &f->off_skill_comp, NULL);

    if (!g_k.off_camp && f->off_camp) g_k.off_camp = f->off_camp;
    if (!g_k.off_hp) { g_k.off_hp = f->off_hp; g_k.off_hp_kind = (size_t)f->hp_kind; }

    f->m_pos = class_method(k, "getPosition", 0);
    if (!f->m_pos) f->m_pos = class_method(k, "get_Position", 0);
    f->m_visible = class_method(k, "get_m_CanSight", 0);
    if (!f->m_visible) f->m_visible = class_method(k, "get_canSight", 0);
    if (!f->m_visible) f->m_visible = class_method(k, "get_m_bCanSight", 0);
    if (!f->m_visible) f->m_visible = class_method(k, "get_m_bVisible", 0);
    f->m_death = class_method(k, "get_m_bDeath", 0);
    f->ready = f->off_hp != 0 || f->m_pos != NULL || f->off_pos != 0;
    blog("class %s: hp=%zu(k%d) hpmax=%zu(k%d) id=%zu camp=%zu same=%zu dead=%zu vis=%zu off=%zu pos=%zu mpos=%d mvis=%d\n",
         g_b.class_get_name(k) ? g_b.class_get_name(k) : "?", f->off_hp, f->hp_kind,
         f->off_hp_max, f->hp_max_kind, f->off_id, f->off_camp, f->off_same_camp,
         f->off_dead, f->off_vis, f->off_offline, f->off_pos,
         f->m_pos ? 1 : 0, f->m_visible ? 1 : 0);
    return f;
}

static int read_int_kind(Il2CppObject* obj, size_t off, int kind) {
    if (!off) return 0;
    if (kind == 2) {
        float f = 0.0f;
        if (!span_read(obj, off, &f, sizeof(f))) return 0;
        if (!(f == f) || f < 0.0f || f > 1.0e7f) return 0;
        return (int)f;
    }
    int iv = 0;
    if (!span_read(obj, off, &iv, sizeof(iv))) return 0;
    if (kind == 1) return iv;
    if (iv >= 0 && iv <= 5000000) return iv;
    float f = 0.0f;
    if (!span_read(obj, off, &f, sizeof(f))) return 0;
    if (!(f == f) || f < 0.0f || f > 1.0e7f) return 0;
    return (int)f;
}

static int read_bool(Il2CppObject* obj, size_t off) {
    if (!off) return 0;
    unsigned char b = 0;
    if (!span_read(obj, off, &b, sizeof(b))) return 0;
    return b ? 1 : 0;
}

static void u16_to_utf8(const uint16_t* src, int len, char* dst, int cap) {
    if (!src || !dst || cap <= 0) return;
    int o = 0;
    if (len < 0) len = 0;
    if (len > 128) len = 128;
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

static bool read_string(Il2CppObject* obj, size_t off, char* dst, int cap) {
    if (!off || !dst || cap <= 0) return false;
    Il2CppString* s = NULL;
    if (!obj_read(obj, off, (Il2CppObject**)&s) || !s) return false;
    u16_to_utf8(s->chars, s->length, dst, cap);
    return dst[0] != 0;
}

// Read dictionary/list element array pointers without depending on Dictionary<,>
// generic instantiation names: _values (Dictionary), _items (List), or direct.
static int container_items(Il2CppObject* container, Il2CppObject*** out_items, uintptr_t* out_n) {
    if (!container || !out_items || !out_n) return 0;
    Il2CppClass* k = class_of_obj(container);
    if (!k) return 0;
    static const char* kArrFields[] = {"_values", "_items", "items"};
    for (size_t i = 0; i < sizeof(kArrFields) / sizeof(kArrFields[0]); ++i) {
        size_t o = 0;
        if (!class_field(k, kArrFields[i], &o)) continue;
        Il2CppObject* arr_obj = NULL;
        if (!obj_read(container, o, &arr_obj) || !arr_obj) continue;
        Il2CppArray* arr = (Il2CppArray*)arr_obj;
        uintptr_t n = arr->max_length;
        if (n == 0) continue;
        if (n > 2048) n = 2048;
        *out_items = (Il2CppObject**)((unsigned char*)arr + 32);
        *out_n = n;
        return 1;
    }
    // If the field is a plain array-valued field on the container itself
    // (m_dicPlayerShow exposed as array on some builds), try that too.
    return 0;
}

// ---- transform position helpers -------------------------------------------
static bool component_position(Il2CppObject* obj, Vec3* out) {
    if (!obj || !out) return false;
    Il2CppClass* k = class_of_obj(obj);
    if (g_b.class_get_field_from_name) {
        // Direct Unity Component (Transform.get_position through get_transform).
        const Il2CppMethod* gt = class_method(k, "get_transform", 0);
        if (gt) {
            Il2CppObject* tr = invoke_obj(gt, obj, NULL);
            if (tr && invoke_vec3(g_k.m_get_position, tr, out) && finite3(*out)) return true;
        }
        const Il2CppMethod* gp = class_method(k, "get_Position", 0);
        if (gp && invoke_vec3(gp, obj, out) && finite3(*out)) return true;
        const Il2CppMethod* gp2 = class_method(k, "getPosition", 0);
        if (gp2 && invoke_vec3(gp2, obj, out) && finite3(*out)) return true;
    }
    // Direct position field fallback (ShowEntity.m_vCachePosition).
    static const char* kPosNames[] = {"m_vCachePosition", "m_Pos", "m_Position", "m_vPos"};
    for (size_t i = 0; i < sizeof(kPosNames) / sizeof(kPosNames[0]); ++i) {
        size_t o = 0;
        if (!class_field(k, kPosNames[i], &o)) continue;
        Vec3 p;
        if (span_read(obj, o, &p, sizeof(p)) && finite3(p) &&
            (p.x != 0.0f || p.y != 0.0f || p.z != 0.0f)) {
            *out = p;
            return true;
        }
    }
    // Legacy LogicFighter chain: get_transform / get_mainComponent / m_Transform.
    const Il2CppMethod* get_tr = g_k.m_player_get_transform;
    if (get_tr) {
        Il2CppObject* tr = invoke_obj(get_tr, obj, NULL);
        if (tr && invoke_vec3(g_k.m_get_position, tr, out) && finite3(*out)) return true;
    }
    if (g_k.m_player_get_main) {
        Il2CppObject* comp = invoke_obj(g_k.m_player_get_main, obj, NULL);
        if (comp) {
            Il2CppClass* ck = class_of_obj(comp);
            const Il2CppMethod* ct = class_method(ck, "get_transform", 0);
            if (ct) {
                Il2CppObject* tr = invoke_obj(ct, comp, NULL);
                if (tr && invoke_vec3(g_k.m_get_position, tr, out) && finite3(*out)) return true;
            }
        }
    }
    if (g_k.has_transform_field) {
        Il2CppObject* tr = NULL;
        if (obj_read(obj, g_k.off_transform_field, &tr) && tr &&
            invoke_vec3(g_k.m_get_position, tr, out) && finite3(*out)) return true;
    }
    if (g_k.has_main_field) {
        Il2CppObject* comp = NULL;
        if (obj_read(obj, g_k.off_main_field, &comp) && comp) {
            Il2CppClass* ck = class_of_obj(comp);
            const Il2CppMethod* ct = class_method(ck, "get_transform", 0);
            if (ct) {
                Il2CppObject* tr = invoke_obj(ct, comp, NULL);
                if (tr && invoke_vec3(g_k.m_get_position, tr, out) && finite3(*out)) return true;
            }
        }
    }
    return false;
}

static void read_skill_cooldowns(Il2CppObject* obj, EntFields* f, ps::Entity* e) {
    if (!obj || !f || !e) return;
    Il2CppObject* comp = NULL;
    if (!f->off_skill_comp || !obj_read(obj, f->off_skill_comp, &comp) || !comp) return;
    Il2CppClass* ck = class_of_obj(comp);
    size_t o = 0;
    if (!class_field(ck, "m_CoolDownComp", &o)) return;
    Il2CppObject* cool = NULL;
    if (!obj_read(comp, o, &cool) || !cool) return;
    Il2CppClass* cck = class_of_obj(cool);
    if (!class_field(cck, "m_DicCoolInfo", &o)) return;
    Il2CppObject* dict = NULL;
    if (!obj_read(cool, o, &dict) || !dict) return;
    Il2CppObject** items = NULL;
    uintptr_t n = 0;
    if (!container_items(dict, &items, &n)) return;
    int w = 0;
    for (uintptr_t i = 0; i < n && w < 4; ++i) {
        Il2CppObject* v = items[i];
        if (!v) continue;
        Il2CppClass* vk = class_of_obj(v);
        const Il2CppMethod* m = class_method(vk, "GetCoolTime", 0);
        if (!m) m = class_method(vk, "get_CoolTime", 0);
        if (!m) m = class_method(vk, "getRemainCoolTime", 0);
        if (!m) m = class_method(vk, "GetRemainCoolTime", 0);
        float cd = 0.0f;
        if (m && invoke_float0(m, v, &cd) && cd == cd && cd >= 0.0f && cd < 3600.0f) {
            e->skill_cd[w++] = cd;
        }
    }
    e->skill_cd_n = w;
}

static bool ent_visible(EntFields* f, Il2CppObject* obj) {
    if (!f) return true;
    if (f->m_visible) {
        bool b = true;
        if (invoke_bool0(f->m_visible, obj, &b)) return b;
    }
    if (f->off_vis) return read_bool(obj, f->off_vis) != 0;
    return true; // visibility unknown: don't hide (Ignore Visibility is default off,
                 // but treating unknown as visible avoids blanking the ESP)
}

static bool ent_dead(EntFields* f, Il2CppObject* obj) {
    if (!f) return false;
    if (f->m_death) {
        bool b = false;
        if (invoke_bool0(f->m_death, obj, &b)) return b;
    }
    return f->off_dead ? read_bool(obj, f->off_dead) != 0 : false;
}

static void read_ent_name(Il2CppObject* obj, EntFields* f, char* dst, int cap) {
    memset(dst, 0, (size_t)cap);
    if (f) {
        if (read_string(obj, f->off_hero_name, dst, cap)) return;
        if (read_string(obj, f->off_role_name, dst, cap)) return;
        if (read_string(obj, f->off_name, dst, cap)) return;
        if (read_string(obj, f->off_team_name, dst, cap)) return;
    }
    if (read_string(obj, g_k.off_hero_name, dst, cap)) return;
    if (read_string(obj, g_k.off_team_name, dst, cap)) return;
}

struct Collected {
    ps::Entity* ents;
    int n;
    int seen;
    int hp_zero;
    bool have_local;
    Vec3 local_pos;
    bool have_local_show;
    Vec3 local_show_pos;
    Il2CppObject* local_player;
    int local_camp;
    int monster_mode;
    bool include_monsters;
};

static void add_entity_obj(Il2CppObject* o, int is_monster, Collected* c) {
    if (!o || !c || c->n >= ps::MAX_ENTITIES) return;
    Il2CppClass* k = class_of_obj(o);
    if (!k) return;
    EntFields* f = ent_fields(k);
    if (!f || !f->ready) return;
    c->seen++;
    Vec3 pos;
    if (!component_position(o, &pos)) {
        if (c->n == 0 && c->seen <= 4)
            blog("ent %p %s: no position\n", (void*)o, g_b.class_get_name(k) ? g_b.class_get_name(k) : "?");
        return;
    }
    if (ent_dead(f, o)) return;
    if (f->off_offline && read_bool(o, f->off_offline)) return;
    int hp = read_int_kind(o, f->off_hp ? f->off_hp : g_k.off_hp,
                           f->off_hp ? f->hp_kind : (int)g_k.off_hp_kind);
    if (hp <= 0) {
        c->hp_zero++;
        return;
    }
    ps::Entity e;
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.hp = hp;
    e.max_hp = read_int_kind(o, f->off_hp_max ? f->off_hp_max : g_k.off_hp_max,
                             f->off_hp_max ? f->hp_max_kind : (int)g_k.off_hp_max_kind);
    if (e.max_hp <= 0) e.max_hp = e.hp;
    if (f->off_id) span_read(o, f->off_id, &e.hero_id, sizeof(int));
    else if (g_k.off_hero_id) span_read(o, g_k.off_hero_id, &e.hero_id, sizeof(int));

    bool is_local = (c->local_player && o == c->local_player);
    if (!is_monster && c->have_local_show && c->local_show_pos.x == pos.x &&
        c->local_show_pos.y == pos.y && c->local_show_pos.z == pos.z) {
        is_local = true;
    }
    if (is_local) {
        c->have_local = true;
        c->local_pos = pos;
        if (f->off_camp) c->local_camp = 0, span_read(o, f->off_camp, &c->local_camp, sizeof(int));
        return;
    }

    if (is_monster) {
        e.team = 1;
    } else {
        bool same = false;
        if (f->off_same_camp) same = read_bool(o, f->off_same_camp) != 0;
        e.team = same ? 0 : 1;
    }
    e.visible = ent_visible(f, o);
    e.feet[0] = pos.x; e.feet[1] = pos.y; e.feet[2] = pos.z;
    float h = is_monster ? 1.5f : 1.8f;
    e.head[0] = pos.x; e.head[1] = pos.y + h; e.head[2] = pos.z;
    read_skill_cooldowns(o, f, &e);
    read_ent_name(o, f, e.name, ps::ENTITY_NAME_LEN);
    c->ents[c->n++] = e;
    if (c->seen <= 3 || c->n <= 2) {
        blog("ent[%d] %s pos=(%.1f,%.1f,%.1f) hp=%d/%d id=%d team=%d vis=%d name=%s\n",
             c->n - 1, g_b.class_get_name(k) ? g_b.class_get_name(k) : "?",
             pos.x, pos.y, pos.z, e.hp, e.max_hp, e.hero_id,
             e.team, e.visible ? 1 : 0, e.name);
    }
}

static Il2CppObject* read_static_obj(Il2CppField* f) {
    if (!f || !g_b.field_static_get_value) return NULL;
    Il2CppObject* o = NULL;
    g_b.field_static_get_value(f, &o);
    return o;
}

static Il2CppObject* get_manager_instance(void) {
    if (g_k.f_mgr_instance) {
        Il2CppObject* m = read_static_obj(g_k.f_mgr_instance);
        if (m) return m;
    }
    if (g_k.kManagerClass) {
        // Try get_Instance() property accessor.
        const Il2CppMethod* gi = class_method(g_k.kManagerClass, "get_Instance", 0);
        if (gi) {
            Il2CppObject* m = invoke_obj(gi, NULL, NULL);
            if (m) return m;
        }
    }
    if (g_k.f_mgr_instance_fallback) {
        Il2CppObject* m = read_static_obj(g_k.f_mgr_instance_fallback);
        if (m) return m;
    }
    if (g_k.kManagerClass && g_b.class_get_type && g_b.type_get_object) {
        const Il2CppType* mt = g_b.class_get_type(g_k.kManagerClass);
        Il2CppReflectionType* mt_obj = mt ? g_b.type_get_object(mt) : NULL;
        Il2CppObject* arr_obj = invoke_find(mt_obj);
        if (arr_obj) {
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            if (arr->max_length > 0) {
                Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
                for (uintptr_t i = 0; i < arr->max_length && i < 8; ++i)
                    if (items[i]) return items[i];
            }
        }
    }
    return NULL;
}

// ---- camera projection + FOV zoom ------------------------------------------
static Il2CppObject* pick_camera_obj(void) {
    if (g_k.m_get_main_camera) {
        Il2CppObject* mc = invoke_obj(g_k.m_get_main_camera, NULL, NULL);
        if (mc) return mc;
    }
    if (g_k.m_get_all_cameras) {
        Il2CppObject* arr_obj = invoke_obj(g_k.m_get_all_cameras, NULL, NULL);
        if (arr_obj) {
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            uintptr_t n = arr->max_length;
            if (n > 24) n = 24;
            Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
            for (uintptr_t i = 0; i < n; ++i)
                if (items[i]) return items[i];
        }
    }
    return NULL;
}

static bool camera_vp(Il2CppObject* cam, float out_vp[16]) {
    if (!cam || !g_k.m_get_proj_matrix || !g_k.m_get_world_to_cam) return false;
    Mat4 proj, view;
    if (!invoke_mat4(g_k.m_get_proj_matrix, cam, &proj)) return false;
    if (!invoke_mat4(g_k.m_get_world_to_cam, cam, &view)) return false;
    // Unity column-major: clip = P * (V * p); element(r,c) = m[r + c*4].
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k)
                s += proj.m[r + k * 4] * view.m[k + c * 4];
            out_vp[r + c * 4] = s;
        }
    }
    return true;
}

static Il2CppObject* g_fov_cam = NULL;
static float g_fov_base = 0.0f;
static bool g_fov_dirty = false;

static void apply_camera_fov(Il2CppObject* cam) {
    if (!cam || !g_k.m_get_fov || !g_k.m_set_fov) return;
    if (cam != g_fov_cam) {
        g_fov_cam = cam;
        float cur = 0.0f;
        if (invoke_float0(g_k.m_get_fov, cam, &cur) && cur > 1.0f && cur < 179.0f)
            g_fov_base = cur;
        else
            g_fov_base = 0.0f;
        g_fov_dirty = false;
    }
    if (g_fov_base <= 0.0f) return;
    ps::Runtime* rt = ps::runtime();
    if (!rt) return;
    int pct = rt->cfg.cam_fov_pct;
    if (pct < 50) pct = 50;
    if (pct > 150) pct = 150;
    if (pct == 100) {
        if (g_fov_dirty) {
            float target = g_fov_base;
            invoke_float1(g_k.m_set_fov, cam, target);
            g_fov_dirty = false;
        }
        return;
    }
    // Higher pct = zoomed in = narrower FOV.
    float target = g_fov_base * 100.0f / (float)pct;
    if (target < 5.0f) target = 5.0f;
    if (target > 170.0f) target = 170.0f;
    invoke_float1(g_k.m_set_fov, cam, target);
    g_fov_dirty = true;
}

static float g_unity_sw = 0.0f;
static float g_unity_sh = 0.0f;

static bool project_camera_point(Il2CppObject* cam, Vec3 p, ps::Engine* eng, float* ox, float* oy) {
    if (!cam || !eng || !ox || !oy) return false;
    // Camera.WorldToScreenPoint returns framebuffer pixels (Screen.width),
    // overlay draws in UIKit points; scale by view_points / Screen_pixels.
    float sx = 1.0f, sy = 1.0f;
    if (g_unity_sw > 1.0f && eng->screen_w > 1.0f) sx = eng->screen_w / g_unity_sw;
    if (g_unity_sh > 1.0f && eng->screen_h > 1.0f) sy = eng->screen_h / g_unity_sh;
    if (g_k.m_world_to_screen) {
        Vec3 v;
        if (!invoke_vec3_arg1(g_k.m_world_to_screen, cam, p, &v)) return false;
        if (!(v.z > 0.001f) || !(v.z == v.z)) return false;
        *ox = v.x * sx;
        *oy = eng->screen_h - v.y * sy; // Unity bottom-left origin -> UIKit top-left
        return true;
    }
    if (g_k.m_world_to_viewport) {
        Vec3 v;
        if (!invoke_vec3_arg1(g_k.m_world_to_viewport, cam, p, &v)) return false;
        if (!(v.z > 0.001f) || !(v.z == v.z)) return false;
        *ox = v.x * eng->screen_w;
        *oy = eng->screen_h - v.y * eng->screen_h;
        return true;
    }
    if (eng->view_layout == ps::MAT_COL_MAJOR_VP) {
        float cx = p.x * eng->view[0] + p.y * eng->view[4] + p.z * eng->view[8] + eng->view[12];
        float cy = p.x * eng->view[1] + p.y * eng->view[5] + p.z * eng->view[9] + eng->view[13];
        float cw = p.x * eng->view[3] + p.y * eng->view[7] + p.z * eng->view[11] + eng->view[15];
        if (!(cw > 0.001f) || !(cw == cw)) return false;
        float nx = cx / cw, ny = cy / cw;
        *ox = (nx * 0.5f + 0.5f) * eng->screen_w;
        *oy = (1.0f - (ny * 0.5f + 0.5f)) * eng->screen_h;
        return true;
    }
    return false;
}

static bool have_screen_projection(void) {
    return g_k.m_world_to_screen || g_k.m_world_to_viewport ||
           (g_k.m_get_proj_matrix && g_k.m_get_world_to_cam);
}

// ---- legacy LogicFighter fallback (FindObjectsOfType path) -----------------
static void collect_via_find_objects(Collected* c) {
    if (!g_k.kPlayerClass) return;
    if (!g_k.m_find_objects_of_type && !g_k.m_find_objects_of_type2 &&
        !g_k.m_find_objects_by_type1 && !g_k.m_find_objects_by_type2) return;
    const Il2CppType* pt = g_b.class_get_type ? g_b.class_get_type(g_k.kPlayerClass) : NULL;
    Il2CppReflectionType* type_obj = pt ? g_b.type_get_object(pt) : NULL;
    Il2CppObject* arr_obj = invoke_find(type_obj);
    if (!arr_obj) return;
    Il2CppArray* arr = (Il2CppArray*)arr_obj;
    uintptr_t n = arr->max_length;
    if (n > 512) n = 512;
    Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
    for (uintptr_t i = 0; i < n; ++i) {
        Il2CppObject* o = items[i];
        if (!o) continue;
        add_entity_obj(o, 0, c);
    }
}

} // namespace

// ---- public API -------------------------------------------------------------
extern "C" int ts_il2cpp_init(void) {
    if (g_b.ready) return 1;
    static int retry_tick = 0;
    if (g_b.tried && !g_b.ready) {
        if ((++retry_tick % 120) != 0) return 0;
        g_log_len = 0; // keep only the latest attempt's report
    }
    g_b.tried = true;
    if (!resolve_exports()) {
        blog("il2cpp: resolve_exports failed (attempt %d)\n", retry_tick);
        return 0;
    }
    Il2CppDomain* dom = g_b.domain_get();
    if (!dom) { blog("il2cpp: domain_get returned null\n"); return 0; }
    memset(&g_k, 0, sizeof(g_k));
    g_ef_n = 0;
    g_fov_cam = NULL;
    g_fov_dirty = false;

    g_k.asm_csharp = find_image(dom, "Assembly-CSharp.dll", "Assembly-CSharp");
    g_k.core_module = find_image(dom, "UnityEngine.CoreModule.dll", "UnityEngine.CoreModule");
    if (!g_k.core_module) g_k.core_module = find_image(dom, "UnityEngine.dll", "UnityEngine");
    blog("images: asm_csharp=%p core=%p\n", (const void*)g_k.asm_csharp, (const void*)g_k.core_module);
    if (!g_k.asm_csharp) {
        size_t n = 0;
        const Il2CppAssembly** asms = g_b.domain_get_assemblies(dom, &n);
        blog("images: assemblies=%zu list:", n);
        for (size_t i = 0; i < n && i < 32; ++i) {
            const Il2CppImage* im = asms && asms[i] ? g_b.assembly_get_image(asms[i]) : NULL;
            const char* nm = (im && g_b.image_get_name) ? g_b.image_get_name(im) : NULL;
            blog(" %s", nm ? nm : "?");
        }
        blog("\n");
        return 0;
    }
    if (!g_k.core_module) g_k.core_module = g_k.asm_csharp;

    bool uni = bind_engine_classes();
    bool game = bind_game_classes();
    g_k.ready = uni && game;
    g_b.ready = g_k.ready;
    if (g_b.ready) retry_tick = 0;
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
    char st[192];
    int sl = snprintf(st, sizeof(st),
                      "status: ticks=%d ents=%d cam=%d local=%d seen=%d hpzero=%d\n",
                      g_stat_ticks, g_stat_ents, g_stat_cam, g_stat_local,
                      g_stat_objs, g_stat_hpzero);
    if (sl > 0) fwrite(st, 1, (size_t)sl, fp);
    fclose(fp);
}

extern "C" int ts_il2cpp_update(void* engine_ptr) {
    ps::Engine* eng = (ps::Engine*)engine_ptr;
    if (!eng || !ts_il2cpp_ready()) return 0;

    // 1) Camera: pick active camera, apply FOV zoom, build fallback VP.
    Il2CppObject* cam = pick_camera_obj();
    if (cam) apply_camera_fov(cam);
    bool vp_ok = cam && camera_vp(cam, eng->view);
    if (vp_ok) eng->view_layout = ps::MAT_COL_MAJOR_VP;
    bool screen_api = have_screen_projection();

    // 2) Manager + ShowEntity dictionaries (Powersoft data path).
    Collected c;
    memset(&c, 0, sizeof(c));
    c.ents = eng->ents;
    c.include_monsters = ps::runtime() && ps::runtime()->cfg.feat[ps::F_ESP_MONSTER];

    if (g_k.asm_csharp) {
        Il2CppObject* mgr = get_manager_instance();
        if (mgr) {
            static bool logged_mgr = false;
            if (!logged_mgr) {
                logged_mgr = true;
                const char* mc = g_b.class_get_name(class_of_obj(mgr));
                blog("live manager=%s\n", mc ? mc : "?");
            }
            Il2CppClass* mk = class_of_obj(mgr);
            // local player show
            size_t o = 0;
            if (class_field(mk, "m_LocalPlayerShow", &o)) {
                Il2CppObject* lps = NULL;
                if (obj_read(mgr, o, &lps) && lps) {
                    Vec3 lp;
                    if (component_position(lps, &lp) && finite3(lp)) {
                        c.have_local_show = true;
                        c.local_show_pos = lp;
                        c.have_local = true;
                        c.local_pos = lp;
                    }
                }
            }
            if (class_field(mk, "m_LocalPlayer", &o)) {
                Il2CppObject* lp = NULL;
                if (obj_read(mgr, o, &lp) && lp) c.local_player = lp;
            }
            // Player dictionary
            if (class_field(mk, "m_dicPlayerShow", &o)) {
                Il2CppObject* dict = NULL;
                if (obj_read(mgr, o, &dict) && dict) {
                    Il2CppObject** items = NULL;
                    uintptr_t n = 0;
                    if (container_items(dict, &items, &n)) {
                        for (uintptr_t i = 0; i < n; ++i)
                            if (items[i]) add_entity_obj(items[i], 0, &c);
                    }
                }
            }
            // Monster dictionary
            if (c.include_monsters && class_field(mk, "m_dicMonsterShow", &o)) {
                Il2CppObject* dict = NULL;
                if (obj_read(mgr, o, &dict) && dict) {
                    Il2CppObject** items = NULL;
                    uintptr_t n = 0;
                    if (container_items(dict, &items, &n)) {
                        for (uintptr_t i = 0; i < n; ++i)
                            if (items[i]) add_entity_obj(items[i], 1, &c);
                    }
                }
            }
        }
    }

    // 3) Fallback: Unity FindObjectsOfType(LogicFighter) when dictionaries are absent.
    if (c.n == 0 && !c.have_local) {
        collect_via_find_objects(&c);
    }

    // Drop self if it slipped through by position (no m_LocalPlayerShow).
    if (c.have_local) {
        int w = 0;
        for (int i = 0; i < c.n; ++i) {
            float dx = c.ents[i].feet[0] - c.local_pos.x;
            float dy = c.ents[i].feet[1] - c.local_pos.y;
            float dz = c.ents[i].feet[2] - c.local_pos.z;
            if (dx * dx + dy * dy + dz * dz < 0.04f) continue;
            c.ents[w++] = c.ents[i];
        }
        c.n = w;
    }

    // 4) Project every entity's head/feet to UIKit pixels via the game camera.
    if (g_k.m_screen_width && g_k.m_screen_height) {
        int uw = 0, uh = 0;
        if (invoke_int0(g_k.m_screen_width, NULL, &uw) && uw > 1) g_unity_sw = (float)uw;
        if (invoke_int0(g_k.m_screen_height, NULL, &uh) && uh > 1) g_unity_sh = (float)uh;
    }
    if (cam && screen_api && eng->screen_w > 1.0f && eng->screen_h > 1.0f) {
        for (int i = 0; i < c.n; ++i) {
            ps::Entity& e = eng->ents[i];
            Vec3 hp = {e.head[0], e.head[1], e.head[2]};
            Vec3 fp = {e.feet[0], e.feet[1], e.feet[2]};
            float hx = 0, hy = 0, fx = 0, fy = 0;
            bool okh = project_camera_point(cam, hp, eng, &hx, &hy);
            bool okf = project_camera_point(cam, fp, eng, &fx, &fy);
            if (okh && okf) {
                e.has_screen = true;
                e.scr_head[0] = hx; e.scr_head[1] = hy;
                e.scr_feet[0] = fx; e.scr_feet[1] = fy;
            }
        }
    }

    if (c.have_local) {
        eng->local[0] = c.local_pos.x;
        eng->local[1] = c.local_pos.y;
        eng->local[2] = c.local_pos.z;
    }
    eng->ent_count = c.n;
    eng->game_ready = cam != NULL && c.n > 0 && (screen_api || vp_ok);

    g_stat_ticks++;
    g_stat_ents = c.n;
    g_stat_cam = cam ? 1 : 0;
    g_stat_local = c.have_local ? 1 : 0;
    g_stat_objs = c.seen;
    g_stat_hpzero = c.hp_zero;
    if ((++g_stat_updates % 600) == 0) ts_il2cpp_report();
    return (cam && (screen_api || vp_ok)) ? 1 : 0;
}
