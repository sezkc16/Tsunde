// ps_config.h — feature state table, JSON save/load.
#ifndef PS_CONFIG_H
#define PS_CONFIG_H

#include "ps_json.h"

namespace ps {

enum FeatureId {
    F_ESP_BOX = 0,
    F_ESP_SKELETON,
    F_ESP_HEALTH,
    F_ESP_DISTANCE,
    F_ESP_LINE,
    F_ESP_ENEMY_ONLY,
    F_ESP_IGNORE_VISIBLE,
    F_AIM_ENABLE,
    F_AIM_VISIBLE_ONLY,
    F_AIM_SILENT,
    F_HERO_COMBO,
    F_SKILL_SMART,
    F_MAP_RADAR,
    F_ANTICHEAT_BYPASS,
    F_STREAMER_MODE,
    F_SAFE_MODE,
    F_ESP_NAME,
    F_ESP_SKILLCD,
    F_ESP_MONSTER,
    F_ESP_ALERT,
    F_ESP_HEROID,
    F_ESP_EDGE,
    F_SKIN_UNLOCK,
    F_COUNT
};

struct FeatureDef {
    int id;
    const char* key;   // JSON / config key
    const char* label; // menu label
    bool def;
};

static inline const FeatureDef* feature_defs() {
    static const FeatureDef defs[F_COUNT] = {
        {F_ESP_BOX,             "esp_box",              "ESP Box",            true},
        {F_ESP_SKELETON,        "esp_skeleton",         "Skeleton",           true},
        {F_ESP_HEALTH,          "esp_health",           "Health Bar",         true},
        {F_ESP_DISTANCE,        "esp_distance",         "Distance",           true},
        {F_ESP_LINE,            "esp_line",             "Snap Lines",         false},
        {F_ESP_ENEMY_ONLY,      "esp_enemy_only",       "Enemy Only",         true},
        {F_ESP_IGNORE_VISIBLE,  "esp_ignore_visible",   "Ignore Visibility",  false},
        {F_AIM_ENABLE,          "aim_enable",           "Aim Assist",         false},
        {F_AIM_VISIBLE_ONLY,    "aim_visible_only",     "Visible Only",       true},
        {F_AIM_SILENT,          "aim_silent",           "Silent Aim",         false},
        {F_HERO_COMBO,          "hero_combo",           "Hero Combo",         false},
        {F_SKILL_SMART,         "skill_smart",          "Smart Skill",        false},
        {F_MAP_RADAR,           "map_radar",            "Map Radar",          false},
        {F_ANTICHEAT_BYPASS,    "anticheat_bypass",     "Anti-Cheat Bypass",  true},
        {F_STREAMER_MODE,       "streamer_mode",        "Streamer Mode",      false},
        {F_SAFE_MODE,           "safe_mode",            "Safe Mode",          false},
        {F_ESP_NAME,            "esp_name",             "Hero Name",          true},
        {F_ESP_SKILLCD,         "esp_skillcd",          "Skills Cooldown",    true},
        {F_ESP_MONSTER,         "esp_monster",          "Monster ESP",        true},
        {F_ESP_ALERT,           "esp_alert",            "Alert ESP",          false},
        {F_ESP_HEROID,          "esp_heroid",           "Hero ID",            false},
        {F_ESP_EDGE,            "esp_edge",             "Edge Indicators",    false},
        {F_SKIN_UNLOCK,         "skin_unlock",          "Skin Unlock",        false},
    };
    return defs;
}

struct Config {
    bool feat[F_COUNT];
    int  aim_fov;        // pixels
    int  aim_smooth;     // percent 1..100
    int  aim_max_dist;   // world units
    int  esp_max_dist;
    int  esp_width_pct;  // box width as % of height
    int  menu_key;       // keycode that toggles the menu
    int  combo_delay_ms; // hero combo step delay
    int  ui_scale_pct;   // overlay scale, percent of base
    int  cam_fov_pct;    // FOV camera adjust, percent of default
};

static inline void config_defaults(Config* c) {
    if (!c) return;
    const FeatureDef* d = feature_defs();
    for (int i = 0; i < F_COUNT; ++i) c->feat[d[i].id] = d[i].def;
    c->aim_fov = 220;
    c->aim_smooth = 35;
    c->aim_max_dist = 60;
    c->esp_max_dist = 120;
    c->esp_width_pct = 45;
    c->menu_key = 0x2D; // VK_INSERT equivalent on the iOS overlay header
    c->combo_delay_ms = 80;
    c->ui_scale_pct = 100;
    c->cam_fov_pct = 100;
}

// config_set: applies a parsed JSON object over the defaults. Unknown keys
// are ignored; wrong types leave the current value alone (fail closed on
// garbage, not crash).
static inline void config_apply_json(Config* c, const JsonObj* o) {
    if (!c || !o) return;
    const FeatureDef* d = feature_defs();
    for (int i = 0; i < F_COUNT; ++i) {
        bool bv;
        if (json_get_bool(o, d[i].key, &bv)) c->feat[d[i].id] = bv;
    }
    i64 iv;
    if (json_get_int(o, "aim_fov", &iv))       c->aim_fov = (int)clampf((float)iv, 10.0f, 800.0f);
    if (json_get_int(o, "aim_smooth", &iv))    c->aim_smooth = (int)clampf((float)iv, 1.0f, 100.0f);
    if (json_get_int(o, "aim_max_dist", &iv))  c->aim_max_dist = (int)clampf((float)iv, 5.0f, 500.0f);
    if (json_get_int(o, "esp_max_dist", &iv))  c->esp_max_dist = (int)clampf((float)iv, 5.0f, 1000.0f);
    if (json_get_int(o, "esp_width_pct", &iv)) c->esp_width_pct = (int)clampf((float)iv, 20.0f, 90.0f);
    if (json_get_int(o, "menu_key", &iv))      c->menu_key = (int)iv;
    if (json_get_int(o, "combo_delay_ms", &iv)) c->combo_delay_ms = (int)clampf((float)iv, 20.0f, 1000.0f);
    if (json_get_int(o, "ui_scale_pct", &iv))  c->ui_scale_pct = (int)clampf((float)iv, 70.0f, 140.0f);
    if (json_get_int(o, "cam_fov_pct", &iv))   c->cam_fov_pct = (int)clampf((float)iv, 80.0f, 160.0f);
}

// config_load: full pipeline from a JSON string. Returns false (defaults kept)
// if the document is not a valid object.
static inline bool config_load(Config* c, const char* json, int len) {
    if (!c) return false;
    Config defaults;
    config_defaults(&defaults);
    JsonObj obj;
    if (!json_parse_object(json, len, &obj)) { *c = defaults; return false; }
    *c = defaults;
    config_apply_json(c, &obj);
    return true;
}

// config_save: emits the full config as one JSON object. Returns bytes written
// (excluding NUL), or -1 on overflow.
static inline int config_save(const Config* c, char* buf, int cap) {
    if (!c || !buf || cap <= 0) return -1;
    JsonWriter w;
    jw_init(&w, buf, cap);
    jw_ch(&w, '{');
    const FeatureDef* d = feature_defs();
    bool first = true;
    for (int i = 0; i < F_COUNT; ++i) {
        jw_key(&w, d[i].key, first); first = false;
        jw_bool(&w, c->feat[d[i].id]);
    }
    jw_key(&w, "aim_fov", false);        jw_int(&w, c->aim_fov);
    jw_key(&w, "aim_smooth", false);     jw_int(&w, c->aim_smooth);
    jw_key(&w, "aim_max_dist", false);   jw_int(&w, c->aim_max_dist);
    jw_key(&w, "esp_max_dist", false);   jw_int(&w, c->esp_max_dist);
    jw_key(&w, "esp_width_pct", false);  jw_int(&w, c->esp_width_pct);
    jw_key(&w, "menu_key", false);       jw_int(&w, c->menu_key);
    jw_key(&w, "combo_delay_ms", false); jw_int(&w, c->combo_delay_ms);
    jw_key(&w, "ui_scale_pct", false);   jw_int(&w, c->ui_scale_pct);
    jw_key(&w, "cam_fov_pct", false);    jw_int(&w, c->cam_fov_pct);
    jw_ch(&w, '}');
    if (w.overflow) return -1;
    return w.len;
}

} // namespace ps
#endif
