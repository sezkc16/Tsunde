// ps_esp.h — box/skeleton/health geometry from projected points.
#ifndef PS_ESP_H
#define PS_ESP_H

#include "ps_math.h"

namespace ps {

struct Rect { float x, y, w, h; };

struct EspBox {
    Rect  box;      // body box
    Rect  health;   // health bar to the left of the box
    float head_r;   // head circle radius
    float width_scale;
};

// esp_box: builds a box that tracks entity height on screen. Height is
// |feet.y - head.y|, width is a fraction of height (MLBB heroes are roughly
// 0.45:1 wide:tall in screen space at normal camera angles).
static inline EspBox esp_box(float head_x, float head_y,
                             float feet_x, float feet_y,
                             float width_frac, float pad_frac) {
    EspBox e;
    float h = absf(feet_y - head_y);
    if (h < 2.0f) h = 2.0f;
    float w = h * clampf(width_frac, 0.2f, 0.9f);
    float pad = h * clampf(pad_frac, 0.0f, 0.2f);
    float cx = 0.5f * (head_x + feet_x);
    e.box.x = cx - 0.5f * w;
    e.box.y = (head_y < feet_y ? head_y : feet_y) - pad;
    e.box.w = w;
    e.box.h = h + pad * 2.0f;
    float hw = clampf(h * 0.035f, 2.0f, 8.0f);
    e.health.x = e.box.x - hw - 3.0f;
    e.health.y = e.box.y;
    e.health.w = hw;
    e.health.h = e.box.h;
    e.head_r = clampf(h * 0.11f, 2.0f, 24.0f);
    e.width_scale = width_frac;
    return e;
}

// esp_visible: shared draw gate for every visual feature.
static inline bool esp_visible(bool onscreen, bool visible, float dist,
                               float max_dist, bool enemies_only, bool is_enemy,
                               bool ignore_visibility) {
    if (!onscreen) return false;
    if (dist > max_dist) return false;
    if (enemies_only && !is_enemy) return false;
    if (!ignore_visibility && !visible) return false;
    return true;
}

} // namespace ps
#endif
