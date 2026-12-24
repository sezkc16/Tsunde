// license.mm — client for our own license server (contract in core/ps_license.h).
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <string.h>

#include "ps_runtime.h"
#include "ts_api.h"

using namespace ps;

// FILL: point at your license server's validate endpoint.
#ifndef TS_LICENSE_URL
#define TS_LICENSE_URL "https://tsunde.example.invalid/api/validate"
#endif

// Dev unlock: 1 = menu opens without a license key (license server not wired yet).
// Flip to 0 (or build with -DTS_DEV_UNLOCK=0) when the server goes live.
#ifndef TS_DEV_UNLOCK
#define TS_DEV_UNLOCK 1
#endif

static NSString* ts_device_id(void) {
    NSUserDefaults* d = [NSUserDefaults standardUserDefaults];
    NSString* v = [d stringForKey:@"tsunde_device_id"];
    if (v.length == 0) {
        NSUUID* u = [[UIDevice currentDevice] identifierForVendor];
        v = u ? [u UUIDString] : [[NSUUID UUID] UUIDString];
        [d setObject:v forKey:@"tsunde_device_id"];
    }
    return v;
}

extern "C" void ts_license_boot(void) {
    Runtime* rt = runtime();
#if TS_DEV_UNLOCK
    rt->lic_state = LIC_OK;
    rt->lic_info.valid = true;
    rt->lic_info.expires_at = 0;
    str_copy(rt->lic_info.message, "dev unlock", JSON_STR_LEN);
    return;
#endif
    rt->lic_state = LIC_INVALID_KEY;
    NSString* cached = [[NSUserDefaults standardUserDefaults] stringForKey:@"tsunde_lic_cache"];
    if (cached.length > 0) {
        const char* s = [cached UTF8String];
        if (s && license_parse_cache(s, (int)strlen(s), &rt->lic)) {
            i64 now = (i64)[[NSDate date] timeIntervalSince1970];
            rt->lic_state = license_check_cache(&rt->lic, now);
            if (rt->lic_state == LIC_OK) {
                rt->lic_info.valid = true;
                rt->lic_info.expires_at = rt->lic.expires_at;
            }
        }
    }
}

extern "C" void ts_license_activate(const char* key_cstr) {
    Runtime* rt = runtime();
    if (rt->lic_inflight) return;
    NSString* key = (key_cstr && key_cstr[0]) ? [NSString stringWithUTF8String:key_cstr] : @"";
    NSString* dev = ts_device_id();
    if (key.length == 0) {
        rt->lic_state = LIC_INVALID_KEY;
        str_copy(rt->lic_info.message, "enter a license key", JSON_STR_LEN);
        return;
    }
    char body[512];
    int blen = license_build_request([dev UTF8String], [key UTF8String], body, sizeof(body));
    if (blen <= 0) {
        rt->lic_state = LIC_BAD_RESPONSE;
        str_copy(rt->lic_info.message, "bad request", JSON_STR_LEN);
        return;
    }
    NSURL* url = [NSURL URLWithString:@TS_LICENSE_URL];
    if (!url) {
        rt->lic_state = LIC_NET_ERROR;
        str_copy(rt->lic_info.message, "bad server url", JSON_STR_LEN);
        return;
    }
    NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = @"POST";
    [req setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
    [req setValue:@"ios" forHTTPHeaderField:@"X-Api-Client"];
    req.HTTPBody = [NSData dataWithBytes:body length:(NSUInteger)blen];
    req.timeoutInterval = 15.0;
    rt->lic_inflight = 1;
    str_copy(rt->lic_info.message, "contacting server...", JSON_STR_LEN);

    NSString* devCopy = [dev copy];
    NSString* keyCopy = [key copy];
    NSURLSessionDataTask* task = [[NSURLSession sharedSession]
        dataTaskWithRequest:req
        completionHandler:^(NSData* data, NSURLResponse* resp, NSError* err) {
          (void)resp;
          dispatch_async(dispatch_get_main_queue(), ^{
            Runtime* r = runtime();
            r->lic_inflight = 0;
            if (err || !data || data.length == 0) {
                r->lic_state = LIC_NET_ERROR;
                str_copy(r->lic_info.message, "network error", JSON_STR_LEN);
                return;
            }
            i64 now = (i64)[[NSDate date] timeIntervalSince1970];
            LicenseInfo info;
            LicenseState st = license_parse_response((const char*)data.bytes, (int)data.length, now, &info);
            r->lic_info = info;
            r->lic_state = st;
            if (st == LIC_OK) {
                license_accept(&r->lic, [devCopy UTF8String], [keyCopy UTF8String], info.expires_at);
                char cb[512];
                int cl = license_serialize_cache(&r->lic, cb, sizeof(cb));
                if (cl > 0) {
                    NSString* s = [[NSString alloc] initWithBytes:cb
                                                           length:(NSUInteger)cl
                                                         encoding:NSUTF8StringEncoding];
                    if (s) {
                        [[NSUserDefaults standardUserDefaults] setObject:s forKey:@"tsunde_lic_cache"];
                        [[NSUserDefaults standardUserDefaults] synchronize];
                    }
                }
            }
          });
        }];
    [task resume];
}
