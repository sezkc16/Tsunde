// ts_api.h — C entry points shared between ios/*.mm and ios/hooks.cpp.
#ifndef TS_API_H
#define TS_API_H

#ifdef __cplusplus
extern "C" {
#endif

// overlay.mm
void ts_overlay_start(void);

// license.mm
void ts_license_boot(void);
void ts_license_activate(const char* key);

// hooks.cpp
unsigned long long ts_find_image_base(const char* image_name);
long ts_read_mem(unsigned long long addr, void* out, unsigned long size);
long ts_write_mem(unsigned long long addr, const void* src, unsigned long size);
long ts_scan_pattern(unsigned long long base, unsigned long size, const char* pattern);
void ts_invalidate_icache(void* addr, unsigned long size);

#ifdef __cplusplus
}
#endif

#endif
