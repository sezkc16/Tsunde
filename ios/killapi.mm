// killapi.mm — cut Powersoft's owner API at runtime (same process).
// Powersoft (when co-injected) phones home through:
//   - WsBridge (NSURLSessionWebSocketTask relay carrying battle_state JSON
//     with player ids) — signalConnectOnce starts it, pushFrame: sends.
//   - License API requests marked X-Api-Client / X-Api-Crypto headers.
// Static patching is impossible (OLLVM computed dispatch hides the connect
// code), so Tsunde swizzles at runtime:
//   WsBridge.signalConnectOnce -> no-op (never connects)
//   WsBridge.pushFrame:        -> no-op (frames never sent)
//   NSURLSession dataTask*     -> requests carrying X-Api-* headers are
//                                 redirected to 127.0.0.1:9 (dead end)
// Game traffic (no X-Api headers) passes through untouched.
#import <Foundation/Foundation.h>
#include <objc/runtime.h>
#include <string.h>

static void noop0(id self, SEL _cmd) { (void)self; (void)_cmd; }
static void noop1(id self, SEL _cmd, id arg) { (void)self; (void)_cmd; (void)arg; }

static bool is_owner_api(NSURLRequest* req) {
    if (!req) return false;
    NSDictionary* h = [req allHTTPHeaderFields];
    if (h[@"X-Api-Client"] || h[@"X-Api-Crypto"] || h[@"X-Enc-Kid"]) return true;
    NSURL* u = [req URL];
    NSString* p = [u path];
    if (p && ([p containsString:@"/api/validate"] || [p containsString:@"/api/license"])) return true;
    return false;
}

static NSURLRequest* dead_request(NSURLRequest* orig) {
    NSMutableURLRequest* r = [orig mutableCopy];
    r.URL = [NSURL URLWithString:@"http://127.0.0.1:9/"];
    return r;
}

@interface NSURLSession (TsundeKillAPI)
@end

@implementation NSURLSession (TsundeKillAPI)

- (NSURLSessionDataTask*)ts_dataTaskWithRequest:(NSURLRequest*)req
                              completionHandler:(void (^)(NSData*, NSURLResponse*, NSError*))handler {
    if (is_owner_api(req)) req = dead_request(req);
    return [self ts_dataTaskWithRequest:req completionHandler:handler];
}

- (NSURLSessionDataTask*)ts_dataTaskWithRequest:(NSURLRequest*)req {
    if (is_owner_api(req)) req = dead_request(req);
    return [self ts_dataTaskWithRequest:req];
}

@end

static void swizzle_instance(Class cls, SEL sel, IMP repl) {
    if (!cls || !sel) return;
    Method m = class_getInstanceMethod(cls, sel);
    if (m) method_setImplementation(m, repl);
}

extern "C" void ts_killapi_start(void) {
    // NSURLSession category swizzle (self-exchange inside category impls).
    Class sess = [NSURLSession class];
    if (sess) {
        SEL a = @selector(dataTaskWithRequest:completionHandler:);
        SEL b = @selector(ts_dataTaskWithRequest:completionHandler:);
        Method ma = class_getInstanceMethod(sess, a);
        Method mb = class_getInstanceMethod(sess, b);
        if (ma && mb) method_exchangeImplementations(ma, mb);
        SEL c = @selector(dataTaskWithRequest:);
        SEL d = @selector(ts_dataTaskWithRequest:);
        Method mc = class_getInstanceMethod(sess, c);
        Method md = class_getInstanceMethod(sess, d);
        if (mc && md) method_exchangeImplementations(mc, md);
    }
    // WsBridge (Powersoft class, resolved at runtime — absent = no-op).
    Class ws = objc_getClass("WsBridge");
    if (ws) {
        swizzle_instance(ws, @selector(signalConnectOnce), (IMP)noop0);
        swizzle_instance(ws, @selector(pushFrame:), (IMP)noop1);
    }
}
