// ps_license.h — client-side license state machine for our own server.
// Wire contract (POST {base}/validate):
//   req : {"device_id":"...","license_key":"..."}
//   resp: {"valid":true,"expires_at":1767225600,"duration_days":30,"sig":"..."}
// Client trusts the server response only over TLS; `sig` must be non-empty.
// Offline: last accepted expires_at is cached and honoured until it passes.
#ifndef PS_LICENSE_H
#define PS_LICENSE_H

#include "ps_json.h"

namespace ps {

enum LicenseState {
    LIC_OK = 0,
    LIC_INVALID_KEY,     // server said valid:false
    LIC_EXPIRED,         // expires_at <= now
    LIC_BAD_RESPONSE,    // malformed / missing fields / empty sig
    LIC_NET_ERROR,       // no response; callers may fall back to cache
};

struct LicenseInfo {
    bool   valid;
    i64    expires_at;
    int    duration_days;
    char   sig[JSON_STR_LEN];
    char   message[JSON_STR_LEN];
};

struct LicenseCache {
    bool has_key;
    char device_id[JSON_STR_LEN];
    char license_key[JSON_STR_LEN];
    i64  expires_at;
};

// license_parse_response: validates shape and expiry against `now`.
static inline LicenseState license_parse_response(const char* body, int len,
                                                  i64 now, LicenseInfo* out) {
    if (out) {
        out->valid = false;
        out->expires_at = 0;
        out->duration_days = 0;
        out->sig[0] = 0;
        out->message[0] = 0;
    }
    JsonObj o;
    if (!json_parse_object(body, len, &o)) return LIC_BAD_RESPONSE;
    const char* msg = json_get_str(&o, "message");
    if (out && msg) str_copy(out->message, msg, JSON_STR_LEN);
    bool valid = false;
    if (!json_get_bool(&o, "valid", &valid)) return LIC_BAD_RESPONSE;
    if (out) out->valid = valid;
    if (!valid) return LIC_INVALID_KEY;
    i64 exp = 0;
    double dd = 0.0;
    const char* sig = json_get_str(&o, "sig");
    if (!json_get_int(&o, "expires_at", &exp)) return LIC_BAD_RESPONSE;
    if (!json_get_num(&o, "duration_days", &dd)) return LIC_BAD_RESPONSE;
    if (!sig || sig[0] == 0) return LIC_BAD_RESPONSE;
    if (out) {
        out->expires_at = exp;
        out->duration_days = (int)dd;
        str_copy(out->sig, sig, JSON_STR_LEN);
    }
    if (exp <= now) return LIC_EXPIRED;
    return LIC_OK;
}

// license_check_cache: offline fallback. OK only if a cached key exists and
// its last server-confirmed expiry has not passed.
static inline LicenseState license_check_cache(const LicenseCache* c, i64 now) {
    if (!c || !c->has_key || c->license_key[0] == 0 || c->expires_at <= 0)
        return LIC_INVALID_KEY;
    if (c->expires_at <= now) return LIC_EXPIRED;
    return LIC_OK;
}

// license_accept: called after LIC_OK to persist the confirmed expiry.
static inline void license_accept(LicenseCache* c, const char* device_id,
                                  const char* license_key, i64 expires_at) {
    if (!c) return;
    c->has_key = true;
    str_copy(c->device_id, device_id, JSON_STR_LEN);
    str_copy(c->license_key, license_key, JSON_STR_LEN);
    c->expires_at = expires_at;
}

// license_build_request: body for the POST to {base}/validate.
static inline int license_build_request(const char* device_id, const char* key,
                                        char* buf, int cap) {
    if (!buf || cap <= 0) return -1;
    JsonWriter w;
    jw_init(&w, buf, cap);
    jw_ch(&w, '{');
    jw_key(&w, "device_id", true);   jw_escaped(&w, device_id ? device_id : "");
    jw_key(&w, "license_key", false); jw_escaped(&w, key ? key : "");
    jw_ch(&w, '}');
    return w.overflow ? -1 : w.len;
}

// license_serialize_cache / license_parse_cache: on-disk cache round trip.
static inline int license_serialize_cache(const LicenseCache* c, char* buf, int cap) {
    if (!c || !buf || cap <= 0) return -1;
    JsonWriter w;
    jw_init(&w, buf, cap);
    jw_ch(&w, '{');
    jw_key(&w, "has_key", true);     jw_bool(&w, c->has_key);
    jw_key(&w, "device_id", false);  jw_escaped(&w, c->device_id);
    jw_key(&w, "license_key", false); jw_escaped(&w, c->license_key);
    jw_key(&w, "expires_at", false); jw_int(&w, c->expires_at);
    jw_ch(&w, '}');
    return w.overflow ? -1 : w.len;
}

static inline bool license_parse_cache(const char* json, int len, LicenseCache* c) {
    if (!c) return false;
    JsonObj o;
    if (!json_parse_object(json, len, &o)) { c->has_key = false; c->expires_at = 0; return false; }
    bool hk = false; i64 exp = 0;
    const char* dev = json_get_str(&o, "device_id");
    const char* key = json_get_str(&o, "license_key");
    if (!json_get_bool(&o, "has_key", &hk) || !json_get_int(&o, "expires_at", &exp)) {
        c->has_key = false; c->expires_at = 0; return false;
    }
    c->has_key = hk;
    c->expires_at = exp;
    str_copy(c->device_id, dev ? dev : "", JSON_STR_LEN);
    str_copy(c->license_key, key ? key : "", JSON_STR_LEN);
    return true;
}

} // namespace ps
#endif
