// ps_aim.h — target selection + smoothing math (pure, testable, game-agnostic).
#ifndef PS_AIM_H
#define PS_AIM_H

#include "ps_math.h"

namespace ps {

struct AimPoint {
    float sx, sy;     // projected screen position (pixels)
    float dist;       // world distance to local player
    int   team;       // 0 = local, 1 = enemy, 2 = ally
    int   hp;
    bool  onscreen;
    bool  visible;
};

struct AimConfig {
    float fov_px;        // selection circle radius around crosshair (pixels)
    float smooth;        // 0.05..1.0; fraction of delta applied per tick
    float max_dist;      // world unit cutoff
    float dist_weight;   // 0..1: how much distance factors into scoring
    bool  require_visible;
    int   local_team;    // targets with team == local_team are skipped
};

struct AimResult {
    int   index;         // -1 if no target
    float dx, dy;        // raw pixel delta target - crosshair
    float apply_x, apply_y; // smoothed delta to feed the aim hook this tick
    float score;
};

// pick_aim: choose target nearest to crosshair inside the FOV circle, weighted
// by distance so a slightly-farther crosshair-adjacent target beats a distant
// one hugging the edge.
static inline AimResult pick_aim(const AimPoint* pts, int n, float cx, float cy,
                                 const AimConfig& cfg) {
    AimResult r = {-1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    if (!pts || n <= 0) return r;
    float best = 1e30f;
    for (int i = 0; i < n; ++i) {
        const AimPoint& p = pts[i];
        if (!p.onscreen) continue;
        if (p.team == cfg.local_team) continue;
        if (p.hp <= 0) continue;
        if (cfg.require_visible && !p.visible) continue;
        if (p.dist > cfg.max_dist) continue;
        float dx = p.sx - cx;
        float dy = p.sy - cy;
        float d2 = dx * dx + dy * dy;
        if (d2 > cfg.fov_px * cfg.fov_px) continue;
        // normalised: pixel term dominant, distance term breaks ties
        float score = sqrtf_(d2) + cfg.dist_weight * p.dist;
        if (score < best) {
            best = score;
            r.index = i;
            r.dx = dx;
            r.dy = dy;
            r.score = score;
        }
    }
    if (r.index >= 0) {
        float s = clampf(cfg.smooth, 0.01f, 1.0f);
        r.apply_x = r.dx * s;
        r.apply_y = r.dy * s;
    }
    return r;
}

} // namespace ps
#endif
