// il2cpp_bridge.cpp — live il2cpp reflection bridge into UnityFramework (MLBB).
// Reconstructs the data path recovered from Powersoft's reflection strings:
//   Assembly-CSharp ShowEntity / LogicFighter objects carrying
//     m_Hp, m_HpMax, m_HeroName, m_sTeamName, m_Name, m_HeroId,
//     m_EntityCampType, m_bSameCampType, m_bInTransform, m_iOriginHeroId,
//     m_bCanSight, m_bVisible, m_bDeath, m_bOffline, m_bConnected,
//     m_Transform / get_mainComponent / get_transform / get_position,
//     m_SkillComp -> m_CoolDownComp -> m_DicCoolInfo -> GetCoolTime.
//   LogicBattleManager (static Instance / get_Instance / FindObjectsOfType)
//     -> ShowEntity dictionaries/lists and m_LocalPlayerShow.
//   UnityEngine.Camera.allCameras / WorldToViewportPoint / WorldToScreenPoint
//     / projectionMatrix * worldToCameraMatrix, Screen.width/height,
//     get_fieldOfView / set_fieldOfView for Camera Zoom.
// Resolved by name at runtime; fuzzy field matching is the fallback when a
// field is renamed on a newer build.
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
    uintptr_t max_length;   // elements start at +32 on 64-bit il2cpp
};

struct Il2CppString {
    void* klass;
    void* monitor;
    int32_t length;
    uint16_t chars[1];
};

struct Vec3 { float x, y, z; };
struct Mat4 { float m[16]; };  // Unity column-major: element(r,c) = m[r + c*4]

// ---- log buffer (keeps the most recent half on overflow) ------------------
static char g_log[65536];
static int g_log_len = 0;
static int g_stat_ticks = 0;
static int g_stat_ents = 0;
static int g_stat_onscreen = 0;
static int g_stat_cam = 0;
static int g_stat_local = 0;
static int g_stat_lcard = 0;
static int g_stat_objs = 0;
static int g_stat_posfail = 0;
static int g_stat_hpzero = 0;
static int g_stat_hpunknown = 0;
static int g_stat_mgr = 0;
static int g_stat_find = 0;
static int g_stat_finderr = 0;
static int g_stat_updates = 0;

static size_t slen(const char* s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    return n;
}

static void slog_move(char* dst, const char* src, size_t n) {
    if (!dst || !src || n == 0) return;
    if (dst < src) {
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    } else {
        for (size_t i = n; i > 0; --i) dst[i - 1] = src[i - 1];
    }
}

static void blog(const char* fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    if (g_log_len + n >= (int)sizeof(g_log) - 1) {
        int half = g_stat_ticks > 0 ? g_log_len / 2 : 0;
        if (half > 0) slog_move(g_log, g_log + half, (size_t)(g_log_len - half));
        g_log_len -= half;
        if (n > (int)sizeof(g_log) - 2 - g_log_len) n = (int)sizeof(g_log) - 2 - g_log_len;
        if (n < 0) n = 0;
    }
    memcpy(g_log + g_log_len, tmp, (size_t)n);
    g_log_len += n;
    g_log[g_log_len] = 0;
}

// ---- symbol handles across all loaded images ------------------------------
static void* g_sym_handles[128];
static int g_sym_handle_count = 0;

static void collect_symbol_handles(void) {
    g_sym_handle_count = 0;
    uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n && g_sym_handle_count < 127; ++i) {
        const char* nm = _dyld_get_image_name(i);
        if (!nm || !nm[0]) continue;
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
    static const char* kPaths[] = {
        "UnityFramework.framework/UnityFramework",
        "@rpath/UnityFramework.framework/UnityFramework",
        "Frameworks/UnityFramework.framework/UnityFramework",
    };
    for (size_t i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]); ++i) {
        void* h = dlopen(kPaths[i], RTLD_LAZY | RTLD_NOLOAD);
        if (!h) continue;
        p = dlsym(h, name);
        if (p) return p;
    }
    return NULL;
}

// ---- il2cpp exports -------------------------------------------------------
struct Bridge {
    bool tried;
    bool ready;
    Il2CppDomain* domain;

    Il2CppDomain* (*domain_get)(void);
    const Il2CppAssembly** (*domain_get_assemblies)(const Il2CppDomain*, size_t*);
    const Il2CppImage* (*assembly_get_image)(const Il2CppAssembly*);
    const char* (*image_get_name)(const Il2CppImage*);
    Il2CppClass* (*class_from_name)(const Il2CppImage*, const char*, const char*);
    const Il2CppMethod* (*class_get_method_from_name)(Il2CppClass*, const char*, int);
    size_t (*image_get_class_count)(const Il2CppImage*);
    Il2CppClass* (*image_get_class)(const Il2CppImage*, size_t);
    const char* (*class_get_name)(const Il2CppClass*);
    const char* (*class_get_namespace)(const Il2CppClass*);
    Il2CppClass* (*class_get_parent)(Il2CppClass*);
    const Il2CppType* (*class_get_type)(const Il2CppClass*);
    Il2CppReflectionType* (*type_get_object)(const Il2CppType*);
    Il2CppObject* (*runtime_invoke)(const Il2CppMethod*, Il2CppObject*, void**, void**);
    Il2CppClass* (*object_get_class)(Il2CppObject*);
    void* (*thread_attach)(void*);
    void* (*thread_current)(void);

    // fields
    const Il2CppField* (*class_get_field_from_name)(Il2CppClass*, const char*);
    size_t (*class_get_field_count)(const Il2CppClass*);
    const Il2CppField* (*class_get_fields)(const Il2CppClass*, void**);
    const char* (*field_get_name)(const Il2CppField*);
    size_t (*field_get_offset)(const Il2CppField*);
    int (*field_get_flags)(const Il2CppField*);
    const Il2CppType* (*field_get_type)(const Il2CppField*);
    void (*field_static_get_value)(const Il2CppField*, void*);

    // types
    char* (*type_get_name)(const Il2CppType*);
    int (*type_get_type)(const Il2CppType*);
    Il2CppClass* (*class_from_type)(const Il2CppType*);
    Il2CppClass* (*class_get_element_class)(Il2CppClass*);
    bool (*class_is_valuetype)(const Il2CppClass*);
    size_t (*class_instance_size)(Il2CppClass*);
};

Bridge g_b = {};

template <typename T>
static bool sym(const char* name, T* out) {
    *out = (T)dlsym_any(name);
    if (!*out) blog("il2cpp: missing export %s\n", name);
    return *out != NULL;
}

template <typename T>
static bool sym_opt(const char* name, T* out) {
    *out = (T)dlsym_any(name);
    return *out != NULL;
}

// ---- small string / memory helpers ---------------------------------------
static bool has_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    for (; *hay; ++hay) {
        const char* a = hay;
        const char* b = needle;
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
            if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
            if (ca != cb) break;
            ++a; ++b;
        }
        if (!*b) return true;
    }
    return false;
}

static bool eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static bool span_read(const void* base, size_t off, void* out, size_t n) {
    if (!base || !out || n == 0 || off > 0x100000) return false;
    memcpy(out, (const char*)base + off, n);
    return true;
}

static bool obj_read(const void* base, size_t off, Il2CppObject** out) {
    if (!out) return false;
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

static const char* cname(Il2CppClass* k) {
    if (!k || !g_b.class_get_name) return "";
    const char* n = g_b.class_get_name(k);
    return n ? n : "";
}

static Il2CppClass* class_of_obj(Il2CppObject* o) {
    if (!o || !g_b.object_get_class) return NULL;
    Il2CppClass* k = g_b.object_get_class(o);
    return (uintptr_t)k > 0x10000 ? k : NULL;
}

// ---- field iteration (walks class -> parent chain) ------------------------
typedef bool (*FieldFn)(Il2CppClass* owner, const Il2CppField* f, const char* name,
                        size_t off, void* ctx);

static bool for_each_field(Il2CppClass* k, FieldFn fn, void* ctx) {
    for (int depth = 0; k && depth < 8; ++depth) {
        Il2CppClass* owner = k;
        if (g_b.class_get_fields) {
            void* iter = NULL;
            for (int guard = 0; guard < 2048; ++guard) {
                const Il2CppField* f = g_b.class_get_fields(k, &iter);
                if (!f) break;
                const char* nm = g_b.field_get_name ? g_b.field_get_name(f) : NULL;
                size_t off = g_b.field_get_offset ? g_b.field_get_offset(f) : 0;
                if (fn(owner, f, nm ? nm : "", off, ctx)) return true;
            }
        } else if (g_b.class_get_field_count && g_b.class_get_field_from_name) {
            // No iterator: cannot enumerate unknown names on this build.
            break;
        }
        k = g_b.class_get_parent ? g_b.class_get_parent(k) : NULL;
    }
    return false;
}

static Il2CppClass* field_type_class(const Il2CppField* f) {
    if (!f || !g_b.field_get_type || !g_b.class_from_type) return NULL;
    const Il2CppType* t = g_b.field_get_type(f);
    return t ? g_b.class_from_type(t) : NULL;
}

static bool class_is_value(Il2CppClass* k) {
    if (!k) return false;
    if (g_b.class_is_valuetype) return g_b.class_is_valuetype(k) != 0;
    const char* n = cname(k);
    return has_ci(n, "Vector") || has_ci(n, "Int") || has_ci(n, "Float") ||
           has_ci(n, "Bool") || has_ci(n, "Double") || has_ci(n, "Long") ||
           has_ci(n, "Byte") || has_ci(n, "Short") || has_ci(n, "Char") ||
           has_ci(n, "Single") || has_ci(n, "Enum");
}

// 0 unknown, 1 integer/enum, 2 float, 3 string, 4 bool, 5 object reference
static int field_kind(const Il2CppField* f) {
    if (!f || !g_b.field_get_type) return 0;
    const Il2CppType* t = g_b.field_get_type(f);
    if (!t) return 0;
    if (g_b.type_get_type) {
        switch (g_b.type_get_type(t)) {
            case 2: return 4;                                    // BOOLEAN
            case 4: case 5: case 6: case 7:                      // I1 U1 I2 U2
            case 8: case 9: case 10: case 11: return 1;          // I4 U4 I8 U8
            case 12: case 13: return 2;                          // R4 R8
            case 14: return 3;                                   // STRING
            case 0x55: return 1;                                 // ENUM
            case 15: case 18: case 20: case 21: case 28: case 29: return 5;
            default: break;
        }
    }
    if (g_b.type_get_name) {
        const char* nm = g_b.type_get_name(t);
        if (nm) {
            if (strcmp(nm, "System.Boolean") == 0) return 4;
            if (strcmp(nm, "System.String") == 0) return 3;
            if (strcmp(nm, "System.Single") == 0 || strcmp(nm, "System.Double") == 0) return 2;
            if (strcmp(nm, "System.Int32") == 0 || strcmp(nm, "System.UInt32") == 0 ||
                strcmp(nm, "System.Int64") == 0 || strcmp(nm, "System.UInt64") == 0 ||
                strcmp(nm, "System.Int16") == 0 || strcmp(nm, "System.UInt16") == 0 ||
                strcmp(nm, "System.Byte") == 0 || strcmp(nm, "System.SByte") == 0)
                return 1;
        }
    }
    Il2CppClass* fc = field_type_class(f);
    if (fc) return class_is_value(fc) ? 0 : 5;
    return 0;
}

static bool class_is_array(Il2CppClass* k) {
    const char* n = cname(k);
    size_t len = slen(n);
    return len > 2 && n[len - 2] == '[' && n[len - 1] == ']';
}

static bool class_is_ref_type(Il2CppClass* k) {
    if (!k) return false;
    if (class_is_array(k)) return true;
    const char* n = cname(k);
    if (has_ci(n, "Dictionary") || has_ci(n, "List") || has_ci(n, "String")) return true;
    return !class_is_value(k);
}

static bool field_is_ref(const Il2CppField* f) {
    int kind = field_kind(f);
    if (kind == 3 || kind == 5) return true;
    if (kind == 1 || kind == 2 || kind == 4) return false;
    Il2CppClass* fc = field_type_class(f);
    return fc ? class_is_ref_type(fc) : false;
}

// Generic field picker. Exact names win; fuzzy_mode (-1 = off) is the fallback.
enum FuzzyMode {
    FM_NONE = -1, FM_HP, FM_HPMAX, FM_CAMP, FM_SAMECAMP, FM_DEAD, FM_VIS,
    FM_OFFLINE, FM_STR, FM_ID, FM_SKILLCOMP, FM_POS, FM_TRANSFORM, FM_MAIN,
    FM_LOCAL, FM_SKILLCD
};

static bool fuzzy_ok(int mode, const char* n, int kind, bool is_ref, const char* tcn) {
    if (!n || !n[0]) return false;
    switch (mode) {
        case FM_HP:
            if (!has_ci(n, "hp") || (kind != 1 && kind != 2)) return false;
            return !(has_ci(n, "max") || has_ci(n, "recover") || has_ci(n, "regen") ||
                     has_ci(n, "steal") || has_ci(n, "heal") || has_ci(n, "count") ||
                     has_ci(n, "rate") || has_ci(n, "pct") || has_ci(n, "percent") ||
                     has_ci(n, "bonus") || has_ci(n, "scale") || has_ci(n, "upper") ||
                     has_ci(n, "percent"));
        case FM_HPMAX:
            return has_ci(n, "hp") && (has_ci(n, "max") || has_ci(n, "full") || has_ci(n, "upper")) &&
                   (kind == 1 || kind == 2);
        case FM_CAMP:
            return has_ci(n, "camp") && !has_ci(n, "same") && (kind == 1 || kind == 0);
        case FM_SAMECAMP:
            return has_ci(n, "same") && has_ci(n, "camp") && (kind == 4 || kind == 1);
        case FM_DEAD:
            return (has_ci(n, "death") || has_ci(n, "dead") || eq_ci(n, "die")) &&
                   (kind == 4 || kind == 1);
        case FM_VIS:
            return (has_ci(n, "sight") || has_ci(n, "visible") || has_ci(n, "cansee")) &&
                   (kind == 4 || kind == 1);
        case FM_OFFLINE:
            return has_ci(n, "offline") && (kind == 4 || kind == 1);
        case FM_STR:
            if (kind != 3) return false;
            return has_ci(n, "heroname") || has_ci(n, "rolename") || has_ci(n, "playername") ||
                   (has_ci(n, "name") && !has_ci(n, "team") && !has_ci(n, "skill") &&
                    !has_ci(n, "anim") && !has_ci(n, "effect") && !has_ci(n, "state"));
        case FM_ID:
            if (kind != 1 && kind != 0) return false;
            return has_ci(n, "heroid") || has_ci(n, "hero_id") || has_ci(n, "originhero") ||
                   eq_ci(n, "m_id") || eq_ci(n, "id");
        case FM_SKILLCOMP:
            return is_ref && has_ci(n, "skill") && has_ci(n, "comp");
        case FM_POS:
            if (is_ref || kind == 3 || kind == 5) return false;
            if (!has_ci(n, "pos")) return false;
            if (tcn && tcn[0]) return has_ci(tcn, "Vector3");
            return has_ci(n, "position") || has_ci(n, "pos");
        case FM_TRANSFORM:
            return is_ref && tcn && has_ci(tcn, "Transform");
        case FM_MAIN:
            return is_ref && ((has_ci(n, "main") && has_ci(n, "comp")) || has_ci(n, "maincomponent"));
        case FM_LOCAL:
            return is_ref && has_ci(n, "local") &&
                   (has_ci(n, "player") || has_ci(n, "hero") || has_ci(n, "show") ||
                    has_ci(n, "fighter"));
        case FM_SKILLCD:
            return is_ref && has_ci(n, "cooldown") && (has_ci(n, "comp") || has_ci(n, "data") ||
                   has_ci(n, "info") || has_ci(n, "mgr"));
        default:
            return false;
    }
}

struct PickCtx {
    const char* const* names;
    int n_names;
    int fuzzy_mode;
    bool exact_only;
    bool require_static;
    bool static_known;
    bool found;
    const Il2CppField* f;
    char name[64];
    size_t off;
    int kind;
    bool is_ref;
    Il2CppClass* fcls;
    // fuzzy state
    int best_score;
};

static bool pick_field_cb(Il2CppClass*, const Il2CppField* f, const char* name,
                          size_t off, void* vp) {
    PickCtx* c = (PickCtx*)vp;
    if (!name || !name[0]) return false;
    if (c->require_static && c->static_known && g_b.field_get_flags) {
        if ((g_b.field_get_flags(f) & 0x10) == 0) return false;
    }
    int kind = field_kind(f);
    bool is_ref = field_is_ref(f);
    Il2CppClass* fcls = field_type_class(f);
    const char* tcn = cname(fcls);
    if (!c->exact_only) {
        if (!fuzzy_ok(c->fuzzy_mode, name, kind, is_ref, tcn)) return false;
        // Prefer names starting with m_ / shorter names.
        int sc = 10;
        if (name[0] == 'm' && name[1] == '_') sc += 5;
        if (c->fuzzy_mode == FM_HPMAX && has_ci(name, "hp") && has_ci(name, "max")) sc += 10;
        if (c->fuzzy_mode == FM_HP && eq_ci(name, "m_Hp")) sc += 10;
        if (sc <= c->best_score) return false;
        c->best_score = sc;
    } else {
        bool hit = false;
        for (int i = 0; i < c->n_names; ++i) {
            if (eq_ci(name, c->names[i])) { hit = true; break; }
        }
        if (!hit) return false;
    }
    c->found = true;
    c->f = f;
    c->off = off;
    c->kind = kind;
    c->is_ref = is_ref;
    c->fcls = fcls;
    size_t nl = slen(name);
    if (nl > sizeof(c->name) - 1) nl = sizeof(c->name) - 1;
    memcpy(c->name, name, nl);
    c->name[nl] = 0;
    if (c->exact_only) return true;
    return false;
}

static void fill_pick(PickCtx* out, const Il2CppField* f, const char* name, size_t off) {
    out->found = true;
    out->f = f;
    out->off = off;
    out->kind = field_kind(f);
    out->is_ref = field_is_ref(f);
    out->fcls = field_type_class(f);
    size_t nl = slen(name);
    if (nl > sizeof(out->name) - 1) nl = sizeof(out->name) - 1;
    for (size_t i = 0; i < nl; ++i) out->name[i] = name[i];
    out->name[nl] = 0;
}

static bool pick_field(Il2CppClass* k, const char* const* names, int n_names,
                       int fuzzy_mode, bool require_static, PickCtx* out) {
    if (!k || !out) return false;
    memset(out, 0, sizeof(*out));
    out->names = names;
    out->n_names = n_names;
    out->fuzzy_mode = fuzzy_mode;
    out->exact_only = true;
    out->require_static = require_static;
    out->static_known = g_b.field_get_flags != NULL;
    out->best_score = -1;
    // Direct lookup first: il2cpp_class_get_field_from_name is exported on
    // every build (Powersoft relies on it) while class_get_fields may not be.
    if (g_b.class_get_field_from_name) {
        Il2CppClass* cur = k;
        for (int depth = 0; cur && depth < 8; ++depth) {
            for (int i = 0; i < n_names; ++i) {
                if (!names[i]) continue;
                const Il2CppField* f = g_b.class_get_field_from_name(cur, names[i]);
                if (!f) continue;
                if (require_static && g_b.field_get_flags &&
                    (g_b.field_get_flags(f) & 0x10) == 0) continue;
                size_t off = g_b.field_get_offset ? g_b.field_get_offset(f) : 0;
                if (!off) {
                    if (!require_static) continue;
                    off = 1;  // static: first field can sit at static-blob offset 0
                }
                fill_pick(out, f, names[i], off);
                return true;
            }
            cur = g_b.class_get_parent ? g_b.class_get_parent(cur) : NULL;
        }
    }
    if (g_b.class_get_fields) {
        if (for_each_field(k, pick_field_cb, out) && out->found) return true;
    }
    if (fuzzy_mode < 0 || require_static || !g_b.class_get_fields) return false;
    memset(out, 0, sizeof(*out));
    out->names = names;
    out->n_names = n_names;
    out->fuzzy_mode = fuzzy_mode;
    out->exact_only = false;
    out->require_static = false;
    out->static_known = g_b.field_get_flags != NULL;
    out->best_score = -1;
    for_each_field(k, pick_field_cb, out);
    return out->found;
}

static size_t class_field_off(Il2CppClass* k, const char* name) {
    if (!k || !name) return 0;
    if (g_b.class_get_field_from_name) {
        const Il2CppField* f = g_b.class_get_field_from_name(k, name);
        if (f && g_b.field_get_offset) return g_b.field_get_offset(f);
        if (f) return 1;
    }
    return 0;
}

// ---- method lookup across parents ----------------------------------------
// class_method_n: try several candidate names, exact arg count.
static const Il2CppMethod* class_method_n(Il2CppClass* k, const char* const* names, int n,
                                          bool ignore_args, int argc) {
    (void)ignore_args;
    if (!k || !g_b.class_get_method_from_name) return NULL;
    for (int depth = 0; k && depth < 8; ++depth) {
        for (int i = 0; i < n; ++i) {
            const Il2CppMethod* m = g_b.class_get_method_from_name(k, names[i], argc);
            if (m) return m;
        }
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

// ---- boxing / runtime_invoke helpers -------------------------------------
static const size_t kBoxHeader = 16;  // Il2CppObject { klass, monitor }

// il2cpp requires the calling OS thread to be attached to the domain before
// runtime_invoke. thread_attach wants the domain pointer, not NULL; an already
// attached thread returns its existing thread object and is a no-op.
static void ensure_thread_attached(void) {
    if (g_b.thread_current && g_b.thread_current()) return;
    if (g_b.thread_attach && g_b.domain) (void)g_b.thread_attach(g_b.domain);
}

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

// ---- bindings -------------------------------------------------------------
struct EntFields;  // defined below

struct Bindings {
    bool ready;
    const Il2CppImage* asm_csharp;
    const Il2CppImage* core_module;

    Il2CppClass* kCamera;
    Il2CppClass* kScreen;
    Il2CppClass* kTransform;
    Il2CppClass* kComponent;
    Il2CppClass* kObject;
    Il2CppClass* kManagerClass;
    Il2CppClass* kPrimary;
    Il2CppClass* ent_classes[16];
    int n_ent_classes;

    const Il2CppMethod* m_get_main_camera;
    const Il2CppMethod* m_get_all_cameras;
    const Il2CppMethod* m_get_proj_matrix;
    const Il2CppMethod* m_get_world_to_cam;
    const Il2CppMethod* m_get_cam_depth;
    const Il2CppMethod* m_get_cam_ortho;
    const Il2CppMethod* m_get_cam_enabled;
    const Il2CppMethod* m_world_to_screen;
    const Il2CppMethod* m_world_to_viewport;
    const Il2CppMethod* m_get_fov;
    const Il2CppMethod* m_set_fov;
    const Il2CppMethod* m_screen_width;
    const Il2CppMethod* m_screen_height;
    const Il2CppMethod* m_get_transform;   // Component.get_transform
    const Il2CppMethod* m_get_position;    // Transform.get_position

    const Il2CppMethod* m_find_by_type1;   // FindObjectsOfType(Type)
    const Il2CppMethod* m_find_by_type2;   // FindObjectsOfType(Type, bool)
    const Il2CppMethod* m_find_by_type_22_1;  // FindObjectsByType(Type)
    const Il2CppMethod* m_find_by_type_22_2;  // FindObjectsByType(Type, FindObjectsSortMode)

    Il2CppField* f_mgr_instance;
    const Il2CppMethod* m_mgr_get_instance;
};

Bindings g_k = {};

// ---- engine class binding -------------------------------------------------
static Il2CppClass* class_any(const char* ns, const char* name) {
    if (!ns || !name || !g_b.class_from_name) return NULL;
    const Il2CppImage* imgs[2] = {g_k.core_module, g_k.asm_csharp};
    for (int i = 0; i < 2; ++i) {
        if (!imgs[i]) continue;
        Il2CppClass* k = g_b.class_from_name(imgs[i], ns, name);
        if (k) return k;
    }
    return NULL;
}

static Il2CppClass* class_asm_any_ns(const char* name) {
    if (!name || !g_b.class_from_name) return NULL;
    static const char* kNs[] = {"", "Assembly-CSharp", "MLBB", "Game", "Battle",
                                "Logic", "Hero", "Player", "Show", "Entity", "MOBA"};
    const Il2CppImage* imgs[2] = {g_k.asm_csharp, g_k.core_module};
    for (int j = 0; j < 2; ++j) {
        if (!imgs[j]) continue;
        for (int i = 0; i < (int)(sizeof(kNs) / sizeof(kNs[0])); ++i) {
            Il2CppClass* k = g_b.class_from_name(imgs[j], kNs[i], name);
            if (k) return k;
        }
    }
    return NULL;
}

static void bind_engine_classes(void) {
    g_k.kCamera = class_any("UnityEngine", "Camera");
    g_k.kScreen = class_any("UnityEngine", "Screen");
    g_k.kTransform = class_any("UnityEngine", "Transform");
    g_k.kComponent = class_any("UnityEngine", "Component");
    g_k.kObject = class_any("UnityEngine", "Object");
    if (!g_k.kCamera || !g_k.kTransform || !g_k.kComponent || !g_k.kObject) {
        blog("unity: class missing Camera=%d Transform=%d Component=%d Object=%d\n",
             g_k.kCamera ? 1 : 0, g_k.kTransform ? 1 : 0,
             g_k.kComponent ? 1 : 0, g_k.kObject ? 1 : 0);
        return;
    }
    if (g_k.kScreen) {
        g_k.m_screen_width = class_method(g_k.kScreen, "get_width", 0);
        g_k.m_screen_height = class_method(g_k.kScreen, "get_height", 0);
    }
    g_k.m_get_main_camera = class_method(g_k.kCamera, "get_main", 0);
    g_k.m_get_all_cameras = class_method(g_k.kCamera, "get_allCameras", 0);
    g_k.m_get_proj_matrix = class_method(g_k.kCamera, "get_projectionMatrix", 0);
    g_k.m_get_world_to_cam = class_method(g_k.kCamera, "get_worldToCameraMatrix", 0);
    g_k.m_get_cam_depth = class_method(g_k.kCamera, "get_depth", 0);
    g_k.m_get_cam_ortho = class_method(g_k.kCamera, "get_orthographic", 0);
    g_k.m_get_cam_enabled = class_method(g_k.kCamera, "get_enabled", 0);
    g_k.m_world_to_screen = class_method(g_k.kCamera, "WorldToScreenPoint", 1);
    g_k.m_world_to_viewport = class_method(g_k.kCamera, "WorldToViewportPoint", 1);
    g_k.m_get_fov = class_method(g_k.kCamera, "get_fieldOfView", 0);
    g_k.m_set_fov = class_method(g_k.kCamera, "set_fieldOfView", 1);
    g_k.m_get_transform = class_method(g_k.kComponent, "get_transform", 0);
    g_k.m_get_position = class_method(g_k.kTransform, "get_position", 0);

    g_k.m_find_by_type1 = class_method(g_k.kObject, "FindObjectsOfType", 1);
    g_k.m_find_by_type2 = class_method(g_k.kObject, "FindObjectsOfType", 2);
    g_k.m_find_by_type_22_1 = class_method(g_k.kObject, "FindObjectsByType", 1);
    g_k.m_find_by_type_22_2 = class_method(g_k.kObject, "FindObjectsByType", 2);
    if (!g_k.m_find_by_type1 && !g_k.m_find_by_type2 &&
        !g_k.m_find_by_type_22_1 && !g_k.m_find_by_type_22_2) {
        g_k.m_find_by_type1 = class_method(g_k.kObject, "FindObjectsOfTypeInternal", 1);
    }
    blog("unity: main=%d all=%d w2s=%d w2vp=%d proj=%d view=%d fov=%d/%d screen=%d/%d find=%d/%d/%d/%d\n",
         g_k.m_get_main_camera ? 1 : 0, g_k.m_get_all_cameras ? 1 : 0,
         g_k.m_world_to_screen ? 1 : 0, g_k.m_world_to_viewport ? 1 : 0,
         g_k.m_get_proj_matrix ? 1 : 0, g_k.m_get_world_to_cam ? 1 : 0,
         g_k.m_get_fov ? 1 : 0, g_k.m_set_fov ? 1 : 0,
         g_k.m_screen_width ? 1 : 0, g_k.m_screen_height ? 1 : 0,
         g_k.m_find_by_type1 ? 1 : 0, g_k.m_find_by_type2 ? 1 : 0,
         g_k.m_find_by_type_22_1 ? 1 : 0, g_k.m_find_by_type_22_2 ? 1 : 0);
}

// ---- symbol resolution ----------------------------------------------------
static bool resolve_exports(void) {
    collect_symbol_handles();
    blog("il2cpp: symbol handles=%d\n", g_sym_handle_count);

    if (!sym("il2cpp_domain_get", &g_b.domain_get)) return false;
    if (!sym("il2cpp_domain_get_assemblies", &g_b.domain_get_assemblies)) return false;
    if (!sym("il2cpp_assembly_get_image", &g_b.assembly_get_image)) return false;
    if (!sym("il2cpp_class_from_name", &g_b.class_from_name)) return false;
    sym_opt("il2cpp_image_get_name", &g_b.image_get_name);
    sym_opt("il2cpp_image_get_class_count", &g_b.image_get_class_count);
    sym_opt("il2cpp_image_get_class", &g_b.image_get_class);
    sym_opt("il2cpp_class_get_name", &g_b.class_get_name);
    sym_opt("il2cpp_class_get_namespace", &g_b.class_get_namespace);
    sym_opt("il2cpp_class_get_parent", &g_b.class_get_parent);
    sym_opt("il2cpp_class_get_method_from_name", &g_b.class_get_method_from_name);
    sym_opt("il2cpp_class_get_type", &g_b.class_get_type);
    sym_opt("il2cpp_type_get_object", &g_b.type_get_object);
    sym_opt("il2cpp_runtime_invoke", &g_b.runtime_invoke);
    sym_opt("il2cpp_object_get_class", &g_b.object_get_class);
    sym_opt("il2cpp_thread_attach", &g_b.thread_attach);
    sym_opt("il2cpp_thread_current", &g_b.thread_current);
    sym_opt("il2cpp_class_get_field_from_name", &g_b.class_get_field_from_name);
    sym_opt("il2cpp_class_get_field_count", &g_b.class_get_field_count);
    sym_opt("il2cpp_class_get_fields", &g_b.class_get_fields);
    sym_opt("il2cpp_field_get_name", &g_b.field_get_name);
    sym_opt("il2cpp_field_get_offset", &g_b.field_get_offset);
    sym_opt("il2cpp_field_get_flags", &g_b.field_get_flags);
    sym_opt("il2cpp_field_get_type", &g_b.field_get_type);
    sym_opt("il2cpp_field_static_get_value", &g_b.field_static_get_value);
    sym_opt("il2cpp_type_get_name", &g_b.type_get_name);
    sym_opt("il2cpp_type_get_type", &g_b.type_get_type);
    sym_opt("il2cpp_class_from_il2cpp_type", &g_b.class_from_type);
    sym_opt("il2cpp_class_get_element_class", &g_b.class_get_element_class);
    sym_opt("il2cpp_class_is_valuetype", &g_b.class_is_valuetype);
    sym_opt("il2cpp_class_instance_size", &g_b.class_instance_size);

    bool invoke = g_b.runtime_invoke != NULL;
    bool fields = g_b.class_get_field_from_name != NULL ||
                  (g_b.class_get_fields && g_b.field_get_name && g_b.field_get_offset);
    bool scan = g_b.image_get_class_count && g_b.image_get_class && g_b.class_get_name;
    blog("il2cpp: invoke=%d fields=%d scan=%d typeinfo=%d containers=%d\n",
         invoke ? 1 : 0, fields ? 1 : 0, scan ? 1 : 0,
         (g_b.field_get_type && g_b.type_get_type) ? 1 : 0,
         (g_b.class_from_type && g_b.class_get_element_class) ? 1 : 0);
    if (!invoke) blog("il2cpp: critical export il2cpp_runtime_invoke missing\n");
    if (!fields) blog("il2cpp: no field lookup exports\n");
    if (!scan) blog("il2cpp: no image class scan exports\n");
    return invoke && fields;
}

static const Il2CppImage* find_image(const Il2CppDomain* dom, const char* file, const char* shortname) {
    if (!dom || !g_b.domain_get_assemblies || !g_b.assembly_get_image) return NULL;
    size_t n = 0;
    const Il2CppAssembly** asms = g_b.domain_get_assemblies(dom, &n);
    if (!asms || n > 4096) return NULL;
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

// ---- FindObjectsOfType / FindObjectsByType across Unity versions --------
static Il2CppObject* invoke_find(Il2CppReflectionType* type_obj) {
    if (!type_obj) return NULL;
    // runtime_invoke takes an array of pointers to argument values; the
    // reflection Type argument is a reference, so args[0] must point at the
    // slot holding the object pointer (not the pointer itself).
    void* type_arg = (void*)type_obj;
    void* args[2] = {&type_arg, NULL};
    Il2CppObject* r = NULL;
    if (g_k.m_find_by_type_22_1) {
        r = invoke_obj(g_k.m_find_by_type_22_1, NULL, args);
        if (r) return r;
    }
    if (g_k.m_find_by_type_22_2) {
        int sort_mode = 0;
        args[1] = &sort_mode;
        r = invoke_obj(g_k.m_find_by_type_22_2, NULL, args);
        if (r) return r;
    }
    if (g_k.m_find_by_type1) {
        args[1] = NULL;
        r = invoke_obj(g_k.m_find_by_type1, NULL, args);
        if (r) return r;
    }
    if (g_k.m_find_by_type2) {
        unsigned char inc = 1;
        args[1] = &inc;
        r = invoke_obj(g_k.m_find_by_type2, NULL, args);
        if (r) return r;
    }
    return NULL;
}

// ---- per-class field cache for entity objects ----------------------------
struct EntFields {
    Il2CppClass* k;
    size_t off_hp, off_hp_max, off_id, off_camp, off_pos, off_level;
    size_t off_dead, off_same_camp, off_vis, off_offline;
    size_t off_hero_name, off_role_name, off_name, off_team_name, off_skill_comp, off_cool_comp;
    int hp_kind, hp_max_kind, level_kind;
    const Il2CppMethod* m_pos;
    const Il2CppMethod* m_pos2;
    const Il2CppMethod* m_visible;
    const Il2CppMethod* m_death;
};

static EntFields g_ef[48];
static int g_ef_n = 0;

static const char* const kHpNames[] = {"m_Hp", "m_HP", "m_hp", "m_iHp", "m_HpNow",
    "m_HpCur", "m_fHp", "m_CurHp", "m_curHp", "hp", "Hp", "HP"};
static const char* const kHpMaxNames[] = {"m_HpMax", "m_HPMax", "m_hpMax", "m_iHpMax",
    "m_MaxHp", "mMaxHp", "m_fHpMax", "m_MaxHP", "m_HpMaxValue", "maxHp"};
static const char* const kIdNames[] = {"m_iOriginHeroId", "m_HeroId", "m_iHeroId",
    "m_HeroID", "m_iHeroID", "m_HeroIdOrigin", "m_OriginHeroId", "m_ID"};
static const char* const kCampNames[] = {"m_EntityCampType", "m_CampType", "m_iCampType",
    "m_Camp", "m_camp", "m_TeamType", "m_CampTypeEnum", "m_EntityCamp"};
static const char* const kSameNames[] = {"m_bSameCampType", "m_bSameCamp", "m_SameCampType",
    "m_bIsSameCamp", "m_SameCamp"};
static const char* const kDeadNames[] = {"m_bDeath", "m_bDead", "m_bIsDead", "m_IsDead",
    "m_Dead", "m_dead", "m_bDie"};
// Real ShowEntity flags (idx 11783): canSight / m_CanSightA / m_CanSightB / m_bLastCanSight.
static const char* const kVisNames[] = {"m_bCanSight", "canSight", "m_CanSightA", "m_CanSightB",
    "m_bLastCanSight", "m_bVisible", "m_CanSight", "m_bCanSee", "m_bVisibleToEnemy", "m_bInSight"};
static const char* const kOfflineNames[] = {"m_bOffline", "m_Offline", "m_bIsOffline"};
static const char* const kPosNames[] = {"m_vCachePosition", "m_CachePosition", "m_vPos",
    "m_Pos", "m_Position", "m_vPosition", "m_vecPos", "m_vWorldPos", "m_WorldPos"};
static const char* const kLevelNames[] = {"m_Level", "m_iLevel", "m_uLevel", "m_LevelValue"};
static const char* const kSkillCompNames[] = {"m_SkillComp", "m_OwnSkillComp", "m_pSkillComp"};
static const char* const kCoolCompNames[] = {"m_ShowCoolDownComp", "m_CoolDownComp",
    "m_ShowCoolDown", "m_pCoolDownComp"};
static const char* const kSkillCDNames[] = {"m_CoolDownComp", "m_CoolDownComponent",
    "m_CoolDown", "m_pCoolDownComp", "m_CoolDownData"};

static EntFields* ent_fields(Il2CppClass* k) {
    if (!k) return NULL;
    for (int i = 0; i < g_ef_n; ++i)
        if (g_ef[i].k == k) return &g_ef[i];
    if (g_ef_n >= 48) return &g_ef[0];
    EntFields* f = &g_ef[g_ef_n++];
    memset(f, 0, sizeof(*f));
    f->k = k;

    PickCtx p;
    if (pick_field(k, kHpNames, (int)(sizeof(kHpNames) / sizeof(kHpNames[0])), FM_HP, false, &p)) {
        f->off_hp = p.off ? p.off : 1; f->hp_kind = p.kind;
    }
    if (pick_field(k, kHpMaxNames, (int)(sizeof(kHpMaxNames) / sizeof(kHpMaxNames[0])), FM_HPMAX, false, &p)) {
        f->off_hp_max = p.off ? p.off : 1; f->hp_max_kind = p.kind;
    }
    if (pick_field(k, kIdNames, (int)(sizeof(kIdNames) / sizeof(kIdNames[0])), FM_ID, false, &p))
        f->off_id = p.off;
    if (pick_field(k, kCampNames, (int)(sizeof(kCampNames) / sizeof(kCampNames[0])), FM_CAMP, false, &p))
        f->off_camp = p.off;
    if (pick_field(k, kSameNames, (int)(sizeof(kSameNames) / sizeof(kSameNames[0])), FM_SAMECAMP, false, &p))
        f->off_same_camp = p.off;
    if (pick_field(k, kDeadNames, (int)(sizeof(kDeadNames) / sizeof(kDeadNames[0])), FM_DEAD, false, &p))
        f->off_dead = p.off;
    if (pick_field(k, kVisNames, (int)(sizeof(kVisNames) / sizeof(kVisNames[0])), FM_VIS, false, &p))
        f->off_vis = p.off;
    if (pick_field(k, kOfflineNames, (int)(sizeof(kOfflineNames) / sizeof(kOfflineNames[0])), FM_OFFLINE, false, &p))
        f->off_offline = p.off;
    if (pick_field(k, kPosNames, (int)(sizeof(kPosNames) / sizeof(kPosNames[0])), FM_POS, false, &p))
        f->off_pos = p.off;
    if (pick_field(k, kSkillCompNames, (int)(sizeof(kSkillCompNames) / sizeof(kSkillCompNames[0])), FM_SKILLCOMP, false, &p))
        f->off_skill_comp = p.off;
    if (pick_field(k, kCoolCompNames, (int)(sizeof(kCoolCompNames) / sizeof(kCoolCompNames[0])), FM_SKILLCD, false, &p))
        f->off_cool_comp = p.off;
    if (pick_field(k, kLevelNames, (int)(sizeof(kLevelNames) / sizeof(kLevelNames[0])), FM_NONE, false, &p)) {
        f->off_level = p.off; f->level_kind = p.kind;
    }

    static const char* const kHeroNames[] = {"m_HeroName", "m_szHeroName", "m_RoleName",
        "m_szRoleName", "m_Name", "m_szName", "m_PlayerName"};
    if (pick_field(k, kHeroNames, (int)(sizeof(kHeroNames) / sizeof(kHeroNames[0])), FM_STR, false, &p)) {
        if (strcmp(p.name, "m_RoleName") == 0 || strcmp(p.name, "m_szRoleName") == 0)
            f->off_role_name = p.off;
        else if (strcmp(p.name, "m_Name") == 0 || strcmp(p.name, "m_szName") == 0 ||
                 strcmp(p.name, "m_PlayerName") == 0)
            f->off_name = p.off;
        else
            f->off_hero_name = p.off;
    }
    static const char* const kRoleNames[] = {"m_RoleName", "m_szRoleName", "m_NAME"};
    if (!f->off_role_name && pick_field(k, kRoleNames, (int)(sizeof(kRoleNames) / sizeof(kRoleNames[0])), FM_NONE, false, &p))
        f->off_role_name = p.off;
    static const char* const kPlainNames[] = {"m_Name", "m_szName", "m_PlayerName"};
    if (!f->off_name && pick_field(k, kPlainNames, (int)(sizeof(kPlainNames) / sizeof(kPlainNames[0])), FM_NONE, false, &p))
        f->off_name = p.off;
    static const char* const kTeamNames[] = {"m_sTeamName", "m_sTeamSimpleName", "m_szTeamName",
        "m_TeamName"};
    if (pick_field(k, kTeamNames, (int)(sizeof(kTeamNames) / sizeof(kTeamNames[0])), FM_NONE, false, &p))
        f->off_team_name = p.off;

    static const char* const kPosMethods[] = {"getPosition", "get_Position", "getPos"};
    f->m_pos = class_method_n(k, kPosMethods, 3, false, 0);
    static const char* const kPosMethods2[] = {"GetPosition", "GetPos"};
    f->m_pos2 = class_method_n(k, kPosMethods2, 2, false, 0);
    static const char* const kVisMethods[] = {"get_m_CanSight", "get_canSight",
        "get_m_bCanSight", "get_m_bVisible", "get_visible", "get_isVisible"};
    f->m_visible = class_method_n(k, kVisMethods, 6, false, 0);
    static const char* const kDeadMethods[] = {"get_m_bDeath", "get_dead", "get_isDead",
        "get_m_bDead", "get_m_bDeathState"};
    f->m_death = class_method_n(k, kDeadMethods, 5, false, 0);

    blog("class %s: hp=%zu(k%d) hpmax=%zu(k%d) id=%zu camp=%zu same=%zu dead=%zu vis=%zu off=%zu pos=%zu skill=%zu mpos=%d mvis=%d\n",
         cname(k)[0] ? cname(k) : "?", f->off_hp, f->hp_kind, f->off_hp_max, f->hp_max_kind,
         f->off_id, f->off_camp, f->off_same_camp, f->off_dead, f->off_vis, f->off_offline,
         f->off_pos, f->off_skill_comp, f->m_pos ? 1 : 0, f->m_visible ? 1 : 0);
    return f;
}

static int read_int_kind(Il2CppObject* obj, size_t off, int kind) {
    if (!obj || !off) return 0;
    if (kind == 2) {
        float f = 0.0f;
        if (!span_read(obj, off, &f, sizeof(f))) return 0;
        if (!(f == f) || f < 0.0f || f > 1.0e7f) return 0;
        return (int)f;
    }
    int iv = 0;
    if (!span_read(obj, off, &iv, sizeof(iv))) return 0;
    if (kind == 1 || kind == 4) return iv;
    if (iv >= 0 && iv <= 5000000) return iv;
    float f = 0.0f;
    if (!span_read(obj, off, &f, sizeof(f))) return 0;
    if (!(f == f) || f < 0.0f || f > 1.0e7f) return 0;
    return (int)f;
}

static bool read_bool(Il2CppObject* obj, size_t off) {
    if (!obj || !off) return false;
    unsigned char b = 0;
    if (!span_read(obj, off, &b, sizeof(b))) return false;
    return b != 0;
}

static void u16_to_utf8(const uint16_t* src, int len, char* dst, int cap) {
    if (!src || !dst || cap <= 0) return;
    int o = 0;
    if (len < 0) len = 0;
    if (len > 64) len = 64;
    for (int i = 0; i < len && o < cap - 1; ++i) {
        uint16_t c = src[i];
        if (c == 0) break;
        if (c < 0x80) {
            if (c < 0x20) dst[o++] = ' ';
            else dst[o++] = (char)c;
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
    if (!obj || !off || !dst || cap <= 0) return false;
    Il2CppString* s = NULL;
    if (!obj_read(obj, off, (Il2CppObject**)&s) || !s) return false;
    if (s->length <= 0 || s->length > 64) return false;
    u16_to_utf8(s->chars, s->length, dst, cap);
    return dst[0] != 0;
}

static bool read_vec3_field(Il2CppObject* obj, size_t off, Vec3* out) {
    if (!obj || !off || !out) return false;
    Vec3 v;
    if (!span_read(obj, off, &v, sizeof(v))) return false;
    if (!finite3(v)) return false;
    *out = v;
    return true;
}

// ---- generic collection -> object references ------------------------------
static int array_ref_items(Il2CppArray* arr, Il2CppObject** out, int cap, int count_hint) {
    if (!arr || !out || cap <= 0) return 0;
    uintptr_t n = arr->max_length;
    if (count_hint > 0 && (uintptr_t)count_hint < n) n = (uintptr_t)count_hint;
    if (n > 2048) n = 2048;
    Il2CppObject** items = (Il2CppObject**)((const char*)arr + 32);
    int w = 0;
    for (uintptr_t i = 0; i < n && w < cap; ++i) {
        Il2CppObject* p = items[i];
        if ((uintptr_t)p > 0x10000 && ((uintptr_t)p & 7) == 0) out[w++] = p;
    }
    return w;
}

static Il2CppClass* array_elem_class(Il2CppClass* arr_cls) {
    if (!arr_cls || !g_b.class_get_element_class) return NULL;
    return g_b.class_get_element_class(arr_cls);
}

// Element class of an array-typed field, via the field's declared type.
// Covers builds where il2cpp_class_get_element_class is not exported.
static Il2CppClass* field_array_elem_class(const Il2CppField* f, Il2CppClass* arr_obj_cls) {
    Il2CppClass* ec = array_elem_class(arr_obj_cls);
    if (ec) return ec;
    if (f && g_b.field_get_type && g_b.class_from_type) {
        const Il2CppType* t = g_b.field_get_type(f);
        Il2CppClass* tc = t ? g_b.class_from_type(t) : NULL;
        if (tc) {
            ec = array_elem_class(tc);
            if (ec) return ec;
            // NOTE: tc is the array class itself, never the element. Returning
            // it here caused Entry structs to be walked as object pointers.
        }
    }
    return NULL;
}

static bool array_holds_refs(Il2CppClass* arr_cls) {
    Il2CppClass* ec = array_elem_class(arr_cls);
    if (!ec) return false;
    return !class_is_value(ec);
}

// Read the object-references out of a Dictionary<,>, List<> or array object.
// Struct-valued dictionaries/lists yield 0 (safe: never unboxed as pointers).
static int container_collect(Il2CppObject* cont, Il2CppObject** out, int cap) {
    if (!cont || !out || cap <= 0) return 0;
    Il2CppClass* k = class_of_obj(cont);
    if (!k) return 0;
    const char* kn = cname(k);
    if (has_ci(kn, "Dictionary")) {
        // Newer .NET / IL2CPP: Dictionary has a _values array field.
        static const char* const kValuesNames[] = {"_values"};
        PickCtx p;
        if (pick_field(k, kValuesNames, 1, FM_NONE, false, &p) && p.is_ref && p.off) {
            Il2CppObject* arr_obj = NULL;
            if (obj_read(cont, p.off, &arr_obj) && arr_obj) {
                Il2CppClass* acls = class_of_obj(arr_obj);
                if (acls && array_holds_refs(acls))
                    return array_ref_items((Il2CppArray*)arr_obj, out, cap, 0);
            }
        }
        // Classic Dictionary: entries (Entry[]), Entry has {key, value};
        // read Entry.value only when TValue is a reference type.
        static const char* const kEntriesNames[] = {"entries", "_entries"};
        if (pick_field(k, kEntriesNames, 2, FM_NONE, false, &p) && p.is_ref && p.off) {
            Il2CppObject* arr_obj = NULL;
            if (!obj_read(cont, p.off, &arr_obj) || !arr_obj) return 0;
            Il2CppClass* acls = class_of_obj(arr_obj);
            Il2CppClass* aec = acls ? field_array_elem_class(p.f, acls) : NULL;
            // Standard Mono Dictionary Entry layout when the element class
            // export is absent (this build): hashCode@0, next@4, key@8,
            // value@16, stride 24 for ref/int64 keys. Downstream
            // obj_looks_like_entity() validates every item before use.
            size_t voff = 16;
            size_t stride = 24;
            if (aec) {
                // Element class resolved: only walk when Entry.value is a
                // reference type. A struct-valued dictionary yields 0.
                static const char* const kValueNames[] = {"value"};
                PickCtx vp;
                if (!pick_field(aec, kValueNames, 1, FM_NONE, false, &vp) || !vp.off || !vp.is_ref)
                    return 0;
                voff = vp.off;
                stride = (voff + sizeof(void*) + 7) & ~(size_t)7;
                if (stride < 16 || stride > 128) return 0;
            }
            int count = 0;
            static const char* const kCountNames[] = {"count", "_count"};
            PickCtx cp;
            if (pick_field(k, kCountNames, 2, FM_NONE, false, &cp) && cp.off)
                count = read_int_kind(cont, cp.off, cp.kind);
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            uintptr_t n = arr->max_length;
            if (count > 0 && (uintptr_t)count < n) n = (uintptr_t)count;
            if (n > 1024) n = 1024;
            const char* base = (const char*)arr + 32;
            int w = 0;
            for (uintptr_t i = 0; i < n && w < cap; ++i) {
                const char* entry = base + i * stride;
                Il2CppObject* v = NULL;
                memcpy(&v, entry + voff, sizeof(v));
                if ((uintptr_t)v > 0x10000 && ((uintptr_t)v & 7) == 0) out[w++] = v;
            }
            return w;
        }
        return 0;
    }
    if (has_ci(kn, "List")) {
        static const char* const kItemsNames[] = {"_items", "items"};
        PickCtx p;
        if (!pick_field(k, kItemsNames, 2, FM_NONE, false, &p) || !p.off || !p.is_ref)
            return 0;
        Il2CppObject* arr_obj = NULL;
        if (!obj_read(cont, p.off, &arr_obj) || !arr_obj) return 0;
        Il2CppClass* acls = class_of_obj(arr_obj);
        if (!acls || !array_holds_refs(acls)) return 0;
        int count = 0;
        static const char* const kSizeNames[] = {"_size", "size"};
        PickCtx sp;
        if (pick_field(k, kSizeNames, 2, FM_NONE, false, &sp) && sp.off)
            count = read_int_kind(cont, sp.off, sp.kind);
        return array_ref_items((Il2CppArray*)arr_obj, out, cap, count);
    }
    if (class_is_array(k)) {
        if (!array_holds_refs(k)) return 0;
        return array_ref_items((Il2CppArray*)cont, out, cap, 0);
    }
    return 0;
}

// ---- entity classification ------------------------------------------------
static bool class_is_entity_class(Il2CppClass* k) {
    if (!k) return false;
    const char* n = cname(k);
    if (has_ci(n, "ShowEntity") || has_ci(n, "ShowMonster") || has_ci(n, "LogicFighter") ||
        has_ci(n, "LogicHero") || has_ci(n, "LogicMonster") || has_ci(n, "BattlePlayer") ||
        has_ci(n, "BattleHero") || has_ci(n, "BattleMonster") || has_ci(n, "HeroEntity") ||
        has_ci(n, "EntityBase") || eq_ci(n, "Hero") || eq_ci(n, "Monster") ||
        has_ci(n, "ShowPlayer") || has_ci(n, "ShowHero"))
        return true;
    return false;
}

// A ShowEntity-style object: has HP and either a cached position or a linked transform.
static bool obj_looks_like_entity(Il2CppObject* o) {
    if (!o) return false;
    Il2CppClass* k = class_of_obj(o);
    if (!k) return false;
    EntFields* f = ent_fields(k);
    if (!f || !f->off_hp) return false;
    if (f->off_pos || f->m_pos || f->m_pos2 || f->off_team_name || f->off_hero_name ||
        f->off_same_camp || f->off_camp)
        return true;
    return class_is_entity_class(k);
}

static void read_ent_name(Il2CppObject* obj, EntFields* f, char* dst, int cap) {
    if (!dst || cap <= 0) return;
    memset(dst, 0, (size_t)cap);
    if (!f || !obj) return;
    // Player name first (m_sTeamName -> "Toji"/"Computer"), hero/monster name after.
    if (read_string(obj, f->off_team_name, dst, cap)) return;
    if (read_string(obj, f->off_hero_name, dst, cap)) return;
    if (read_string(obj, f->off_role_name, dst, cap)) return;
    if (read_string(obj, f->off_name, dst, cap)) return;
}

static bool ent_visible(EntFields* f, Il2CppObject* obj) {
    if (!f || !obj) return true;
    if (f->m_visible) {
        bool b = true;
        if (invoke_bool0(f->m_visible, obj, &b)) return b;
    }
    if (f->off_vis) return read_bool(obj, f->off_vis);
    return true;  // Unknown: never blank the ESP on a missing field.
}

static bool ent_dead(EntFields* f, Il2CppObject* obj) {
    if (!f || !obj) return false;
    if (f->m_death) {
        bool b = false;
        if (invoke_bool0(f->m_death, obj, &b)) return b;
    }
    if (f->off_dead) return read_bool(obj, f->off_dead);
    return false;
}

// ---- position extraction --------------------------------------------------
static bool transform_pos(Il2CppObject* tr, Vec3* out) {
    if (!tr || !out) return false;
    if (g_k.m_get_position && invoke_vec3(g_k.m_get_position, tr, out) && finite3(*out))
        return true;
    static const char* const kTPos[] = {"get_position", "get_localPosition", "getPosition"};
    Il2CppClass* tk = class_of_obj(tr);
    const Il2CppMethod* m = class_method_n(tk, kTPos, 3, false, 0);
    if (m && invoke_vec3(m, tr, out) && finite3(*out)) return true;
    static const char* const kTPosFields[] = {"m_LocalPosition", "position", "m_Position"};
    PickCtx p;
    if (pick_field(tk, kTPosFields, 3, FM_NONE, false, &p) && p.off && !p.is_ref)
        return read_vec3_field(tr, p.off, out);
    return false;
}

static bool component_transform_pos(Il2CppObject* comp, Vec3* out) {
    if (!comp || !out) return false;
    Il2CppClass* ck = class_of_obj(comp);
    const Il2CppMethod* gt = g_k.m_get_transform ? g_k.m_get_transform : class_method(ck, "get_transform", 0);
    if (gt) {
        Il2CppObject* tr = invoke_obj(gt, comp, NULL);
        if (tr && transform_pos(tr, out)) return true;
    }
    static const char* const kTFields[] = {"m_Transform", "m_CachedTransform", "transform",
        "m_transform"};
    PickCtx p;
    if (pick_field(ck, kTFields, 4, FM_TRANSFORM, false, &p) && p.off && p.is_ref) {
        Il2CppObject* tr = NULL;
        if (obj_read(comp, p.off, &tr) && tr && transform_pos(tr, out)) return true;
    }
    return false;
}

static bool obj_direct_pos(Il2CppObject* obj, EntFields* f, Vec3* out) {
    if (f && f->off_pos && read_vec3_field(obj, f->off_pos, out)) {
        if (!(out->x == 0.0f && out->y == 0.0f && out->z == 0.0f) || f->off_camp || f->off_same_camp)
            return true;
        // All-zero at spawn: keep it only when there is no live transform source.
    }
    if (f && f->m_pos && invoke_vec3(f->m_pos, obj, out) && finite3(*out)) return true;
    if (f && f->m_pos2 && invoke_vec3(f->m_pos2, obj, out) && finite3(*out)) return true;
    return false;
}

static bool obj_pos(Il2CppObject* obj, EntFields* f, Vec3* out) {
    if (!obj || !out) return false;
    Il2CppClass* k = class_of_obj(obj);
    if (!k) return false;

    // 1) Explicit transform field / getter on the entity itself.
    static const char* const kTField[] = {"m_Transform", "m_CachedTransform", "m_transform",
        "m_pTransform"};
    PickCtx tp;
    if (pick_field(k, kTField, 4, FM_TRANSFORM, false, &tp) && tp.off && tp.is_ref) {
        Il2CppObject* tr = NULL;
        if (obj_read(obj, tp.off, &tr) && tr && transform_pos(tr, out)) return true;
    }
    const Il2CppMethod* gt = class_method(k, "get_transform", 0);
    if (gt) {
        Il2CppObject* tr = invoke_obj(gt, obj, NULL);
        if (tr && transform_pos(tr, out)) return true;
    }
    // 2) mainComponent / get_mainComponent -> Component.get_transform.
    const Il2CppMethod* gm = class_method(k, "get_mainComponent", 0);
    if (!gm) gm = class_method(k, "get_MainComponent", 0);
    if (gm) {
        Il2CppObject* comp = invoke_obj(gm, obj, NULL);
        if (comp && component_transform_pos(comp, out)) return true;
    }
    static const char* const kMField[] = {"m_mainComponent", "m_MainComponent", "m_Comp",
        "m_Component", "m_Obj"};
    PickCtx mp;
    if (pick_field(k, kMField, 5, FM_MAIN, false, &mp) && mp.off && mp.is_ref) {
        Il2CppObject* comp = NULL;
        if (obj_read(obj, mp.off, &comp) && comp && component_transform_pos(comp, out)) return true;
    }
    // 2b) ShowEntity._logicFighter -> mainComponent -> transform -> position.
    // The cached m_vCachePosition can be stale/zero; the logic side is live.
    {
        static const char* const kLfFields[] = {"_logicFighter", "m_logicFighter",
            "m_LogicFighter", "m_Fighter", "m_pLogicFighter", "m_LogicEntity"};
        PickCtx lf;
        if (pick_field(k, kLfFields, (int)(sizeof(kLfFields) / sizeof(kLfFields[0])),
                       FM_NONE, false, &lf) && lf.off && lf.is_ref) {
            Il2CppObject* lfo = NULL;
            if (obj_read(obj, lf.off, &lfo) && lfo) {
                if (component_transform_pos(lfo, out)) return true;
                Il2CppClass* lk = class_of_obj(lfo);
                const Il2CppMethod* lgm = class_method(lk, "get_mainComponent", 0);
                if (!lgm) lgm = class_method(lk, "get_MainComponent", 0);
                if (lgm) {
                    Il2CppObject* comp = invoke_obj(lgm, lfo, NULL);
                    if (comp && component_transform_pos(comp, out)) return true;
                }
                static const char* const kLfPos[] = {"m_vPos", "m_vPosition",
                    "m_Position", "m_vWorldPos"};
                PickCtx lp;
                if (pick_field(lk, kLfPos, (int)(sizeof(kLfPos) / sizeof(kLfPos[0])),
                               FM_NONE, false, &lp) && lp.off && !lp.is_ref) {
                    if (read_vec3_field(lfo, lp.off, out)) return true;
                }
            }
        }
    }
    // 3) Cached position field / getPosition().
    if (obj_direct_pos(obj, f, out)) return true;
    // 4) m_bInTransform / child transform / rigidbody.
    static const char* const kInTr[] = {"m_bInTransform", "m_InTransform"};
    PickCtx ip;
    if (pick_field(k, kInTr, 2, FM_NONE, false, &ip) && ip.off && ip.is_ref) {
        Il2CppObject* tr = NULL;
        if (obj_read(obj, ip.off, &tr) && tr && transform_pos(tr, out)) return true;
    }
    return false;
}

// ---- skill cooldown walk: ShowEntity.m_SkillComp -> m_CoolDownComp ->
//      m_DicCoolInfo -> CoolDownData.GetCoolTime() --------------------------
static bool read_cool_time(Il2CppObject* v, float* out) {
    if (!v || !out) return false;
    Il2CppClass* vk = class_of_obj(v);
    if (!vk) return false;
    static const char* const kM[] = {"GetCoolTime", "get_CoolTime", "GetRemainCoolTime",
        "getRemainCoolTime", "get_RemainCoolTime", "get_TotalCoolTime", "GetTotalCoolTime"};
    for (int i = 0; i < (int)(sizeof(kM) / sizeof(kM[0])); ++i) {
        const Il2CppMethod* m = class_method(vk, kM[i], 0);
        if (!m) continue;
        float f = 0.0f;
        if (invoke_float0(m, v, &f) && f == f && f >= 0.0f && f < 3600.0f) {
            *out = f;
            return true;
        }
    }
    static const char* const kF[] = {"m_fCoolTime", "m_CoolTime", "m_RemainTime",
        "m_fRemainTime", "m_fTotalTime", "m_fCD", "m_Cd"};
    PickCtx p;
    if (pick_field(vk, kF, 7, FM_NONE, false, &p) && p.off && (p.kind == 2 || p.kind == 1)) {
        float f = 0.0f;
        if (p.kind == 2) {
            if (span_read(v, p.off, &f, sizeof(f)) && f == f && f >= 0.0f && f < 3600.0f) {
                *out = f;
                return true;
            }
        } else {
            int iv = 0;
            if (span_read(v, p.off, &iv, sizeof(iv)) && iv >= 0 && iv < 3600000) {
                *out = (float)iv / 1000.0f;
                return true;
            }
        }
    }
    return false;
}

static bool walk_cool_from(Il2CppObject* comp, ps::Entity* e) {
    if (!comp || !e) return false;
    Il2CppObject* cur = comp;
    Il2CppObject* cool = NULL;
    for (int hop = 0; hop < 4 && cur; ++hop) {
        Il2CppClass* ck = class_of_obj(cur);
        if (!ck) break;
        PickCtx p;
        if (pick_field(ck, kSkillCDNames, (int)(sizeof(kSkillCDNames) / sizeof(kSkillCDNames[0])),
                       FM_SKILLCD, false, &p) && p.off && p.is_ref) {
            Il2CppObject* nxt = NULL;
            if (obj_read(cur, p.off, &nxt) && nxt) { cool = nxt; break; }
        }
        // Some builds hang the cool info directly off the skill component.
        if (class_field_off(ck, "m_DicCoolInfo")) { cool = cur; break; }
        static const char* const kNext[] = {"m_SkillComp", "m_CoolDownComp", "m_Comp"};
        bool moved = false;
        for (int i = 0; i < 3 && !moved; ++i) {
            size_t o = class_field_off(ck, kNext[i]);
            if (!o) continue;
            Il2CppObject* nxt = NULL;
            if (obj_read(cur, o, &nxt) && nxt && nxt != cur) { cur = nxt; moved = true; }
        }
        if (!moved) break;
    }
    if (!cool) cool = comp;
    Il2CppClass* cck = class_of_obj(cool);
    if (!cck) return false;
    size_t dic_off = class_field_off(cck, "m_DicCoolInfo");
    if (!dic_off) {
        PickCtx p;
        static const char* const kDic[] = {"m_DicCoolInfo", "m_dicCoolInfo", "m_CoolInfoDict",
            "m_CoolDownDic", "m_DicCoolDown"};
        if (pick_field(cck, kDic, 5, FM_NONE, false, &p)) dic_off = p.off;
    }
    if (!dic_off) {
        // Direct list/dictionary on the component.
        Il2CppObject* direct[8];
        int dn = container_collect(cool, direct, 8);
        int w = 0;
        for (int i = 0; i < dn && w < 4; ++i) {
            float cd = 0.0f;
            if (read_cool_time(direct[i], &cd)) e->skill_cd[w++] = cd;
        }
        e->skill_cd_n = w;
        return w > 0;
    }
    Il2CppObject* dict = NULL;
    if (!obj_read(cool, dic_off, &dict) || !dict) return false;
    Il2CppObject* vals[16];
    memset(vals, 0, sizeof(vals));
    int n = container_collect(dict, vals, 16);
    int w = 0;
    for (int i = 0; i < n && w < 4; ++i) {
        float cd = 0.0f;
        if (read_cool_time(vals[i], &cd)) e->skill_cd[w++] = cd;
    }
    e->skill_cd_n = w;
    return w > 0;
}

static void read_skill_cooldowns(Il2CppObject* obj, EntFields* f, ps::Entity* e) {
    if (!obj || !f || !e || (f->off_cool_comp == 0 && f->off_skill_comp == 0)) return;
    size_t offs[2] = {f->off_cool_comp, f->off_skill_comp};
    for (int i = 0; i < 2; ++i) {
        if (!offs[i]) continue;
        if (i == 1 && offs[1] == offs[0]) continue;
        Il2CppObject* comp = NULL;
        if (!obj_read(obj, offs[i], &comp) || !comp) continue;
        e->skill_cd_n = 0;
        if (walk_cool_from(comp, e)) return;
    }
}

// ---- entity registration --------------------------------------------------
struct Collected {
    ps::Entity* ents;
    int cap;
    int n;
    int seen;
    int posfail;
    int hpzero;
    int hpunknown;
    bool have_local;
    bool local_known;
    Vec3 local_pos;
    Il2CppObject* local_obj;
    Il2CppObject* manager;
    int local_camp;
    bool have_camp;
    int monster_mode;
    bool include_monsters;
    int from_manager;
    int from_find;
    int from_primary;
    ps::Entity local_ent;
    bool has_local_ent;
    Il2CppObject* seen_obj[256];
    int seen_obj_n;
};

// Reads the shared ShowEntity/LogicFighter fields. Returns false when the
// object is unusable (no position, dead, offline, zero hp).
static bool build_entity(Il2CppObject* o, EntFields* f, int is_monster, Collected* c,
                         ps::Entity* e, Vec3* pos_out) {
    Vec3 pos;
    if (!obj_pos(o, f, &pos)) {
        if (c) c->posfail++;
        return false;
    }
    if (pos.x == 0.0f && pos.y == 0.0f && pos.z == 0.0f) {
        if (c) c->posfail++;
        return false;
    }
    if (ent_dead(f, o)) return false;
    if (f->off_offline && read_bool(o, f->off_offline)) return false;
    if (f->off_offline == 0) {
        size_t oo = class_field_off(class_of_obj(o), "m_bOffline");
        if (oo && read_bool(o, oo)) return false;
    }

    bool hp_known = f->off_hp != 0;
    int hp = hp_known ? read_int_kind(o, f->off_hp, f->hp_kind) : 1;
    if (hp_known && hp <= 0) {
        if (c) c->hpzero++;
        return false;
    }
    if (!hp_known && c) c->hpunknown++;

    memset(e, 0, sizeof(*e));
    e->valid = true;
    e->hp = hp_known ? hp : 1;
    e->max_hp = f->off_hp_max ? read_int_kind(o, f->off_hp_max, f->hp_max_kind) : 0;
    if (e->max_hp <= 0) e->max_hp = e->hp > 0 ? e->hp : 1;
    if (f->off_id) span_read(o, f->off_id, &e->hero_id, sizeof(int));
    if (f->off_level) e->level = read_int_kind(o, f->off_level, f->level_kind);
    e->visible = ent_visible(f, o);
    e->feet[0] = pos.x; e->feet[1] = pos.y; e->feet[2] = pos.z;
    float h = is_monster ? 1.5f : 1.8f;
    e->head[0] = pos.x; e->head[1] = pos.y + h; e->head[2] = pos.z;
    read_ent_name(o, f, e->name, ps::ENTITY_NAME_LEN);
    read_string(o, f->off_hero_name, e->hero_name, ps::ENTITY_NAME_LEN);
    read_skill_cooldowns(o, f, e);
    if (pos_out) *pos_out = pos;
    return true;
}

static void add_entity_obj(Il2CppObject* o, int is_monster, int from_kind, Collected* c) {
    if (!o || !c || c->n >= c->cap) return;
    Il2CppClass* k = class_of_obj(o);
    if (!k) return;
    EntFields* f = ent_fields(k);
    if (!f) return;
    for (int i = 0; i < c->seen_obj_n; ++i)
        if (c->seen_obj[i] == o) return;
    if (c->seen_obj_n < 256) c->seen_obj[c->seen_obj_n++] = o;
    c->seen++;

    ps::Entity e;
    Vec3 pos;
    if (!build_entity(o, f, is_monster, c, &e, &pos)) return;

    int camp = -1000;
    if (f->off_camp) camp = read_int_kind(o, f->off_camp, 1);

    bool is_local = (c->local_obj && o == c->local_obj);
    if (!is_local && c->have_local && c->local_pos.x == pos.x &&
        c->local_pos.y == pos.y && c->local_pos.z == pos.z)
        is_local = true;

    if (is_local) {
        c->have_local = true;
        c->local_known = true;
        c->local_pos = pos;
        c->local_obj = o;
        if (camp != -1000) { c->local_camp = camp; c->have_camp = true; }
        e.team = 0;
        c->local_ent = e;
        c->has_local_ent = true;
        return;
    }

    if (!c->have_local && camp == 1) {
        // Still hunting for local player: camp 1 is the usual local camp.
        c->have_local = true;
        c->local_known = true;
        c->local_pos = pos;
        c->local_obj = o;
        c->local_camp = camp;
        c->have_camp = true;
        e.team = 0;
        c->local_ent = e;
        c->has_local_ent = true;
        return;
    }

    bool same = false;
    bool same_known = false;
    if (f->off_same_camp) { same = read_bool(o, f->off_same_camp); same_known = true; }
    if (is_monster && c->monster_mode != 1) {
        // Monster visible with its own mode; team is flagged non-local-camp.
        int lc = c->have_camp ? c->local_camp : 1;
        e.team = (camp != -1000 && camp != lc) ? 1 : 0;
    } else if (same_known) {
        e.team = same ? 0 : 1;
    } else if (camp != -1000) {
        int lc = c->have_camp ? c->local_camp : 1;
        e.team = (camp != lc) ? 1 : 0;
    } else {
        e.team = 1;  // Unknown: default to enemy so ESP never blanks out.
    }

    c->ents[c->n++] = e;
    if (c->n <= 2) {
        blog("ent[%d] src=%d %s pos=(%.1f,%.1f,%.1f) hp=%d/%d id=%d lv=%d team=%d vis=%d cd=%d name=%s hero=%s\n",
             c->n - 1, from_kind, cname(k)[0] ? cname(k) : "?", pos.x, pos.y, pos.z,
             e.hp, e.max_hp, e.hero_id, e.level, e.team, e.visible ? 1 : 0, e.skill_cd_n,
             e.name[0] ? e.name : "-", e.hero_name[0] ? e.hero_name : "-");
    }
}

// ---- manager instance ------------------------------------------------------
static Il2CppObject* read_static_obj(const Il2CppField* f) {
    if (!f || !g_b.field_static_get_value) return NULL;
    Il2CppObject* o = NULL;
    g_b.field_static_get_value(f, &o);
    return ((uintptr_t)o > 0x10000) ? o : NULL;
}

static Il2CppObject* manager_instance(void) {
    if (!g_k.kManagerClass) return NULL;
    // 1) static field
    if (g_k.f_mgr_instance) {
        Il2CppObject* m = read_static_obj(g_k.f_mgr_instance);
        if (m) return m;
    }
    // 2) static getter (get_Instance / get_instance / Instance etc.)
    static const char* const kGet[] = {"get_Instance", "get_instance", "GetInstance",
        "get_Current", "get_current"};
    const Il2CppMethod* gm = class_method_n(g_k.kManagerClass, kGet, 5, false, 0);
    if (gm) {
        Il2CppObject* m = invoke_obj(gm, NULL, NULL);
        if (m) return m;
    }
    // 3) FindObjectsOfType(ManagerClass)
    if (g_b.class_get_type && g_b.type_get_object) {
        const Il2CppType* t = g_b.class_get_type(g_k.kManagerClass);
        Il2CppReflectionType* to = t ? g_b.type_get_object(t) : NULL;
        Il2CppObject* arr_obj = invoke_find(to);
        if (arr_obj) {
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            if (arr->max_length > 0 && arr->max_length < 4096) {
                Il2CppObject* items[8];
                int n = array_ref_items(arr, items, 8, 0);
                for (int i = 0; i < n; ++i)
                    if (items[i] && class_of_obj(items[i]) == g_k.kManagerClass) return items[i];
                // No class match: return NULL. Guessing items[0] fed garbage
                // offsets into the collectors and crashed at launch.
            }
        }
    }
    return NULL;
}

static void container_into_collected(Il2CppObject* container, int is_monster, int from_kind,
                                     Collected* c) {
    if (!container || !c) return;
    Il2CppObject* items[128];
    int n = container_collect(container, items, 128);
    if (n > 0) {
        static int s_diag = 0;
        if ((s_diag++ % 600) == 0) {
            int looks = 0;
            for (int i = 0; i < n; ++i) if (items[i] && obj_looks_like_entity(items[i])) looks++;
            blog("container kind=%s class=%s items=%d looks_like=%d first=%s\n",
                 is_monster ? "monster" : "player",
                 cname(class_of_obj(container))[0] ? cname(class_of_obj(container)) : "?",
                 n, looks,
                 (n > 0 && items[0]) ? cname(class_of_obj(items[0])) : "-");
        }
    }
    for (int i = 0; i < n && c->n < c->cap; ++i) {
        Il2CppObject* o = items[i];
        if (!o) continue;
        if (!obj_looks_like_entity(o)) continue;
        add_entity_obj(o, is_monster, from_kind, c);
    }
}

// Manager field sweep: try every reference field as a container. This is
// the fallback when dictionary field names were renamed on this build.
struct SweepCtx {
    Collected* c;
    Il2CppObject* mgr;
    Il2CppObject* seen[256];
    int seen_n;
    int scanned;
    int containers;
};

static bool sweep_field_cb(Il2CppClass* owner, const Il2CppField* f, const char* name,
                           size_t off, void* vctx) {
    (void)owner;
    SweepCtx* s = (SweepCtx*)vctx;
    if (!s || !s->c || s->scanned >= 512) return false;
    if (!off || !f || s->c->n >= s->c->cap) return false;
    if (field_kind(f) != 5) return false;  // object references only
    // Name gate: only fields that look like entity containers. Trying every
    // reference field walks garbage containers (crashes on this build).
    if (!name || !name[0]) return false;
    if (!has_ci(name, "dic") && !has_ci(name, "list") && !has_ci(name, "show") &&
        !has_ci(name, "entit") && !has_ci(name, "player") && !has_ci(name, "fighter") &&
        !has_ci(name, "hero") && !has_ci(name, "monster") && !has_ci(name, "arr"))
        return false;
    s->scanned++;
    Il2CppObject* cont = NULL;
    if (!obj_read(s->mgr, off, &cont) || !cont) return false;
    {
        Il2CppClass* ck = class_of_obj(cont);
        const char* ckn = ck ? cname(ck) : "";
        if (!has_ci(ckn, "Dictionary") && !has_ci(ckn, "List") && !class_is_array(ck))
            return false;
    }
    Il2CppObject* items[128];
    int n = container_collect(cont, items, 128);
    if (n <= 0) return false;
    s->containers++;
    int looks = 0;
    for (int i = 0; i < n; ++i) {
        Il2CppObject* o = items[i];
        if (!o || !obj_looks_like_entity(o)) continue;
        bool dup = false;
        for (int j = 0; j < s->seen_n; ++j) if (s->seen[j] == o) { dup = true; break; }
        if (dup) continue;
        if (s->seen_n < 256) s->seen[s->seen_n++] = o;
        looks++;
        add_entity_obj(o, 0, 3, s->c);
        if (s->c->n >= s->c->cap) break;
    }
    if (looks > 0) {
        blog("sweep field %s off=%zu items=%d looks=%d\n", name ? name : "?", off, n, looks);
    }
    return false;
}

static int collect_from_manager(Il2CppObject* mgr, Collected* c) {
    if (!mgr || !c) return 0;
    Il2CppClass* mk = class_of_obj(mgr);
    if (!mk) return 0;
    c->manager = mgr;
    int before = c->n;
    int room = c->cap - c->n;

    // local player show object (also gives us the entity class)
    PickCtx p;
    static const char* const kLocalNames[] = {"m_LocalPlayerShow", "m_LocalPlayer", "m_LocalHero",
        "m_LocalShow", "m_LocalEntity", "m_LocalFighter", "m_OwnerPlayer", "m_MainPlayer"};
    if (pick_field(mk, kLocalNames, (int)(sizeof(kLocalNames) / sizeof(kLocalNames[0])),
                   FM_LOCAL, false, &p) && p.off && p.is_ref) {
        Il2CppObject* lp = NULL;
        if (obj_read(mgr, p.off, &lp) && lp) {
            c->local_obj = lp;
            add_entity_obj(lp, 0, 4, c);
            if (!c->have_local) {
                // Dead/zero-hp local still anchors snaplines/radar when positioned.
                Vec3 lpos;
                EntFields* lf = ent_fields(class_of_obj(lp));
                if (lf && obj_pos(lp, lf, &lpos) &&
                    !(lpos.x == 0 && lpos.y == 0 && lpos.z == 0)) {
                    c->have_local = true;
                    c->local_known = true;
                    c->local_pos = lpos;
                    if (lf->off_camp) {
                        int lc = read_int_kind(lp, lf->off_camp, 1);
                        c->local_camp = lc;
                        c->have_camp = true;
                    }
                }
            }
        }
    }

    // ShowEntity dictionaries / lists / arrays. BattleManager (idx 11887)
    // owns m_dicPlayerShow / m_dicMonsterShow / m_ShowPlayers / m_ShowMonsters /
    // m_LocalShowPlayers / m_ShowPlayerSummons / m_LocalPlayerShow.
    struct DictDef { const char* name; const char* fuzzy; int monster; };
    static const DictDef kDicts[] = {
        {"m_dicPlayerShow", NULL, 0}, {"m_dicMonsterShow", NULL, 1},
        {"m_ShowPlayers", NULL, 0}, {"m_ShowMonsters", NULL, 1},
        {"m_LocalShowPlayers", NULL, 0}, {"m_ShowPlayerSummons", NULL, 0},
        {"m_dicHeroShow", NULL, 0}, {"m_dicAllyShow", NULL, 0},
        {"m_dicEnemyShow", NULL, 0}, {"m_dicShowEntity", NULL, 0},
        {"m_dicShow", NULL, 0}, {"m_dicPlayer", NULL, 0},
        {"m_ShowEntityList", NULL, 0}, {"m_listShowEntity", NULL, 0},
        {"m_listPlayerShow", NULL, 0}, {"m_listHeroShow", NULL, 0},
        {"m_dicAllShow", NULL, 0}, {"m_dicEntities", NULL, 0},
        {"m_dicFighters", NULL, 0}, {"m_dicLogicFighter", NULL, 0},
    };
    for (size_t i = 0; i < sizeof(kDicts) / sizeof(kDicts[0]) && c->n - before < room; ++i) {
        if (kDicts[i].monster && !c->include_monsters) continue;
        PickCtx dp;
        if (!pick_field(mk, &kDicts[i].name, 1, FM_NONE, false, &dp) || !dp.off || !dp.is_ref)
            continue;
        Il2CppObject* cont = NULL;
        if (!obj_read(mgr, dp.off, &cont) || !cont) continue;
        int n0 = c->n;
        container_into_collected(cont, kDicts[i].monster, 1, c);
        if (c->n > n0) c->from_manager += c->n - n0;
    }
    // Field sweep fallback: named dictionaries yielded nothing (renamed on
    // this build, or dictionary walk differs). Try every object-reference
    // field of the manager class as a container, deduped by object pointer.
    if (false && c->n == before && c->have_local) {  // BISECT: sweep disabled
        // have_local gate: in lobby/no-match the manager containers are not
        // populated yet and sweeping them walks stale/garbage references.
        SweepCtx s;
        memset(&s, 0, sizeof(s));
        s.c = c;
        s.mgr = mgr;
        for_each_field(mk, sweep_field_cb, &s);
        blog("manager sweep: scanned=%d containers=%d ents=%d\n", s.scanned, s.containers, c->n - before);
        if (c->n > before) c->from_manager += c->n - before;
    }

    // Remaining scalar/local fields.
    if (!c->have_local) {
        static const char* const kLocVec[] = {"m_vLocalPos", "m_LocalPos", "m_LocalPosition"};
        PickCtx lp;
        if (pick_field(mk, kLocVec, 3, FM_NONE, false, &lp) && lp.off && !lp.is_ref) {
            Vec3 lv;
            if (read_vec3_field(mgr, lp.off, &lv)) {
                c->have_local = true; c->local_known = true; c->local_pos = lv;
            }
        }
    }
    return c->n - before;
}

// ---- FindObjectsOfType(animal class) sweep --------------------------------
static void add_candidate_class(Il2CppClass* k) {
    if (!k) return;
    for (int i = 0; i < g_k.n_ent_classes; ++i)
        if (g_k.ent_classes[i] == k) return;
    if (g_k.n_ent_classes >= (int)(sizeof(g_k.ent_classes) / sizeof(g_k.ent_classes[0]))) return;
    g_k.ent_classes[g_k.n_ent_classes++] = k;
}

static void discover_entity_classes(void) {
    // 1) Manager's declared local/entity field type.
    if (g_k.kManagerClass && g_b.class_get_field_from_name) {
        static const char* const kTypeFields[] = {"m_LocalPlayerShow", "m_LocalPlayer",
            "m_LocalHero", "m_LocalShow", "m_LocalEntity", "m_LocalFighter"};
        for (int i = 0; i < 6; ++i) {
            const Il2CppField* f = g_b.class_get_field_from_name(g_k.kManagerClass, kTypeFields[i]);
            if (!f) continue;
            Il2CppClass* fc = field_type_class(f);
            if (fc && class_is_entity_class(fc)) add_candidate_class(fc);
        }
    }
    // 2) Known Assembly-CSharp names.
    static const char* const kNames[] = {"ShowEntity", "ShowEntityBase", "LogicFighter",
        "BattlePlayer", "BattleHero", "BattleMonster", "LogicHero", "LogicMonster",
        "ShowMonster", "ShowPlayer", "ShowHero", "HeroEntity", "ShowEntityData",
        "LogicShowEntity", "FightRole", "FighterRole"};
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        Il2CppClass* k = class_asm_any_ns(kNames[i]);
        if (k) add_candidate_class(k);
    }
    // 3) Scan the Assembly-CSharp image by class name.
    if (g_b.image_get_class_count && g_b.image_get_class && g_k.asm_csharp) {
        size_t n = g_b.image_get_class_count(g_k.asm_csharp);
        if (n > 60000) n = 60000;
        for (size_t i = 0; i < n; ++i) {
            Il2CppClass* k = g_b.image_get_class(g_k.asm_csharp, i);
            if (!k) continue;
            const char* nm = cname(k);
            if (!nm[0]) continue;
            if (class_is_entity_class(k)) add_candidate_class(k);
        }
    }
}

static void collect_from_find(Collected* c) {
    if (!c || !g_k.n_ent_classes) return;
    if (!g_b.class_get_type || !g_b.type_get_object) return;
    for (int ci = 0; ci < g_k.n_ent_classes && c->n < c->cap; ++ci) {
        Il2CppClass* k = g_k.ent_classes[ci];
        const Il2CppType* t = g_b.class_get_type(k);
        Il2CppReflectionType* to = t ? g_b.type_get_object(t) : NULL;
        if (!to) continue;
        Il2CppObject* arr_obj = invoke_find(to);
        if (!arr_obj) { c->from_find++; continue; }
        Il2CppArray* arr = (Il2CppArray*)arr_obj;
        if (arr->max_length == 0) continue;
        if (arr->max_length > 4096) continue;
        Il2CppObject* items[256];
        int n = array_ref_items(arr, items, 256, 0);
        int n0 = c->n;
        for (int i = 0; i < n && c->n < c->cap; ++i) {
            Il2CppObject* o = items[i];
            if (!o) continue;
            if (class_of_obj(o) != k && !obj_looks_like_entity(o)) continue;
            add_entity_obj(o, 0, 2, c);
        }
        if (c->n > n0) { c->from_find++; c->from_primary += c->n - n0; }
    }
}

// ---- camera projection + FOV zoom ------------------------------------------
static bool cam_usable(Il2CppObject* c) {
    if (!c) return false;
    if (g_k.m_get_cam_enabled) {
        bool en = false;
        if (invoke_bool0(g_k.m_get_cam_enabled, c, &en) && !en) return false;
    }
    if (g_k.m_get_cam_ortho) {
        bool ortho = false;
        if (invoke_bool0(g_k.m_get_cam_ortho, c, &ortho) && ortho) return false;
    }
    return true;
}

static float cam_depth(Il2CppObject* c) {
    float d = 0.0f;
    if (c && g_k.m_get_cam_depth && invoke_float0(g_k.m_get_cam_depth, c, &d) && d == d)
        return d;
    return -1000000.0f;
}

static Il2CppObject* pick_camera_obj(void) {
    Il2CppObject* main_cam = g_k.m_get_main_camera
        ? invoke_obj(g_k.m_get_main_camera, NULL, NULL) : NULL;
    if (main_cam && cam_usable(main_cam)) return main_cam;
    Il2CppObject* best = NULL;
    float best_depth = -1.0e9f;
    if (g_k.m_get_all_cameras) {
        Il2CppObject* arr_obj = invoke_obj(g_k.m_get_all_cameras, NULL, NULL);
        if (arr_obj) {
            Il2CppArray* arr = (Il2CppArray*)arr_obj;
            if (arr->max_length > 0 && arr->max_length < 1024) {
                Il2CppObject* items[32];
                int n = array_ref_items(arr, items, 32, 0);
                for (int i = 0; i < n; ++i) {
                    Il2CppObject* c = items[i];
                    if (!c || !cam_usable(c)) continue;
                    float d = cam_depth(c);
                    if (!best || d > best_depth) { best = c; best_depth = d; }
                }
            }
        }
    }
    if (best) return best;
    // Main camera failed the usable check but may still carry a projection
    // (some MLBB builds mark the gameplay camera disabled on the managed side).
    return main_cam;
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

static void apply_camera_fov(Il2CppObject* cam) {
    if (!cam || !g_k.m_get_fov || !g_k.m_set_fov) return;
    ps::Runtime* rt = ps::runtime();
    if (!rt) return;
    if (cam != g_fov_cam) {
        g_fov_cam = cam;
        g_fov_base = 0.0f;
        float cur = 0.0f;
        if (invoke_float0(g_k.m_get_fov, cam, &cur) && cur > 1.0f && cur < 179.0f)
            g_fov_base = cur;
    }
    if (g_fov_base <= 0.0f) return;
    int pct = rt->cfg.cam_fov_pct;
    if (pct < 80) pct = 80;
    if (pct > 160) pct = 160;
    if (pct == 100) {
        // Restore only when we actually changed it before.
        static bool dirty = false;
        if (dirty) { invoke_float1(g_k.m_set_fov, cam, g_fov_base); dirty = false; }
        return;
    }
    float target = g_fov_base * 100.0f / (float)pct;
    if (target < 5.0f) target = 5.0f;
    if (target > 170.0f) target = 170.0f;
    invoke_float1(g_k.m_set_fov, cam, target);
}

static float g_unity_sw = 0.0f;
static float g_unity_sh = 0.0f;

static bool project_camera_point(Il2CppObject* cam, Vec3 p, ps::Engine* eng,
                                 float* ox, float* oy) {
    if (!cam || !eng || !ox || !oy) return false;
    // WorldToViewportPoint is resolution-independent: vp * overlay points.
    if (g_k.m_world_to_viewport) {
        Vec3 v;
        if (invoke_vec3_arg1(g_k.m_world_to_viewport, cam, p, &v)) {
            if (v.z > 0.001f && v.z == v.z && v.x == v.x && v.y == v.y &&
                v.x > -2.0f && v.x < 3.0f && v.y > -2.0f && v.y < 3.0f) {
                *ox = v.x * eng->screen_w;
                *oy = eng->screen_h - v.y * eng->screen_h;
                return true;
            }
            return false;
        }
    }
    if (g_k.m_world_to_screen) {
        Vec3 v;
        if (invoke_vec3_arg1(g_k.m_world_to_screen, cam, p, &v)) {
            if (!(v.z > 0.001f) || !(v.z == v.z)) return false;
            float sx = (g_unity_sw > 1.0f && eng->screen_w > 1.0f) ? eng->screen_w / g_unity_sw : 1.0f;
            float sy = (g_unity_sh > 1.0f && eng->screen_h > 1.0f) ? eng->screen_h / g_unity_sh : 1.0f;
            *ox = v.x * sx;
            *oy = eng->screen_h - v.y * sy;
            return true;
        }
    }
    return false;
}

static bool have_screen_projection(void) {
    return g_k.m_world_to_viewport != NULL || g_k.m_world_to_screen != NULL;
}

// ---- init ------------------------------------------------------------------
// Score a manager candidate: the real manager is the class that carries the
// ShowEntity containers or the static Instance handle. Names alone lie:
// LogicBattleManager (idx 11032) exists and holds the logic dictionaries, but
// BattleManager (idx 11887) owns m_dicPlayerShow / m_dicMonsterShow /
// m_LocalPlayerShow / m_ShowPlayers.
static int score_manager_class(Il2CppClass* k) {
    if (!k) return 0;
    int sc = 0;
    const char* nm = cname(k);
    if (class_field_off(k, "m_dicPlayerShow")) sc += 100;
    if (class_field_off(k, "m_LocalPlayerShow")) sc += 60;
    if (class_field_off(k, "m_dicMonsterShow")) sc += 40;
    if (class_field_off(k, "m_ShowPlayers") || class_field_off(k, "m_LocalShowPlayers")) sc += 30;
    if (class_field_off(k, "m_ShowMonsters") || class_field_off(k, "m_ShowPlayerSummons")) sc += 20;
    static const char* const kInst[] = {"Instance", "m_Instance", "s_Instance", "_instance"};
    for (int i = 0; i < 4; ++i) {
        if (class_field_off(k, kInst[i])) { sc += 120; break; }
    }
    if (strcmp(nm, "BattleManager") == 0) sc += 25;
    else if (strcmp(nm, "LogicBattleManager") == 0) sc += 15;
    else if (has_ci(nm, "BattleManage")) sc += 10;
    return sc;
}

static Il2CppClass* g_mgr_candidates[16];
static int g_mgr_candidate_n = 0;

static void consider_manager_class(Il2CppClass* k) {
    if (!k) return;
    for (int i = 0; i < g_mgr_candidate_n; ++i)
        if (g_mgr_candidates[i] == k) return;
    if (g_mgr_candidate_n >= 16) return;
    g_mgr_candidates[g_mgr_candidate_n++] = k;
}

static bool bind_game_classes(void) {
    if (!g_k.asm_csharp) return false;
    g_mgr_candidate_n = 0;
    static const char* const kMgrNames[] = {"BattleManager", "LogicBattleManager",
        "LogicBattleManage", "BattleManage", "GameBattleManager", "BattleDataManager",
        "LogicBattleData", "BattleData", "BattleInstance"};
    for (size_t i = 0; i < sizeof(kMgrNames) / sizeof(kMgrNames[0]); ++i) {
        Il2CppClass* k = class_asm_any_ns(kMgrNames[i]);
        if (k) consider_manager_class(k);
    }
    if (g_b.image_get_class_count && g_b.image_get_class) {
        size_t n = g_b.image_get_class_count(g_k.asm_csharp);
        if (n > 60000) n = 60000;
        for (size_t i = 0; i < n; ++i) {
            Il2CppClass* k = g_b.image_get_class(g_k.asm_csharp, i);
            if (!k) continue;
            const char* nm = cname(k);
            if (!nm[0]) continue;
            if (!has_ci(nm, "BattleManage") && !has_ci(nm, "BattleData") &&
                !has_ci(nm, "LogicBattle")) continue;
            consider_manager_class(k);
        }
    }
    // Pick the highest-scoring candidate across the whole set (never stop at
    // the first name hit).
    int best = 0;
    for (int i = 0; i < g_mgr_candidate_n; ++i) {
        Il2CppClass* k = g_mgr_candidates[i];
        int sc = score_manager_class(k);
        blog("manager cand[%d]=%s score=%d\n", i, cname(k), sc);
        if (sc > best) { best = sc; g_k.kManagerClass = k; }
    }
    if (g_k.kManagerClass) {
        static const char* const kInst[] = {"Instance", "m_Instance", "s_Instance",
            "_instance", "s_instance", "m_instance", "m_BattleData", "m_BattleManager"};
        PickCtx p;
        bool have_inst = false;
        if (pick_field(g_k.kManagerClass, kInst, (int)(sizeof(kInst) / sizeof(kInst[0])),
                       FM_NONE, true, &p) && p.f) {
            g_k.f_mgr_instance = (Il2CppField*)p.f;
            have_inst = true;
            blog("manager: %s static field %s off=%zu\n", cname(g_k.kManagerClass), p.name, p.off);
        } else {
            blog("manager: %s no static Instance field\n", cname(g_k.kManagerClass));
        }
        // If the chosen class lacks the handle, scan the other candidates for
        // the class that carries the static Instance field.
        if (!have_inst) {
            for (int i = 0; i < g_mgr_candidate_n; ++i) {
                Il2CppClass* k = g_mgr_candidates[i];
                if (k == g_k.kManagerClass) continue;
                if (pick_field(k, kInst, (int)(sizeof(kInst) / sizeof(kInst[0])),
                               FM_NONE, true, &p) && p.f) {
                    blog("manager: instance field %s lives on %s\n", p.name, cname(k));
                    g_k.f_mgr_instance = (Il2CppField*)p.f;
                    break;
                }
            }
        }
        blog("manager: %s dicPlayer=%d local=%d dicMonster=%d showPlayers=%d\n",
             cname(g_k.kManagerClass),
             class_field_off(g_k.kManagerClass, "m_dicPlayerShow") ? 1 : 0,
             class_field_off(g_k.kManagerClass, "m_LocalPlayerShow") ? 1 : 0,
             class_field_off(g_k.kManagerClass, "m_dicMonsterShow") ? 1 : 0,
             class_field_off(g_k.kManagerClass, "m_ShowPlayers") ? 1 : 0);
    } else {
        blog("manager: no BattleManager class found in Assembly-CSharp\n");
    }
    return g_k.kManagerClass != NULL;
}

static bool resolve_il2cpp(void) {
    if (!resolve_exports()) return false;
    Il2CppDomain* dom = g_b.domain_get ? g_b.domain_get() : NULL;
    if (!dom) { blog("il2cpp: domain_get returned null\n"); return false; }
    g_b.domain = dom;
    g_k.asm_csharp = find_image(dom, "Assembly-CSharp.dll", "Assembly-CSharp");
    g_k.core_module = find_image(dom, "UnityEngine.CoreModule.dll", "UnityEngine.CoreModule");
    if (!g_k.core_module) g_k.core_module = find_image(dom, "UnityEngine.dll", "UnityEngine");
    blog("images: asm_csharp=%p core=%p\n", (const void*)g_k.asm_csharp, (const void*)g_k.core_module);
    if (!g_k.asm_csharp && g_b.domain_get_assemblies && g_b.assembly_get_image) {
        size_t n = 0;
        const Il2CppAssembly** asms = g_b.domain_get_assemblies(dom, &n);
        blog("images: assemblies=%zu list:", n);
        for (size_t i = 0; i < n && i < 48; ++i) {
            const Il2CppImage* im = asms && asms[i] ? g_b.assembly_get_image(asms[i]) : NULL;
            const char* nm = (im && g_b.image_get_name) ? g_b.image_get_name(im) : NULL;
            blog(" %s", nm ? nm : "?");
        }
        blog("\n");
    }
    if (!g_k.core_module) g_k.core_module = g_k.asm_csharp;
    bind_engine_classes();
    bind_game_classes();
    discover_entity_classes();
    blog("classes: entity_candidates=%d\n", g_k.n_ent_classes);
    for (int i = 0; i < g_k.n_ent_classes && i < 8; ++i)
        blog("  cand[%d]=%s\n", i, cname(g_k.ent_classes[i]));
    bool have_cam = (g_k.m_get_main_camera || g_k.m_get_all_cameras) &&
                    (g_k.m_world_to_viewport || g_k.m_world_to_screen ||
                     (g_k.m_get_proj_matrix && g_k.m_get_world_to_cam));
    bool have_find = (g_k.m_find_by_type1 || g_k.m_find_by_type2 ||
                      g_k.m_find_by_type_22_1 || g_k.m_find_by_type_22_2) &&
                     g_b.class_get_type && g_b.type_get_object;
    g_k.ready = g_b.runtime_invoke != NULL && have_cam &&
                (g_k.kManagerClass != NULL || (have_find && g_k.n_ent_classes > 0));
    blog("ready=%d cam=%d mgr=%d find=%d cand=%d\n", g_k.ready ? 1 : 0, have_cam ? 1 : 0,
         g_k.kManagerClass ? 1 : 0, have_find ? 1 : 0, g_k.n_ent_classes);
    return g_k.ready;
}

} // namespace

// ---- public API ------------------------------------------------------------
extern "C" int ts_il2cpp_init(void) {
    if (g_b.ready) return 1;
    static int attempts = 0;
    if (g_b.tried && !g_b.ready) {
        // Retry every ~2 seconds (called per tick) until UnityFramework is up.
        if ((++attempts % 120) != 0) return 0;
        g_log_len = 0;
    }
    g_b.tried = true;
    memset(&g_k, 0, sizeof(g_k));
    g_ef_n = 0;
    g_fov_cam = NULL;
    g_fov_base = 0.0f;
    g_log_len = 0;
    g_stat_ticks = 0;
    g_stat_ents = 0;
    g_stat_onscreen = 0;
    g_stat_cam = 0;
    g_stat_local = 0;
    g_stat_lcard = 0;
    g_stat_objs = 0;
    g_stat_posfail = 0;
    g_stat_hpzero = 0;
    g_stat_hpunknown = 0;
    g_stat_mgr = 0;
    g_stat_find = 0;
    g_stat_finderr = 0;
    g_stat_updates = 0;

    if (!resolve_il2cpp()) {
        blog("il2cpp: resolve failed (attempt %d)\n", attempts);
        ts_il2cpp_report();
        return 0;
    }
    g_b.ready = true;
    attempts = 0;
    blog("init ok: manager=%s entities=%d\n",
         cname(g_k.kManagerClass)[0] ? cname(g_k.kManagerClass) : "none", g_k.n_ent_classes);
    ts_il2cpp_report();
    return 1;
}

extern "C" int ts_il2cpp_ready(void) {
    return (g_b.ready && g_k.ready) ? 1 : 0;
}

extern "C" void ts_il2cpp_status(char* out, int cap) {
    if (!out || cap < 16) return;
    snprintf(out, (size_t)cap,
        "brg=%d rdy=%d mgr=%d ent=%d on=%d cam=%d loc=%d lcard=%d obj=%d posf=%d hp0=%d",
        g_b.ready ? 1 : 0, g_k.ready ? 1 : 0, g_stat_mgr, g_stat_ents,
        g_stat_onscreen, g_stat_cam, g_stat_local, g_stat_lcard, g_stat_objs,
        g_stat_posfail, g_stat_hpzero);
}

extern "C" void ts_il2cpp_report(void) {
    // iOS apps usually have no HOME env var; fall back to /tmp (app-writable).
    const char* home = getenv("HOME");
    if (!home || !home[0]) home = "/tmp";
    char path[1024];
    snprintf(path, sizeof(path), "%s/Documents/tsunde_il2cpp.log", home);
    if (strstr(home, "/tmp")) snprintf(path, sizeof(path), "%s/tsunde_il2cpp.log", home);
    FILE* fp = fopen(path, "wb");
    if (!fp) return;
    if (g_log_len > 0) fwrite(g_log, 1, (size_t)g_log_len, fp);
    char st[256];
    int sl = snprintf(st, sizeof(st),
        "status: ticks=%d ents=%d onscr=%d cam=%d local=%d lcard=%d objs=%d posfail=%d hpzero=%d "
        "hpunknown=%d mgr=%d find=%d finderr=%d ready=%d\n",
        g_stat_ticks, g_stat_ents, g_stat_onscreen, g_stat_cam, g_stat_local, g_stat_lcard,
        g_stat_objs, g_stat_posfail, g_stat_hpzero, g_stat_hpunknown,
        g_stat_mgr, g_stat_find, g_stat_finderr, g_k.ready ? 1 : 0);
    if (sl > 0) fwrite(st, 1, (size_t)sl, fp);
    fclose(fp);
}

static void project_entity(Il2CppObject* cam, ps::Engine* eng, ps::Entity* e, int* onscr) {
    if (!e) return;
    e->has_screen = false;
    Vec3 hp = {e->head[0], e->head[1], e->head[2]};
    Vec3 fp = {e->feet[0], e->feet[1], e->feet[2]};
    float hx = 0, hy = 0, fx = 0, fy = 0;
    bool okh = project_camera_point(cam, hp, eng, &hx, &hy);
    bool okf = project_camera_point(cam, fp, eng, &fx, &fy);
    if (!okh || !okf) return;
    e->has_screen = true;
    e->scr_head[0] = hx; e->scr_head[1] = hy;
    e->scr_feet[0] = fx; e->scr_feet[1] = fy;
    if (onscr && hx > -40.0f && hx < eng->screen_w + 40.0f &&
        hy > -80.0f && hy < eng->screen_h + 80.0f) (*onscr)++;
}

extern "C" int ts_il2cpp_update(void* engine_ptr) {
    ps::Engine* eng = (ps::Engine*)engine_ptr;
    if (!eng || !ts_il2cpp_ready()) return 0;
    ensure_thread_attached();

    // 1) Camera + FOV + fallback matrix.
    Il2CppObject* cam = pick_camera_obj();
    if (cam) apply_camera_fov(cam);
    bool vp_ok = cam && camera_vp(cam, eng->view);
    if (vp_ok) eng->view_layout = ps::MAT_COL_MAJOR_VP;
    bool screen_api = have_screen_projection();
    if (g_k.m_screen_width && g_k.m_screen_height) {
        int uw = 0, uh = 0;
        if (invoke_int0(g_k.m_screen_width, NULL, &uw) && uw > 1 && uw < 16384) g_unity_sw = (float)uw;
        if (invoke_int0(g_k.m_screen_height, NULL, &uh) && uh > 1 && uh < 16384) g_unity_sh = (float)uh;
    }

    // 2) Entities from LogicBattleManager (Powersoft path) then FindObjectsOfType.
    Collected c;
    memset(&c, 0, sizeof(c));
    c.ents = eng->ents;
    c.cap = ps::MAX_ENTITIES;
    ps::Runtime* rt = ps::runtime();
    c.include_monsters = rt && rt->cfg.feat[ps::F_ESP_MONSTER];

    Il2CppObject* mgr = manager_instance();
    if (mgr) collect_from_manager(mgr, &c);
    if (c.n == 0 || !c.have_local) collect_from_find(&c);

    // Drop our own entity if it slipped in by object identity / position.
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

    // 3) Project head + feet into overlay points.
    int onscr = 0;
    if (cam && screen_api && eng->screen_w > 1.0f && eng->screen_h > 1.0f) {
        for (int i = 0; i < c.n; ++i)
            project_entity(cam, eng, &eng->ents[i], &onscr);
    }

    eng->has_local_ent = c.has_local_ent;
    if (c.has_local_ent) {
        eng->local_ent = c.local_ent;
        eng->local_ent.has_screen = false;
        if (cam && screen_api && eng->screen_w > 1.0f && eng->screen_h > 1.0f)
            project_entity(cam, eng, &eng->local_ent, NULL);
    }
    if (c.have_local) {
        eng->local[0] = c.local_pos.x;
        eng->local[1] = c.local_pos.y;
        eng->local[2] = c.local_pos.z;
    }
    eng->ent_count = c.n;
    eng->game_ready = cam != NULL && (c.n > 0 || c.has_local_ent) && (screen_api || vp_ok);

    g_stat_ticks++;
    g_stat_ents = c.n;
    g_stat_onscreen = onscr;
    g_stat_cam = cam ? 1 : 0;
    g_stat_local = c.have_local ? 1 : 0;
    g_stat_lcard = c.has_local_ent ? 1 : 0;
    g_stat_objs = c.seen;
    g_stat_posfail = c.posfail;
    g_stat_hpzero = c.hpzero;
    g_stat_hpunknown = c.hpunknown;
    g_stat_mgr = mgr ? 1 : 0;
    g_stat_find = c.from_find;
    g_stat_finderr = c.from_primary;
    if ((++g_stat_updates % 600) == 0 || (g_stat_updates == 1 && c.n > 0))
        ts_il2cpp_report();
    return (cam && (screen_api || vp_ok)) ? 1 : 0;
}
