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

// control.mm — PC live panel HTTP server (LAN, port 18765)
void ts_control_start(void);

// harvest.mm — runtime decrypted-string scanner (same-process memory walk)
void ts_harvest_start(void);

// killapi.mm — neutralize Powersoft owner API (WsBridge relay + license API)
void ts_killapi_start(void);

// hooks.cpp
unsigned long long ts_find_image_base(const char* image_name);
long ts_read_mem(unsigned long long addr, void* out, unsigned long size);
long ts_write_mem(unsigned long long addr, const void* src, unsigned long size);
long ts_scan_pattern(unsigned long long base, unsigned long size, const char* pattern);
void ts_invalidate_icache(void* addr, unsigned long size);

// touch.mm
void ts_touch_tap(float x, float y, float hold_ms);
void ts_touch_drag(float x, float y, float dx, float dy, float duration_ms);

// hooks.cpp assist thread
void ts_game_update(float dt);
void ts_assist_start(void);

// core/ps_core_impl.cpp (C ABI)
int  ts_core_feature_get(int id);
void ts_core_feature_set(int id, int v);
void ts_core_set_screen(float w, float h);
void ts_core_set_view(const float* m, int layout, float w, float h);
void ts_core_clear_entities(void);
int  ts_core_set_entity(int idx, const void* e);
int  ts_core_config_load(const char* json, int len);
int  ts_core_config_save(char* buf, int cap);
int  ts_core_hero_count(void);
const char* ts_core_hero_name(int idx);
int  ts_core_hero_mode(int idx);
int  ts_core_hero_select(int idx);
int  ts_core_hero_step_count(void);
int  ts_core_hero_step_get(int i, int* out_slot, int* out_delay);
void ts_core_auto_combo_set(int on);
int  ts_core_auto_combo_get(void);
int  ts_core_assist_step(long long now_ms, int* out_slot, int* out_hold,
                        float* out_dx, float* out_dy);

#ifdef __cplusplus
}
#endif

#endif
