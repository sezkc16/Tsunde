// entry.mm — dylib constructor: boot license state, start overlay, log to Documents.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "ps_runtime.h"
#include "ts_api.h"

using namespace ps;

static void ts_log(const char* fmt, ...) {
    static FILE* fp = NULL;
    if (!fp) {
        NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
        NSString* path = (dirs.count > 0)
            ? [dirs[0] stringByAppendingPathComponent:@"tsunde.log"]
            : @"/tmp/tsunde.log";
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

__attribute__((constructor))
static void tsunde_ctor(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            Runtime* rt = runtime();
            ts_log("[tsunde] boot pid=%d", (int)getpid());
            ts_license_boot();
            ts_log("[tsunde] license state=%d", (int)rt->lic_state);
            if (rt->overlay_ready == 0) {
                ts_overlay_start();
                ts_log("[tsunde] overlay started ready=%d", rt->overlay_ready);
            }
            // BISECT: PC panel disabled (ts_control_start) until launch crash isolated.
            ts_log("[tsunde] pc panel disabled (bisect)");
            ts_harvest_start();
            ts_log("[tsunde] string harvester started");
            ts_killapi_start();
            ts_log("[tsunde] powersoft owner api kill armed");
        }
    });
}
