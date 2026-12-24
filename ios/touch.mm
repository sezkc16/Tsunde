// touch.mm — synthetic touch injection for aim drag + ability presses (iOS).
// Uses the private IOHIDEvent digitizer path (works inside the app process).
// No-op if the symbols are unavailable; callers never block on it.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <dlfcn.h>
#import <mach/mach_time.h>
#include <math.h>

extern "C" {
typedef void* IOHIDEventSystemClientRef;
typedef void* IOHIDEventRef;

// IOHIDEventCreateDigitizerFingerEvent(alloc, timeStamp, index, identity, eventMask,
//   buttonMask, x, y, z, tipPressure, twist, range, touch, options) -> 14 args
typedef IOHIDEventRef (*fn_CreateDigitizerFinger)(CFAllocatorRef, uint64_t, uint32_t, uint32_t,
                                                  uint32_t, uint8_t, CGFloat, CGFloat, CGFloat,
                                                  CGFloat, CGFloat, bool, bool, bool);
// IOHIDEventCreateDigitizerEvent(alloc, timeStamp, transducerType, index, identity,
//   eventMask, buttonMask, x, y, z, tipPressure, twist, range, touch, options) -> 15 args
typedef IOHIDEventRef (*fn_CreateDigitizer)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, uint32_t,
                                            uint32_t, uint8_t, CGFloat, CGFloat, CGFloat, CGFloat,
                                            CGFloat, bool, bool, bool);
typedef void (*fn_Dispatch)(IOHIDEventSystemClientRef, IOHIDEventRef);
typedef IOHIDEventSystemClientRef (*fn_ClientCreate)(CFAllocatorRef);
typedef void (*fn_Append)(IOHIDEventRef, IOHIDEventRef);
typedef void (*fn_SetInteger)(IOHIDEventRef, uint32_t, int64_t);
typedef void (*fn_SetDouble)(IOHIDEventRef, uint32_t, double);
typedef void (*fn_Release)(CFTypeRef);
}

static fn_CreateDigitizerFinger pFinger = NULL;
static fn_CreateDigitizer pDigitizer = NULL;
static fn_Dispatch pDispatch = NULL;
static fn_ClientCreate pClientCreate = NULL;
static fn_Append pAppend = NULL;
static fn_SetInteger pSetInt = NULL;
static fn_SetDouble pSetDouble = NULL;
static fn_Release pRelease = NULL;
static IOHIDEventSystemClientRef g_client = NULL;
static bool g_tried = false;

// HID event field constants (from IOHIDEventTypes.h)
static const uint32_t kHIDPageDigitizer = 0x000d;      // kHIDPage_Digitizer
static const uint32_t kHIDUsageTouchScreen = 0x0004;   // kHIDUsage_Dig_TouchScreen
static const uint32_t kHIDEventFieldDigitizerX = (kHIDPageDigitizer << 16) | 0x04;
static const uint32_t kHIDEventFieldDigitizerY = (kHIDPageDigitizer << 16) | 0x05;
static const uint32_t kHIDEventFieldIsDisplayIntegrated = 0x00000000 | (0x0c << 16) | 0x01;

static void touch_resolve(void) {
    if (g_tried) return;
    g_tried = true;
    void* h = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY);
    if (!h) return;
    pFinger = (fn_CreateDigitizerFinger)dlsym(h, "IOHIDEventCreateDigitizerFingerEvent");
    pDigitizer = (fn_CreateDigitizer)dlsym(h, "IOHIDEventCreateDigitizerEvent");
    pDispatch = (fn_Dispatch)dlsym(h, "IOHIDEventSystemClientDispatchEvent");
    pClientCreate = (fn_ClientCreate)dlsym(h, "IOHIDEventSystemClientCreate");
    pAppend = (fn_Append)dlsym(h, "IOHIDEventAppendEvent");
    pSetInt = (fn_SetInteger)dlsym(h, "IOHIDEventSetIntegerValue");
    pSetDouble = (fn_SetDouble)dlsym(h, "IOHIDEventSetFloatValue");
    pRelease = (fn_Release)dlsym(h, "CFRelease");
    if (pClientCreate && pDispatch && pFinger && pDigitizer) {
        g_client = pClientCreate(kCFAllocatorDefault);
    }
    (void)pSetInt;
    (void)pSetDouble;
    (void)kHIDEventFieldDigitizerX;
    (void)kHIDEventFieldDigitizerY;
    (void)kHIDEventFieldIsDisplayIntegrated;
}

static uint64_t ts_now_ns(void) {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) mach_timebase_info(&tb);
    return (uint64_t)((double)mach_absolute_time() * (double)tb.numer / (double)tb.denom);
}

static void ts_send_finger(bool down, uint32_t index, CGFloat x, CGFloat y) {
    touch_resolve();
    if (!g_client || !pDispatch || !pFinger || !pRelease) return;
    // finger event: allocator, timestamp(ns), index, identity, eventMask,
    // buttonMask, x, y, z, tipPressure, twist, range, touch, options
    IOHIDEventRef finger = pFinger(kCFAllocatorDefault, ts_now_ns(), index, index,
                                   0, down ? 1 : 0,
                                   x, y, 0.0, down ? 1.0 : 0.0, 0.0, true, true, false);
    if (!finger) return;
    IOHIDEventRef parent = pDigitizer(kCFAllocatorDefault, ts_now_ns(), kHIDUsageTouchScreen,
                                      0, 0, 0, 0, 0, 0, 0, 0, 0, false, true, false);
    if (parent) {
        if (pAppend) pAppend(parent, finger);
        pDispatch(g_client, parent);
        pRelease(parent);
    } else {
        pDispatch(g_client, finger);
    }
    pRelease(finger);
}

static uint32_t g_finger_index = 2; // avoid colliding with user's first two fingers

// ts_touch_tap: quick tap at screen point.
extern "C" void ts_touch_tap(float x, float y, float hold_ms) {
    uint32_t idx = g_finger_index;
    ts_send_finger(true, idx, x, y);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(hold_ms * 1000000.0)),
                   dispatch_get_main_queue(), ^{
        ts_send_finger(false, idx, x, y);
    });
}

// ts_touch_drag: move a held finger by (dx, dy) from current (x, y); releases at end.
extern "C" void ts_touch_drag(float x, float y, float dx, float dy, float duration_ms) {
    uint32_t idx = g_finger_index;
    ts_send_finger(true, idx, x, y);
    int steps = 6;
    for (int i = 1; i <= steps; ++i) {
        float t = (float)i / (float)steps;
        float nx = x + dx * t;
        float ny = y + dy * t;
        __block uint32_t bidx = idx;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(duration_ms * 1000000.0 * t)),
                       dispatch_get_main_queue(), ^{
            ts_send_finger(true, bidx, nx, ny);
            if (i == steps) ts_send_finger(false, bidx, nx, ny);
        });
    }
}
