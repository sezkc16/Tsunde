// overlay.mm — Tsunde Pro overlay: centered glass window + icon sidebar + ESP layer.
// Layout follows the reference screenshot: title bar "Tsunde Pro", left icon rail
// (ESP / Memory / Room / Minimap / Stream / Account / Skins / Settings), info card,
// -/+ sliders, sub-tabs, Off/On pill, diamond checkbox grid.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreGraphics/CoreGraphics.h>
#import <mach/mach_time.h>
#import <objc/runtime.h>
#include <math.h>

#include "ps_runtime.h"
#include "ps_esp.h"
#include "ps_radar.h"
#include "ts_api.h"
#include "il2cpp_bridge.h"

using namespace ps;

static UIWindow* g_win = nil;

// Palette (same values as ui_mockup.html)
#define TS_ACCENT   [UIColor colorWithRed:0.435 green:0.706 blue:1.000 alpha:1.0]
#define TS_ACCENT2  [UIColor colorWithRed:0.302 green:0.608 blue:1.000 alpha:1.0]
#define TS_PANEL    [UIColor colorWithRed:0.043 green:0.075 blue:0.149 alpha:0.90]
#define TS_PANEL2   [UIColor colorWithRed:0.035 green:0.055 blue:0.106 alpha:0.92]
#define TS_BORDER   [UIColor colorWithRed:0.431 green:0.627 blue:0.902 alpha:0.55]
#define TS_ROW      [UIColor colorWithRed:0.063 green:0.094 blue:0.173 alpha:0.92]
#define TS_LINE     [UIColor colorWithRed:0.471 green:0.627 blue:0.902 alpha:0.22]
#define TS_TXT      [UIColor colorWithRed:0.918 green:0.941 blue:1.000 alpha:1.0]
#define TS_MUTED    [UIColor colorWithRed:0.604 green:0.651 blue:0.753 alpha:1.0]
#define TS_DIM      [UIColor colorWithRed:0.431 green:0.478 blue:0.588 alpha:1.0]
#define TS_GREEN    [UIColor colorWithRed:0.349 green:0.902 blue:0.541 alpha:1.0]
#define TS_RED      [UIColor colorWithRed:1.000 green:0.365 blue:0.424 alpha:1.0]

static const int kTabCount = 9;
static const char* kTabGlyphs[9] = {"\u2694", "\u25CE", "\u2316", "\u25C8", "\u25A6", "\u25C9", "\u25CD", "\u2662", "\u2726"};
static const char* kTabTitles[9] = {"Assist", "ESP", "Memory", "Room", "Minimap", "Stream", "Account", "Skins", "Settings"};
static const char* kTabHeader[9] = {
    "Aim assist + hero auto combo.",
    "Player, monster & alert overlays.",
    "Memory reads and offsets.",
    "Match telemetry and room state.",
    "Map radar and minimap overlays.",
    "Streamer privacy filters.",
    "License activation and device binding.",
    "Skin catalog and pack tools.",
    "Overlay scale, hotkey, config profile.",
};

// Ability button positions on screen (fractions of screen w/h). These target
// the standard MLBB skill layout; FILL with the device's real coords if needed.
static const float kSlotX[5] = {0.86f, 0.75f, 0.64f, 0.90f, 0.12f};
static const float kSlotY[5] = {0.72f, 0.80f, 0.88f, 0.88f, 0.90f};

// ---------------------------------------------------------------------------
// ESP layer (non-interactive, draws every frame from runtime state)
// ---------------------------------------------------------------------------
@interface TsundeEspView : UIView
@end

@implementation TsundeEspView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.backgroundColor = [UIColor clearColor];
        self.userInteractionEnabled = NO;
        self.opaque = NO;
    }
    return self;
}

- (void)drawRect:(CGRect)rect {
    Runtime* rt = runtime();
    if (!rt) return;
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (!ctx) return;
    float sw = (float)rect.size.width;
    float sh = (float)rect.size.height;
    if (sw <= 1.0f || sh <= 1.0f) return;

    // Streamer Mode: no debug readout, no names/distances on screen (capture-safe).
    // Bridge status shows whenever the menu is open OR the engine is not ready,
    // top-center on a dark pill so it is never hidden under game UI.
    bool streamer = rt->cfg.feat[F_STREAMER_MODE];
    if ((rt->menu_open || !rt->eng.game_ready) && !streamer) {
        char sbuf[160];
        sbuf[0] = 0;
        ts_il2cpp_status(sbuf, (int)sizeof(sbuf));
        if (sbuf[0]) {
            NSDictionary* dattrs = @{
                NSFontAttributeName: [UIFont monospacedDigitSystemFontOfSize:11.0 weight:UIFontWeightSemibold],
                NSForegroundColorAttributeName: [UIColor colorWithRed:0.62 green:0.88 blue:1.0 alpha:1.0]
            };
            NSString* dstr = [NSString stringWithUTF8String:sbuf];
            CGSize dsz = [dstr sizeWithAttributes:dattrs];
            float dx0 = sw * 0.5f - dsz.width * 0.5f - 8.0f;
            float dy0 = 54.0f;
            CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 0.62);
            CGContextFillRect(ctx, CGRectMake(dx0, dy0, dsz.width + 16.0f, dsz.height + 8.0f));
            [dstr drawAtPoint:CGPointMake(dx0 + 8.0f, dy0 + 4.0f) withAttributes:dattrs];
        }
    }
    if (!rt->eng.game_ready) return;

    const Config& c = rt->cfg;
    bool want_esp = c.feat[F_ESP_BOX] || c.feat[F_ESP_SKELETON] || c.feat[F_ESP_HEALTH] ||
                    c.feat[F_ESP_DISTANCE] || c.feat[F_ESP_LINE] || c.feat[F_ESP_NAME] ||
                    c.feat[F_ESP_HEROID] || c.feat[F_ESP_SKILLCD];
    float maxd = (float)c.esp_max_dist;
    float wfrac = (float)c.esp_width_pct / 100.0f;
    bool enemy_only = c.feat[F_ESP_ENEMY_ONLY];
    bool ignore_vis = c.feat[F_ESP_IGNORE_VISIBLE];

    if (want_esp) {
        for (int i = 0; i < rt->eng.ent_count && i < MAX_ENTITIES; ++i) {
            const Entity& e = rt->eng.ents[i];
            if (!e.valid || e.hp <= 0) continue;
            bool is_enemy = (e.team != 0);
            if (enemy_only && !is_enemy) continue;
            float dist = v3_dist(v3(e.feet[0], e.feet[1], e.feet[2]),
                                 v3(rt->eng.local[0], rt->eng.local[1], rt->eng.local[2]));
            ScreenResult rh, rf;
            bool have_screen = e.has_screen;
            if (!have_screen) {
                if (!world_to_screen(rt->eng.view, v3(e.head[0], e.head[1], e.head[2]),
                                     rt->eng.view_layout, sw, sh, false, &rh)) continue;
                if (!world_to_screen(rt->eng.view, v3(e.feet[0], e.feet[1], e.feet[2]),
                                     rt->eng.view_layout, sw, sh, false, &rf)) continue;
            } else {
                rh.pos.x = e.scr_head[0]; rh.pos.y = e.scr_head[1];
                rf.pos.x = e.scr_feet[0]; rf.pos.y = e.scr_feet[1];
                rh.onscreen = rh.pos.x >= -40.0f && rh.pos.x <= sw + 40.0f &&
                              rh.pos.y >= -40.0f && rh.pos.y <= sh + 40.0f &&
                              rf.pos.y >= -40.0f && rf.pos.y <= sh + 40.0f;
                rf.onscreen = rh.onscreen;
            }
            if (!esp_visible(rh.onscreen && rf.onscreen, e.visible, dist, maxd,
                             enemy_only, is_enemy, ignore_vis)) continue;

            CGFloat cr = is_enemy ? 1.0 : 0.35;
            CGFloat cg = is_enemy ? 0.28 : 0.95;
            CGFloat cb = is_enemy ? 0.34 : 0.45;

            EspBox b = esp_box(rh.pos.x, rh.pos.y, rf.pos.x, rf.pos.y, wfrac, 0.02f);

            // Powersoft-style snapline: local feet -> enemy feet, [Nm] mid-label.
            if (c.feat[F_ESP_LINE]) {
                ScreenResult rl;
                bool have_local = world_to_screen(rt->eng.view, v3(rt->eng.local[0], rt->eng.local[1], rt->eng.local[2]),
                                                  rt->eng.view_layout, sw, sh, false, &rl);
                float lx = have_local ? rl.pos.x : sw * 0.5f;
                float ly = have_local ? rl.pos.y : sh;
                CGContextSetRGBStrokeColor(ctx, cr, cg, cb, 0.65);
                CGContextSetLineWidth(ctx, 1.2);
                CGContextMoveToPoint(ctx, lx, ly);
                CGContextAddLineToPoint(ctx, rf.pos.x, rf.pos.y);
                CGContextStrokePath(ctx);
                CGContextSetRGBFillColor(ctx, cr, cg, cb, 1.0);
                CGContextFillEllipseInRect(ctx, CGRectMake(rf.pos.x - 2.5f, rf.pos.y - 2.5f, 5.0f, 5.0f));
                if (!streamer && c.feat[F_ESP_DISTANCE]) {
                    NSString* dt = [NSString stringWithFormat:@"[%.0fM]", dist];
                    NSDictionary* attrs = @{
                        NSFontAttributeName: [UIFont boldSystemFontOfSize:11.0],
                        NSForegroundColorAttributeName: [UIColor colorWithRed:cr green:cg blue:cb alpha:1.0]
                    };
                    CGSize sz = [dt sizeWithAttributes:attrs];
                    float mx = 0.5f * (lx + rf.pos.x) - sz.width * 0.5f;
                    float my = 0.5f * (ly + rf.pos.y) - sz.height;
                    CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 0.45);
                    CGContextFillRect(ctx, CGRectMake(mx - 2.0f, my - 1.0f, sz.width + 4.0f, sz.height + 2.0f));
                    [dt drawAtPoint:CGPointMake(mx, my) withAttributes:attrs];
                }
            }
            if (c.feat[F_ESP_BOX]) {
                // Corner-bracket box (Powersoft screenshot style).
                float bx = b.box.x, by = b.box.y, bw = b.box.w, bh = b.box.h;
                float arm = fminf(bw * 0.32f, bh * 0.28f);
                if (arm < 4.0f) arm = 4.0f;
                CGContextSetRGBStrokeColor(ctx, cr, cg, cb, 0.98);
                CGContextSetLineWidth(ctx, 1.6);
                CGContextMoveToPoint(ctx, bx, by + arm); CGContextAddLineToPoint(ctx, bx, by); CGContextAddLineToPoint(ctx, bx + arm, by);
                CGContextMoveToPoint(ctx, bx + bw - arm, by); CGContextAddLineToPoint(ctx, bx + bw, by); CGContextAddLineToPoint(ctx, bx + bw, by + arm);
                CGContextMoveToPoint(ctx, bx + bw, by + bh - arm); CGContextAddLineToPoint(ctx, bx + bw, by + bh); CGContextAddLineToPoint(ctx, bx + bw - arm, by + bh);
                CGContextMoveToPoint(ctx, bx + arm, by + bh); CGContextAddLineToPoint(ctx, bx, by + bh); CGContextAddLineToPoint(ctx, bx, by + bh - arm);
                CGContextStrokePath(ctx);
            }
            if (c.feat[F_ESP_SKELETON]) {
                float cx = 0.5f * (rh.pos.x + rf.pos.x);
                float neck_y = rh.pos.y + b.box.h * 0.18f;
                float hip_y = rh.pos.y + b.box.h * 0.58f;
                float shoulder = b.box.w * 0.5f;
                CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 0.8);
                CGContextSetLineWidth(ctx, 1.2);
                CGContextMoveToPoint(ctx, cx, neck_y);
                CGContextAddLineToPoint(ctx, cx, hip_y);
                CGContextMoveToPoint(ctx, cx - shoulder, neck_y + b.box.h * 0.08f);
                CGContextAddLineToPoint(ctx, cx + shoulder, neck_y + b.box.h * 0.08f);
                CGContextMoveToPoint(ctx, cx, hip_y);
                CGContextAddLineToPoint(ctx, b.box.x + b.box.w * 0.25f, b.box.y + b.box.h);
                CGContextMoveToPoint(ctx, cx, hip_y);
                CGContextAddLineToPoint(ctx, b.box.x + b.box.w * 0.75f, b.box.y + b.box.h);
                CGContextStrokePath(ctx);
            }
            // Powersoft-style: HP bar across the top of the box.
            if (c.feat[F_ESP_HEALTH] && e.max_hp > 0) {
                float frac = clampf((float)e.hp / (float)e.max_hp, 0.0f, 1.0f);
                float hw = clampf(b.box.w, 18.0f, 90.0f);
                float hx = b.box.x + (b.box.w - hw) * 0.5f;
                float hy = b.box.y - 13.0f;
                CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 0.72);
                CGContextFillRect(ctx, CGRectMake(hx - 1.0f, hy - 1.0f, hw + 2.0f, 6.0f));
                if (is_enemy) CGContextSetRGBFillColor(ctx, 0.92, 0.20, 0.22, 0.98);
                else CGContextSetRGBFillColor(ctx, 0.30, 0.90, 0.34, 0.98);
                CGContextFillRect(ctx, CGRectMake(hx, hy, hw * frac, 4.0f));
                CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 0.75);
                CGContextSetLineWidth(ctx, 0.7);
                CGContextStrokeRect(ctx, CGRectMake(hx - 1.0f, hy - 1.0f, hw + 2.0f, 6.0f));
            }
            // Level badge at top-left of the box (gray circle + number).
            if (!streamer && c.feat[F_ESP_NAME]) {
                float lr = 9.0f;
                float lx2 = b.box.x - lr - 2.0f;
                float ly2 = b.box.y - lr - 12.0f;
                CGContextSetRGBFillColor(ctx, 0.16, 0.18, 0.22, 0.95);
                CGContextFillEllipseInRect(ctx, CGRectMake(lx2 - lr, ly2 - lr, lr * 2.0f, lr * 2.0f));
                CGContextSetRGBStrokeColor(ctx, 0.75, 0.78, 0.85, 0.9);
                CGContextSetLineWidth(ctx, 1.0);
                CGContextStrokeEllipseInRect(ctx, CGRectMake(lx2 - lr, ly2 - lr, lr * 2.0f, lr * 2.0f));
                NSString* lv = @"4";
                NSDictionary* lattrs = @{
                    NSFontAttributeName: [UIFont boldSystemFontOfSize:10.0],
                    NSForegroundColorAttributeName: [UIColor whiteColor]
                };
                CGSize lsz = [lv sizeWithAttributes:lattrs];
                [lv drawAtPoint:CGPointMake(lx2 - lsz.width * 0.5f, ly2 - lsz.height * 0.5f) withAttributes:lattrs];
            }
            float label_y = b.box.y - 2.0f;
            if (c.feat[F_ESP_DISTANCE] && !streamer && !c.feat[F_ESP_LINE]) {
                NSString* dt = [NSString stringWithFormat:@"%.0fm", dist];
                NSDictionary* attrs = @{
                    NSFontAttributeName: [UIFont boldSystemFontOfSize:11.0],
                    NSForegroundColorAttributeName: [UIColor colorWithRed:cr green:cg blue:cb alpha:1.0]
                };
                CGSize sz = [dt sizeWithAttributes:attrs];
                [dt drawAtPoint:CGPointMake(b.box.x + (b.box.w - sz.width) * 0.5f,
                                            label_y - sz.height)
                 withAttributes:attrs];
                label_y -= sz.height + 1.0f;
            }
            if (!streamer && c.feat[F_ESP_NAME] && e.name[0] != 0) {
                NSString* nm = [NSString stringWithUTF8String:e.name];
                if (nm.length > 0) {
                    NSDictionary* attrs = @{
                        NSFontAttributeName: [UIFont boldSystemFontOfSize:12.0],
                        NSForegroundColorAttributeName: [UIColor whiteColor]
                    };
                    CGSize sz = [nm sizeWithAttributes:attrs];
                    [nm drawAtPoint:CGPointMake(b.box.x + (b.box.w - sz.width) * 0.5f,
                                                label_y - sz.height)
                     withAttributes:attrs];
                    label_y -= sz.height + 1.0f;
                }
            }
            if (c.feat[F_ESP_HEROID] && !streamer) {
                NSString* hid = [NSString stringWithFormat:@"ID %d", e.hero_id];
                NSDictionary* attrs = @{
                    NSFontAttributeName: [UIFont monospacedDigitSystemFontOfSize:9.0 weight:UIFontWeightBold],
                    NSForegroundColorAttributeName: [UIColor colorWithRed:0.70 green:0.86 blue:1.0 alpha:1.0]
                };
                CGSize sz = [hid sizeWithAttributes:attrs];
                [hid drawAtPoint:CGPointMake(b.box.x + (b.box.w - sz.width) * 0.5f,
                                             label_y - sz.height)
                 withAttributes:attrs];
                label_y -= sz.height + 1.0f;
            }
            // Right-side skill stack: icon dot + Ready / cooldown seconds.
            if (c.feat[F_ESP_SKILLCD] && e.skill_cd_n > 0) {
                float sx = b.box.x + b.box.w + 6.0f;
                float sy = b.box.y;
                for (int s = 0; s < e.skill_cd_n && s < 4; ++s) {
                    float cdv = e.skill_cd[s];
                    bool ready = !(cdv > 0.05f);
                    NSString* lab = ready ? @"Ready" : [NSString stringWithFormat:@"%.0fs", cdv];
                    CGContextSetRGBFillColor(ctx, ready ? 0.95 : 0.25, ready ? 0.25 : 0.28, ready ? 0.22 : 0.30, 0.95);
                    CGContextFillEllipseInRect(ctx, CGRectMake(sx, sy + 2.0f, 11.0f, 11.0f));
                    NSDictionary* attrs = @{
                        NSFontAttributeName: [UIFont boldSystemFontOfSize:10.0],
                        NSForegroundColorAttributeName: [UIColor colorWithRed:ready ? 1.0 : 0.75 green:ready ? 0.30 : 0.55 blue:ready ? 0.30 : 0.62 alpha:1.0]
                    };
                    [lab drawAtPoint:CGPointMake(sx + 15.0f, sy) withAttributes:attrs];
                    sy += 15.0f;
                }
            }
        }
    }

    // ---- Edge Hero Indicators: off-screen enemy arrows pinned to the border ----
    if (c.feat[F_ESP_EDGE]) {
        float cxs = sw * 0.5f, cys = sh * 0.5f;
        float inset = 22.0f;
        float hw = cxs - inset, hh = cys - inset;
        for (int i = 0; i < rt->eng.ent_count && i < MAX_ENTITIES; ++i) {
            const Entity& e = rt->eng.ents[i];
            if (!e.valid || e.hp <= 0 || e.team == 0) continue;
            float dist = v3_dist(v3(e.feet[0], e.feet[1], e.feet[2]),
                                 v3(rt->eng.local[0], rt->eng.local[1], rt->eng.local[2]));
            if (dist > maxd) continue;
            ScreenResult rh;
            bool on_screen = false;
            float sx = 0.0f, sy = 0.0f;
            if (e.has_screen) {
                sx = e.scr_head[0]; sy = e.scr_head[1];
                on_screen = sx >= 0.0f && sx <= sw && sy >= 0.0f && sy <= sh;
            } else if (world_to_screen(rt->eng.view, v3(e.head[0], e.head[1], e.head[2]),
                                       rt->eng.view_layout, sw, sh, false, &rh) && rh.w > 0.001f) {
                sx = rh.pos.x; sy = rh.pos.y;
                on_screen = rh.onscreen;
            }
            if (on_screen) continue;
            float dx, dy;
            if (sx != 0.0f || sy != 0.0f) {
                dx = sx - cxs; dy = sy - cys;
            } else {
                // behind camera or unresolved: steer by world delta (top-down)
                dx = e.feet[0] - rt->eng.local[0];
                dy = -(e.feet[2] - rt->eng.local[2]);
            }
            float len = sqrtf(dx * dx + dy * dy);
            if (len < 1e-3f) continue;
            dx /= len; dy /= len;
            float tx = fabsf(dx) > 1e-4f ? hw / fabsf(dx) : 1e9f;
            float ty = fabsf(dy) > 1e-4f ? hh / fabsf(dy) : 1e9f;
            float t = tx < ty ? tx : ty;
            float px = cxs + dx * t, py = cys + dy * t;
            // arrowhead pointing outward
            float ang = atan2f(dy, dx);
            float a1 = ang + 2.5f, a2 = ang - 2.5f;
            CGContextSetRGBFillColor(ctx, 1.0, 0.28, 0.33, 0.95);
            CGContextMoveToPoint(ctx, px, py);
            CGContextAddLineToPoint(ctx, px + cosf(a1) * 10.0f, py + sinf(a1) * 10.0f);
            CGContextAddLineToPoint(ctx, px + cosf(a2) * 10.0f, py + sinf(a2) * 10.0f);
            CGContextClosePath(ctx);
            CGContextFillPath(ctx);
            if (!streamer) {
                NSString* dt = [NSString stringWithFormat:@"%.0fm", dist];
                NSDictionary* attrs = @{
                    NSFontAttributeName: [UIFont boldSystemFontOfSize:9.0],
                    NSForegroundColorAttributeName: [UIColor colorWithRed:1.0 green:0.5 blue:0.55 alpha:1.0]
                };
                [dt drawAtPoint:CGPointMake(px - dx * 16.0f - 8.0f, py - dy * 16.0f - 5.0f)
                 withAttributes:attrs];
            }
        }
    }

    // ---- Map Radar (local-centered box, top-left) ----
    if (c.feat[F_MAP_RADAR]) {
        const float RB = 148.0f;
        const float rx = 12.0f, ry = 12.0f;
        float range = (float)c.esp_max_dist;
        CGContextSetRGBFillColor(ctx, 0.02, 0.04, 0.09, 0.62);
        CGContextFillRect(ctx, CGRectMake(rx, ry, RB, RB));
        CGContextSetRGBStrokeColor(ctx, 0.44, 0.63, 0.90, 0.65);
        CGContextSetLineWidth(ctx, 1.2);
        CGContextStrokeRect(ctx, CGRectMake(rx, ry, RB, RB));
        CGContextSetRGBStrokeColor(ctx, 0.44, 0.63, 0.90, 0.30);
        CGContextMoveToPoint(ctx, rx, ry + RB * 0.5f);
        CGContextAddLineToPoint(ctx, rx + RB, ry + RB * 0.5f);
        CGContextMoveToPoint(ctx, rx + RB * 0.5f, ry);
        CGContextAddLineToPoint(ctx, rx + RB * 0.5f, ry + RB);
        CGContextStrokePath(ctx);
        // local player center dot
        CGContextSetRGBFillColor(ctx, 0.35, 0.90, 0.54, 1.0);
        CGContextFillEllipseInRect(ctx, CGRectMake(rx + RB * 0.5f - 3.0f, ry + RB * 0.5f - 3.0f, 6.0f, 6.0f));
        for (int i = 0; i < rt->eng.ent_count && i < MAX_ENTITIES; ++i) {
            const Entity& e = rt->eng.ents[i];
            if (!e.valid || e.hp <= 0) continue;
            float px = 0.0f, py = 0.0f;
            if (!radar_point(e.feet[0], e.feet[2], rt->eng.local[0], rt->eng.local[2],
                             range, rx, ry, RB, RB, &px, &py)) continue;
            bool en = (e.team != 0);
            if (en) CGContextSetRGBFillColor(ctx, 1.0, 0.28, 0.33, 1.0);
            else    CGContextSetRGBFillColor(ctx, 0.35, 0.90, 0.54, 1.0);
            float dot = en ? 7.0f : 5.0f;
            CGContextFillEllipseInRect(ctx, CGRectMake(px - dot * 0.5f, py - dot * 0.5f, dot, dot));
        }
        if (!streamer) {
            NSString* rl = @"RADAR";
            NSDictionary* attrs = @{
                NSFontAttributeName: [UIFont boldSystemFontOfSize:9.0],
                NSForegroundColorAttributeName: [UIColor colorWithRed:0.62 green:0.88 blue:1.0 alpha:1.0]
            };
            [rl drawAtPoint:CGPointMake(rx + 4.0f, ry + 3.0f) withAttributes:attrs];
        }
    }

    // ---- Alert ESP: nearest enemy inside alert range -> top-center banner ----
    if (c.feat[F_ESP_ALERT]) {
        const float kAlertRange = 18.0f;
        float best = 1e9f;
        for (int i = 0; i < rt->eng.ent_count && i < MAX_ENTITIES; ++i) {
            const Entity& e = rt->eng.ents[i];
            if (!e.valid || e.hp <= 0) continue;
            float d = v3_dist(v3(e.feet[0], e.feet[1], e.feet[2]),
                              v3(rt->eng.local[0], rt->eng.local[1], rt->eng.local[2]));
            if (radar_alert(d, e.team != 0, e.visible, ignore_vis, kAlertRange) && d < best) best = d;
        }
        if (best < 1e8f) {
            NSString* at = [NSString stringWithFormat:@"! ENEMY %.0fm", best];
            NSDictionary* attrs = @{
                NSFontAttributeName: [UIFont boldSystemFontOfSize:15.0],
                NSForegroundColorAttributeName: [UIColor colorWithRed:1.0 green:0.30 blue:0.35 alpha:1.0]
            };
            CGSize sz = [at sizeWithAttributes:attrs];
            CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 0.55);
            CGContextFillRect(ctx, CGRectMake(sw * 0.5f - sz.width * 0.5f - 8.0f, 10.0f, sz.width + 16.0f, sz.height + 8.0f));
            [at drawAtPoint:CGPointMake(sw * 0.5f - sz.width * 0.5f, 14.0f) withAttributes:attrs];
        }
    }

    if (c.feat[F_AIM_ENABLE] && !c.feat[F_SAFE_MODE]) {
        float fov = (float)c.aim_fov;
        CGContextSetRGBStrokeColor(ctx, 0.36, 0.62, 1.0, 0.55);
        CGContextSetLineWidth(ctx, 1.2);
        CGContextStrokeEllipseInRect(ctx, CGRectMake(sw * 0.5f - fov, sh * 0.5f - fov,
                                                     fov * 2.0f, fov * 2.0f));
    }
}

@end

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------
typedef void (^TsIntCB)(int tag, int value);
typedef void (^TsFidCB)(int fid, int value);
typedef void (^TsTabCB)(int idx);

// Two-segment Off | On pill with accent highlight.
@interface TsundePill : UIView {
    UIButton* offBtn;
    UIButton* onBtn;
    BOOL onState;
    TsFidCB cb;
    int fid;
}
- (instancetype)initWithFid:(int)fidValue on:(BOOL)on cb:(TsFidCB)block;
- (void)setOn:(BOOL)on;
@end

@implementation TsundePill

- (instancetype)initWithFid:(int)fidValue on:(BOOL)on cb:(TsFidCB)block {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        fid = fidValue;
        cb = [block copy];
        self.translatesAutoresizingMaskIntoConstraints = NO;
        self.backgroundColor = [UIColor colorWithRed:0.031 green:0.047 blue:0.094 alpha:0.85];
        self.layer.cornerRadius = 6.0;
        self.layer.borderWidth = 1.0;
        self.layer.borderColor = TS_LINE.CGColor;
        offBtn = [UIButton buttonWithType:UIButtonTypeCustom];
        offBtn.translatesAutoresizingMaskIntoConstraints = NO;
        offBtn.titleLabel.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightBold];
        [offBtn setTitle:@"Off" forState:UIControlStateNormal];
        [offBtn addTarget:self action:@selector(pickOff) forControlEvents:UIControlEventTouchUpInside];
        onBtn = [UIButton buttonWithType:UIButtonTypeCustom];
        onBtn.translatesAutoresizingMaskIntoConstraints = NO;
        onBtn.titleLabel.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightBold];
        [onBtn setTitle:@"On" forState:UIControlStateNormal];
        [onBtn addTarget:self action:@selector(pickOn) forControlEvents:UIControlEventTouchUpInside];
        [self addSubview:offBtn];
        [self addSubview:onBtn];
        [NSLayoutConstraint activateConstraints:@[
            [self.heightAnchor constraintEqualToConstant:24],
            [self.widthAnchor constraintEqualToConstant:88],
            [offBtn.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [offBtn.topAnchor constraintEqualToAnchor:self.topAnchor],
            [offBtn.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [offBtn.widthAnchor constraintEqualToAnchor:self.widthAnchor multiplier:0.5],
            [onBtn.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [onBtn.topAnchor constraintEqualToAnchor:self.topAnchor],
            [onBtn.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [onBtn.widthAnchor constraintEqualToAnchor:self.widthAnchor multiplier:0.5],
        ]];
        [self setOn:on];
    }
    return self;
}

- (void)setOn:(BOOL)on {
    onState = on;
    onBtn.backgroundColor = on ? TS_ACCENT2 : [UIColor clearColor];
    onBtn.layer.cornerRadius = 5.0;
    onBtn.layer.shadowColor = TS_ACCENT.CGColor;
    onBtn.layer.shadowOpacity = on ? 0.6 : 0.0;
    onBtn.layer.shadowRadius = 5.0;
    onBtn.layer.shadowOffset = CGSizeZero;
    [onBtn setTitleColor:(on ? [UIColor whiteColor] : TS_MUTED) forState:UIControlStateNormal];
    offBtn.backgroundColor = on ? [UIColor clearColor] : [UIColor colorWithRed:0.29 green:0.40 blue:0.62 alpha:0.55];
    offBtn.layer.cornerRadius = 5.0;
    [offBtn setTitleColor:(on ? TS_MUTED : [UIColor whiteColor]) forState:UIControlStateNormal];
}

- (void)pickOff {
    [self setOn:NO];
    if (cb) cb(fid, 0);
}
- (void)pickOn {
    [self setOn:YES];
    if (cb) cb(fid, 1);
}

@end

// Diamond checkbox: rotated square + label, whole row tappable.
@interface TsundeCheck : UIControl {
    UIView* dm;
    UILabel* lb;
    BOOL onState;
    TsFidCB cb;
    int fid;
}
- (instancetype)initWithFid:(int)fidValue on:(BOOL)on title:(NSString*)title cb:(TsFidCB)block;
@end

@implementation TsundeCheck

- (instancetype)initWithFid:(int)fidValue on:(BOOL)on title:(NSString*)title cb:(TsFidCB)block {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        fid = fidValue;
        cb = [block copy];
        self.translatesAutoresizingMaskIntoConstraints = NO;
        onState = on;
        dm = [[UIView alloc] initWithFrame:CGRectZero];
        dm.translatesAutoresizingMaskIntoConstraints = NO;
        dm.transform = CGAffineTransformMakeRotation((CGFloat)M_PI_4);
        dm.layer.cornerRadius = 2.0;
        dm.layer.borderWidth = 1.5;
        dm.userInteractionEnabled = NO;
        [self addSubview:dm];
        lb = [[UILabel alloc] initWithFrame:CGRectZero];
        lb.translatesAutoresizingMaskIntoConstraints = NO;
        lb.text = title;
        lb.font = [UIFont systemFontOfSize:12.0];
        lb.textColor = TS_TXT;
        lb.userInteractionEnabled = NO;
        [self addSubview:lb];
        [NSLayoutConstraint activateConstraints:@[
            [self.heightAnchor constraintEqualToConstant:26],
            [dm.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:4],
            [dm.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
            [dm.widthAnchor constraintEqualToConstant:12],
            [dm.heightAnchor constraintEqualToConstant:12],
            [lb.leadingAnchor constraintEqualToAnchor:dm.trailingAnchor constant:8],
            [lb.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
            [lb.trailingAnchor constraintLessThanOrEqualToAnchor:self.trailingAnchor constant:-2],
        ]];
        [self addTarget:self action:@selector(tapped) forControlEvents:UIControlEventTouchUpInside];
        [self apply];
    }
    return self;
}

- (void)apply {
    if (onState) {
        dm.layer.borderColor = TS_ACCENT.CGColor;
        dm.backgroundColor = [UIColor colorWithRed:0.353 green:0.588 blue:1.0 alpha:0.35];
        dm.layer.shadowColor = TS_ACCENT.CGColor;
        dm.layer.shadowOpacity = 0.6;
        dm.layer.shadowRadius = 5.0;
        dm.layer.shadowOffset = CGSizeZero;
    } else {
        dm.layer.borderColor = [UIColor colorWithRed:0.365 green:0.435 blue:0.588 alpha:1.0].CGColor;
        dm.backgroundColor = [UIColor clearColor];
        dm.layer.shadowOpacity = 0.0;
    }
}

- (void)tapped {
    onState = !onState;
    [self apply];
    if (cb) cb(fid, onState ? 1 : 0);
}

@end

// Slider track matching the mockup: thin rail, gradient fill, diamond knob.
@interface TsundeTrack : UIControl {
    UIView* rail;
    UIView* fill;
    CAGradientLayer* fillGrad;
    UIView* knob;
    float mnV, mxV, valV;
    void (^onVal)(float);
}
- (instancetype)initWithMin:(float)mn max:(float)mx value:(float)val cb:(void (^)(float))cb;
- (void)setVal:(float)v;
- (float)val;
@end

@implementation TsundeTrack

- (instancetype)initWithMin:(float)mn max:(float)mx value:(float)val cb:(void (^)(float))cb {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        self.translatesAutoresizingMaskIntoConstraints = NO;
        self.backgroundColor = [UIColor clearColor];
        mnV = mn;
        mxV = mx;
        valV = val;
        onVal = [cb copy];
        rail = [[UIView alloc] initWithFrame:CGRectZero];
        rail.backgroundColor = [UIColor colorWithRed:0.157 green:0.216 blue:0.353 alpha:0.85];
        rail.layer.cornerRadius = 2.5;
        [self addSubview:rail];
        fill = [[UIView alloc] initWithFrame:CGRectZero];
        fill.layer.cornerRadius = 2.5;
        fill.layer.shadowColor = TS_ACCENT.CGColor;
        fill.layer.shadowOpacity = 0.6;
        fill.layer.shadowRadius = 4.0;
        fill.layer.shadowOffset = CGSizeZero;
        [rail addSubview:fill];
        fillGrad = [CAGradientLayer layer];
        fillGrad.colors = @[(id)[UIColor colorWithRed:0.239 green:0.498 blue:0.878 alpha:1.0].CGColor,
                            (id)[UIColor colorWithRed:0.549 green:0.769 blue:1.0 alpha:1.0].CGColor];
        fillGrad.startPoint = CGPointMake(0.0, 0.5);
        fillGrad.endPoint = CGPointMake(1.0, 0.5);
        fillGrad.cornerRadius = 2.5;
        [fill.layer addSublayer:fillGrad];
        knob = [[UIView alloc] initWithFrame:CGRectZero];
        knob.backgroundColor = [UIColor colorWithRed:0.737 green:0.863 blue:1.0 alpha:1.0];
        knob.layer.cornerRadius = 2.0;
        knob.transform = CGAffineTransformMakeRotation((CGFloat)M_PI_4);
        knob.layer.shadowColor = TS_ACCENT.CGColor;
        knob.layer.shadowOpacity = 0.8;
        knob.layer.shadowRadius = 4.0;
        knob.layer.shadowOffset = CGSizeZero;
        knob.userInteractionEnabled = NO;
        [self addSubview:knob];
    }
    return self;
}

- (float)val { return valV; }

- (void)setVal:(float)v {
    valV = v;
    [self setNeedsLayout];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGFloat w = self.bounds.size.width;
    CGFloat h = self.bounds.size.height;
    if (w <= 1.0 || h <= 1.0) return;
    const CGFloat knobS = 12.0;
    const CGFloat railH = 5.0;
    CGFloat usable = MAX(1.0, w - knobS);
    CGFloat frac = (mxV > mnV) ? (valV - mnV) / (mxV - mnV) : 0.0f;
    frac = clampf((float)frac, 0.0f, 1.0f);
    rail.frame = CGRectMake(knobS * 0.5, (h - railH) * 0.5, usable, railH);
    fill.frame = CGRectMake(0.0, 0.0, usable * frac, railH);
    fillGrad.frame = fill.bounds;
    knob.bounds = CGRectMake(0.0, 0.0, knobS, knobS);
    knob.center = CGPointMake(rail.frame.origin.x + usable * frac, h * 0.5);
}

- (void)applyTouch:(UITouch*)t {
    CGPoint p = [t locationInView:self];
    CGFloat usable = MAX(1.0, self.bounds.size.width - 12.0);
    CGFloat frac = clampf((float)((p.x - 6.0) / usable), 0.0f, 1.0f);
    float nv = roundf(mnV + frac * (mxV - mnV));
    if (nv < mnV) nv = mnV;
    if (nv > mxV) nv = mxV;
    if (nv != valV) {
        valV = nv;
        [self setNeedsLayout];
        if (onVal) onVal(valV);
    }
}

- (BOOL)beginTrackingWithTouch:(UITouch*)touch withEvent:(UIEvent*)event {
    (void)event;
    [self applyTouch:touch];
    return YES;
}

- (BOOL)continueTrackingWithTouch:(UITouch*)touch withEvent:(UIEvent*)event {
    (void)event;
    [self applyTouch:touch];
    return YES;
}

@end

// Minus / track / plus slider with live numeric label on the right of the title.
@interface TsundeSlider : UIView {
    TsundeTrack* track;
    UILabel* valLabel;
    int tagId;
    float mnS, mxS;
    TsIntCB cb;
    NSString* (^fmtBlock)(int);
}
- (instancetype)initWithTag:(int)tagId title:(NSString*)title min:(float)mn max:(float)mx
                      value:(float)val cb:(TsIntCB)block display:(NSString* (^)(int))fmt;
@end

@implementation TsundeSlider

- (instancetype)initWithTag:(int)t title:(NSString*)title min:(float)mn max:(float)mx
                      value:(float)val cb:(TsIntCB)block display:(NSString* (^)(int))fmt {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        tagId = t;
        mnS = mn;
        mxS = mx;
        cb = [block copy];
        fmtBlock = [fmt copy];
        self.translatesAutoresizingMaskIntoConstraints = NO;

        UILabel* tl = [[UILabel alloc] initWithFrame:CGRectZero];
        tl.translatesAutoresizingMaskIntoConstraints = NO;
        tl.text = title;
        tl.font = [UIFont systemFontOfSize:12.0];
        tl.textColor = TS_TXT;
        valLabel = [[UILabel alloc] initWithFrame:CGRectZero];
        valLabel.translatesAutoresizingMaskIntoConstraints = NO;
        valLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightBold];
        valLabel.textColor = TS_ACCENT;
        valLabel.textAlignment = NSTextAlignmentRight;
        [self addSubview:tl];
        [self addSubview:valLabel];

        UIColor* nbTxt = [UIColor colorWithRed:0.616 green:0.718 blue:0.878 alpha:1.0];
        UIButton* minus = [UIButton buttonWithType:UIButtonTypeCustom];
        minus.translatesAutoresizingMaskIntoConstraints = NO;
        minus.layer.cornerRadius = 5.0;
        minus.backgroundColor = TS_ROW;
        minus.layer.borderWidth = 1.0;
        minus.layer.borderColor = TS_LINE.CGColor;
        [minus setTitle:@"\u2212" forState:UIControlStateNormal];
        [minus setTitleColor:nbTxt forState:UIControlStateNormal];
        minus.titleLabel.font = [UIFont boldSystemFontOfSize:12.0];
        [minus addTarget:self action:@selector(stepDown:) forControlEvents:UIControlEventTouchUpInside];

        track = [[TsundeTrack alloc] initWithMin:mn max:mx value:val cb:^(float v) {
            [self trackMoved:v];
        }];

        UIButton* plus = [UIButton buttonWithType:UIButtonTypeCustom];
        plus.translatesAutoresizingMaskIntoConstraints = NO;
        plus.layer.cornerRadius = 5.0;
        plus.backgroundColor = TS_ROW;
        plus.layer.borderWidth = 1.0;
        plus.layer.borderColor = TS_LINE.CGColor;
        [plus setTitle:@"+" forState:UIControlStateNormal];
        [plus setTitleColor:nbTxt forState:UIControlStateNormal];
        plus.titleLabel.font = [UIFont boldSystemFontOfSize:13.0];
        [plus addTarget:self action:@selector(stepUp:) forControlEvents:UIControlEventTouchUpInside];

        [self addSubview:minus];
        [self addSubview:track];
        [self addSubview:plus];
        [NSLayoutConstraint activateConstraints:@[
            [tl.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:2],
            [tl.topAnchor constraintEqualToAnchor:self.topAnchor constant:1],
            [valLabel.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-2],
            [valLabel.centerYAnchor constraintEqualToAnchor:tl.centerYAnchor],
            [valLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:tl.trailingAnchor constant:8],
            [minus.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:2],
            [minus.topAnchor constraintEqualToAnchor:tl.bottomAnchor constant:4],
            [minus.widthAnchor constraintEqualToConstant:18],
            [minus.heightAnchor constraintEqualToConstant:18],
            [track.leadingAnchor constraintEqualToAnchor:minus.trailingAnchor constant:8],
            [track.centerYAnchor constraintEqualToAnchor:minus.centerYAnchor],
            [track.heightAnchor constraintEqualToConstant:18],
            [plus.leadingAnchor constraintEqualToAnchor:track.trailingAnchor constant:8],
            [plus.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-2],
            [plus.widthAnchor constraintEqualToConstant:18],
            [plus.heightAnchor constraintEqualToConstant:18],
            [plus.centerYAnchor constraintEqualToAnchor:minus.centerYAnchor],
            [minus.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-2],
        ]];
        valLabel.text = fmtBlock ? fmtBlock((int)lroundf(val)) : [NSString stringWithFormat:@"%d", (int)lroundf(val)];
    }
    return self;
}

- (void)trackMoved:(float)v {
    int iv = (int)lroundf(v);
    valLabel.text = fmtBlock ? fmtBlock(iv) : [NSString stringWithFormat:@"%d", iv];
    if (cb) cb(tagId, iv);
}

- (void)stepUp {
    float step = (mxS - mnS) > 100.0f ? 5.0f : 1.0f;
    float nv = MIN(mxS, [track val] + step);
    [track setVal:nv];
    [self trackMoved:nv];
}

- (void)stepDown {
    float step = (mxS - mnS) > 100.0f ? 5.0f : 1.0f;
    float nv = MAX(mnS, [track val] - step);
    [track setVal:nv];
    [self trackMoved:nv];
}

@end

// ---------------------------------------------------------------------------
// Sidebar nav button: glyph above title, accent glow when selected.
// ---------------------------------------------------------------------------
@interface TsundeNav : UIControl {
    UILabel* glyph;
    UILabel* title;
}
- (instancetype)initWithGlyph:(NSString*)g title:(NSString*)t;
- (void)setActive:(BOOL)active;
@end

@implementation TsundeNav

- (instancetype)initWithGlyph:(NSString*)g title:(NSString*)t {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        self.translatesAutoresizingMaskIntoConstraints = NO;
        self.layer.cornerRadius = 8.0;
        glyph = [[UILabel alloc] initWithFrame:CGRectZero];
        glyph.translatesAutoresizingMaskIntoConstraints = NO;
        glyph.text = g;
        glyph.textAlignment = NSTextAlignmentCenter;
        glyph.font = [UIFont systemFontOfSize:14.0];
        glyph.userInteractionEnabled = NO;
        [self addSubview:glyph];
        title = [[UILabel alloc] initWithFrame:CGRectZero];
        title.translatesAutoresizingMaskIntoConstraints = NO;
        title.text = t;
        title.textAlignment = NSTextAlignmentCenter;
        title.font = [UIFont systemFontOfSize:9.5 weight:UIFontWeightSemibold];
        title.userInteractionEnabled = NO;
        [self addSubview:title];
        [NSLayoutConstraint activateConstraints:@[
            [self.heightAnchor constraintEqualToConstant:36],
            [glyph.topAnchor constraintEqualToAnchor:self.topAnchor constant:4],
            [glyph.centerXAnchor constraintEqualToAnchor:self.centerXAnchor],
            [title.topAnchor constraintEqualToAnchor:glyph.bottomAnchor constant:0],
            [title.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [title.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        ]];
        [self setActive:NO];
    }
    return self;
}

- (void)setActive:(BOOL)active {
    if (active) {
        self.backgroundColor = [UIColor colorWithRed:0.24 green:0.45 blue:0.90 alpha:0.55];
        self.layer.borderWidth = 1.0;
        self.layer.borderColor = [UIColor colorWithRed:0.59 green:0.78 blue:1.0 alpha:0.55].CGColor;
        self.layer.shadowColor = TS_ACCENT.CGColor;
        self.layer.shadowOpacity = 0.55;
        self.layer.shadowRadius = 9.0;
        self.layer.shadowOffset = CGSizeZero;
        title.textColor = [UIColor whiteColor];
        glyph.textColor = [UIColor whiteColor];
    } else {
        self.backgroundColor = [UIColor clearColor];
        self.layer.borderWidth = 0.0;
        self.layer.shadowOpacity = 0.0;
        title.textColor = TS_DIM;
        glyph.textColor = TS_DIM;
    }
}

@end

// ---------------------------------------------------------------------------
// Root VC
// ---------------------------------------------------------------------------
static NSString* ts_lic_state_text(int st) {
    switch (st) {
        case LIC_OK:           return @"Licensed";
        case LIC_INVALID_KEY:  return @"Not activated";
        case LIC_EXPIRED:      return @"License expired";
        case LIC_BAD_RESPONSE: return @"Invalid server response";
        case LIC_NET_ERROR:    return @"Network error";
        default:               return @"";
    }
}

@interface TsundeRootVC : UIViewController {
@public
    UIView*      menuPanel;
    UIButton*    toggleBtn;
    UIView*      sidebar;
    UIView*      mainArea;
    UILabel*     headerTitle;
    TsundeNav*   navButtons[kTabCount];
    UIScrollView* scroll;
    UIStackView*  contentStack;
    UIView*       backdrop;
    TsundeEspView* espView;
    CADisplayLink* link;
    int builtTab;
    int builtLic;
    int builtInflight;
    int builtSub;
    int builtScale;
    int builtHero;
    int builtCombo;
    int subTab;
    NSTimeInterval lastTouch;
    NSString* savedKey;
    UITextField* keyField;
}
@end

@implementation TsundeRootVC

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.opaque = NO;
    self.view.backgroundColor = [UIColor clearColor];

    espView = [[TsundeEspView alloc] initWithFrame:self.view.bounds];
    espView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:espView];

    // Tap outside the panel closes the menu; hidden when menu is closed so the
    // game gets every touch through the passthrough window.
    backdrop = [[UIView alloc] initWithFrame:self.view.bounds];
    backdrop.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    backdrop.backgroundColor = [UIColor clearColor];
    backdrop.hidden = YES;
    [backdrop addGestureRecognizer:[[UITapGestureRecognizer alloc] initWithTarget:self
                                                                             action:@selector(backdropTapped)]];
    [self.view addSubview:backdrop];

    // floating toggle
    toggleBtn = [UIButton buttonWithType:UIButtonTypeCustom];
    toggleBtn.frame = CGRectMake(14, 52, 40, 40);
    toggleBtn.layer.cornerRadius = 10.0;
    toggleBtn.layer.backgroundColor = TS_PANEL.CGColor;
    toggleBtn.layer.borderWidth = 1.0;
    toggleBtn.layer.borderColor = [UIColor colorWithRed:0.431 green:0.627 blue:1.0 alpha:0.85].CGColor;
    [toggleBtn setTitle:@"T" forState:UIControlStateNormal];
    [toggleBtn setTitleColor:[UIColor colorWithRed:0.659 green:0.800 blue:1.0 alpha:1.0] forState:UIControlStateNormal];
    toggleBtn.titleLabel.font = [UIFont boldSystemFontOfSize:17.0];
    [toggleBtn addTarget:self action:@selector(toggleTapped) forControlEvents:UIControlEventTouchUpInside];
    [toggleBtn addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(togglePanned:)]];
    [self.view addSubview:toggleBtn];

    // centered glass window
    menuPanel = [[UIView alloc] initWithFrame:CGRectZero];
    menuPanel.backgroundColor = [UIColor clearColor];
    menuPanel.layer.cornerRadius = 12.0;
    menuPanel.layer.masksToBounds = YES;
    menuPanel.layer.borderWidth = 1.0;
    menuPanel.layer.borderColor = TS_BORDER.CGColor;
    menuPanel.layer.shadowColor = [UIColor colorWithRed:0.30 green:0.55 blue:1.0 alpha:1.0].CGColor;
    menuPanel.layer.shadowOpacity = 0.50;
    menuPanel.layer.shadowRadius = 22.0;
    menuPanel.layer.shadowOffset = CGSizeZero;
    CAGradientLayer* bgGrad = [CAGradientLayer layer];
    bgGrad.colors = @[(id)[UIColor colorWithRed:0.055 green:0.082 blue:0.157 alpha:0.86].CGColor,
                      (id)[UIColor colorWithRed:0.031 green:0.047 blue:0.094 alpha:0.90].CGColor];
    bgGrad.startPoint = CGPointMake(0.5, 0.0);
    bgGrad.endPoint = CGPointMake(0.5, 1.0);
    [menuPanel.layer insertSublayer:bgGrad atIndex:0];
    menuPanel.hidden = YES;
    [self.view addSubview:menuPanel];

    // title bar
    UILabel* brand = [[UILabel alloc] initWithFrame:CGRectZero];
    brand.translatesAutoresizingMaskIntoConstraints = NO;
    brand.text = @"Tsunde";
    brand.font = [UIFont systemFontOfSize:17.0 weight:UIFontWeightBold];
    brand.textColor = [UIColor colorWithRed:0.812 green:0.890 blue:1.0 alpha:1.0];
    [menuPanel addSubview:brand];
    UILabel* pro = [[UILabel alloc] initWithFrame:CGRectZero];
    pro.translatesAutoresizingMaskIntoConstraints = NO;
    pro.text = @"Pro";
    pro.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    pro.textColor = [UIColor whiteColor];
    [menuPanel addSubview:pro];
    // centre brand + pro as a pair using a container
    UIView* titleRow = [[UIView alloc] initWithFrame:CGRectZero];
    titleRow.translatesAutoresizingMaskIntoConstraints = NO;
    [brand removeFromSuperview];
    [pro removeFromSuperview];
    [titleRow addSubview:brand];
    [titleRow addSubview:pro];
    [menuPanel addSubview:titleRow];
    [NSLayoutConstraint activateConstraints:@[
        [titleRow.topAnchor constraintEqualToAnchor:menuPanel.topAnchor constant:6],
        [titleRow.centerXAnchor constraintEqualToAnchor:menuPanel.centerXAnchor],
        [titleRow.heightAnchor constraintEqualToConstant:24],
        [brand.leadingAnchor constraintEqualToAnchor:titleRow.leadingAnchor],
        [brand.centerYAnchor constraintEqualToAnchor:titleRow.centerYAnchor],
        [pro.leadingAnchor constraintEqualToAnchor:brand.trailingAnchor constant:4],
        [pro.trailingAnchor constraintEqualToAnchor:titleRow.trailingAnchor],
        [pro.centerYAnchor constraintEqualToAnchor:titleRow.centerYAnchor constant:2],
    ]];

    // sidebar
    sidebar = [[UIView alloc] initWithFrame:CGRectZero];
    sidebar.translatesAutoresizingMaskIntoConstraints = NO;
    [menuPanel addSubview:sidebar];
    UIView* sep = [[UIView alloc] initWithFrame:CGRectZero];
    sep.translatesAutoresizingMaskIntoConstraints = NO;
    sep.backgroundColor = [UIColor colorWithRed:0.471 green:0.627 blue:0.902 alpha:0.12];
    [menuPanel addSubview:sep];
    [NSLayoutConstraint activateConstraints:@[
        [sidebar.leadingAnchor constraintEqualToAnchor:menuPanel.leadingAnchor],
        [sidebar.topAnchor constraintEqualToAnchor:menuPanel.topAnchor constant:36],
        [sidebar.bottomAnchor constraintEqualToAnchor:menuPanel.bottomAnchor],
        [sidebar.widthAnchor constraintEqualToConstant:86],
        [sep.leadingAnchor constraintEqualToAnchor:sidebar.trailingAnchor],
        [sep.topAnchor constraintEqualToAnchor:menuPanel.topAnchor constant:36],
        [sep.bottomAnchor constraintEqualToAnchor:menuPanel.bottomAnchor],
        [sep.widthAnchor constraintEqualToConstant:1],
    ]];

    UIStackView* navStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    navStack.translatesAutoresizingMaskIntoConstraints = NO;
    navStack.axis = UILayoutConstraintAxisVertical;
    navStack.spacing = 2.0;
    navStack.alignment = UIStackViewAlignmentFill;
    navStack.distribution = UIStackViewDistributionFillEqually;
    [sidebar addSubview:navStack];
    [NSLayoutConstraint activateConstraints:@[
        [navStack.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor constant:8],
        [navStack.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:-8],
        [navStack.topAnchor constraintEqualToAnchor:sidebar.topAnchor constant:6],
        [navStack.bottomAnchor constraintEqualToAnchor:sidebar.bottomAnchor constant:-8],
    ]];
    for (int i = 0; i < kTabCount; ++i) {
        TsundeNav* nb = [[TsundeNav alloc] initWithGlyph:[NSString stringWithUTF8String:kTabGlyphs[i]]
                                                   title:[NSString stringWithUTF8String:kTabTitles[i]]];
        nb.tag = 100 + i;
        [nb addTarget:self action:@selector(navTapped:) forControlEvents:UIControlEventTouchUpInside];
        [navStack addArrangedSubview:nb];
        navButtons[i] = nb;
    }

    // main area
    mainArea = [[UIView alloc] initWithFrame:CGRectZero];
    mainArea.translatesAutoresizingMaskIntoConstraints = NO;
    [menuPanel addSubview:mainArea];
    [NSLayoutConstraint activateConstraints:@[
        [mainArea.leadingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:1],
        [mainArea.trailingAnchor constraintEqualToAnchor:menuPanel.trailingAnchor],
        [mainArea.topAnchor constraintEqualToAnchor:menuPanel.topAnchor constant:36],
        [mainArea.bottomAnchor constraintEqualToAnchor:menuPanel.bottomAnchor],
    ]];

    headerTitle = [[UILabel alloc] initWithFrame:CGRectZero];
    headerTitle.translatesAutoresizingMaskIntoConstraints = NO;
    headerTitle.text = @"ESP";
    headerTitle.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightBold];
    headerTitle.textColor = [UIColor whiteColor];
    headerTitle.hidden = YES;
    [mainArea addSubview:headerTitle];

    scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.alwaysBounceVertical = YES;
    scroll.showsVerticalScrollIndicator = NO;
    [mainArea addSubview:scroll];
    [NSLayoutConstraint activateConstraints:@[
        [headerTitle.leadingAnchor constraintEqualToAnchor:mainArea.leadingAnchor constant:12],
        [headerTitle.topAnchor constraintEqualToAnchor:mainArea.topAnchor constant:2],
        [scroll.leadingAnchor constraintEqualToAnchor:mainArea.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:mainArea.trailingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:mainArea.topAnchor constant:2],
        [scroll.bottomAnchor constraintEqualToAnchor:mainArea.bottomAnchor],
    ]];

    contentStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    contentStack.axis = UILayoutConstraintAxisVertical;
    contentStack.spacing = 5.0;
    contentStack.translatesAutoresizingMaskIntoConstraints = NO;
    [scroll addSubview:contentStack];
    [NSLayoutConstraint activateConstraints:@[
        [contentStack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:2],
        [contentStack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-10],
        [contentStack.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor constant:16],
        [contentStack.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor constant:-16],
        [contentStack.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor constant:-32],
    ]];

    builtTab = -1;
    builtLic = -1;
    builtInflight = -1;
    builtSub = -1;
    builtScale = -1;
    builtHero = -1;
    builtCombo = -1;
    lastTouch = 0;
    subTab = 0;
    savedKey = @"";

    link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (void)dealloc {
    [link invalidate];
}

// Menu must follow the game's landscape scene bounds; never expose an
// orientation preference here (that would let UIKit negotiate the app's
// interface orientation with the overlay's root controller).
- (void)viewWillTransitionToSize:(CGSize)size
       withTransitionCoordinator:(id<UIViewControllerTransitionCoordinator>)coordinator {
    [super viewWillTransitionToSize:size withTransitionCoordinator:coordinator];
    [coordinator animateAlongsideTransition:^(id<UIViewControllerTransitionCoordinatorContext> ctx) {
        (void)ctx;
        [self.view setNeedsLayout];
        [self layoutMenu];
        [self rebuildContent];
    } completion:^(id<UIViewControllerTransitionCoordinatorContext> ctx) {
        (void)ctx;
        [self.view setNeedsLayout];
        [self layoutMenu];
    }];
}

- (void)layoutMenu {
    CGRect b = self.view.bounds;
    Runtime* rt = runtime();
    float scale = clampf((float)rt->cfg.ui_scale_pct / 100.0f, 0.7f, 1.4f);
    CGFloat margin = 10.0;
    CGFloat w = MIN((CGFloat)640.0, b.size.width - margin * 2.0);
    CGFloat h = 350.0 * scale;
    CGFloat maxH = b.size.height - 120.0;
    if (h > maxH) h = maxH;
    if (h < 300.0) h = 300.0;
    CGFloat x = (b.size.width - w) * 0.5;
    CGFloat y = (b.size.height - h) * 0.5 - 24.0;
    if (y < 44.0) y = 44.0;
    menuPanel.frame = CGRectMake(x, y, w, h);
    // gradient background follows but does not cover the content stack
    for (CALayer* l in menuPanel.layer.sublayers) {
        if ([l isKindOfClass:[CAGradientLayer class]]) l.frame = menuPanel.bounds;
    }
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    [self layoutMenu];
}

static double ts_mono_ms(void) {
    static double scale = 0.0;
    if (scale == 0.0) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        scale = 1e-6 * (double)tb.numer / (double)tb.denom;
    }
    return (double)mach_absolute_time() * scale;
}

// The overlay must live in the game's landscape coordinate space. A UIWindow
// created from a window scene comes up with the scene's portrait portrait-space
// bounds; UIKit then rotates the root view 90° to fit the landscape interface,
// which shows the whole menu sideways. Copying the game's own window frame each
// tick keeps our window in the same landscape bounds, so no rotation is applied.
static UIWindow* ts_game_window(UIWindowScene* sc, UIWindow* self_win) {
    if (!sc) return nil;
    UIWindow* best = nil;
    for (UIWindow* ow in sc.windows) {
        if (ow == self_win) continue;
        if (ow.windowLevel >= UIWindowLevelAlert) continue;
        if (ow.bounds.size.width < 1.0 || ow.bounds.size.height < 1.0) continue;
        best = ow;
        if (ow.isKeyWindow) break;
    }
    return best;
}

static void ts_ov_log(const char* fmt, ...) {
    static FILE* fp = NULL;
    if (!fp) {
        NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
        if (dirs.count == 0) return;
        NSString* path = [dirs[0] stringByAppendingPathComponent:@"tsunde_overlay.log"];
        fp = fopen([path UTF8String], "a");
        if (!fp) return;
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);
    fputc('\n', fp);
    fflush(fp);
}

// Pin the overlay window to the game's landscape window, reset any portrait
// rotation UIKit applied to the root view, and relayout the menu.
- (void)syncGeometry {
    UIWindow* w = self.view.window;
    if (!w) return;
    UIWindow* gw = ts_game_window(w.windowScene, w);
    if (gw) {
        if (!CGRectEqualToRect(w.frame, gw.frame)) {
            w.frame = gw.frame;
        }
        CGAffineTransform t = self.view.transform;
        if (t.a != 1.0 || t.b != 0.0 || t.c != 0.0 || t.d != 1.0) {
            self.view.transform = CGAffineTransformIdentity;
        }
    }
    if (!CGRectEqualToRect(self.view.frame, w.bounds)) {
        self.view.frame = w.bounds;
    }
    [self layoutMenu];
}

- (void)tick:(CADisplayLink*)l {
    Runtime* rt = runtime();
    UIWindow* w = self.view.window;
    if (!w) return;
    UIWindowScene* sc = w.windowScene;
    UIWindow* gw = ts_game_window(sc, w);
    [self syncGeometry];
    // Log window geometry once per second or on change while the menu is open.
    {
        static double lastLogMs = 0.0;
        static CGRect lastLogged = CGRectZero;
        double nowMs = ts_mono_ms();
        if (nowMs - lastLogMs > 1000.0 || !CGRectEqualToRect(lastLogged, w.bounds)) {
            lastLogMs = nowMs;
            lastLogged = w.bounds;
            CGRect gb = gw ? gw.bounds : CGRectZero;
            CGRect gf = gw ? gw.frame : CGRectZero;
            int io = (int)sc.interfaceOrientation;
            ts_ov_log("io=%d win[%.0f,%.0f %.0fx%.0f] game[%.0f,%.0f %.0fx%.0f] f[%.0f,%.0f %.0fx%.0f] view[%.0f,%.0f %.0fx%.0f] tf=%.2f,%.2f,%.2f,%.2f",
                      io, w.frame.origin.x, w.frame.origin.y, w.bounds.size.width, w.bounds.size.height,
                      gf.origin.x, gf.origin.y, gb.size.width, gb.size.height,
                      self.view.frame.origin.x, self.view.frame.origin.y,
                      self.view.bounds.size.width, self.view.bounds.size.height,
                      self.view.transform.a, self.view.transform.b, self.view.transform.c, self.view.transform.d);
        }
    }
    // ---- game bridge + assist (runs while menu is closed too) ----
    static double lastMs = 0.0;
    static double lastDragMs = 0.0;
    double now = ts_mono_ms();
    float dt = lastMs > 0.0 ? (float)((now - lastMs) * 0.001) : (float)l.duration;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.25f) dt = 0.25f;
    lastMs = now;
    {
        CGRect sb = self.view.bounds;
        ts_core_set_screen((float)sb.size.width, (float)sb.size.height);
    }
    ts_game_update(dt);
    {
        // Bridge diagnostics to Documents/tsunde_overlay.log every ~5s so a
        // dead ESP can be diagnosed from the file, not just the screen.
        static double lastStatusLogMs = 0.0;
        if (now - lastStatusLogMs >= 5000.0) {
            lastStatusLogMs = now;
            char sb[192];
            sb[0] = 0;
            ts_il2cpp_status(sb, (int)sizeof(sb));
            ts_ov_log("bridge ready=%d %s", rt->eng.game_ready ? 1 : 0, sb);
            ts_il2cpp_report();
        }
    }
    if (rt->lic_state == LIC_OK) {
        int slot = -1, hold = 30;
        float dx = 0.0f, dy = 0.0f;
        int flags = ts_core_assist_step((long long)now, &slot, &hold, &dx, &dy);
        if ((flags & 2) && slot >= 0 && slot < 5) {
            CGRect b = self.view.bounds;
            float px = b.size.width * kSlotX[slot];
            float py = b.size.height * kSlotY[slot];
            ts_touch_tap(px, py, (float)hold);
        }
        if (flags & 1) {
            float mag = sqrtf(dx * dx + dy * dy);
            if (mag > 2.0f && (now - lastDragMs) >= 100.0) {
                lastDragMs = now;
                CGRect b = self.view.bounds;
                float cx = (float)b.size.width * 0.5f;
                float cy = (float)b.size.height * 0.5f;
                float md = 40.0f;
                float sdx = dx, sdy = dy;
                if (mag > md) { sdx = dx * (md / mag); sdy = dy * (md / mag); }
                ts_touch_drag(cx, cy, sdx, sdy, 50.0f);
            }
        }
    }

    Runtime* r = runtime();
    int wantTab = r->tab;
    if (wantTab < 0 || wantTab >= kTabCount) wantTab = 0;
    if (r->lic_state != LIC_OK) wantTab = 6;
    r->tab = wantTab;

    [self layoutMenu];

    for (int i = 0; i < kTabCount; ++i) {
        [navButtons[i] setActive:(wantTab == i)];
        navButtons[i].enabled = (r->lic_state == LIC_OK) || (i == 6);
        navButtons[i].alpha = (r->lic_state == LIC_OK || i == 6) ? 1.0 : 0.45;
    }
    headerTitle.text = [NSString stringWithFormat:@"[%s]", kTabTitles[wantTab]];
    menuPanel.hidden = (r->menu_open == 0);
    backdrop.hidden = (r->menu_open == 0);
    [espView setNeedsDisplay];

    if (r->menu_open != 0 &&
        (builtTab != wantTab || builtLic != (int)r->lic_state ||
         builtInflight != r->lic_inflight || builtSub != subTab ||
         builtScale != r->cfg.ui_scale_pct ||
         builtHero != r->hero_idx || builtCombo != r->auto_combo)) {
        [self rebuildContent];
    }
}

- (void)toggleTapped {
    // Pin landscape geometry before the menu appears on this tap.
    [self syncGeometry];
    Runtime* rt = runtime();
    if (rt->lic_state != LIC_OK) {
        rt->tab = 6;
        rt->menu_open = 1;
        return;
    }
    rt->menu_open = rt->menu_open ? 0 : 1;
}

- (void)backdropTapped {
    runtime()->menu_open = 0;
}

- (void)togglePanned:(UIPanGestureRecognizer*)g {
    CGPoint t = [g translationInView:self.view];
    CGPoint c = toggleBtn.center;
    c.x += t.x; c.y += t.y;
    CGFloat half = 21.0;
    c.x = MAX(half + 4.0, MIN(self.view.bounds.size.width - half - 4.0, c.x));
    c.y = MAX(half + 4.0, MIN(self.view.bounds.size.height - half - 4.0, c.y));
    toggleBtn.center = c;
    [g setTranslation:CGPointZero inView:self.view];
}

- (void)navTapped:(TsundeNav*)b {
    Runtime* rt = runtime();
    int idx = (int)(b.tag - 100);
    if (rt->lic_state != LIC_OK && idx != 6) return;
    rt->tab = idx;
    subTab = 0;
    [self rebuildContent];
}

- (void)heroTapped:(UIButton*)b {
    int idx = (int)(b.tag - 200);
    ts_core_hero_select(idx);
    builtHero = -1;
    [self rebuildContent];
}

- (void)comboToggleTapped {
    Runtime* rt = runtime();
    ts_core_auto_combo_set(rt->auto_combo ? 0 : 1);
    builtCombo = -1;
    [self rebuildContent];
}

- (void)pillChanged:(int)fid value:(int)v {
    ts_core_feature_set(fid, v);
    if (fid == F_HERO_COMBO) {
        ts_core_auto_combo_set(v);
        builtCombo = -1;
    }
}

- (void)sliderChangedTag:(int)tag value:(int)v {
    Runtime* rt = runtime();
    switch (tag) {
        case 1: rt->cfg.aim_fov = v; break;
        case 2: rt->cfg.aim_smooth = v; break;
        case 3: rt->cfg.aim_max_dist = v; break;
        case 4: rt->cfg.esp_max_dist = v; break;
        case 5: rt->cfg.esp_width_pct = v; break;
        case 6: rt->cfg.combo_delay_ms = v; break;
        case 7: rt->cfg.ui_scale_pct = v; break;
        case 8: rt->cfg.cam_fov_pct = v; break;
        default: break;
    }
}

- (void)activateTapped {
    if (keyField) savedKey = keyField.text ? keyField.text : @"";
    ts_license_activate([savedKey UTF8String]);
}

// ---- content builders -----------------------------------------------------
- (UILabel*)label:(NSString*)text size:(CGFloat)sz color:(UIColor*)col bold:(BOOL)b {
    UILabel* l = [[UILabel alloc] initWithFrame:CGRectZero];
    l.translatesAutoresizingMaskIntoConstraints = NO;
    l.text = text;
    l.font = b ? [UIFont boldSystemFontOfSize:sz] : [UIFont systemFontOfSize:sz];
    l.textColor = col;
    l.numberOfLines = 0;
    return l;
}

- (UIView*)infoCard:(int)tabIdx {
    UIView* card = [[UIView alloc] initWithFrame:CGRectZero];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.layer.cornerRadius = 9.0;
    card.layer.borderWidth = 1.0;
    card.layer.borderColor = TS_LINE.CGColor;
    card.backgroundColor = [UIColor colorWithRed:0.039 green:0.063 blue:0.118 alpha:0.6];
    UIView* ring = [[UIView alloc] initWithFrame:CGRectZero];
    ring.translatesAutoresizingMaskIntoConstraints = NO;
    ring.layer.cornerRadius = 15.0;
    ring.layer.borderWidth = 1.5;
    ring.layer.borderColor = TS_ACCENT.CGColor;
    ring.layer.shadowColor = TS_ACCENT.CGColor;
    ring.layer.shadowOpacity = 0.4;
    ring.layer.shadowRadius = 6.0;
    ring.layer.shadowOffset = CGSizeZero;
    [card addSubview:ring];
    UILabel* g = [self label:[NSString stringWithUTF8String:kTabGlyphs[tabIdx]] size:13.0 color:TS_ACCENT bold:NO];
    g.textAlignment = NSTextAlignmentCenter;
    [ring addSubview:g];
    UILabel* t1 = [self label:[NSString stringWithFormat:@"[%s]", kTabTitles[tabIdx]] size:13.5 color:[UIColor whiteColor] bold:YES];
    UILabel* t2 = [self label:[NSString stringWithUTF8String:kTabHeader[tabIdx]] size:11.0 color:TS_MUTED bold:NO];
    [card addSubview:t1];
    [card addSubview:t2];
    [NSLayoutConstraint activateConstraints:@[
        [ring.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:12],
        [ring.centerYAnchor constraintEqualToAnchor:card.centerYAnchor],
        [ring.widthAnchor constraintEqualToConstant:30],
        [ring.heightAnchor constraintEqualToConstant:30],
        [g.centerXAnchor constraintEqualToAnchor:ring.centerXAnchor],
        [g.centerYAnchor constraintEqualToAnchor:ring.centerYAnchor],
        [t1.leadingAnchor constraintEqualToAnchor:ring.trailingAnchor constant:12],
        [t1.topAnchor constraintEqualToAnchor:card.topAnchor constant:8],
        [t2.leadingAnchor constraintEqualToAnchor:t1.leadingAnchor],
        [t2.topAnchor constraintEqualToAnchor:t1.bottomAnchor constant:2],
        [t2.trailingAnchor constraintLessThanOrEqualToAnchor:card.trailingAnchor constant:-12],
        [card.bottomAnchor constraintEqualToAnchor:t2.bottomAnchor constant:8],
        [card.heightAnchor constraintGreaterThanOrEqualToConstant:48],
    ]];
    return card;
}

- (void)addSection:(NSString*)title {
    UILabel* l = [self label:title size:12.0 color:[UIColor whiteColor] bold:YES];
    UIView* wrap = [[UIView alloc] initWithFrame:CGRectZero];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    [wrap addSubview:l];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor constant:2],
        [l.topAnchor constraintEqualToAnchor:wrap.topAnchor constant:6],
        [l.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor constant:-1],
    ]];
    [contentStack addArrangedSubview:wrap];
}

- (void)addPillRow:(NSString*)title fid:(int)fid {
    Runtime* rt = runtime();
    UIView* row = [[UIView alloc] initWithFrame:CGRectZero];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:title size:12.5 color:TS_TXT bold:NO];
    TsundePill* pill = [[TsundePill alloc] initWithFid:fid on:rt->cfg.feat[fid]
                                                  cb:^(int f, int v) { [self pillChanged:f value:v]; }];
    [row addSubview:l];
    [row addSubview:pill];
    [NSLayoutConstraint activateConstraints:@[
        [row.heightAnchor constraintEqualToConstant:32],
        [l.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:2],
        [l.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [pill.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-2],
        [pill.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
    ]];
    [contentStack addArrangedSubview:row];
}

- (void)addSliderTag:(int)tag title:(NSString*)title min:(float)mn max:(float)mx
               value:(float)val display:(NSString* (^)(int))fmt {
    TsundeSlider* s = [[TsundeSlider alloc] initWithTag:tag title:title min:mn max:mx value:val
                                                    cb:^(int t, int v) { [self sliderChangedTag:t value:v]; }
                                               display:fmt];
    [contentStack addArrangedSubview:s];
}

- (void)addChecks:(const int*)fids titles:(NSArray<NSString*>*)titles cols:(int)cols {
    Runtime* rt = runtime();
    int n = (int)titles.count;
    for (int i = 0; i < n; i += cols) {
        UIStackView* row = [[UIStackView alloc] initWithFrame:CGRectZero];
        row.axis = UILayoutConstraintAxisHorizontal;
        row.spacing = 24.0;
        row.distribution = UIStackViewDistributionFillEqually;
        row.translatesAutoresizingMaskIntoConstraints = NO;
        for (int c = 0; c < cols; ++c) {
            int idx = i + c;
            if (idx >= n) {
                UIView* pad = [[UIView alloc] initWithFrame:CGRectZero];
                pad.translatesAutoresizingMaskIntoConstraints = NO;
                [row addArrangedSubview:pad];
                continue;
            }
            int fid = fids[idx];
            TsundeCheck* ck = [[TsundeCheck alloc] initWithFid:fid on:rt->cfg.feat[fid]
                                                          title:titles[idx]
                                                             cb:^(int f, int v) { [self pillChanged:f value:v]; }];
            [row addArrangedSubview:ck];
        }
        [contentStack addArrangedSubview:row];
    }
}

- (void)addSubtabs:(NSArray<NSString*>*)names {
    UIView* wrap = [[UIView alloc] initWithFrame:CGRectZero];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    UIStackView* row = [[UIStackView alloc] initWithFrame:CGRectZero];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    row.axis = UILayoutConstraintAxisHorizontal;
    row.spacing = 0.0;
    row.alignment = UIStackViewAlignmentFill;
    [wrap addSubview:row];
    UIView* line = [[UIView alloc] initWithFrame:CGRectZero];
    line.translatesAutoresizingMaskIntoConstraints = NO;
    line.backgroundColor = TS_LINE;
    [wrap addSubview:line];
    [NSLayoutConstraint activateConstraints:@[
        [wrap.heightAnchor constraintEqualToConstant:32],
        [row.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor],
        [row.trailingAnchor constraintLessThanOrEqualToAnchor:wrap.trailingAnchor],
        [row.topAnchor constraintEqualToAnchor:wrap.topAnchor],
        [row.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor],
        [line.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor],
        [line.trailingAnchor constraintEqualToAnchor:wrap.trailingAnchor],
        [line.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor],
        [line.heightAnchor constraintEqualToConstant:1],
    ]];
    for (NSUInteger i = 0; i < names.count; ++i) {
        UIButton* b = [UIButton buttonWithType:UIButtonTypeCustom];
        b.translatesAutoresizingMaskIntoConstraints = NO;
        b.tag = 300 + (int)i;
        [b setTitle:names[i] forState:UIControlStateNormal];
        BOOL sel = ((int)i == subTab);
        [b setTitleColor:(sel ? TS_ACCENT : TS_MUTED) forState:UIControlStateNormal];
        b.titleLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
        [b addTarget:self action:@selector(subtabTapped:) forControlEvents:UIControlEventTouchUpInside];
        UIView* ul = [[UIView alloc] initWithFrame:CGRectZero];
        ul.translatesAutoresizingMaskIntoConstraints = NO;
        ul.backgroundColor = sel ? TS_ACCENT : [UIColor clearColor];
        ul.userInteractionEnabled = NO;
        [b addSubview:ul];
        [NSLayoutConstraint activateConstraints:@[
            [b.widthAnchor constraintGreaterThanOrEqualToConstant:62],
            [ul.leadingAnchor constraintEqualToAnchor:b.leadingAnchor constant:2],
            [ul.trailingAnchor constraintEqualToAnchor:b.trailingAnchor constant:-2],
            [ul.bottomAnchor constraintEqualToAnchor:b.bottomAnchor constant:-1],
            [ul.heightAnchor constraintEqualToConstant:2],
        ]];
        [row addArrangedSubview:b];
    }
    [contentStack addArrangedSubview:wrap];
}

- (void)subtabTapped:(UIButton*)b {
    subTab = (int)(b.tag - 300);
    [self rebuildContent];
}

- (void)addNote:(NSString*)text color:(UIColor*)col {
    UILabel* l = [self label:text size:11.5 color:col bold:NO];
    UIView* wrap = [[UIView alloc] initWithFrame:CGRectZero];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    [wrap addSubview:l];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor constant:2],
        [l.trailingAnchor constraintEqualToAnchor:wrap.trailingAnchor constant:-2],
        [l.topAnchor constraintEqualToAnchor:wrap.topAnchor constant:3],
        [l.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor constant:-3],
    ]];
    [contentStack addArrangedSubview:wrap];
}

- (NSString*)comboPreview {
    static const char* kSlotNames[5] = {"S1", "S2", "ULT", "AA", "REC"};
    int n = ts_core_hero_step_count();
    NSMutableArray<NSString*>* parts = [NSMutableArray array];
    for (int i = 0; i < n && i < 8; ++i) {
        int slot = 0, delay = 0;
        if (ts_core_hero_step_get(i, &slot, &delay)) {
            const char* nm = (slot >= 0 && slot < 5) ? kSlotNames[slot] : "?";
            [parts addObject:[NSString stringWithUTF8String:nm]];
        }
    }
    return [parts componentsJoinedByString:@" \u2192 "];
}

- (void)addHeroPicker {
    Runtime* rt = runtime();
    UIScrollView* hs = [[UIScrollView alloc] initWithFrame:CGRectZero];
    hs.translatesAutoresizingMaskIntoConstraints = NO;
    hs.showsHorizontalScrollIndicator = NO;
    hs.alwaysBounceHorizontal = YES;
    UIStackView* row = [[UIStackView alloc] initWithFrame:CGRectZero];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    row.axis = UILayoutConstraintAxisHorizontal;
    row.spacing = 5.0;
    [hs addSubview:row];
    [NSLayoutConstraint activateConstraints:@[
        [row.leadingAnchor constraintEqualToAnchor:hs.contentLayoutGuide.leadingAnchor constant:2],
        [row.trailingAnchor constraintEqualToAnchor:hs.contentLayoutGuide.trailingAnchor constant:-2],
        [row.topAnchor constraintEqualToAnchor:hs.contentLayoutGuide.topAnchor constant:2],
        [row.bottomAnchor constraintEqualToAnchor:hs.contentLayoutGuide.bottomAnchor constant:-2],
        [row.heightAnchor constraintEqualToAnchor:hs.frameLayoutGuide.heightAnchor constant:-4],
    ]];
    int n = ts_core_hero_count();
    for (int i = 0; i < n; ++i) {
        const char* nm = ts_core_hero_name(i);
        UIButton* chip = [UIButton buttonWithType:UIButtonTypeCustom];
        chip.translatesAutoresizingMaskIntoConstraints = NO;
        chip.tag = 200 + i;
        [chip setTitle:[NSString stringWithUTF8String:nm] forState:UIControlStateNormal];
        chip.titleLabel.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightSemibold];
        chip.layer.cornerRadius = 7.0;
        chip.layer.borderWidth = 1.0;
        BOOL sel = (i == rt->hero_idx);
        chip.backgroundColor = sel ? TS_ACCENT2 : TS_ROW;
        chip.layer.borderColor = (sel ? TS_ACCENT : TS_LINE).CGColor;
        [chip setTitleColor:(sel ? [UIColor whiteColor] : TS_MUTED) forState:UIControlStateNormal];
        [chip addTarget:self action:@selector(heroTapped:) forControlEvents:UIControlEventTouchUpInside];
        [chip.heightAnchor constraintEqualToConstant:28].active = YES;
        [chip.widthAnchor constraintGreaterThanOrEqualToConstant:64].active = YES;
        [row addArrangedSubview:chip];
    }
    [contentStack addArrangedSubview:hs];
    [hs.heightAnchor constraintEqualToConstant:34].active = YES;
}

- (void)rebuildContent {
    Runtime* rt = runtime();
    builtTab = rt->tab;
    builtLic = (int)rt->lic_state;
    builtInflight = rt->lic_inflight;
    builtSub = subTab;
    builtScale = rt->cfg.ui_scale_pct;
    builtHero = rt->hero_idx;
    builtCombo = rt->auto_combo;

    for (UIView* v in [contentStack.arrangedSubviews copy]) {
        [contentStack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
    keyField = nil;

    int tab = rt->tab;
    if (rt->lic_state != LIC_OK) tab = 6;

    [contentStack addArrangedSubview:[self infoCard:tab]];

    if (tab == 0) { // Assist
        [self addPillRow:@"Aim Assist" fid:F_AIM_ENABLE];
        [self addSliderTag:1 title:@"FOV Radius" min:20 max:500 value:(float)rt->cfg.aim_fov
                   display:^NSString*(int v) { return [NSString stringWithFormat:@"%d px", v]; }];
        [self addSliderTag:2 title:@"Smoothing" min:1 max:100 value:(float)rt->cfg.aim_smooth
                   display:^NSString*(int v) { return [NSString stringWithFormat:@"%d%%", v]; }];
        [self addSliderTag:3 title:@"Max Distance" min:5 max:300 value:(float)rt->cfg.aim_max_dist
                   display:^NSString*(int v) { return [NSString stringWithFormat:@"%d m", v]; }];
        static const int aimFids[2] = {F_AIM_VISIBLE_ONLY, F_AIM_SILENT};
        [self addChecks:aimFids titles:@[@"Visible Only", @"Silent Aim"] cols:2];
        [self addNote:@"Hero" color:[UIColor whiteColor]];
        [self addHeroPicker];
        [self addPillRow:@"Auto Combo" fid:F_HERO_COMBO];
        int mode = ts_core_hero_mode(rt->hero_idx);
        NSString* modeTxt = mode == HM_AUTO_SWORD ? @"Loop · auto sword weave" :
                            (mode == HM_AUTO_FIRE ? @"Loop · auto fire + skills" : @"One-shot combo · press again to repeat");
        [self addNote:modeTxt color:TS_ACCENT];
        [self addNote:[NSString stringWithFormat:@"Combo: %@", [self comboPreview]] color:TS_TXT];
        [self addSliderTag:6 title:@"Combo Delay" min:20 max:400 value:(float)rt->cfg.combo_delay_ms
                   display:^NSString*(int v) { return [NSString stringWithFormat:@"%d ms", v]; }];
        static const int comboFids[2] = {F_HERO_COMBO, F_SKILL_SMART};
        [self addChecks:comboFids titles:@[@"Auto Combo", @"Smart Skill"] cols:2];
    } else if (tab == 1) { // ESP
        [self addSliderTag:8 title:@"Camera Zoom" min:80 max:160 value:(float)rt->cfg.cam_fov_pct
                   display:^NSString*(int v) { return [NSString stringWithFormat:@"%.2fx", v / 100.0f]; }];
        [self addSubtabs:@[@"Player", @"Monster", @"Alert"]];
        if (subTab == 0) {
            [self addPillRow:@"Player ESP" fid:F_ESP_BOX];
            static const int fids[8] = {F_ESP_LINE, F_ESP_BOX, F_ESP_HEALTH, F_ESP_DISTANCE,
                                        F_ESP_NAME, F_ESP_HEROID, F_ESP_SKILLCD, F_ESP_EDGE};
            [self addChecks:fids titles:@[@"Line", @"Box", @"Health", @"Distance",
                                          @"Hero Name", @"Hero ID", @"Skills Cooldown", @"Edge Indicators"] cols:2];
            [self addSliderTag:4 title:@"ESP Max Distance" min:10 max:300 value:(float)rt->cfg.esp_max_dist
                       display:^NSString*(int v) { return [NSString stringWithFormat:@"%d m", v]; }];
            [self addSliderTag:5 title:@"Box Width" min:20 max:90 value:(float)rt->cfg.esp_width_pct
                       display:^NSString*(int v) { return [NSString stringWithFormat:@"%d%%", v]; }];
            [self addPillRow:@"Enemy Only" fid:F_ESP_ENEMY_ONLY];
            [self addPillRow:@"Ignore Visibility" fid:F_ESP_IGNORE_VISIBLE];
        } else if (subTab == 1) {
            [self addPillRow:@"Monster ESP" fid:F_ESP_MONSTER];
            static const int fids[3] = {F_ESP_MONSTER, F_ESP_BOX, F_ESP_HEALTH};
            [self addChecks:fids titles:@[@"Monster Box", @"Health", @"Distance"] cols:2];
            [self addNote:@"Monsters share the entity loop; team 2 = jungle." color:TS_MUTED];
        } else {
            [self addPillRow:@"Alert ESP" fid:F_ESP_ALERT];
            [self addNote:@"Alert flashes when an enemy enters your aim radius." color:TS_MUTED];
        }
    } else if (tab == 2) { // Memory
        [self addPillRow:@"Map Radar" fid:F_MAP_RADAR];
        static const int fids[2] = {F_ESP_ENEMY_ONLY, F_ESP_IGNORE_VISIBLE};
        [self addChecks:fids titles:@[@"Enemy Only", @"Ignore Visibility"] cols:2];
        [self addNote:@"Memory bridge: offsets in ios/offsets.h; zero = read disabled." color:TS_MUTED];
    } else if (tab == 3) { // Room
        [self addPillRow:@"Map Radar" fid:F_MAP_RADAR];
        static const int fids[2] = {F_ESP_ENEMY_ONLY, F_ESP_IGNORE_VISIBLE};
        [self addChecks:fids titles:@[@"Enemy Only", @"Ignore Visibility"] cols:2];
        [self addNote:@"Room telemetry hooks attach once game offsets resolve." color:TS_MUTED];
    } else if (tab == 4) { // Minimap
        [self addPillRow:@"Map Radar" fid:F_MAP_RADAR];
        static const int fids[1] = {F_MAP_RADAR};
        [self addChecks:fids titles:@[@"Radar Overlay"] cols:1];
        [self addNote:@"Radar draws enemy positions on the minimap layer." color:TS_MUTED];
    } else if (tab == 5) { // Stream
        [self addPillRow:@"Streamer Mode" fid:F_STREAMER_MODE];
        [self addPillRow:@"Safe Mode" fid:F_SAFE_MODE];
        static const int fids[2] = {F_STREAMER_MODE, F_SAFE_MODE};
        [self addChecks:fids titles:@[@"Streamer Mode", @"Safe Mode"] cols:2];
        [self addNote:@"Streamer hides names; Safe Mode keeps hooks read-only." color:TS_MUTED];
    } else if (tab == 6) { // Account / license
        UIColor* col = (rt->lic_state == LIC_OK) ? TS_GREEN : TS_RED;
        [self addNote:ts_lic_state_text(rt->lic_state) color:col];
        if (rt->lic_info.message[0] != 0)
            [self addNote:[NSString stringWithUTF8String:rt->lic_info.message] color:TS_MUTED];
        if (rt->lic_state == LIC_OK) {
            long long exp = (long long)rt->lic_info.expires_at;
            if (exp <= 0) exp = (long long)rt->lic.expires_at;
            if (exp <= 0) {
                [self addNote:@"Expiry: dev build (no license required)" color:TS_TXT];
            } else {
                NSDate* d = [NSDate dateWithTimeIntervalSince1970:(NSTimeInterval)exp];
                NSDateFormatter* f = [[NSDateFormatter alloc] init];
                f.dateFormat = @"yyyy-MM-dd HH:mm";
                [self addNote:[NSString stringWithFormat:@"Expires: %@", [f stringFromDate:d]] color:TS_TXT];
            }
        } else {
            keyField = [[UITextField alloc] initWithFrame:CGRectZero];
            keyField.translatesAutoresizingMaskIntoConstraints = NO;
            keyField.placeholder = @"License key";
            keyField.text = savedKey;
            keyField.textColor = [UIColor whiteColor];
            keyField.backgroundColor = TS_ROW;
            keyField.layer.cornerRadius = 7.0;
            keyField.layer.borderWidth = 1.0;
            keyField.layer.borderColor = TS_LINE.CGColor;
            keyField.font = [UIFont systemFontOfSize:13.0];
            keyField.autocapitalizationType = UITextAutocapitalizationTypeNone;
            keyField.autocorrectionType = UITextAutocorrectionTypeNo;
            keyField.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 34)];
            keyField.leftViewMode = UITextFieldViewModeAlways;
            [contentStack addArrangedSubview:keyField];
            [keyField.heightAnchor constraintEqualToConstant:34].active = YES;

            UIButton* b = [UIButton buttonWithType:UIButtonTypeSystem];
            b.translatesAutoresizingMaskIntoConstraints = NO;
            [b setTitle:@"Activate" forState:UIControlStateNormal];
            [b setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
            b.titleLabel.font = [UIFont systemFontOfSize:13.0 weight:UIFontWeightBold];
            b.backgroundColor = TS_ACCENT2;
            b.layer.cornerRadius = 7.0;
            [b addTarget:self action:@selector(activateTapped) forControlEvents:UIControlEventTouchUpInside];
            [contentStack addArrangedSubview:b];
            [b.heightAnchor constraintEqualToConstant:34].active = YES;
        }
        [self addNote:@"POST /api/validate → expires_at, duration_days, sig" color:TS_MUTED];
        [self addNote:@"Device ID: IDFV · cached for offline grace until expiry" color:TS_DIM];
    } else if (tab == 7) { // Skins
        [self addPillRow:@"Skin Unlock" fid:F_SKIN_UNLOCK];
        static const int fids[1] = {F_SKIN_UNLOCK};
        [self addChecks:fids titles:@[@"Unlock Catalog"] cols:1];
        [self addNote:@"Catalog tools wire to the .nl_skin pack loader." color:TS_MUTED];
    } else { // Settings (8)
        [self addPillRow:@"Streamer Mode" fid:F_STREAMER_MODE];
        [self addPillRow:@"Safe Mode" fid:F_SAFE_MODE];
        static const int fids[2] = {F_ANTICHEAT_BYPASS, F_SAFE_MODE};
        [self addChecks:fids titles:@[@"Anti-Cheat Bypass", @"Safe Mode"] cols:2];
        [self addNote:@"config.json · hotkey INSERT · Tsunde Pro" color:TS_DIM];
    }
}

@end

// ---------------------------------------------------------------------------
// Passthrough window: only controls inside the window / toggle receive touches.
// ---------------------------------------------------------------------------
@interface TsundeWindow : UIWindow
@end

@implementation TsundeWindow

- (UIView*)hitTest:(CGPoint)point withEvent:(UIEvent*)event {
    UIView* v = [super hitTest:point withEvent:event];
    if (!v || v == self) return nil;
    UIViewController* rvc = self.rootViewController;
    if (![rvc isKindOfClass:[TsundeRootVC class]]) return nil;
    TsundeRootVC* vc = (TsundeRootVC*)rvc;
    if (v == vc.view) return nil;
    if ([v isDescendantOfView:vc->menuPanel]) return v;
    if ([v isDescendantOfView:vc->backdrop]) return v;
    if ([v isDescendantOfView:vc->toggleBtn]) return v;
    return nil;
}

@end

extern "C" void ts_overlay_start(void) {
    if (g_win) return;
    UIWindowScene* scene = nil;
    for (UIScene* sc in [UIApplication sharedApplication].connectedScenes) {
        if (![sc isKindOfClass:[UIWindowScene class]]) continue;
        UIWindowScene* ws = (UIWindowScene*)sc;
        if (ws.activationState == UISceneActivationStateForegroundActive) { scene = ws; break; }
        if (!scene) scene = ws;
    }
    if (!scene) {
        // Scene not attached yet (dylib loads early) — retry on the main queue.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.4 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{ ts_overlay_start(); });
        return;
    }
    TsundeWindow* win = [[TsundeWindow alloc] initWithWindowScene:scene];
    // Pin to the game's own landscape window before the first frame shows;
    // otherwise the new window comes up in portrait bounds and rotates.
    UIWindow* gw = ts_game_window(scene, win);
    if (gw) win.frame = gw.frame;
    TsundeRootVC* vc = [[TsundeRootVC alloc] init];
    win.rootViewController = vc;
    win.windowLevel = UIWindowLevelAlert + 100.0;
    win.opaque = NO;
    win.backgroundColor = [UIColor clearColor];
    win.hidden = NO;
    g_win = win;
    runtime()->overlay_ready = 1;
    runtime()->menu_open = 0; // starts closed; opens on T icon tap (landscape)
    runtime()->tab = 0;
}
