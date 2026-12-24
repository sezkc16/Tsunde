// ps_math.h — freestanding math for the Powersoft mod core.
// No libc/std headers: compiles for iOS dylib and for wasm32 host tests.
#ifndef PS_MATH_H
#define PS_MATH_H

namespace ps {

typedef unsigned long long u64;
typedef long long i64;
typedef unsigned int u32;

static inline float absf(float v) { return v < 0.0f ? -v : v; }

static inline float sqrtf_(float v) {
    if (v <= 0.0f) return 0.0f;
    // fast inverse sqrt seed + 3 Newton steps -> <1e-6 rel err on [1e-6, 1e12]
    union { float f; u32 i; } u;
    u.f = v;
    u.i = 0x5f3759dfu - (u.i >> 1);
    float x = u.f;
    x = x * (1.5f - 0.5f * v * x * x);
    x = x * (1.5f - 0.5f * v * x * x);
    x = x * (1.5f - 0.5f * v * x * x);
    return v * x;
}

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

struct Vec2 { float x, y; };

struct Vec3 {
    float x, y, z;
};

static inline Vec3 v3(float x, float y, float z) { Vec3 r = {x, y, z}; return r; }
static inline Vec3 v3_add(Vec3 a, Vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline Vec3 v3_sub(Vec3 a, Vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline Vec3 v3_scale(Vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float v3_len(Vec3 a) { return sqrtf_(v3_dot(a, a)); }
static inline float v3_dist(Vec3 a, Vec3 b) { return v3_len(v3_sub(a, b)); }
static inline Vec3 v3_norm(Vec3 a) {
    float l = v3_len(a);
    if (l < 1e-6f) return v3(0.0f, 0.0f, 0.0f);
    float inv = 1.0f / l;
    return v3(a.x * inv, a.y * inv, a.z * inv);
}

// Matrix layout selector for world-to-screen.
enum MatrixLayout {
    MAT_ROW_MAJOR_ROWVEC = 0,   // Source-style: clip = p * M (translation in m[12..14], w row m[12..15])
    MAT_COL_MAJOR_VP     = 1,   // Unity-style column-major view-projection: clip = M * p
};

struct ScreenResult {
    Vec2 pos;       // pixel coords, origin top-left unless flip_y requested
    float ndc_z;    // clip-space depth / w
    float w;        // clip w
    bool onscreen;  // w > 0 and ndc inside [-1,1] x [-1,1]
};

// world_to_screen: returns false if point is behind the camera (w <= 0.001) or matrix bad.
static inline bool world_to_screen(const float m[16], Vec3 p, int layout,
                                   float screen_w, float screen_h,
                                   bool flip_y, ScreenResult* out) {
    float cx, cy, cz, cw;
    if (layout == MAT_ROW_MAJOR_ROWVEC) {
        cx = p.x * m[0] + p.y * m[1] + p.z * m[2]  + m[3];
        cy = p.x * m[4] + p.y * m[5] + p.z * m[6]  + m[7];
        cz = p.x * m[8] + p.y * m[9] + p.z * m[10] + m[11];
        cw = p.x * m[12] + p.y * m[13] + p.z * m[14] + m[15];
    } else {
        cx = m[0] * p.x + m[4] * p.y + m[8]  * p.z + m[12];
        cy = m[1] * p.x + m[5] * p.y + m[9]  * p.z + m[13];
        cz = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
        cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
    }
    if (screen_w <= 0.0f || screen_h <= 0.0f) return false;
    if (cw <= 0.001f) return false;
    float inv = 1.0f / cw;
    float nx = cx * inv;
    float ny = cy * inv;
    float nz = cz * inv;
    float sx = (nx * 0.5f + 0.5f) * screen_w;
    float sy = flip_y ? (ny * 0.5f + 0.5f) * screen_h
                      : (1.0f - (ny * 0.5f + 0.5f)) * screen_h;
    if (out) {
        out->pos.x = sx;
        out->pos.y = sy;
        out->ndc_z = nz;
        out->w = cw;
        out->onscreen = (nx >= -1.0f && nx <= 1.0f && ny >= -1.0f && ny <= 1.0f);
    }
    return true;
}

} // namespace ps
#endif
