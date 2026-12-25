// test_api.cpp — wasm exports for host-side tests (no libc, no game).
#include "../core/ps_math.h"
#include "../core/ps_aim.h"
#include "../core/ps_esp.h"
#include "../core/ps_pattern.h"
#include "../core/ps_json.h"
#include "../core/ps_config.h"
#include "../core/ps_license.h"
#include "../core/ps_combo.h"
#include "../core/ps_heroes.h"
#include "../core/ps_radar.h"

extern "C" {
int  ts_core_hero_count(void);
const char* ts_core_hero_name(int idx);
int  ts_core_hero_select(int idx);
void ts_core_auto_combo_set(int on);
int  ts_core_auto_combo_get(void);
int  ts_core_assist_step(long long now_ms, int* out_slot, int* out_hold,
                         float* out_dx, float* out_dy);
int  ts_core_feature_get(int id);
void ts_core_feature_set(int id, int v);
}

using namespace ps;

static bool nearf(float a, float b, float eps) { return absf(a - b) <= eps; }

// Identity row-vector matrix: screen_w=1920 screen_h=1080. A point at NDC
// (0,0) is the screen center (960, 540) with default top-left y.
extern "C" int test_math_basic() {
    if (!nearf(sqrtf_(16.0f), 4.0f, 1e-4f)) return 1;
    if (!nearf(sqrtf_(2.0f), 1.41421356f, 1e-4f)) return 2;
    if (!nearf(v3_dist(v3(0, 0, 0), v3(3, 4, 0)), 5.0f, 1e-4f)) return 3;
    Vec3 n = v3_norm(v3(0, 0, 5));
    if (!nearf(n.z, 1.0f, 1e-5f)) return 4;
    if (!nearf(clampf(1.5f, 0.0f, 1.0f), 1.0f, 1e-6f)) return 5;
    return 0;
}

extern "C" int test_w2s_row() {
    // Row-vector identity: ndc = (x,y,z), w=1.
    float m[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    ScreenResult r;
    if (!world_to_screen(m, v3(0.0f, 0.0f, 0.0f), MAT_ROW_MAJOR_ROWVEC, 1920, 1080, false, &r)) return 1;
    if (!nearf(r.pos.x, 960.0f, 0.01f) || !nearf(r.pos.y, 540.0f, 0.01f)) return 2;
    if (!r.onscreen) return 3;
    // top-right corner ndc (1,1) -> (1920, 0) when y-down flip
    if (!world_to_screen(m, v3(1.0f, 1.0f, 0.0f), MAT_ROW_MAJOR_ROWVEC, 1920, 1080, false, &r)) return 4;
    if (!nearf(r.pos.x, 1920.0f, 0.01f) || !nearf(r.pos.y, 0.0f, 0.01f)) return 5;
    // y-up flip: ndc y=1 -> bottom of screen (1080)
    if (!world_to_screen(m, v3(1.0f, 1.0f, 0.0f), MAT_ROW_MAJOR_ROWVEC, 1920, 1080, true, &r)) return 6;
    if (!nearf(r.pos.y, 1080.0f, 0.01f)) return 7;
    // negative w (behind camera) must fail: w row has x coefficient -1
    float mneg[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, -1,0,0,1};
    if (world_to_screen(mneg, v3(2.0f, 0.0f, 0.0f), MAT_ROW_MAJOR_ROWVEC, 1920, 1080, false, &r)) return 8;
    return 0;
}

extern "C" int test_w2s_col() {
    // Column-major VP with scale 2 on x,y,z: clip = M*p, w=1.
    float m[16] = {2,0,0,0, 0,2,0,0, 0,0,1,0, 0,0,0,1};
    ScreenResult r;
    if (!world_to_screen(m, v3(0.25f, 0.25f, 0.0f), MAT_COL_MAJOR_VP, 1000, 500, false, &r)) return 1;
    // ndc (0.5, 0.5) -> x = (0.75)*1000 = 750, y = (1-0.75)*500 = 125
    if (!nearf(r.pos.x, 750.0f, 0.01f) || !nearf(r.pos.y, 125.0f, 0.01f)) return 2;
    if (!nearf(r.ndc_z, 0.0f, 1e-6f)) return 3;
    // off-screen point still projects but onscreen=false
    if (!world_to_screen(m, v3(2.0f, 0.0f, 0.0f), MAT_COL_MAJOR_VP, 1000, 500, false, &r)) return 4;
    if (r.onscreen) return 5;
    return 0;
}

extern "C" int test_pattern() {
    Pattern p = pattern_parse("48 8B ?? ?? 05");
    if (!p.ok || p.len != 5) return 1;
    unsigned char buf[16] = {0x48, 0x8B, 0x11, 0x22, 0x05, 0x48, 0x8B, 0x00, 0x00, 0x05, 0, 0, 0, 0, 0, 0};
    if (pattern_scan(p, buf, 16, 0) != 0) return 2;
    if (pattern_scan(p, buf, 16, 1) != 5) return 3;
    Pattern bad = pattern_parse("48 8B ?? ? 05");
    if (bad.ok) return 4;
    Pattern nib = pattern_parse("4? 8B");
    if (!nib.ok || nib.len != 2) return 5;
    unsigned char b2[4] = {0x40, 0x8B, 0x00, 0x00};
    if (pattern_scan(nib, b2, 4, 0) != 0) return 6;
    unsigned char b3[4] = {0x41, 0x8B, 0x00, 0x00};
    if (pattern_scan(nib, b3, 4, 0) != 0) return 7;
    Pattern none = pattern_parse("FF FF");
    if (pattern_scan(none, buf, 16, 0) != -1) return 8;
    return 0;
}

extern "C" int test_aim() {
    AimPoint pts[4] = {
        {1000, 520, 10.0f, 1, 100, true, true},   // near crosshair (960,540): d=41.5
        {960, 540, 40.0f, 1, 100, true, true},    // dead center but far
        {970, 540, 12.0f, 0, 100, true, true},    // same team -> skip
        {1500, 540, 5.0f, 1, 100, true, true},    // outside 220px fov
    };
    AimConfig cfg = {220.0f, 0.5f, 60.0f, 0.0f, true, 0};
    AimResult r = pick_aim(pts, 4, 960.0f, 540.0f, cfg);
    if (r.index != 1) return 1;                 // center beats near when weight 0? d=0 vs 41: center wins
    if (!nearf(r.dx, 0.0f, 1e-4f) || !nearf(r.apply_x, 0.0f, 1e-4f)) return 2;
    // visibility required: mark center invisible -> picks index 0
    pts[1].visible = false;
    r = pick_aim(pts, 4, 960.0f, 540.0f, cfg);
    if (r.index != 0) return 3;
    if (!nearf(r.apply_x, 40.0f * 0.5f, 1e-3f)) return 4;
    if (!nearf(r.apply_y, -20.0f * 0.5f, 1e-3f)) return 5;
    // distance weight flips choice when both in fov
    AimPoint two[2] = {
        {1000, 520, 55.0f, 1, 100, true, true},  // screen d=41.5, dist 55
        {960, 540, 20.0f, 1, 100, true, true},   // screen d=0, dist 20
    };
    AimResult r2 = pick_aim(two, 2, 960.0f, 540.0f, cfg);
    if (r2.index != 1) return 6;
    // empty list -> -1
    AimResult r3 = pick_aim(0, 0, 960.0f, 540.0f, cfg);
    if (r3.index != -1) return 7;
    // dead target skipped
    pts[0].hp = 0;
    r = pick_aim(pts, 4, 960.0f, 540.0f, cfg);
    if (r.index != -1) return 8;
    return 0;
}

extern "C" int test_esp() {
    EspBox b = esp_box(1000.0f, 200.0f, 1000.0f, 400.0f, 0.45f, 0.0f);
    if (!nearf(b.box.h, 200.0f, 0.01f)) return 1;
    if (!nearf(b.box.w, 90.0f, 0.01f)) return 2;
    if (!nearf(b.box.x, 955.0f, 0.01f) || !nearf(b.box.y, 200.0f, 0.01f)) return 3;
    if (!nearf(b.health.x, b.box.x - b.health.w - 3.0f, 0.01f)) return 4;
    if (b.health.h != b.box.h) return 5;
    if (!nearf(b.head_r, 22.0f, 0.01f)) return 6;
    // negative/zero height clamps to 2 px minimum
    EspBox z = esp_box(10.0f, 50.0f, 10.0f, 50.0f, 0.45f, 0.0f);
    if (z.box.h < 2.0f - 1e-4f) return 7;
    if (!esp_visible(true, true, 30.0f, 120.0f, true, true, false)) return 8;
    if (esp_visible(true, false, 30.0f, 120.0f, true, true, false)) return 9;
    if (!esp_visible(true, false, 30.0f, 120.0f, true, true, true)) return 10;
    if (esp_visible(true, true, 130.0f, 120.0f, true, true, false)) return 11;
    if (esp_visible(true, true, 30.0f, 120.0f, true, false, false)) return 12;
    if (esp_visible(false, true, 30.0f, 120.0f, true, true, false)) return 13;
    return 0;
}

extern "C" int test_json() {
    const char* s = "{\"valid\":true,\"expires_at\":1767225600,\"duration_days\":30,"
                    "\"sig\":\"abc123\",\"note\":\"he said \\\"hi\\\"\",\"nested\":{\"a\":[1,2]},\"f\":1.5}";
    JsonObj o;
    if (!json_parse_object(s, str_len(s), &o)) return 1;
    bool bv = false; i64 iv = 0; double dv = 0;
    if (!json_get_bool(&o, "valid", &bv) || !bv) return 2;
    if (!json_get_int(&o, "expires_at", &iv) || iv != 1767225600LL) return 3;
    if (!json_get_num(&o, "duration_days", &dv) || !nearf((float)dv, 30.0f, 1e-3f)) return 4;
    if (!str_eq(json_get_str(&o, "sig"), "abc123")) return 5;
    if (!str_eq(json_get_str(&o, "note"), "he said \"hi\"")) return 6;
    const JsonKV* nested = json_get(&o, "nested");
    if (!nested || nested->type != JSON_RAW) return 7;
    if (!json_get_num(&o, "f", &dv) || !nearf((float)dv, 1.5f, 1e-3f)) return 8;
    // malformed must fail
    JsonObj bad;
    if (json_parse_object("{\"a\":", 5, &bad)) return 9;
    if (json_parse_object("[]", 2, &bad)) return 10;
    if (json_parse_object("{\"a\":1,}", 8, &bad)) return 11;
    // writer round trip
    char buf[128];
    JsonWriter w; jw_init(&w, buf, 128);
    jw_ch(&w, '{'); jw_key(&w, "k", true); jw_escaped(&w, "v\"1"); jw_ch(&w, '}');
    JsonObj o2;
    if (!json_parse_object(buf, w.len, &o2)) return 12;
    if (!str_eq(json_get_str(&o2, "k"), "v\"1")) return 13;
    return 0;
}

extern "C" int test_config() {
    static Config c;
    config_defaults(&c);
    if (!c.feat[F_ESP_BOX] || !c.feat[F_ANTICHEAT_BYPASS] || c.feat[F_AIM_ENABLE]) return 1;
    char buf[2048];
    int n = config_save(&c, buf, sizeof(buf));
    if (n <= 0) return 2;
    static Config c2;
    if (!config_load(&c2, buf, n)) return 3;
    if (c2.aim_fov != 220 || c2.aim_smooth != 35 || c2.esp_width_pct != 45) return 4;
    if (c2.feat[F_ESP_BOX] != c.feat[F_ESP_BOX]) return 5;
    // partial JSON applies over defaults, clamps out-of-range numbers
    const char* part = "{\"aim_fov\":9999,\"aim_smooth\":0,\"esp_box\":false,\"bogus\":1}";
    if (!config_load(&c2, part, str_len(part))) return 6;
    if (c2.aim_fov != 800 || c2.aim_smooth != 1) return 7;
    if (c2.feat[F_ESP_BOX]) return 8;
    if (!c2.feat[F_ESP_HEALTH]) return 9;  // untouched defaults survive
    // malformed -> defaults restored, returns false
    if (config_load(&c2, "{bad", 4)) return 10;
    if (!c2.feat[F_ESP_BOX] || c2.aim_fov != 220) return 11;
    // buffer too small -> -1, no overflow
    char tiny[8];
    if (config_save(&c, tiny, sizeof(tiny)) != -1) return 12;
    return 0;
}

extern "C" int test_license() {
    static LicenseInfo info;
    const char* good = "{\"valid\":true,\"expires_at\":2000,\"duration_days\":30,\"sig\":\"sigsigsig\"}";
    LicenseState st = license_parse_response(good, str_len(good), 1000, &info);
    if (st != LIC_OK) return 1;
    if (info.expires_at != 2000 || info.duration_days != 30 || !str_eq(info.sig, "sigsigsig")) return 2;
    // expired
    st = license_parse_response(good, str_len(good), 2000, &info);
    if (st != LIC_EXPIRED) return 3;
    // invalid key response
    const char* badkey = "{\"valid\":false,\"message\":\"unknown key\"}";
    st = license_parse_response(badkey, str_len(badkey), 1000, &info);
    if (st != LIC_INVALID_KEY || !str_eq(info.message, "unknown key")) return 4;
    // empty sig rejected
    const char* nosig = "{\"valid\":true,\"expires_at\":2000,\"duration_days\":30,\"sig\":\"\"}";
    if (license_parse_response(nosig, str_len(nosig), 1000, &info) != LIC_BAD_RESPONSE) return 5;
    // missing duration rejected
    const char* nodur = "{\"valid\":true,\"expires_at\":2000,\"sig\":\"x\"}";
    if (license_parse_response(nodur, str_len(nodur), 1000, &info) != LIC_BAD_RESPONSE) return 6;
    // garbage rejected
    if (license_parse_response("notjson", 7, 1000, &info) != LIC_BAD_RESPONSE) return 7;
    // cache round trip and offline grace
    static LicenseCache cache;
    cache.has_key = false; cache.expires_at = 0; cache.device_id[0] = 0; cache.license_key[0] = 0;
    if (license_check_cache(&cache, 1000) != LIC_INVALID_KEY) return 8;
    license_accept(&cache, "DEV-1", "KEY-1", 2000);
    if (license_check_cache(&cache, 1500) != LIC_OK) return 9;
    if (license_check_cache(&cache, 2500) != LIC_EXPIRED) return 10;
    char buf[512];
    int n = license_serialize_cache(&cache, buf, sizeof(buf));
    if (n <= 0) return 11;
    static LicenseCache cache2;
    if (!license_parse_cache(buf, n, &cache2)) return 12;
    if (!cache2.has_key || cache2.expires_at != 2000 || !str_eq(cache2.device_id, "DEV-1")
        || !str_eq(cache2.license_key, "KEY-1")) return 13;
    // request body builder
    char req[256];
    int rn = license_build_request("DEV-1", "KEY-1", req, sizeof(req));
    JsonObj o;
    if (rn <= 0 || !json_parse_object(req, rn, &o)) return 14;
    if (!str_eq(json_get_str(&o, "device_id"), "DEV-1") || !str_eq(json_get_str(&o, "license_key"), "KEY-1")) return 15;
    return 0;
}

extern "C" int test_combo() {
    Combo c;
    c.n = 3;
    c.loop = false;
    c.steps[0] = {0, 100, 40};
    c.steps[1] = {1, 150, 40};
    c.steps[2] = {2, 200, 60};
    ComboState s;
    combo_reset(&s);
    if (!combo_start(&s, &c, 1000)) return 1;
    int slot = -1, hold = 0;
    if (!combo_tick(&s, &c, 1000, &slot, &hold) || slot != 0 || hold != 40) return 2;
    if (combo_tick(&s, &c, 1050, &slot, &hold)) return 3;   // not due yet
    if (!combo_tick(&s, &c, 1100, &slot, &hold) || slot != 1) return 4;
    if (!combo_tick(&s, &c, 1250, &slot, &hold) || slot != 2 || hold != 60) return 5;
    if (combo_tick(&s, &c, 1500, &slot, &hold)) return 6;   // finished, not looping
    if (s.completed != 1 || s.running) return 7;
    // interrupt + loop behaviour
    c.loop = true;
    combo_start(&s, &c, 0);
    combo_tick(&s, &c, 0, &slot, &hold);
    combo_interrupt(&s);
    if (combo_tick(&s, &c, 10000, &slot, &hold)) return 8;
    combo_start(&s, &c, 0);
    combo_tick(&s, &c, 0, &slot, &hold);
    combo_tick(&s, &c, 100, &slot, &hold);
    combo_tick(&s, &c, 250, &slot, &hold);
    if (!combo_tick(&s, &c, 450, &slot, &hold) || slot != 0) return 9; // loops back
    if (s.completed != 1) return 10;
    return 0;
}

extern "C" int test_heroes() {
    const HeroDef* d = hero_defs();
    for (int i = 0; i < HERO_COUNT; ++i) {
        if (!d[i].name || !d[i].name[0]) return 1;
        if (d[i].n <= 0 || d[i].n > COMBO_MAX_STEPS) return 2;
        if (d[i].steps[0].delay_ms <= 0) return 3;
    }
    // Ling: loop sword weave, first step skill2 (sword), then basic
    int ling = -1, kimmy = -1;
    for (int i = 0; i < HERO_COUNT; ++i) {
        if (str_eq(d[i].name, "Ling")) ling = i;
        if (str_eq(d[i].name, "Kimmy")) kimmy = i;
    }
    if (ling < 0 || kimmy < 0) return 4;
    if (d[ling].mode != HM_AUTO_SWORD || !d[ling].loop) return 5;
    if (d[ling].steps[0].slot != SLOT_S2) return 6;
    if (d[kimmy].mode != HM_AUTO_FIRE || !d[kimmy].loop) return 7;
    if (d[kimmy].steps[0].slot != SLOT_BASIC) return 8;
    // combo copy + scheduler fires Ling steps in order and loops
    Combo c;
    hero_make_combo(&d[ling], &c);
    if (c.n != d[ling].n || !c.loop) return 9;
    ComboState s;
    combo_reset(&s);
    if (!combo_start(&s, &c, 0)) return 10;
    int slot = -1, hold = 0;
    if (!combo_tick(&s, &c, 0, &slot, &hold) || slot != d[ling].steps[0].slot) return 11;
    i64 t = c.steps[0].delay_ms;
    if (!combo_tick(&s, &c, t, &slot, &hold) || slot != d[ling].steps[1].slot) return 12;
    // C API round trip: select Ling, arm auto combo, first tick fires skill2
    if (ts_core_hero_count() != HERO_COUNT) return 13;
    if (!str_eq(ts_core_hero_name(ling), "Ling")) return 14;
    if (!ts_core_hero_select(ling)) return 15;
    if (ts_core_auto_combo_get() != 0) return 16;
    ts_core_auto_combo_set(1);
    if (ts_core_auto_combo_get() != 1) return 17;
    float dx = 0.0f, dy = 0.0f;
    int flags = ts_core_assist_step(5000, &slot, &hold, &dx, &dy);
    if (!(flags & 2) || slot != d[ling].steps[0].slot || hold <= 0) return 18;
    // next tick before delay: nothing due
    flags = ts_core_assist_step(5000 + d[ling].steps[0].delay_ms - 1, &slot, &hold, &dx, &dy);
    if (flags & 2) return 19;
    ts_core_auto_combo_set(0);
    if (ts_core_auto_combo_get() != 0) return 20;
    return 0;
}

extern "C" int test_radar() {
    float px = 0.0f, py = 0.0f;
    // local player at center
    if (!radar_point(10.0f, 20.0f, 10.0f, 20.0f, 100.0f, 0.0f, 0.0f, 148.0f, 148.0f, &px, &py)) return 1;
    if (!nearf(px, 74.0f, 0.01f) || !nearf(py, 74.0f, 0.01f)) return 2;
    // +range east -> right edge, -range north -> top edge
    if (!radar_point(110.0f, 20.0f, 10.0f, 20.0f, 100.0f, 0.0f, 0.0f, 148.0f, 148.0f, &px, &py)) return 3;
    if (!nearf(px, 148.0f, 0.01f)) return 4;
    if (!radar_point(10.0f, -80.0f, 10.0f, 20.0f, 100.0f, 0.0f, 0.0f, 148.0f, 148.0f, &px, &py)) return 5;
    if (!nearf(py, 0.0f, 0.01f)) return 6;
    // beyond range clamps to edge, never outside box
    if (!radar_point(1000.0f, 1000.0f, 10.0f, 20.0f, 100.0f, 12.0f, 12.0f, 148.0f, 148.0f, &px, &py)) return 7;
    if (px > 160.0f || py > 160.0f) return 8;
    if (radar_point(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 148.0f, 148.0f, &px, &py)) return 9;
    // alert rules
    if (!radar_alert(10.0f, true, true, false, 18.0f)) return 10;
    if (radar_alert(10.0f, true, false, false, 18.0f)) return 11;
    if (!radar_alert(10.0f, true, false, true, 18.0f)) return 12;
    if (radar_alert(10.0f, false, true, true, 18.0f)) return 13;
    if (radar_alert(30.0f, true, true, true, 18.0f)) return 14;
    // Safe Mode gates assist: combo armed but assist_step must stay silent
    ts_core_hero_select(0);
    ts_core_auto_combo_set(1);
    ts_core_feature_set(F_SAFE_MODE, 1);
    int slot = -1, hold = 0;
    float dx = 0.0f, dy = 0.0f;
    int flags = ts_core_assist_step(99999, &slot, &hold, &dx, &dy);
    if (flags != 0) return 15;
    ts_core_feature_set(F_SAFE_MODE, 0);
    ts_core_auto_combo_set(0);
    return 0;
}
