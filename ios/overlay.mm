// overlay.mm — Tsunde overlay: ESP layer + Neverlose-style sidebar menu (UIKit + CoreGraphics).
// Sidebar left (96px): logo + nav items with accent bar on active + keybind footer.
// Content right: header (title + user/status), scrollable rows (switches/sliders), Config tab hosts license.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreGraphics/CoreGraphics.h>

#include "ps_runtime.h"
#include "ps_esp.h"
#include "ts_api.h"

using namespace ps;

static UIWindow* g_win = nil;

// Palette (same values as ui_mockup.html)
#define TS_COL_ACCENT    [UIColor colorWithRed:0.361 green:0.620 blue:1.000 alpha:1.0]
#define TS_COL_ACCENT_D  [UIColor colorWithRed:0.549 green:0.722 blue:1.000 alpha:1.0]
#define TS_COL_ACCENT_S  [UIColor colorWithRed:0.361 green:0.620 blue:1.000 alpha:0.14]
#define TS_COL_PANEL     [UIColor colorWithRed:0.043 green:0.051 blue:0.078 alpha:0.97]
#define TS_COL_PANEL2    [UIColor colorWithRed:0.063 green:0.075 blue:0.114 alpha:1.0]
#define TS_COL_BORDER    [UIColor colorWithRed:0.141 green:0.165 blue:0.239 alpha:1.0]
#define TS_COL_ROW       [UIColor colorWithRed:0.082 green:0.098 blue:0.153 alpha:1.0]
#define TS_COL_TXT       [UIColor colorWithRed:0.914 green:0.925 blue:0.961 alpha:1.0]
#define TS_COL_MUTED     [UIColor colorWithRed:0.498 green:0.522 blue:0.596 alpha:1.0]
#define TS_COL_GREEN     [UIColor colorWithRed:0.349 green:0.902 blue:0.541 alpha:1.0]
#define TS_COL_RED       [UIColor colorWithRed:1.000 green:0.365 blue:0.424 alpha:1.0]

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
                CGContextStrokeEllipseInRect(ctx, CGRectMake(rh.pos.x - b.head_r,
                                                             rh.pos.y - b.head_r,
                                                             b.head_r * 2.0f, b.head_r * 2.0f));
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
// Sidebar nav button (glyph + label + accent bar when selected)
// ---------------------------------------------------------------------------
@interface TsundeNavButton : UIControl {
@public
    UILabel* glyph;
    UILabel* label;
    UIView* bar;
}
- (instancetype)initWithGlyph:(NSString*)g title:(NSString*)t;
- (void)setActive:(BOOL)active;
@end

@implementation TsundeNavButton

- (instancetype)initWithGlyph:(NSString*)g title:(NSString*)t {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        self.translatesAutoresizingMaskIntoConstraints = NO;
        bar = [[UIView alloc] init];
        bar.translatesAutoresizingMaskIntoConstraints = NO;
        bar.backgroundColor = TS_COL_ACCENT;
        bar.layer.cornerRadius = 1.5;
        bar.hidden = YES;
        [self addSubview:bar];
        glyph = [[UILabel alloc] init];
        glyph.translatesAutoresizingMaskIntoConstraints = NO;
        glyph.text = g;
        glyph.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightSemibold];
        glyph.textAlignment = NSTextAlignmentCenter;
        glyph.textColor = TS_COL_MUTED;
        [self addSubview:glyph];
        label = [[UILabel alloc] init];
        label.translatesAutoresizingMaskIntoConstraints = NO;
        label.text = t;
        label.font = [UIFont systemFontOfSize:11.5 weight:UIFontWeightSemibold];
        label.textColor = TS_COL_MUTED;
        [self addSubview:label];
        [NSLayoutConstraint activateConstraints:@[
            [self.heightAnchor constraintEqualToConstant:38],
            [bar.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:-8],
            [bar.topAnchor constraintEqualToAnchor:self.topAnchor constant:8],
            [bar.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-8],
            [bar.widthAnchor constraintEqualToConstant:3],
            [glyph.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:8],
            [glyph.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
            [glyph.widthAnchor constraintEqualToConstant:16],
            [label.leadingAnchor constraintEqualToAnchor:glyph.trailingAnchor constant:4],
            [label.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
            [label.trailingAnchor constraintLessThanOrEqualToAnchor:self.trailingAnchor constant:-4],
        ]];
    }
    return self;
}

- (void)setActive:(BOOL)active {
    bar.hidden = !active;
    self.backgroundColor = active ? TS_COL_ACCENT_S : [UIColor clearColor];
    self.layer.cornerRadius = 9.0;
    label.textColor = active ? [UIColor whiteColor] : TS_COL_MUTED;
    glyph.textColor = active ? [UIColor whiteColor] : TS_COL_MUTED;
}

@end

// ---------------------------------------------------------------------------
// Root VC: sidebar window + floating toggle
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

static const char* kTabTitles[4] = {"COMBAT", "VISUALS", "MISC", "CONFIG"};

@interface TsundeRootVC : UIViewController {
@public
    UIView*      menuPanel;
    UIButton*    toggleBtn;
    UIView*      sidebar;
    UIView*      mainArea;
    UILabel*     headerTitle;
    UILabel*     headerWho;
    UIButton*    navButtons[4];
    UIScrollView* scroll;
    UIStackView*  contentStack;
    TsundeEspView* espView;
    CADisplayLink* link;
    int builtTab;
    int builtLic;
    int builtInflight;
    int builtMenuOpen;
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
    toggleBtn.layer.backgroundColor = TS_COL_PANEL.CGColor;
    toggleBtn.layer.borderWidth = 1.0;
    toggleBtn.layer.borderColor = TS_COL_ACCENT.CGColor;
    [toggleBtn setTitle:@"T" forState:UIControlStateNormal];
    [toggleBtn setTitleColor:TS_COL_ACCENT_D forState:UIControlStateNormal];
    toggleBtn.titleLabel.font = [UIFont boldSystemFontOfSize:20.0];
    [toggleBtn addTarget:self action:@selector(toggleTapped) forControlEvents:UIControlEventTouchUpInside];
    [toggleBtn addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(togglePanned:)]];
    [self.view addSubview:toggleBtn];

    // menu window: 14pt inset, bottom 14, top 70
    CGFloat sw = self.view.bounds.size.width;
    CGFloat top = 70.0;
    CGFloat bottomInset = 14.0;
    CGFloat margin = 14.0;
    menuPanel = [[UIView alloc] initWithFrame:CGRectMake(margin, top, sw - margin * 2.0,
                                                         560)];
    menuPanel.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    menuPanel.backgroundColor = TS_COL_PANEL;
    menuPanel.layer.cornerRadius = 16.0;
    menuPanel.layer.borderWidth = 1.0;
    menuPanel.layer.borderColor = TS_COL_BORDER.CGColor;
    menuPanel.layer.shadowColor = [UIColor blackColor].CGColor;
    menuPanel.layer.shadowOpacity = 0.55;
    menuPanel.layer.shadowRadius = 18.0;
    menuPanel.layer.shadowOffset = CGSizeMake(0, 8);
    menuPanel.clipsToBounds = YES;
    menuPanel.hidden = YES;
    (void)bottomInset;
    [self.view addSubview:menuPanel];

    // sidebar (96 wide)
    sidebar = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 96, 560)];
    sidebar.autoresizingMask = UIViewAutoresizingFlexibleHeight;
    sidebar.backgroundColor = TS_COL_PANEL2;
    [menuPanel addSubview:sidebar];
    UIView* sep = [[UIView alloc] initWithFrame:CGRectMake(95, 0, 1, 560)];
    sep.autoresizingMask = UIViewAutoresizingFlexibleHeight;
    sep.backgroundColor = TS_COL_BORDER;
    [sidebar addSubview:sep];

    UILabel* logo = [[UILabel alloc] init];
    logo.translatesAutoresizingMaskIntoConstraints = NO;
    logo.text = @"TSUNDE";
    logo.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightHeavy];
    logo.textColor = TS_COL_ACCENT;
    logo.textAlignment = NSTextAlignmentCenter;
    [sidebar addSubview:logo];
    UILabel* logoSub = [[UILabel alloc] init];
    logoSub.translatesAutoresizingMaskIntoConstraints = NO;
    logoSub.text = @"MOD";
    logoSub.font = [UIFont systemFontOfSize:9.0 weight:UIFontWeightSemibold];
    logoSub.textColor = TS_COL_MUTED;
    logoSub.textAlignment = NSTextAlignmentCenter;
    [sidebar addSubview:logoSub];
    [NSLayoutConstraint activateConstraints:@[
        [logo.topAnchor constraintEqualToAnchor:sidebar.topAnchor constant:12],
        [logo.centerXAnchor constraintEqualToAnchor:sidebar.centerXAnchor],
        [logoSub.topAnchor constraintEqualToAnchor:logo.bottomAnchor constant:1],
        [logoSub.centerXAnchor constraintEqualToAnchor:sidebar.centerXAnchor],
    ]];

    UIStackView* navStack = [[UIStackView alloc] init];
    navStack.translatesAutoresizingMaskIntoConstraints = NO;
    navStack.axis = UILayoutConstraintAxisVertical;
    navStack.spacing = 4.0;
    navStack.alignment = UIStackViewAlignmentFill;
    [sidebar addSubview:navStack];
    NSString* glyphs[4] = {@"\u25CE", @"\u25C9", @"\u2726", @"\u26BF"};
    NSString* titles[4] = {@"Combat", @"Visuals", @"Misc", @"Config"};
    for (int i = 0; i < 4; ++i) {
        UIButton* b = [UIButton buttonWithType:UIButtonTypeCustom];
        b.translatesAutoresizingMaskIntoConstraints = NO;
        [b setTitle:[NSString stringWithFormat:@"%@  %@", glyphs[i], titles[i]] forState:UIControlStateNormal];
        [b setTitleColor:TS_COL_MUTED forState:UIControlStateNormal];
        b.titleLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
        b.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeft;
        b.contentEdgeInsets = UIEdgeInsetsMake(0, 12, 0, 4);
        b.backgroundColor = [UIColor clearColor];
        b.layer.cornerRadius = 9.0;
        b.tag = 100 + i;
        [b addTarget:self action:@selector(navTapped:) forControlEvents:UIControlEventTouchUpInside];
        [b.heightAnchor constraintEqualToConstant:38].active = YES;
        [navStack addArrangedSubview:b];
        navButtons[i] = b;
    }
    UILabel* keyHint = [[UILabel alloc] init];
    keyHint.translatesAutoresizingMaskIntoConstraints = NO;
    keyHint.text = @"INSERT\ntoggle";
    keyHint.numberOfLines = 2;
    keyHint.textAlignment = NSTextAlignmentCenter;
    keyHint.font = [UIFont systemFontOfSize:9.0];
    keyHint.textColor = TS_COL_MUTED;
    [sidebar addSubview:keyHint];
    [NSLayoutConstraint activateConstraints:@[
        [navStack.topAnchor constraintEqualToAnchor:logoSub.bottomAnchor constant:14],
        [navStack.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor constant:8],
        [navStack.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:-8],
        [keyHint.bottomAnchor constraintEqualToAnchor:sidebar.bottomAnchor constant:-10],
        [keyHint.centerXAnchor constraintEqualToAnchor:sidebar.centerXAnchor],
    ]];

    // main area right of sidebar
    mainArea = [[UIView alloc] initWithFrame:CGRectMake(96, 0, sw - margin * 2.0 - 96, 560)];
    mainArea.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [menuPanel addSubview:mainArea];

    headerTitle = [[UILabel alloc] init];
    headerTitle.translatesAutoresizingMaskIntoConstraints = NO;
    headerTitle.text = @"COMBAT";
    headerTitle.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightHeavy];
    headerTitle.textColor = TS_COL_TXT;
    [mainArea addSubview:headerTitle];
    headerWho = [[UILabel alloc] init];
    headerWho.translatesAutoresizingMaskIntoConstraints = NO;
    headerWho.font = [UIFont systemFontOfSize:10.0];
    headerWho.textColor = TS_COL_MUTED;
    headerWho.textAlignment = NSTextAlignmentRight;
    [mainArea addSubview:headerWho];
    UIView* hsep = [[UIView alloc] init];
    hsep.translatesAutoresizingMaskIntoConstraints = NO;
    hsep.backgroundColor = TS_COL_BORDER;
    [mainArea addSubview:hsep];
    [NSLayoutConstraint activateConstraints:@[
        [headerTitle.leadingAnchor constraintEqualToAnchor:mainArea.leadingAnchor constant:14],
        [headerTitle.topAnchor constraintEqualToAnchor:mainArea.topAnchor constant:12],
        [headerWho.trailingAnchor constraintEqualToAnchor:mainArea.trailingAnchor constant:-14],
        [headerWho.centerYAnchor constraintEqualToAnchor:headerTitle.centerYAnchor],
        [hsep.leadingAnchor constraintEqualToAnchor:mainArea.leadingAnchor],
        [hsep.trailingAnchor constraintEqualToAnchor:mainArea.trailingAnchor],
        [hsep.topAnchor constraintEqualToAnchor:mainArea.topAnchor constant:42],
        [hsep.heightAnchor constraintEqualToConstant:1],
    ]];

    scroll = [[UIScrollView alloc] initWithFrame:CGRectMake(0, 44, 240, 500)];
    scroll.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    scroll.alwaysBounceVertical = YES;
    scroll.showsVerticalScrollIndicator = NO;
    [mainArea addSubview:scroll];

    contentStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    contentStack.axis = UILayoutConstraintAxisVertical;
    contentStack.spacing = 6.0;
    contentStack.translatesAutoresizingMaskIntoConstraints = NO;
    [scroll addSubview:contentStack];
    [NSLayoutConstraint activateConstraints:@[
        [contentStack.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:4],
        [contentStack.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-12],
        [contentStack.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor],
        [contentStack.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor],
        [contentStack.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor],
    ]];

    builtTab = -1;
    builtLic = -1;
    builtInflight = -1;
    builtMenuOpen = -1;
    savedKey = @"";
    [self rebuildContent];

    link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (void)dealloc {
    [link invalidate];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    CGRect b = self.view.bounds;
    menuPanel.frame = CGRectMake(14, 70, b.size.width - 28, b.size.height - 70 - 14);
}

- (void)tick:(CADisplayLink*)l {
    (void)l;
    Runtime* rt = runtime();
    if (rt->lic_state != LIC_OK && rt->tab != 3) {
        rt->tab = 3;
    }
    for (int i = 0; i < 4; ++i) {
        navButtons[i].enabled = (rt->lic_state == LIC_OK) || (i == 3);
        BOOL active = (rt->tab == i);
        navButtons[i].backgroundColor = active ? TS_COL_ACCENT_S : [UIColor clearColor];
        [navButtons[i] setTitleColor:(active ? [UIColor whiteColor] : TS_COL_MUTED) forState:UIControlStateNormal];
    }
    headerTitle.text = [NSString stringWithUTF8String:kTabTitles[rt->tab < 0 || rt->tab > 3 ? 3 : rt->tab]];
    if (rt->lic_state == LIC_OK) {
        headerWho.text = @"user tsunde";
        headerWho.textColor = TS_COL_MUTED;
    } else {
        headerWho.text = @"status locked";
        headerWho.textColor = TS_COL_RED;
    }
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
        rt->menu_open = 1;
        [self rebuildContent];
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

- (void)navTapped:(UIButton*)b {
    Runtime* rt = runtime();
    int idx = (int)(b.tag - 100);
    if (rt->lic_state != LIC_OK && idx != 3) return;
    rt->tab = idx;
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
    UILabel* l = [self label:title size:10.0 color:TS_COL_ACCENT_D bold:YES];
    UIView* wrap = [[UIView alloc] init];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    [wrap addSubview:l];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor constant:14],
        [l.topAnchor constraintEqualToAnchor:wrap.topAnchor constant:10],
        [l.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor constant:-2],
        [wrap.heightAnchor constraintEqualToConstant:30],
    ]];
    [contentStack addArrangedSubview:wrap];
}

- (void)addSwitchRow:(int)fid title:(NSString*)title {
    Runtime* rt = runtime();
    UIView* row = [[UIView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:title size:13.0 color:TS_COL_TXT bold:NO];
    UISwitch* sw = [[UISwitch alloc] init];
    sw.translatesAutoresizingMaskIntoConstraints = NO;
    sw.onTintColor = TS_COL_ACCENT;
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
        [row.heightAnchor constraintEqualToConstant:38],
    ]];
    [contentStack addArrangedSubview:row];
}

- (void)addSliderRow:(int)tag title:(NSString*)title min:(float)mn max:(float)mx value:(float)val {
    UIView* row = [[UIView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:title size:13.0 color:TS_COL_TXT bold:NO];
    UILabel* v = [self label:[NSString stringWithFormat:@"%.0f", val] size:12.0
                        color:TS_COL_ACCENT_D bold:YES];
    v.tag = 2000 + tag;
    UISlider* sl = [[UISlider alloc] init];
    sl.translatesAutoresizingMaskIntoConstraints = NO;
    sl.minimumValue = mn;
    sl.maximumValue = mx;
    sl.value = val;
    sl.tag = tag;
    sl.minimumTrackTintColor = TS_COL_ACCENT;
    sl.maximumTrackTintColor = TS_COL_ROW;
    [sl addTarget:self action:@selector(sliderChanged:) forControlEvents:UIControlEventValueChanged];
    [row addSubview:l];
    [row addSubview:v];
    [row addSubview:sl];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:14],
        [l.topAnchor constraintEqualToAnchor:row.topAnchor constant:6],
        [v.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-14],
        [v.centerYAnchor constraintEqualToAnchor:l.centerYAnchor],
        [sl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:12],
        [sl.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-12],
        [sl.topAnchor constraintEqualToAnchor:l.bottomAnchor constant:2],
        [row.bottomAnchor constraintEqualToAnchor:sl.bottomAnchor constant:6],
    ]];
    [contentStack addArrangedSubview:row];
}

- (void)addNote:(NSString*)text color:(UIColor*)col {
    UIView* wrap = [[UIView alloc] init];
    wrap.translatesAutoresizingMaskIntoConstraints = NO;
    UILabel* l = [self label:text size:12.0 color:col bold:NO];
    [wrap addSubview:l];
    [NSLayoutConstraint activateConstraints:@[
        [l.leadingAnchor constraintEqualToAnchor:wrap.leadingAnchor constant:14],
        [l.trailingAnchor constraintEqualToAnchor:wrap.trailingAnchor constant:-14],
        [l.topAnchor constraintEqualToAnchor:wrap.topAnchor constant:5],
        [l.bottomAnchor constraintEqualToAnchor:wrap.bottomAnchor constant:-5],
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
        [self addSection:@"AIM ASSIST"];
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
                 color:TS_COL_MUTED];
    } else {
        [self addSection:@"LICENSE"];
        UIColor* col = (rt->lic_state == LIC_OK) ? TS_COL_GREEN : TS_COL_RED;
        [self addNote:ts_lic_state_text(rt->lic_state) color:col];
        if (rt->lic_info.message[0] != 0) {
            [self addNote:[NSString stringWithUTF8String:rt->lic_info.message] color:TS_COL_MUTED];
        }
        if (rt->lic_state == LIC_OK) {
            long long exp = (long long)rt->lic_info.expires_at;
            if (exp <= 0) exp = (long long)rt->lic.expires_at;
            NSDate* d = [NSDate dateWithTimeIntervalSince1970:(NSTimeInterval)exp];
            NSDateFormatter* f = [[NSDateFormatter alloc] init];
            f.dateFormat = @"yyyy-MM-dd HH:mm";
            [self addNote:[NSString stringWithFormat:@"Expires: %@", [f stringFromDate:d]]
                    color:TS_COL_TXT];
        } else {
            keyField = [[UITextField alloc] init];
            keyField.translatesAutoresizingMaskIntoConstraints = NO;
            keyField.placeholder = @"License key";
            keyField.text = savedKey;
            keyField.textColor = [UIColor whiteColor];
            keyField.backgroundColor = TS_COL_ROW;
            keyField.layer.cornerRadius = 8.0;
            keyField.autocapitalizationType = UITextAutocapitalizationTypeNone;
            keyField.autocorrectionType = UITextAutocorrectionTypeNo;
            keyField.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 36)];
            keyField.leftViewMode = UITextFieldViewModeAlways;
            [contentStack addArrangedSubview:keyField];
            [keyField.heightAnchor constraintEqualToConstant:36].active = YES;

            UIButton* b = [UIButton buttonWithType:UIButtonTypeSystem];
            b.translatesAutoresizingMaskIntoConstraints = NO;
            [b setTitle:@"Activate" forState:UIControlStateNormal];
            [b setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
            b.titleLabel.font = [UIFont boldSystemFontOfSize:14.0];
            b.backgroundColor = TS_COL_ACCENT;
            b.layer.cornerRadius = 8.0;
            [b addTarget:self action:@selector(activateTapped) forControlEvents:UIControlEventTouchUpInside];
            [contentStack addArrangedSubview:b];
            [b.heightAnchor constraintEqualToConstant:38].active = YES;
        }
        [self addNote:@"Tsunde runs on your own license server."
                 color:TS_COL_MUTED];
        [self addSection:@"PROFILE"];
        [self addNote:@"config.json · saved on change" color:TS_COL_MUTED];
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
