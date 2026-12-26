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
        g_runtime.eng.has_local_ent = false;
        g_runtime.eng.local_ent = Entity();
        g_runtime.lic.has_key = false;
        g_runtime.lic.expires_at = 0;
        g_runtime.lic.device_id[0] = 0;
        g_runtime.lic.license_key[0] = 0;
        g_runtime.lic_state = LIC_INVALID_KEY;
        g_runtime.lic_inflight = 0;
        g_runtime.menu_open = 0;
        g_runtime.tab = 0;
        g_runtime.overlay_ready = 0;
        g_runtime.hero_idx = 0;
        g_runtime.auto_combo = 0;
        hero_make_combo(&hero_defs()[g_runtime.hero_idx], &g_runtime.combo);
        combo_reset(&g_runtime.combo_state);
        g_runtime.now_ms = 0;
        g_runtime.aim_target = -1;
        g_runtime.aim_dx = 0.0f;
        g_runtime.aim_dy = 0.0f;
    }
    return &g_runtime;
}

} // namespace ps

extern "C" {

void ts_core_reset(void) {
    ps::Runtime* rt = ps::runtime();
    ps::config_defaults(&rt->cfg);
    rt->eng.ent_count = 0;
    rt->eng.has_local_ent = false;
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

void ts_core_set_screen(float w, float h) {
    ps::Runtime* rt = ps::runtime();
    rt->eng.screen_w = w;
    rt->eng.screen_h = h;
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

// ---- hero combo / assist ---------------------------------------------------
int ts_core_hero_count(void) { return ps::HERO_COUNT; }

const char* ts_core_hero_name(int idx) {
    if (idx < 0 || idx >= ps::HERO_COUNT) return "";
    return ps::hero_defs()[idx].name;
}

int ts_core_hero_mode(int idx) {
    if (idx < 0 || idx >= ps::HERO_COUNT) return 0;
    return ps::hero_defs()[idx].mode;
}

int ts_core_hero_select(int idx) {
    ps::Runtime* rt = ps::runtime();
    if (idx < 0 || idx >= ps::HERO_COUNT) return 0;
    rt->hero_idx = idx;
    ps::hero_make_combo(&ps::hero_defs()[idx], &rt->combo);
    ps::combo_reset(&rt->combo_state);
    if (rt->auto_combo) ps::combo_start(&rt->combo_state, &rt->combo, rt->now_ms);
    return 1;
}

int ts_core_hero_step_count(void) {
    return ps::runtime()->combo.n;
}

// Returns step preview: slot in *out_slot, delay in *out_delay.
int ts_core_hero_step_get(int i, int* out_slot, int* out_delay) {
    ps::Runtime* rt = ps::runtime();
    if (i < 0 || i >= rt->combo.n) return 0;
    if (out_slot) *out_slot = rt->combo.steps[i].slot;
    if (out_delay) *out_delay = rt->combo.steps[i].delay_ms;
    return 1;
}

void ts_core_auto_combo_set(int on) {
    ps::Runtime* rt = ps::runtime();
    rt->auto_combo = on ? 1 : 0;
    if (rt->auto_combo) ps::combo_start(&rt->combo_state, &rt->combo, rt->now_ms);
    else ps::combo_stop(&rt->combo_state);
}

int ts_core_auto_combo_get(void) { return ps::runtime()->auto_combo; }

// ts_core_assist_step: called from the display link every tick.
// Computes aim drag (dx, dy in screen px) and advances the hero combo.
// out_slot is the ability slot to press now, or -1 if nothing due.
// Returns bitmask: 1 = aim drag active, 2 = combo fired.
int ts_core_assist_step(ps::i64 now_ms, int* out_slot, int* out_hold,
                        float* out_dx, float* out_dy) {
    ps::Runtime* rt = ps::runtime();
    if (out_slot) *out_slot = -1;
    if (out_hold) *out_hold = 0;
    if (out_dx) *out_dx = 0.0f;
    if (out_dy) *out_dy = 0.0f;
    rt->now_ms = now_ms;
    int flags = 0;

    // Safe Mode: read-only — no aim drag, no combo taps (touch injection off).
    if (rt->cfg.feat[ps::F_SAFE_MODE]) {
        rt->aim_target = -1;
        rt->aim_dx = 0.0f;
        rt->aim_dy = 0.0f;
        return 0;
    }

    if (rt->cfg.feat[ps::F_AIM_ENABLE] && rt->eng.ent_count > 0 &&
        rt->eng.screen_w > 1.0f && rt->eng.screen_h > 1.0f) {
        ps::AimPoint pts[ps::MAX_ENTITIES];
        int n = 0;
        float sw = rt->eng.screen_w, sh = rt->eng.screen_h;
        float cx = sw * 0.5f, cy = sh * 0.5f;
        for (int i = 0; i < rt->eng.ent_count && i < ps::MAX_ENTITIES; ++i) {
            const ps::Entity& e = rt->eng.ents[i];
            if (!e.valid || e.hp <= 0) continue;
            ps::ScreenResult r;
            if (!ps::world_to_screen(rt->eng.view,
                                     ps::v3((e.head[0] + e.feet[0]) * 0.5f,
                                            (e.head[1] + e.feet[1]) * 0.5f,
                                            (e.head[2] + e.feet[2]) * 0.5f),
                                     rt->eng.view_layout, sw, sh, false, &r)) continue;
            if (!r.onscreen) continue;
            float d = ps::v3_dist(ps::v3(e.feet[0], e.feet[1], e.feet[2]),
                                  ps::v3(rt->eng.local[0], rt->eng.local[1], rt->eng.local[2]));
            pts[n].sx = r.pos.x;
            pts[n].sy = r.pos.y;
            pts[n].dist = d;
            pts[n].team = e.team;
            pts[n].hp = e.hp;
            pts[n].onscreen = true;
            pts[n].visible = e.visible;
            n++;
        }
        ps::AimConfig ac;
        ac.fov_px = (float)rt->cfg.aim_fov;
        ac.smooth = (float)rt->cfg.aim_smooth / 100.0f;
        ac.max_dist = (float)rt->cfg.aim_max_dist;
        ac.dist_weight = 0.15f;
        ac.require_visible = rt->cfg.feat[ps::F_AIM_VISIBLE_ONLY];
        ac.local_team = 0;
        ps::AimResult ar = ps::pick_aim(pts, n, cx, cy, ac);
        rt->aim_target = ar.index;
        if (ar.index >= 0) {
            if (out_dx) *out_dx = ar.apply_x;
            if (out_dy) *out_dy = ar.apply_y;
            rt->aim_dx = ar.apply_x;
            rt->aim_dy = ar.apply_y;
            flags |= 1;
        } else {
            rt->aim_dx = 0.0f;
            rt->aim_dy = 0.0f;
        }
    }

    if (rt->auto_combo && rt->combo.n > 0) {
        if (!rt->combo_state.running && rt->combo.loop)
            ps::combo_start(&rt->combo_state, &rt->combo, now_ms);
        int slot = -1, hold = 0;
        if (ps::combo_tick(&rt->combo_state, &rt->combo, now_ms, &slot, &hold)) {
            if (out_slot) *out_slot = slot;
            if (out_hold) *out_hold = hold;
            flags |= 2;
        }
    }
    return flags;
}

} // extern "C"
