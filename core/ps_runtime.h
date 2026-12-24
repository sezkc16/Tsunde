// ps_runtime.h — shared runtime state between core, hooks, overlay, license.
#ifndef PS_RUNTIME_H
#define PS_RUNTIME_H

#include "ps_config.h"
#include "ps_license.h"
#include "ps_math.h"

namespace ps {

static const int MAX_ENTITIES = 64;
static const int ENTITY_NAME_LEN = 24;

struct Entity {
    bool  valid;
    int   team;
    int   hp;
    int   max_hp;
    int   hero_id;
    bool  visible;
    float feet[3];   // world position (feet)
    float head[3];   // world position (head)
    char  name[ENTITY_NAME_LEN];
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
};

struct Runtime {
    Config        cfg;
    Engine        eng;
    LicenseCache  lic;
    LicenseInfo   lic_info;
    LicenseState  lic_state;
    int           menu_open;
    int           tab;          // 0 Combat, 1 Visuals, 2 Misc, 3 License
    int           lic_inflight;
    int           overlay_ready;
};

Runtime* runtime();

} // namespace ps

#endif
