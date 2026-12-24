// ps_core_impl.cpp — runtime singleton + C API used by overlay/hooks/license.
#include "ps_runtime.h"
#include "ps_esp.h"
#include "ps_aim.h"
#include "ps_combo.h"

namespace ps {

static Runtime g_runtime;
static bool g_runtime_init = false;

Runtime* runtime() {
    if (!g_runtime_init) {
        g_runtime_init = true;
        config_defaults(&g_runtime.cfg);
        g_runtime.eng.game_ready = false;
        g_runtime.eng.image_base = 0;
        g_runtime.eng.slide = 0;
        g_runtime.eng.view_layout = MAT_ROW_MAJOR_ROWVEC;
        g_runtime.eng.screen_w = 0.0f;
        g_runtime.eng.screen_h = 0.0f;
        g_runtime.eng.local[0] = 0.0f;
        g_runtime.eng.local[1] = 0.0f;
        g_runtime.eng.local[2] = 0.0f;
        g_runtime.eng.ent_count = 0;
        g_runtime.lic.has_key = false;
        g_runtime.lic.expires_at = 0;
        g_runtime.lic.device_id[0] = 0;
        g_runtime.lic.license_key[0] = 0;
        g_runtime.lic_state = LIC_INVALID_KEY;
        g_runtime.lic_inflight = 0;
        g_runtime.menu_open = 0;
        g_runtime.tab = 0;
        g_runtime.overlay_ready = 0;
    }
    return &g_runtime;
}

} // namespace ps

extern "C" {

void ts_core_reset(void) {
    ps::Runtime* rt = ps::runtime();
    ps::config_defaults(&rt->cfg);
    rt->eng.ent_count = 0;
}

int ts_core_feature_get(int id) {
    ps::Runtime* rt = ps::runtime();
    if (id < 0 || id >= ps::F_COUNT) return 0;
    return rt->cfg.feat[id] ? 1 : 0;
}

void ts_core_feature_set(int id, int v) {
    ps::Runtime* rt = ps::runtime();
    if (id < 0 || id >= ps::F_COUNT) return;
    rt->cfg.feat[id] = v != 0;
}

void ts_core_set_view(const float* m, int layout, float w, float h) {
    ps::Runtime* rt = ps::runtime();
    if (!m) return;
    for (int i = 0; i < 16; ++i) rt->eng.view[i] = m[i];
    rt->eng.view_layout = layout;
    rt->eng.screen_w = w;
    rt->eng.screen_h = h;
}

void ts_core_clear_entities(void) {
    ps::runtime()->eng.ent_count = 0;
}

int ts_core_set_entity(int idx, const ps::Entity* e) {
    ps::Runtime* rt = ps::runtime();
    if (idx < 0 || idx >= ps::MAX_ENTITIES || !e) return 0;
    rt->eng.ents[idx] = *e;
    if (idx + 1 > rt->eng.ent_count) rt->eng.ent_count = idx + 1;
    return 1;
}

int ts_core_config_load(const char* json, int len) {
    return ps::config_load(&ps::runtime()->cfg, json, len) ? 1 : 0;
}

int ts_core_config_save(char* buf, int cap) {
    return ps::config_save(&ps::runtime()->cfg, buf, cap);
}

} // extern "C"
