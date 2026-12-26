// ps_runtime.h — shared runtime state between core, hooks, overlay, license.
#ifndef PS_RUNTIME_H
#define PS_RUNTIME_H

#include "ps_config.h"
#include "ps_license.h"
#include "ps_math.h"
#include "ps_heroes.h"

namespace ps {

static const int MAX_ENTITIES = 64;
static const int ENTITY_NAME_LEN = 24;

struct Entity {
    bool  valid;
    int   team;
    int   hp;
    int   max_hp;
    int   hero_id;
    int   level;      // m_Level from ShowEntity
    bool  visible;
    float feet[3];   // world position (feet)
    float head[3];   // world position (head)
    char  name[ENTITY_NAME_LEN];        // display name (m_sTeamName / m_RoleName)
    char  hero_name[ENTITY_NAME_LEN];   // m_HeroName (e.g. "Zilong")
    bool  has_screen;       // scr_head/scr_feet filled by Camera.WorldToScreenPoint
    float scr_head[2];      // UIKit pixels, origin top-left
    float scr_feet[2];
    float skill_cd[4];      // remaining cooldowns (seconds), 0 when ready
    int   skill_cd_n;
};

struct Engine {
    bool  game_ready;
    unsigned long long image_base;
    unsigned long long slide;
    float view[16];
    int   view_layout;   // ps::MatrixLayout
    float screen_w;
    float screen_h;
    float local[3];      // local player feet position
    Entity ents[MAX_ENTITIES];
    int   ent_count;
    Entity local_ent;    // BattleManager.m_LocalPlayerShow card (green box)
    bool  has_local_ent;
};

struct Runtime {
    Config        cfg;
    Engine        eng;
    LicenseCache  lic;
    LicenseInfo   lic_info;
    LicenseState  lic_state;
    int           menu_open;
    int           tab;          // 0 Assist, 1 ESP, 2 Memory, 3 Room, 4 Minimap, 5 Stream, 6 Account, 7 Skins, 8 Settings
    int           lic_inflight;
    int           overlay_ready;
    // Assist
    int           hero_idx;     // index into ps::hero_defs()
    int           auto_combo;   // hero auto combo armed
    Combo         combo;
    ComboState    combo_state;
    i64           now_ms;
    int           aim_target;   // entity index under aim, -1 none
    float         aim_dx;       // smoothed drag delta for touch injection
    float         aim_dy;
};

Runtime* runtime();

} // namespace ps

#endif
