// overlay.mm — Tsunde overlay: ESP layer + custom dark menu (UIKit + CoreGraphics).
// No external UI dependency. Menu is passthrough: touches outside controls go to the game.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreGraphics/CoreGraphics.h>

#include "ps_runtime.h"
#include "ps_esp.h"
#include "ts_api.h"

using namespace ps;

static UIWindow* g_win = nil;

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
    if (!rt || !rt->eng.game_ready) return;
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (!ctx) return;
    float sw = (float)rect.size.width;
    float sh = (float)rect.size.height;
    if (sw <= 1.0f || sh <= 1.0f) return;

    const Config& c = rt->cfg;
    bool want_esp = c.feat[F_ESP_BOX] || c.feat[F_ESP_SKELETON] || c.feat[F_ESP_HEALTH] ||
                    c.feat[F_ESP_DISTANCE] || c.feat[F_ESP_LINE];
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
            if (!world_to_screen(rt->eng.view, v3(e.head[0], e.head[1], e.head[2]),
                                 rt->eng.view_layout, sw, sh, false, &rh)) continue;
            if (!world_to_screen(rt->eng.view, v3(e.feet[0], e.feet[1], e.feet[2]),
                                 rt->eng.view_layout, sw, sh, false, &rf)) continue;
            if (!esp_visible(rh.onscreen && rf.onscreen, e.visible, dist, maxd,
                             enemy_only, is_enemy, ignore_vis)) continue;

            CGFloat cr = is_enemy ? 1.0 : 0.35;
            CGFloat cg = is_enemy ? 0.28 : 0.95;
            CGFloat cb = is_enemy ? 0.34 : 0.45;

            EspBox b = esp_box(rh.pos.x, rh.pos.y, rf.pos.x, rf.pos.y, wfrac, 0.02f);

            if (c.feat[F_ESP_LINE]) {
                CGContextSetRGBStrokeColor(ctx, cr, cg, cb, 0.55);
                CGContextSetLineWidth(ctx, 1.0);
                CGContextMoveToPoint(ctx, sw * 0.5f, sh);
                CGContextAddLineToPoint(ctx, rf.pos.x, rf.pos.y);
                CGContextStrokePath(ctx);
            }
            if (c.feat[F_ESP_BOX]) {
                CGContextSetRGBStrokeColor(ctx, cr, cg, cb, 0.95);
                CGContextSetLineWidth(ctx, 1.5);
                CGContextStrokeRect(ctx, CGRectMake(b.box.x, b.box.y, b.box.w, b.box.h));
                // head circle
                CGContextStrokeEllipseInRect(ctx, CGRectMake(rh.pos.x - b.head_r,
                                                             rh.pos.y - b.head_r,
                                                             b.head_r * 2.0f, b.head_r * 2.0f));
            }
            if (c.feat[F_ESP_SKELETON]) {
                // spine + shoulders + legs from head/feet screen points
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
            if (c.feat[F_ESP_HEALTH] && e.max_hp > 0) {
                float frac = clampf((float)e.hp / (float)e.max_hp, 0.0f, 1.0f);
                CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 0.6);
                CGContextFillRect(ctx, CGRectMake(b.health.x - 1, b.health.y - 1,
                                                  b.health.w + 2, b.health.h + 2));
                CGContextSetRGBFillColor(ctx, 0.25 + 0.7 * (1.0 - frac), 0.85 * frac + 0.15, 0.25, 0.95);
                float fh = b.health.h * frac;
                CGContextFillRect(ctx, CGRectMake(b.health.x, b.health.y + (b.health.h - fh),
                                                  b.health.w, fh));
            }
            if (c.feat[F_ESP_DISTANCE]) {
                NSString* dt = [NSString stringWithFormat:@"%.0fm", dist];
                NSDictionary* attrs = @{
                    NSFontAttributeName: [UIFont boldSystemFontOfSize:11.0],
                    NSForegroundColorAttributeName: [UIColor colorWithRed:cr green:cg blue:cb alpha:1.0]
                };
                CGSize sz = [dt sizeWithAttributes:attrs];
                [dt drawAtPoint:CGPointMake(b.box.x + (b.box.w - sz.width) * 0.5f,
                                            b.box.y - sz.height - 2.0f)
                 withAttributes:attrs];
            }
            if (e.name[0] != 0) {
                NSString* nm = [NSString stringWithUTF8String:e.name];
                if (nm.length > 0) {
                    NSDictionary* attrs = @{
                        NSFontAttributeName: [UIFont systemFontOfSize:10.0],
                        NSForegroundColorAttributeName: [UIColor whiteColor]
                    };
                    CGSize sz = [nm sizeWithAttributes:attrs];
                    [nm drawAtPoint:CGPointMake(b.box.x + (b.box.w - sz.width) * 0.5f,
                                                b.box.y - sz.height - (c.feat[F_ESP_DISTANCE] ? 15.0f : 2.0f))
                     withAttributes:attrs];
                }
            }
        }
    }

    // Aim FOV ring around screen center (visual feedback only).
    if (c.feat[F_AIM_ENABLE]) {
        float fov = (float)c.aim_fov;
        CGContextSetRGBStrokeColor(ctx, 0.36, 0.62, 1.0, 0.55);
        CGContextSetLineWidth(ctx, 1.2);
        CGContextStrokeEllipseInRect(ctx, CGRectMake(sw * 0.5f - fov, sh * 0.5f - fov,
                                                     fov * 2.0f, fov * 2.0f));
    }
}

@end

// ---------------------------------------------------------------------------
// Root VC: menu panel + floating toggle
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
    UISegmentedControl* tabs;
    UIScrollView* scroll;
    UIStackView*  contentStack;
    TsundeEspView* espView;
    CADisplayLink* link;
    int builtTab;
    int builtLic;
    int builtInflight;
    NSString* savedKey;
    UITextField* keyField;
}
@end

@implementation TsundeRootVC

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = [UIColor clearColor];

    espView = [[TsundeEspView alloc] initWithFrame:self.view.bounds];
    espView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:espView];

    // floating toggle button
    toggleBtn = [UIButton buttonWithType:UIButtonTypeCustom];
    toggleBtn.frame = CGRectMake(14, 84, 46, 46);
    toggleBtn.layer.cornerRadius = 12.0;
    toggleBtn.layer.backgroundColor = [UIColor colorWithRed:0.06 green:0.07 blue:0.10 alpha:0.88].CGColor;
    toggleBtn.layer.borderWidth = 1.0;
    toggleBtn.layer.borderColor = [UIColor colorWithRed:0.36 green:0.62 blue:1.0 alpha:0.9].CGColor;
    [toggleBtn setTitle:@"T" forState:UIControlStateNormal];
    [toggleBtn setTitleColor:[UIColor colorWithRed:0.55 green:0.75 blue:1.0 alpha:1.0] forState:UIControlStateNormal];
    toggleBtn.titleLabel.font = [UIFont boldSystemFontOfSize:20.0];
    [toggleBtn addTarget:self action:@selector(toggleTapped) forControlEvents:UIControlEventTouchUpInside];
    [toggleBtn addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(togglePanned:)]];
    [self.view addSubview:toggleBtn];

    // menu panel
    CGFloat pw = 330.0;
    CGFloat sw = self.view.bounds.size.width;
    if (pw > sw - 24.0) pw = sw - 24.0;
    menuPanel = [[UIView alloc] initWithFrame:CGRectMake((sw - pw) * 0.5, 70, pw, 470)];
    menuPanel.backgroundColor = [UIColor colorWithRed:0.055 green:0.06 blue:0.085 alpha:0.96];
    menuPanel.layer.cornerRadius = 16.0;
    menuPanel.layer.borderWidth = 1.0;
    menuPanel.layer.borderColor = [UIColor colorWithRed:0.20 green:0.23 blue:0.32 alpha:1.0].CGColor;
    menuPanel.layer.shadowColor = [UIColor blackColor].CGColor;
    menuPanel.layer.shadowOpacity = 0.5;
    menuPanel.layer.shadowRadius = 18.0;
    menuPanel.layer.shadowOffset = CGSizeMake(0, 8);
    menuPanel.hidden = YES;
    [self.view addSubview:menuPanel];

    UILabel* title = [[UILabel alloc] initWithFrame:CGRectMake(16, 12, 160, 26)];
    title.text = @"TSUNDE";
    title.font = [UIFont boldSystemFontOfSize:20.0];
    title.textColor = [UIColor colorWithRed:0.55 green:0.75 blue:1.0 alpha:1.0];
    [menuPanel addSubview:title];

    UILabel* sub = [[UILabel alloc] initWithFrame:CGRectMake(pw - 150, 18, 134, 18)];
    sub.text = @"v1.0";
    sub.textAlignment = NSTextAlignmentRight;
    sub.font = [UIFont systemFontOfSize:12.0];
    sub.textColor = [UIColor colorWithWhite:0.5 alpha:1.0];
    [menuPanel addSubview:sub];

    tabs = [[UISegmentedControl alloc] initWithItems:@[@"Combat", @"Visuals", @"Misc", @"License"]];
    tabs.frame = CGRectMake(12, 46, pw - 24, 32);
    tabs.selectedSegmentIndex = 0;
    tabs.selectedSegmentTintColor = [UIColor colorWithRed:0.36 green:0.62 blue:1.0 alpha:1.0];
    tabs.backgroundColor = [UIColor colorWithRed:0.10 green:0.11 blue:0.15 alpha:1.0];
    NSDictionary* tattrs = @{ NSFontAttributeName: [UIFont systemFontOfSize:12.0],
                              NSForegroundColorAttributeName: [UIColor whiteColor] };
    [tabs setTitleTextAttributes:tattrs forState:UIControlStateNormal];
    [tabs setTitleTextAttributes:tattrs forState:UIControlStateSelected];
    [tabs addTarget:self action:@selector(tabChanged) forControlEvents:UIControlEventValueChanged];
    [menuPanel addSubview:tabs];

    scroll = [[UIScrollView alloc] initWithFrame:CGRectMake(0, 86, pw, 470 - 86)];
    scroll.alwaysBounceVertical = YES;
    scroll.showsVerticalScrollIndicator = NO;
    [menuPanel addSubview:scroll];

    contentStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    contentStack.axis = UILayoutConstraintAxisVertical;
    contentStack.spacing = 6.0;
    contentStack.translatesAutoresizingMaskIntoConstraints = NO;
    [scroll addSubview:contentStack];
    [NSLayoutConstraint activateConstraints:@[
        [contentStack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:8],
        [contentStack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-12],
        [contentStack.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor],
        [contentStack.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor],
        [contentStack.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor],
    ]];

    builtTab = -1;
    builtLic = -1;
    builtInflight = -1;
    savedKey = @"";
    [self rebuildContent];

    link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (void)dealloc {
    [link invalidate];
}

- (void)tick:(CADisplayLink*)l {
    (void)l;
    Runtime* rt = runtime();
    if (rt->lic_state != LIC_OK && rt->tab != 3) {
        rt->tab = 3;
        tabs.selectedSegmentIndex = 3;
    }
    tabs.userInteractionEnabled = (rt->lic_state == LIC_OK);
    menuPanel.hidden = (rt->menu_open == 0);
    [espView setNeedsDisplay];
    if (rt->menu_open != 0 &&
        (builtTab != rt->tab || builtLic != (int)rt->lic_state || builtInflight != rt->lic_inflight)) {
        [self rebuildContent];
    }
}

- (void)toggleTapped {
    Runtime* rt = runtime();
    if (rt->lic_state != LIC_OK) {
        rt->tab = 3;
        tabs.selectedSegmentIndex = 3;
        rt->menu_open = 1;
        return;
    }
    rt->menu_open = rt->menu_open ? 0 : 1;
}

- (void)togglePanned:(UIPanGestureRecognizer*)g {
    CGPoint t = [g translationInView:self.view];
    CGPoint c = toggleBtn.center;
    c.x += t.x; c.y += t.y;
    CGFloat half = 23.0;
    c.x = MAX(half + 4.0, MIN(self.view.bounds.size.width - half - 4.0, c.x));
    c.y = MAX(half + 4.0, MIN(self.view.bounds.size.height - half - 4.0, c.y));
    toggleBtn.center = c;
    [g setTranslation:CGPointZero inView:self.view];
}

- (void)tabChanged {
    Runtime* rt = runtime();
    if (rt->lic_state != LIC_OK) {
        tabs.selectedSegmentIndex = 3;
        rt->tab = 3;
    } else {
        rt->tab = (int)tabs.selectedSegmentIndex;
    }
    [self rebuildContent];
}

- (void)switchChanged:(UISwitch*)sw {
    int fid = (int)sw.tag - 1000;
    ts_core_feature_set(fid, sw.isOn ? 1 : 0);
}

- (void)sliderChanged:(UISlider*)sl {
    Runtime* rt = runtime();
    int v = (int)lroundf(sl.value);
    switch (sl.tag) {
        case 1: rt->cfg.aim_fov = v; break;
        case 2: rt->cfg.aim_smooth = v; break;
        case 3: rt->cfg.aim_max_dist = v; break;
        case 4: rt->cfg.esp_max_dist = v; break;
        case 5: rt->cfg.esp_width_pct = v; break;
        case 6: rt->cfg.combo_delay_ms = v; break;
        default: break;
    }
    // refresh the value label sitting next to the slider
    UIView* row = sl.superview;
    if (row) {
        for (UIView* vw in row.subviews) {
            if ([vw isKindOfClass:[UILabel class]] && vw.tag == 2000 + sl.tag) {
                ((UILabel*)vw).text = [NSString stringWithFormat:@"%d", v];
            }
        }
    }
}

- (void)activateTapped {
    if (keyField) savedKey = keyField.text ? keyField.text : @"";
    ts_license_activate([savedKey UTF8String]);
}

- (UILabel*)label:(NSString*)text size:(CGFloat)sz color:(UIColor*)col bold:(BOOL)b {
    UILabel* l = [[UILabel alloc] init];
    l.text = text;
    l.font = b ? [UIFont boldSystemFontOfSize:sz] : [UIFont systemFontOfSize:sz];
    l.textColor = col;
    l.numberOfLines = 0;
    l.translatesAutoresizingMaskIntoConstraints = NO;
    return l;
}

- (void)addSection:(NSString*)title {
    UILabel* l = [self label:title size:12.0
                       color:[UIColor colorWithRed:0.55 green:0.75 blue:1.0 alpha:1.0] bold:YES];
    UIView* wrap = [[UIView alloc] init];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    [wrap addSubview:l];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor constant:14],
        [l.topAnchor constraintEqualToAnchor:wrap.topAnchor constant:10],
        [l.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor constant:-2],
        [wrap.heightAnchor constraintEqualToConstant:32],
    ]];
    [contentStack addArrangedSubview:wrap];
}

- (void)addSwitchRow:(int)fid title:(NSString*)title {
    Runtime* rt = runtime();
    UIView* row = [[UIView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:title size:14.0 color:[UIColor colorWithWhite:0.92 alpha:1.0] bold:NO];
    UISwitch* sw = [[UISwitch alloc] init];
    sw.translatesAutoresizingMaskIntoConstraints = NO;
    sw.onTintColor = [UIColor colorWithRed:0.36 green:0.62 blue:1.0 alpha:1.0];
    sw.on = rt->cfg.feat[fid];
    sw.tag = 1000 + fid;
    [sw addTarget:self action:@selector(switchChanged:) forControlEvents:UIControlEventValueChanged];
    [row addSubview:l];
    [row addSubview:sw];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:14],
        [l.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [sw.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-14],
        [sw.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [row.heightAnchor constraintEqualToConstant:44],
    ]];
    [contentStack addArrangedSubview:row];
}

- (void)addSliderRow:(int)tag title:(NSString*)title min:(float)mn max:(float)mx value:(float)val {
    UIView* row = [[UIView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:title size:14.0 color:[UIColor colorWithWhite:0.92 alpha:1.0] bold:NO];
    UILabel* v = [self label:[NSString stringWithFormat:@"%.0f", val] size:13.0
                        color:[UIColor colorWithRed:0.55 green:0.75 blue:1.0 alpha:1.0] bold:YES];
    v.tag = 2000 + tag;
    UISlider* sl = [[UISlider alloc] init];
    sl.translatesAutoresizingMaskIntoConstraints = NO;
    sl.minimumValue = mn;
    sl.maximumValue = mx;
    sl.value = val;
    sl.tag = tag;
    sl.minimumTrackTintColor = [UIColor colorWithRed:0.36 green:0.62 blue:1.0 alpha:1.0];
    sl.maximumTrackTintColor = [UIColor colorWithWhite:0.22 alpha:1.0];
    [sl addTarget:self action:@selector(sliderChanged:) forControlEvents:UIControlEventValueChanged];
    [row addSubview:l];
    [row addSubview:v];
    [row addSubview:sl];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:14],
        [l.topAnchor constraintEqualToAnchor:row.topAnchor constant:8],
        [v.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-14],
        [v.centerYAnchor constraintEqualToAnchor:l.centerYAnchor],
        [sl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:12],
        [sl.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-12],
        [sl.topAnchor constraintEqualToAnchor:l.bottomAnchor constant:4],
        [row.bottomAnchor constraintEqualToAnchor:sl.bottomAnchor constant:8],
    ]];
    [contentStack addArrangedSubview:row];
}

- (void)addNote:(NSString*)text color:(UIColor*)col {
    UIView* wrap = [[UIView alloc] init];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:text size:13.0 color:col bold:NO];
    [wrap addSubview:l];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor constant:14],
        [l.trailingAnchor constraintEqualToAnchor:wrap.trailingAnchor constant:-14],
        [l.topAnchor constraintEqualToAnchor:wrap.topAnchor constant:6],
        [l.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor constant:-6],
    ]];
    [contentStack addArrangedSubview:wrap];
}

- (void)rebuildContent {
    Runtime* rt = runtime();
    builtTab = rt->tab;
    builtLic = (int)rt->lic_state;
    builtInflight = rt->lic_inflight;

    for (UIView* v in [contentStack.arrangedSubviews copy]) {
        [contentStack removeArrangedSubview:v];
        [v removeFromSuperview];
    }
    keyField = nil;

    int tab = rt->tab;
    if (rt->lic_state != LIC_OK) tab = 3;

    if (tab == 0) {
        [self addSection:@"AIM"];
        [self addSwitchRow:F_AIM_ENABLE title:@"Aim Assist"];
        [self addSwitchRow:F_AIM_VISIBLE_ONLY title:@"Visible Check Only"];
        [self addSwitchRow:F_AIM_SILENT title:@"Silent Aim"];
        [self addSliderRow:1 title:@"FOV Radius (px)" min:20 max:500 value:(float)rt->cfg.aim_fov];
        [self addSliderRow:2 title:@"Smoothing (%)" min:1 max:100 value:(float)rt->cfg.aim_smooth];
        [self addSliderRow:3 title:@"Max Distance (m)" min:5 max:300 value:(float)rt->cfg.aim_max_dist];
        [self addSection:@"HERO"];
        [self addSwitchRow:F_HERO_COMBO title:@"Hero Combo"];
        [self addSwitchRow:F_SKILL_SMART title:@"Smart Skill"];
        [self addSliderRow:6 title:@"Combo Delay (ms)" min:20 max:400 value:(float)rt->cfg.combo_delay_ms];
    } else if (tab == 1) {
        [self addSection:@"ESP"];
        [self addSwitchRow:F_ESP_BOX title:@"Box + Head"];
        [self addSwitchRow:F_ESP_SKELETON title:@"Skeleton"];
        [self addSwitchRow:F_ESP_HEALTH title:@"Health Bar"];
        [self addSwitchRow:F_ESP_DISTANCE title:@"Distance"];
        [self addSwitchRow:F_ESP_LINE title:@"Snap Lines"];
        [self addSwitchRow:F_ESP_ENEMY_ONLY title:@"Enemy Only"];
        [self addSwitchRow:F_ESP_IGNORE_VISIBLE title:@"Ignore Visibility"];
        [self addSwitchRow:F_MAP_RADAR title:@"Map Radar"];
        [self addSliderRow:4 title:@"ESP Max Distance (m)" min:10 max:300 value:(float)rt->cfg.esp_max_dist];
        [self addSliderRow:5 title:@"Box Width (%)" min:20 max:90 value:(float)rt->cfg.esp_width_pct];
    } else if (tab == 2) {
        [self addSection:@"MISC"];
        [self addSwitchRow:F_ANTICHEAT_BYPASS title:@"Anti-Cheat Bypass"];
        [self addSwitchRow:F_STREAMER_MODE title:@"Streamer Mode"];
        [self addSwitchRow:F_SAFE_MODE title:@"Safe Mode"];
        [self addNote:@"Safe Mode disables combat hooks and keeps visuals read-only."
                 color:[UIColor colorWithWhite:0.55 alpha:1.0]];
    } else {
        [self addSection:@"LICENSE"];
        UIColor* col = (rt->lic_state == LIC_OK)
            ? [UIColor colorWithRed:0.35 green:0.9 blue:0.5 alpha:1.0]
            : [UIColor colorWithRed:1.0 green:0.45 blue:0.4 alpha:1.0];
        [self addNote:ts_lic_state_text(rt->lic_state) color:col];
        if (rt->lic_info.message[0] != 0) {
            [self addNote:[NSString stringWithUTF8String:rt->lic_info.message]
                    color:[UIColor colorWithWhite:0.65 alpha:1.0]];
        }
        if (rt->lic_state == LIC_OK) {
            long long exp = (long long)rt->lic_info.expires_at;
            if (exp <= 0) exp = (long long)rt->lic.expires_at;
            NSDate* d = [NSDate dateWithTimeIntervalSince1970:(NSTimeInterval)exp];
            NSDateFormatter* f = [[NSDateFormatter alloc] init];
            f.dateFormat = @"yyyy-MM-dd HH:mm";
            [self addNote:[NSString stringWithFormat:@"Expires: %@", [f stringFromDate:d]]
                    color:[UIColor colorWithWhite:0.75 alpha:1.0]];
        } else {
            keyField = [[UITextField alloc] init];
            keyField.translatesAutoresizingMaskIntoConstraints = NO;
            keyField.placeholder = @"License key";
            keyField.text = savedKey;
            keyField.textColor = [UIColor whiteColor];
            keyField.backgroundColor = [UIColor colorWithRed:0.10 green:0.11 blue:0.15 alpha:1.0];
            keyField.layer.cornerRadius = 8.0;
            keyField.autocapitalizationType = UITextAutocapitalizationTypeNone;
            keyField.autocorrectionType = UITextAutocorrectionTypeNo;
            keyField.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 36)];
            keyField.leftViewMode = UITextFieldViewModeAlways;
            [contentStack addArrangedSubview:keyField];
            [keyField.heightAnchor constraintEqualToConstant:38].active = YES;

            UIButton* b = [UIButton buttonWithType:UIButtonTypeSystem];
            b.translatesAutoresizingMaskIntoConstraints = NO;
            [b setTitle:@"Activate" forState:UIControlStateNormal];
            [b setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
            b.titleLabel.font = [UIFont boldSystemFontOfSize:15.0];
            b.backgroundColor = [UIColor colorWithRed:0.36 green:0.62 blue:1.0 alpha:1.0];
            b.layer.cornerRadius = 8.0;
            [b addTarget:self action:@selector(activateTapped) forControlEvents:UIControlEventTouchUpInside];
            [contentStack addArrangedSubview:b];
            [b.heightAnchor constraintEqualToConstant:40].active = YES;
        }
        [self addNote:@"Tsunde runs on your own license server."
                 color:[UIColor colorWithWhite:0.45 alpha:1.0]];
    }
}

@end

// ---------------------------------------------------------------------------
// Passthrough window: only controls inside the menu / toggle receive touches.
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
    if ([v isDescendantOfView:vc->toggleBtn]) return v;
    return nil;
}

@end

extern "C" void ts_overlay_start(void) {
    if (g_win) return;
    TsundeWindow* win = nil;
    for (UIScene* sc in [UIApplication sharedApplication].connectedScenes) {
        if ([sc isKindOfClass:[UIWindowScene class]]) {
            win = [[TsundeWindow alloc] initWithWindowScene:(UIWindowScene*)sc];
            break;
        }
    }
    if (!win) win = [[TsundeWindow alloc] initWithFrame:[UIScreen mainScreen].bounds];
    TsundeRootVC* vc = [[TsundeRootVC alloc] init];
    win.rootViewController = vc;
    win.windowLevel = UIWindowLevelAlert + 100.0;
    win.backgroundColor = [UIColor clearColor];
    win.hidden = NO;
    g_win = win;
    runtime()->overlay_ready = 1;
}
