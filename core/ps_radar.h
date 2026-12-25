// ps_radar.h — world XZ -> radar box mapping (pure, unit-tested).
// Radar is local-centered: local player at box center, range = esp_max_dist
// world units mapped to the box half-size. Points outside range clamp to edge.
#ifndef PS_RADAR_H
#define PS_RADAR_H

#include "ps_math.h"

namespace ps {

// Maps (wx, wz) to radar pixel (px, py) inside box (bx, by, bw, bh).
// North (smaller world Z) is up. Returns false when range <= 0.
static inline bool radar_point(float wx, float wz, float lx, float lz, float range,
                               float bx, float by, float bw, float bh,
                               float* px, float* py) {
    if (!px || !py || range <= 0.01f || bw <= 1.0f || bh <= 1.0f) return false;
    float dx = (wx - lx) / range;   // -1..1 across half box
    float dz = (wz - lz) / range;
    dx = clampf(dx, -1.0f, 1.0f);
    dz = clampf(dz, -1.0f, 1.0f);
    *px = bx + bw * 0.5f + dx * bw * 0.5f;
    *py = by + bh * 0.5f + dz * bh * 0.5f;
    return true;
}

// Alert: nearest visible enemy within alert_range world units.
static inline bool radar_alert(float dist, bool is_enemy, bool visible,
                               bool ignore_vis, float alert_range) {
    if (!is_enemy) return false;
    if (dist > alert_range) return false;
    return visible || ignore_vis;
}

} // namespace ps
#endif
