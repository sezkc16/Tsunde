// il2cpp_bridge.cpp — live il2cpp reflection bridge into UnityFramework (MLBB).
// Mirrors what the original Powersoft build reaches through il2cpp:
//   Assembly-CSharp: LogicBattleManager.m_LocalPlayer, LogicFighter fields
//   (m_Hp, m_HpMax, m_HeroName, m_szTeamName, m_Name, m_HeroId, m_EntityCampType,
//    m_bVisible/m_bCanSight/m_bDeath, m_Level), transform position chain
//   (get_mainComponent -> get_transform -> get_position).
//   UnityEngine.CoreModule: Camera.allCameras + get_main, projectionMatrix /
//   worldToCameraMatrix, Object.FindObjectsOfType(Type), Component.get_transform.
// Every class, method and field is resolved by name at runtime; a readable
// capability report goes to Documents/tsunde_il2cpp.log.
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

    // optional exports (newer il2cpp builds)
    const Il2CppField* (*class_get_field_from_name)(Il2CppClass*, const char*);
    Il2CppClass* (*class_get_parent)(Il2CppClass*);
    uint32_t (*class_get_type_token)(Il2CppClass*);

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
    const Il2CppMethod* (*class_get_methods)(Il2CppClass*, void**);
    const char* (*method_get_name)(const Il2CppMethod*);
    int (*method_get_param_count)(const Il2CppMethod*);
};

Bridge g_b = {};

static char g_log[65536];
static int g_log_len = 0;
static int g_stat_ticks = 0;
static int g_stat_ents = 0;
static int g_stat_cam = 0;
static int g_stat_local = 0;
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
    void* p = dlsym(g_b.handle, name);
    *out = (T)p;
    return p != NULL;
}

template <typename T>
static bool sym_opt(const char* name, T* out) {
    void* p = dlsym(g_b.handle, name);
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

// Walk the class -> parent chain so inherited fields (m_Hp etc.) resolve.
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
// il2cpp_runtime_invoke with a value-type return boxes the struct:
// [klass, monitor, payload...]. Payload sits at offset 16.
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
    const Il2CppMethod* m_get_all_cameras;
    const Il2CppMethod* m_get_proj_matrix;
    const Il2CppMethod* m_get_world_to_cam;
    const Il2CppMethod* m_get_transform;       // Component.get_transform
    const Il2CppMethod* m_get_position;        // Transform.get_position
    const Il2CppMethod* m_find_objects_of_type;      // 1-arg (Type)
    const Il2CppMethod* m_find_objects_of_type2;     // 2-arg (Type, bool)

    const Il2CppMethod* m_player_get_transform;  // class-specific direct getter
    const Il2CppMethod* m_player_get_main;       // get_mainComponent
    const Il2CppMethod* m_main_get_transform;    // get_transform on component class

    // field bindings (LogicFighter and parents)
    size_t off_local_player;
    size_t off_hp, off_hp_max, off_hero_id, off_camp;
    size_t off_hero_name, off_name, off_team_name;
    size_t off_visible, off_can_sight, off_death, off_offline, off_connected, off_level;
    size_t off_transform_field, off_main_field, off_pos_field;
    size_t off_hp_kind;          // 1 int, 2 float, 0 heuristic
    size_t off_hp_max_kind;
    size_t off_hero_name_kind;
    size_t off_name_kind;
    size_t off_team_name_kind;
    bool has_local_player;
    bool has_transform_field;
    bool has_main_field;
    bool has_pos_field;
};

Bindings g_k = {};

// ---- init -------------------------------------------------------------------
static bool resolve_exports(void) {
    g_b.handle = dlopen(NULL, RTLD_LAZY);
    void* h2 = dlopen("UnityFramework.framework/UnityFramework", RTLD_LAZY | RTLD_NOLOAD);
    if (h2) g_b.handle = h2;
    if (!g_b.handle) return false;

    if (!sym("il2cpp_domain_get", &g_b.domain_get)) return false;
    if (!sym("il2cpp_domain_get_assemblies", &g_b.domain_get_assemblies)) return false;
    if (!sym("il2cpp_assembly_get_image", &g_b.assembly_get_image)) return false;
    if (!sym("il2cpp_class_from_name", &g_b.class_from_name)) return false;
    if (!sym("il2cpp_class_get_method_from_name", &g_b.class_get_method_from_name)) return false;
    sym_opt("il2cpp_image_get_class_count", &g_b.image_get_class_count);
    sym_opt("il2cpp_image_get_class", &g_b.image_get_class);
    sym_opt("il2cpp_class_get_name", &g_b.class_get_name);
    if (!sym("il2cpp_class_get_type", &g_b.class_get_type)) return false;
    if (!sym("il2cpp_type_get_object", &g_b.type_get_object)) return false;
    if (!sym("il2cpp_runtime_invoke", &g_b.runtime_invoke)) return false;
    sym_opt("il2cpp_image_get_name", &g_b.image_get_name);

    // Field lookup: preferred by-name export, else field list walk.
    bool by_name = sym_opt("il2cpp_class_get_field_from_name", &g_b.class_get_field_from_name);
    if (!sym_opt("il2cpp_class_get_field_count", &g_b.class_get_field_count) ||
        !sym_opt("il2cpp_class_get_fields", &g_b.class_get_fields) ||
        !sym_opt("il2cpp_field_get_name", &g_b.field_get_name) ||
        !sym_opt("il2cpp_field_get_offset", &g_b.field_get_offset)) {
        if (!by_name) return false;
    }
    sym_opt("il2cpp_class_get_parent", &g_b.class_get_parent);
    sym_opt("il2cpp_class_get_namespace", &g_b.class_get_namespace);
    sym_opt("il2cpp_field_get_type", &g_b.field_get_type);
    sym_opt("il2cpp_type_get_name", &g_b.type_get_name);
    sym_opt("il2cpp_type_get_type", &g_b.type_get_type);
    sym_opt("il2cpp_object_get_class", &g_b.object_get_class);
    sym_opt("il2cpp_class_get_methods", &g_b.class_get_methods);
    sym_opt("il2cpp_method_get_name", &g_b.method_get_name);
    sym_opt("il2cpp_method_get_param_count", &g_b.method_get_param_count);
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

    g_k.m_get_main_camera = class_method(g_k.kCamera, "get_main", 0);
    g_k.m_get_all_cameras = class_method(g_k.kCamera, "get_allCameras", 0);
    g_k.m_get_proj_matrix = class_method(g_k.kCamera, "get_projectionMatrix", 0);
    g_k.m_get_world_to_cam = class_method(g_k.kCamera, "get_worldToCameraMatrix", 0);
    g_k.m_get_transform = class_method(g_k.kComponent, "get_transform", 0);
    g_k.m_get_position = class_method(g_k.kTransform, "get_position", 0);
    g_k.m_find_objects_of_type = class_method(g_k.kObject, "FindObjectsOfType", 1);
    g_k.m_find_objects_of_type2 = class_method(g_k.kObject, "FindObjectsOfType", 2);
    if (!g_k.m_find_objects_of_type && !g_k.m_find_objects_of_type2) {
        // some Unity versions expose it on GameObject or Components
        g_k.m_find_objects_of_type = class_method(g_k.kObject, "FindObjectsOfTypeInternal", 1);
    }

    blog("unity: Camera=%p Transform=%p Component=%p Object=%p\n",
         (const void*)g_k.kCamera, (const void*)g_k.kTransform,
         (const void*)g_k.kComponent, (const void*)g_k.kObject);
    blog("unity: main=%d all=%d proj=%d view=%d get_transform=%d get_position=%d find=%d/%d\n",
         g_k.m_get_main_camera ? 1 : 0, g_k.m_get_all_cameras ? 1 : 0,
         g_k.m_get_proj_matrix ? 1 : 0, g_k.m_get_world_to_cam ? 1 : 0,
         g_k.m_get_transform ? 1 : 0, g_k.m_get_position ? 1 : 0,
         g_k.m_find_objects_of_type ? 1 : 0, g_k.m_find_objects_of_type2 ? 1 : 0);
    return g_k.m_get_proj_matrix && g_k.m_get_world_to_cam && g_k.m_get_transform &&
           g_k.m_get_position && (g_k.m_find_objects_of_type || g_k.m_find_objects_of_type2);
}

static const char* kHpNames[] = {"m_Hp", "m_iHp", "m_HpNow", "hp", "HP"};
static const char* kHpMaxNames[] = {"m_HpMax", "m_iHpMax", "m_MaxHp", "mMaxHp", "maxHp"};
static const char* kHeroIdNames[] = {"m_HeroId", "m_iOriginHeroId", "m_iHeroId", "m_HeroID", "m_uiHeroId"};
static const char* kHeroNameNames[] = {"m_HeroName", "m_szHeroName", "m_Name", "m_szName", "m_PlayerName"};
static const char* kTeamNames[] = {"m_szTeamName", "m_TeamName"};
static const char* kCampNames[] = {"m_EntityCampType", "m_iCampType", "m_CampType", "m_iEntityCampType"};
static const char* kVisibleNames[] = {"m_bVisible", "m_bCanSight"};
static const char* kDeathNames[] = {"m_bDeath", "m_bDead"};
static const char* kTransformFieldNames[] = {"m_Transform", "m_CachedTransform", "m_TransformComponent"};
static const char* kMainFieldNames[] = {"m_mainComponent", "m_MainComponent", "m_Component", "m_Obj"};
static const char* kPosFieldNames[] = {"m_Pos", "m_Position", "m_vPos"};

// Scan Assembly-CSharp for LogicFighter (with hp field) and the battle manager
// holding m_LocalPlayer. Reports what was found into the capability log.
static bool bind_game_classes(void) {
    if (!g_k.asm_csharp) return false;
    // Direct class lookup first; names taken from the Powersoft reflection list.
    Il2CppClass* player = NULL;
    Il2CppClass* manager = NULL;
    int player_score = 0, manager_score = 0;
    static const char* kPlayerNames[] = {"LogicFighter", "BattlePlayer", "LogicEntity",
                                         "LogicHero", "HeroBase", "EntityBase"};
    static const char* kManagerNames[] = {"LogicBattleManager", "BattleManager",
                                          "LogicBattle", "BattleInstance"};
    for (size_t i = 0; i < sizeof(kPlayerNames) / sizeof(kPlayerNames[0]); ++i) {
        Il2CppClass* k = g_b.class_from_name(g_k.asm_csharp, "", kPlayerNames[i]);
        if (!k) k = g_b.class_from_name(g_k.asm_csharp, "Assembly-CSharp", kPlayerNames[i]);
        if (!k) continue;
        size_t o = 0;
        if (class_field(k, "m_Hp", &o)) {
            player = k;
            player_score = 100 - (int)i;
            break;
        }
    }
    for (size_t i = 0; i < sizeof(kManagerNames) / sizeof(kManagerNames[0]); ++i) {
        Il2CppClass* k = g_b.class_from_name(g_k.asm_csharp, "", kManagerNames[i]);
        if (!k) k = g_b.class_from_name(g_k.asm_csharp, "Assembly-CSharp", kManagerNames[i]);
        if (!k) continue;
        size_t o = 0;
        if (class_field(k, "m_LocalPlayer", &o)) {
            manager = k;
            manager_score = 100 - (int)i;
            break;
        }
    }
    // Fallback: enumerate Assembly-CSharp classes when direct names miss.
    if ((!player || !manager) && g_b.image_get_class_count && g_b.image_get_class &&
        g_b.class_get_name) {
        size_t n = g_b.image_get_class_count(g_k.asm_csharp);
        if (n > 60000) n = 60000;
        blog("scan: Assembly-CSharp classes=%zu\n", n);
        for (size_t i = 0; i < n && (!player || !manager); ++i) {
            Il2CppClass* k = g_b.image_get_class(g_k.asm_csharp, i);
            if (!k) continue;
            const char* cn = g_b.class_get_name(k);
            if (!cn) continue;
            if (!player && (strcmp(cn, "LogicFighter") == 0 || strcmp(cn, "BattlePlayer") == 0 ||
                            str_has(cn, "LogicFighter") || (str_has(cn, "Fighter") && !str_has(cn, "Manager")))) {
                int sc = strcmp(cn, "LogicFighter") == 0 ? 100 :
                         (strcmp(cn, "BattlePlayer") == 0 ? 95 :
                          (str_has(cn, "LogicFighter") ? 80 : 30));
                size_t o = 0;
                if (class_field(k, "m_Hp", &o)) sc += 40;
                if (class_field(k, "m_HpMax", &o)) sc += 10;
                if (class_field(k, "m_HeroName", &o) || class_field(k, "m_Name", &o)) sc += 10;
                if (class_field(k, "m_Transform", &o) || class_field(k, "m_Obj", &o)) sc += 15;
                if (sc > player_score) { player_score = sc; player = k; }
            }
            if (!manager && str_has(cn, "BattleManager")) {
                int msc = strcmp(cn, "LogicBattleManager") == 0 ? 90 :
                          (strcmp(cn, "BattleManager") == 0 ? 80 : 40);
                size_t o = 0;
                if (class_field(k, "m_LocalPlayer", &o)) msc = 100;
                if (class_field(k, "m_bSameCampType", &o)) msc += 10;
                if (msc > manager_score) { manager_score = msc; manager = k; }
            }
        }
    }
    if (manager) {
        g_k.kManagerClass = manager;
        g_k.has_local_player = class_field(manager, "m_LocalPlayer", &g_k.off_local_player) != NULL;
        blog("bound manager class=%s local=%d off=%zu\n", g_b.class_get_name(manager),
             g_k.has_local_player ? 1 : 0, g_k.off_local_player);
    } else {
        blog("manager: no LogicBattleManager found\n");
    }
    if (!player) { blog("player: no LogicFighter found\n"); return false; }
    g_k.kPlayerClass = player;
    blog("bound player class=%s score=%d\n", g_b.class_get_name(player), player_score);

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
        if (f) { (void)f; break; }
    }
    for (size_t i = 0; i < sizeof(kDeathNames) / sizeof(kDeathNames[0]) && !g_k.off_death; ++i) {
        const Il2CppField* f = class_field(player, kDeathNames[i], &g_k.off_death);
        if (f) { (void)f; break; }
    }
    class_field(player, "m_bOffline", &g_k.off_offline);
    class_field(player, "m_bConnected", &g_k.off_connected);
    class_field(player, "m_Level", &g_k.off_level);

    // String-ish fields; only read fields whose il2cpp type is System.String.
    for (size_t i = 0; i < sizeof(kHeroNameNames) / sizeof(kHeroNameNames[0]) && !g_k.off_hero_name; ++i) {
        size_t o = 0;
        const Il2CppField* f = class_field(player, kHeroNameNames[i], &o);
        if (!f) continue;
        int kind = field_kind(f);
        if (kind == 0 || kind == 3) {
            g_k.off_hero_name = o;
            g_k.off_hero_name_kind = (size_t)kind;
        }
    }
    for (size_t i = 0; i < sizeof(kTeamNames) / sizeof(kTeamNames[0]) && !g_k.off_team_name; ++i) {
        size_t o = 0;
        const Il2CppField* f = class_field(player, kTeamNames[i], &o);
        if (!f) continue;
        int kind = field_kind(f);
        if (kind == 0 || kind == 3) {
            g_k.off_team_name = o;
            g_k.off_team_name_kind = (size_t)kind;
        }
    }
    g_k.off_name = g_k.off_hero_name; // used only when hero name field is absent
    g_k.off_name_kind = g_k.off_hero_name_kind;

    // Transform chain resolution.
    g_k.m_player_get_transform = class_method(player, "get_transform", 0);
    g_k.m_player_get_main = class_method(player, "get_mainComponent", 0);
    if (g_k.m_player_get_main && g_b.object_get_class) {
        // Discover the component class returned by get_mainComponent only when
        // we can test it later; use Component.get_transform as the fallback.
    }
    g_k.m_main_get_transform = g_k.m_get_transform;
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

    blog("fields: hp=%d(off=%zu kind=%zu) hpmax=%d(off=%zu kind=%zu) heroId=%d(off=%zu) camp=%d(off=%zu)\n",
         g_k.off_hp ? 1 : 0, g_k.off_hp, g_k.off_hp_kind,
         g_k.off_hp_max ? 1 : 0, g_k.off_hp_max, g_k.off_hp_max_kind,
         g_k.off_hero_id ? 1 : 0, g_k.off_hero_id,
         g_k.off_camp ? 1 : 0, g_k.off_camp);
    blog("fields: heroName=%d(off=%zu kind=%zu) teamName=%d(off=%zu kind=%zu) visible=%d(off=%zu) death=%d(off=%zu) level=%d(off=%zu)\n",
         g_k.off_hero_name ? 1 : 0, g_k.off_hero_name, g_k.off_hero_name_kind,
         g_k.off_team_name ? 1 : 0, g_k.off_team_name, g_k.off_team_name_kind,
         g_k.off_visible ? 1 : 0, g_k.off_visible,
         g_k.off_death ? 1 : 0, g_k.off_death,
         g_k.off_level ? 1 : 0, g_k.off_level);
    blog("position: direct_get_transform=%d get_mainComponent=%d transformField=%d(%zu) mainField=%d(%zu) posField=%d(%zu)\n",
         g_k.m_player_get_transform ? 1 : 0, g_k.m_player_get_main ? 1 : 0,
         g_k.has_transform_field ? 1 : 0, g_k.off_transform_field,
         g_k.has_main_field ? 1 : 0, g_k.off_main_field,
         g_k.has_pos_field ? 1 : 0, g_k.off_pos_field);

    if (!g_k.off_hp) {
        blog("player: no m_Hp field (walk parents unavailable=%d)\n", g_b.class_get_parent ? 0 : 1);
        return false;
    }
    return true;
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

static int read_bool(Il2CppObject* obj, size_t off) {
    if (!off) return 0;
    unsigned char b = 0;
    if (!span_read(obj, off, &b, sizeof(b))) return 0;
    return b ? 1 : 0;
}

static int read_int_auto(Il2CppObject* obj, size_t off, size_t kind) {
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
    // Unknown kind: int first (a float like 100.0f reinterprets as 1120403456,
    // far outside the sane HP range), then float fallback.
    if (iv >= 0 && iv <= 5000000) return iv;
    float f = 0.0f;
    if (!span_read(obj, off, &f, sizeof(f))) return 0;
    if (!(f == f) || f < 0.0f || f > 1.0e7f) return 0;
    return (int)f;
}

// Resolves the Unity world position for a LogicFighter object using the same
// path the Powersoft ESP uses: get_mainComponent -> get_transform -> get_position.
static bool entity_position(Il2CppObject* obj, Vec3* out) {
    if (!obj || !out) return false;

    const Il2CppMethod* get_tr = g_k.m_player_get_transform;
    if (!get_tr && g_k.has_transform_field) {
        Il2CppObject* tr = NULL;
        if (obj_read(obj, g_k.off_transform_field, &tr) && tr &&
            invoke_vec3(g_k.m_get_position, tr, out)) return true;
    }
    if (!get_tr && g_k.m_player_get_main) {
        Il2CppObject* comp = invoke_obj(g_k.m_player_get_main, obj, NULL);
        if (comp) {
            Il2CppObject* tr = invoke_obj(g_k.m_main_get_transform, comp, NULL);
            if (tr && invoke_vec3(g_k.m_get_position, tr, out)) return true;
        }
    }
    if (!get_tr && g_k.has_main_field) {
        Il2CppObject* comp = NULL;
        if (obj_read(obj, g_k.off_main_field, &comp) && comp) {
            Il2CppObject* tr = invoke_obj(g_k.m_main_get_transform, comp, NULL);
            if (tr && invoke_vec3(g_k.m_get_position, tr, out)) return true;
        }
    }
    if (get_tr) {
        Il2CppObject* tr = invoke_obj(get_tr, obj, NULL);
        if (tr && invoke_vec3(g_k.m_get_position, tr, out)) return true;
    } else {
        // LogicFighter derives from Component in some game builds.
        Il2CppObject* tr = invoke_obj(g_k.m_get_transform, obj, NULL);
        if (tr && invoke_vec3(g_k.m_get_position, tr, out)) return true;
    }
    // Direct position field fallback (Vector3 stored inline).
    if (g_k.has_pos_field && span_read(obj, g_k.off_pos_field, out, sizeof(Vec3))) {
        if (out->x == out->x && out->y == out->y && out->z == out->z &&
            (out->x != 0.0f || out->y != 0.0f || out->z != 0.0f)) return true;
    }
    return false;
}

// ---- live camera view-projection -------------------------------------------
struct CamEntry {
    Il2CppObject* cam;
    Mat4 proj;
    Mat4 view;
    float vp[16];
    bool ok;
};

static bool camera_vp(CamEntry* ce) {
    if (!ce || !ce->cam) return false;
    if (!invoke_mat4(g_k.m_get_proj_matrix, ce->cam, &ce->proj)) return false;
    if (!invoke_mat4(g_k.m_get_world_to_cam, ce->cam, &ce->view)) return false;
    // Unity: clip = P * (V * p); both column-major, element(r,c)=m[r + c*4].
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k)
                s += ce->proj.m[r + k * 4] * ce->view.m[k + c * 4];
            ce->vp[r + c * 4] = s;
        }
    }
    ce->ok = true;
    return true;
}

static bool vp_usable(const float m[16], Vec3 p, float* ox, float* oy) {
    float cx = p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12];
    float cy = p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13];
    float cw = p.x * m[3] + p.y * m[7] + p.z * m[11] + m[15];
    if (!(cw > 0.001f) || !(cw == cw)) return false;
    float nx = cx / cw;
    float ny = cy / cw;
    if (ox) *ox = nx;
    if (oy) *oy = ny;
    return nx >= -1.3f && nx <= 1.3f && ny >= -1.3f && ny <= 1.3f;
}

static bool pick_camera(ps::Engine* eng, float out_vp[16]) {
    // Reference point used to tell the battle camera from UI cameras.
    Vec3 ref;
    bool have_ref = false;
    if (eng->local[0] != 0.0f || eng->local[2] != 0.0f) {
        ref.x = eng->local[0]; ref.y = eng->local[1]; ref.z = eng->local[2];
        have_ref = true;
    } else if (eng->ent_count > 0) {
        ref.x = eng->ents[0].feet[0];
        ref.y = eng->ents[0].feet[1];
        ref.z = eng->ents[0].feet[2];
        have_ref = true;
    }

    // Main camera first (Camera.main), then Camera.allCameras entries.
    Il2CppObject* candidates[24];
    int nc = 0;
    if (g_k.m_get_main_camera) {
        Il2CppObject* mc = invoke_obj(g_k.m_get_main_camera, NULL, NULL);
        if (mc && nc < 24) candidates[nc++] = mc;
    }
    if (g_k.m_get_all_cameras) {
        Il2CppObject* arr_obj = invoke_obj(g_k.m_get_all_cameras, NULL, NULL);
        if (arr_obj) {
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            uintptr_t n = arr->max_length;
            if (n > 23) n = 23;
            Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
            for (uintptr_t i = 0; i < n; ++i) {
                Il2CppObject* c = items[i];
                if (!c) continue;
                bool dup = false;
                for (int j = 0; j < nc; ++j) if (candidates[j] == c) { dup = true; break; }
                if (!dup && nc < 24) candidates[nc++] = c;
            }
        }
    }
    if (nc == 0) return false;

    float fallback_vp[16];
    bool have_fallback = false;
    for (int i = 0; i < nc; ++i) {
        CamEntry ce;
        memset(&ce, 0, sizeof(ce));
        ce.cam = candidates[i];
        if (!camera_vp(&ce)) continue;
        if (!have_fallback) { memcpy(fallback_vp, ce.vp, sizeof(fallback_vp)); have_fallback = true; }
        if (!have_ref) {
            memcpy(out_vp, ce.vp, sizeof(ce.vp));
            return true;
        }
        float nx = 0.0f, ny = 0.0f;
        if (vp_usable(ce.vp, ref, &nx, &ny)) {
            memcpy(out_vp, ce.vp, sizeof(ce.vp));
            return true;
        }
        // Also test head-height point (feet may sit below frame edge).
        Vec3 head = {ref.x, ref.y + 1.8f, ref.z};
        if (vp_usable(ce.vp, head, &nx, &ny)) {
            memcpy(out_vp, ce.vp, sizeof(ce.vp));
            return true;
        }
    }
    if (have_fallback) {
        memcpy(out_vp, fallback_vp, sizeof(fallback_vp));
        return true;
    }
    return false;
}

static int local_team_camp = -1;

static void fill_one_entity(Il2CppObject* obj, const Vec3& pos, bool is_local,
                            int camp, ps::Entity* e) {
    memset(e, 0, sizeof(*e));
    e->valid = true;
    e->hp = read_int_auto(obj, g_k.off_hp, g_k.off_hp_kind);
    e->max_hp = g_k.off_hp_max ? read_int_auto(obj, g_k.off_hp_max, g_k.off_hp_max_kind) : 0;
    if (e->max_hp <= 0) e->max_hp = e->hp > 0 ? e->hp : 1;
    if (g_k.off_hero_id) span_read(obj, g_k.off_hero_id, &e->hero_id, sizeof(int));
    if (is_local) local_team_camp = camp;
    e->team = is_local ? 0 : (local_team_camp >= 0 && camp == local_team_camp ? 0 : 1);
    e->visible = g_k.off_visible ? (read_bool(obj, g_k.off_visible) != 0) : true;
    if (g_k.off_death && read_bool(obj, g_k.off_death)) e->hp = 0;
    if (g_k.off_offline && read_bool(obj, g_k.off_offline)) e->hp = 0;

    e->feet[0] = pos.x;
    e->feet[1] = pos.y;
    e->feet[2] = pos.z;
    e->head[0] = pos.x;
    e->head[1] = pos.y + 1.8f;
    e->head[2] = pos.z;

    if (g_k.off_hero_name) {
        Il2CppString* s = NULL;
        if (obj_read(obj, g_k.off_hero_name, (Il2CppObject**)&s) && s) {
            u16_to_utf8(s->chars, s->length, e->name, ps::ENTITY_NAME_LEN);
        }
    }
    if (e->name[0] == 0 && g_k.off_team_name) {
        Il2CppString* s = NULL;
        if (obj_read(obj, g_k.off_team_name, (Il2CppObject**)&s) && s) {
            u16_to_utf8(s->chars, s->length, e->name, ps::ENTITY_NAME_LEN);
        }
    }
}

} // namespace

// ---- public API -------------------------------------------------------------
extern "C" int ts_il2cpp_init(void) {
    if (g_b.ready) return 1;
    // Throttle failed retries so a missing export does not rescan 40k classes
    // every display frame; callers retry from ts_game_update (~2s cadence).
    static int retry_tick = 0;
    if (g_b.tried && !g_b.ready) {
        if ((++retry_tick % 120) != 0) return 0;
    }
    g_b.tried = true;
    if (!resolve_exports()) {
        if (retry_tick < 3) blog("il2cpp: exports not found (UnityFramework not loaded yet)\n");
        return 0;
    }
    Il2CppDomain* dom = g_b.domain_get();
    if (!dom) { blog("il2cpp: domain_get returned null\n"); return 0; }
    memset(&g_k, 0, sizeof(g_k));
    g_k.asm_csharp = find_image(dom, "Assembly-CSharp.dll", "Assembly-CSharp");
    g_k.core_module = find_image(dom, "UnityEngine.CoreModule.dll", "UnityEngine.CoreModule");
    if (!g_k.core_module) g_k.core_module = find_image(dom, "UnityEngine.dll", "UnityEngine");
    blog("images: asm_csharp=%p core=%p\n", (const void*)g_k.asm_csharp, (const void*)g_k.core_module);
    if (!g_k.asm_csharp || !g_k.core_module) return 0;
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
    char st[160];
    int sl = snprintf(st, sizeof(st), "status: ticks=%d ents=%d cam=%d local=%d\n",
                      g_stat_ticks, g_stat_ents, g_stat_cam, g_stat_local);
    if (sl > 0) fwrite(st, 1, (size_t)sl, fp);
    fclose(fp);
}

extern "C" int ts_il2cpp_update(void* engine_ptr) {
    ps::Engine* eng = (ps::Engine*)engine_ptr;
    if (!eng || !ts_il2cpp_ready()) return 0;

    // 1) Resolve the local player object from LogicBattleManager.m_LocalPlayer.
    Il2CppObject* local_player = NULL;
    if (g_k.kManagerClass && g_k.has_local_player) {
        const Il2CppType* mt = g_b.class_get_type(g_k.kManagerClass);
        Il2CppReflectionType* mt_obj = mt ? g_b.type_get_object(mt) : NULL;
        if (mt_obj) {
            void* args[2] = {(void*)mt_obj, NULL};
            Il2CppObject* arr_obj = g_k.m_find_objects_of_type
                ? invoke_obj(g_k.m_find_objects_of_type, NULL, args)
                : NULL;
            if (!arr_obj && g_k.m_find_objects_of_type2) {
                unsigned char include_inactive = 1;
                args[1] = &include_inactive;
                arr_obj = invoke_obj(g_k.m_find_objects_of_type2, NULL, args);
            }
            if (arr_obj) {
                Il2CppArray* arr = (Il2CppArray*)arr_obj;
                if (arr->max_length > 0) {
                    Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
                    for (uintptr_t i = 0; i < arr->max_length && i < 8; ++i) {
                        Il2CppObject* mgr = items[i];
                        if (!mgr) continue;
                        if (obj_read(mgr, g_k.off_local_player, &local_player) && local_player) break;
                    }
                }
            }
        }
    }

    // 2) FindObjectsOfType(LogicFighter) and fill the entity table.
    int out_count = 0;
    bool have_local_pos = false;
    Vec3 local_pos = {0.0f, 0.0f, 0.0f};
    Il2CppReflectionType* type_obj = NULL;
    if (g_k.kPlayerClass) {
        const Il2CppType* pt = g_b.class_get_type(g_k.kPlayerClass);
        if (pt) type_obj = g_b.type_get_object(pt);
    }
    if (type_obj) {
        void* args[2] = {(void*)type_obj, NULL};
        Il2CppObject* arr_obj = g_k.m_find_objects_of_type
            ? invoke_obj(g_k.m_find_objects_of_type, NULL, args)
            : NULL;
        if (!arr_obj && g_k.m_find_objects_of_type2) {
            unsigned char include_inactive = 1;
            args[1] = &include_inactive;
            arr_obj = invoke_obj(g_k.m_find_objects_of_type2, NULL, args);
        }
        if (arr_obj) {
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            uintptr_t n = arr->max_length;
            if (n > 512) n = 512;
            Il2CppObject** items = (Il2CppObject**)((unsigned char*)arr + 32);
            for (uintptr_t i = 0; i < n; ++i) {
                Il2CppObject* o = items[i];
                if (!o) continue;
                Vec3 pos;
                if (!entity_position(o, &pos)) continue;
                int camp = 0;
                if (g_k.off_camp) span_read(o, g_k.off_camp, &camp, sizeof(int));
                bool is_local = (local_player != NULL && o == local_player);
                if (is_local) {
                    local_pos = pos;
                    have_local_pos = true;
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
    if (have_local_pos) {
        eng->local[0] = local_pos.x;
        eng->local[1] = local_pos.y;
        eng->local[2] = local_pos.z;
    }

    // 3) Pick the battle camera (Camera.main / Camera.allCameras) and store VP.
    bool cam_ok = pick_camera(eng, eng->view);
    if (cam_ok) eng->view_layout = ps::MAT_COL_MAJOR_VP;
    eng->game_ready = cam_ok && out_count > 0;
    g_stat_ticks++;
    g_stat_ents = out_count;
    g_stat_cam = cam_ok ? 1 : 0;
    g_stat_local = have_local_pos ? 1 : 0;
    if ((++g_stat_updates % 600) == 0) ts_il2cpp_report();
    return cam_ok ? 1 : 0;
}
