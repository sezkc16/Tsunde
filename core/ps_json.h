// ps_json.h — minimal flat-object JSON reader/writer (freestanding, no libc).
// Supports: {"key": value, ...} where value = string | number | true | false | null.
// Nested objects/arrays are skipped as opaque spans (value_type = RAW).
#ifndef PS_JSON_H
#define PS_JSON_H

#include "ps_math.h"

namespace ps {

static const int JSON_MAX_KEYS = 32;
static const int JSON_KEY_LEN = 32;
static const int JSON_STR_LEN = 160;

enum JsonType { JSON_NONE = 0, JSON_STR, JSON_NUM, JSON_BOOL, JSON_NULL, JSON_RAW };

struct JsonKV {
    char key[JSON_KEY_LEN];
    char str[JSON_STR_LEN];
    double num;
    int  type;   // JsonType
    int  bval;
};

struct JsonObj {
    JsonKV kv[JSON_MAX_KEYS];
    int n;
};

static inline int str_len(const char* s) {
    int n = 0;
    while (s && s[n]) ++n;
    return n;
}

static inline bool str_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static inline void str_copy(char* dst, const char* src, int cap) {
    int i = 0;
    if (!src) { if (cap > 0) dst[0] = 0; return; }
    while (src[i] && i < cap - 1) { dst[i] = src[i]; ++i; }
    if (cap > 0) dst[i] = 0;
}

struct JsonCursor { const char* s; int n; int i; };

static inline void j_ws(JsonCursor& c) {
    while (c.i < c.n) {
        char ch = c.s[c.i];
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') ++c.i;
        else break;
    }
}

static inline bool j_expect(JsonCursor& c, char ch) {
    j_ws(c);
    if (c.i < c.n && c.s[c.i] == ch) { ++c.i; return true; }
    return false;
}

static inline bool j_string(JsonCursor& c, char* out, int cap) {
    j_ws(c);
    if (c.i >= c.n || c.s[c.i] != '"') return false;
    ++c.i;
    int o = 0;
    while (c.i < c.n) {
        char ch = c.s[c.i++];
        if (ch == '"') { if (out) out[o < cap ? o : cap - 1] = 0; return true; }
        if (ch == '\\') {
            if (c.i >= c.n) return false;
            char e = c.s[c.i++];
            if (e == 'n') ch = '\n';
            else if (e == 't') ch = '\t';
            else if (e == 'r') ch = '\r';
            else if (e == 'u') {
                // skip 4 hex digits; keep a '?' placeholder
                for (int k = 0; k < 4 && c.i < c.n; ++k) ++c.i;
                ch = '?';
            } else ch = e;
        }
        if (out && o < cap - 1) out[o++] = ch;
    }
    return false;
}

static inline bool j_number(JsonCursor& c, double* out) {
    j_ws(c);
    int start = c.i;
    bool neg = false, any = false;
    if (c.i < c.n && c.s[c.i] == '-') { neg = true; ++c.i; }
    double v = 0.0;
    while (c.i < c.n && c.s[c.i] >= '0' && c.s[c.i] <= '9') {
        v = v * 10.0 + (c.s[c.i] - '0');
        ++c.i; any = true;
    }
    if (c.i < c.n && c.s[c.i] == '.') {
        ++c.i;
        double frac = 0.1;
        while (c.i < c.n && c.s[c.i] >= '0' && c.s[c.i] <= '9') {
            v += (c.s[c.i] - '0') * frac;
            frac *= 0.1; ++c.i; any = true;
        }
    }
    if (!any) { c.i = start; return false; }
    if (c.i < c.n && (c.s[c.i] == 'e' || c.s[c.i] == 'E')) {
        ++c.i;
        int es = 1;
        if (c.i < c.n && (c.s[c.i] == '+' || c.s[c.i] == '-')) {
            if (c.s[c.i] == '-') es = -1;
            ++c.i;
        }
        int ev = 0;
        while (c.i < c.n && c.s[c.i] >= '0' && c.s[c.i] <= '9') {
            ev = ev * 10 + (c.s[c.i] - '0'); ++c.i;
        }
        while (ev-- > 0) v *= (es > 0 ? 10.0 : 0.1);
    }
    if (out) *out = neg ? -v : v;
    return true;
}

static inline bool j_skip_value(JsonCursor& c);

static inline bool j_skip_container(JsonCursor& c, char open, char close) {
    j_ws(c);
    if (c.i >= c.n || c.s[c.i] != open) return false;
    ++c.i;
    int depth = 1;
    while (c.i < c.n && depth > 0) {
        char ch = c.s[c.i++];
        if (ch == '"') {
            while (c.i < c.n) {
                char q = c.s[c.i++];
                if (q == '\\') { if (c.i < c.n) ++c.i; continue; }
                if (q == '"') break;
            }
        } else if (ch == open) ++depth;
        else if (ch == close) --depth;
    }
    return depth == 0;
}

static inline bool j_skip_value(JsonCursor& c) {
    j_ws(c);
    if (c.i >= c.n) return false;
    char ch = c.s[c.i];
    if (ch == '"') return j_string(c, 0, 0);
    if (ch == '{') return j_skip_container(c, '{', '}');
    if (ch == '[') return j_skip_container(c, '[', ']');
    if (ch == 't') {
        if (c.n - c.i >= 4 && c.s[c.i+1]=='r' && c.s[c.i+2]=='u' && c.s[c.i+3]=='e') { c.i += 4; return true; }
        return false;
    }
    if (ch == 'f') {
        if (c.n - c.i >= 5 && c.s[c.i+1]=='a' && c.s[c.i+2]=='l' && c.s[c.i+3]=='s' && c.s[c.i+4]=='e') { c.i += 5; return true; }
        return false;
    }
    if (ch == 'n') {
        if (c.n - c.i >= 4 && c.s[c.i+1]=='u' && c.s[c.i+2]=='l' && c.s[c.i+3]=='l') { c.i += 4; return true; }
        return false;
    }
    double tmp;
    return j_number(c, &tmp);
}

// json_parse_object: parses a top-level JSON object into flat key/value pairs.
static inline bool json_parse_object(const char* s, int n, JsonObj* obj) {
    if (!s || !obj || n <= 0) return false;
    obj->n = 0;
    JsonCursor c = {s, n, 0};
    if (!j_expect(c, '{')) return false;
    j_ws(c);
    if (c.i < c.n && c.s[c.i] == '}') { ++c.i; return true; }
    while (c.i < c.n) {
        char key[JSON_KEY_LEN];
        if (!j_string(c, key, JSON_KEY_LEN)) return false;
        if (!j_expect(c, ':')) return false;
        j_ws(c);
        if (c.i >= c.n) return false;
        char ch = c.s[c.i];
        JsonKV* slot = 0;
        if (obj->n < JSON_MAX_KEYS) {
            slot = &obj->kv[obj->n];
            str_copy(slot->key, key, JSON_KEY_LEN);
            slot->type = JSON_NONE;
            slot->str[0] = 0;
            slot->num = 0.0;
            slot->bval = 0;
        }
        if (ch == '"') {
            char val[JSON_STR_LEN];
            if (!j_string(c, val, JSON_STR_LEN)) return false;
            if (slot) { slot->type = JSON_STR; str_copy(slot->str, val, JSON_STR_LEN); }
        } else if (ch == 't' || ch == 'f') {
            int bv = (ch == 't');
            if (!j_skip_value(c)) return false;
            if (slot) { slot->type = JSON_BOOL; slot->bval = bv; }
        } else if (ch == 'n') {
            if (!j_skip_value(c)) return false;
            if (slot) { slot->type = JSON_NULL; }
        } else if (ch == '{' || ch == '[') {
            if (!j_skip_value(c)) return false;
            if (slot) { slot->type = JSON_RAW; }
        } else {
            double num;
            if (!j_number(c, &num)) return false;
            if (slot) { slot->type = JSON_NUM; slot->num = num; }
        }
        if (slot) obj->n++;
        j_ws(c);
        if (c.i < c.n && c.s[c.i] == ',') { ++c.i; continue; }
        if (c.i < c.n && c.s[c.i] == '}') { ++c.i; return true; }
        return false;
    }
    return false;
}

static inline const JsonKV* json_get(const JsonObj* o, const char* key) {
    if (!o) return 0;
    for (int i = 0; i < o->n; ++i)
        if (str_eq(o->kv[i].key, key)) return &o->kv[i];
    return 0;
}

static inline bool json_get_num(const JsonObj* o, const char* key, double* out) {
    const JsonKV* v = json_get(o, key);
    if (!v || v->type != JSON_NUM) return false;
    if (out) *out = v->num;
    return true;
}

static inline bool json_get_int(const JsonObj* o, const char* key, i64* out) {
    const JsonKV* v = json_get(o, key);
    if (!v || v->type != JSON_NUM) return false;
    if (out) *out = (i64)v->num;
    return true;
}

static inline bool json_get_bool(const JsonObj* o, const char* key, bool* out) {
    const JsonKV* v = json_get(o, key);
    if (!v || v->type != JSON_BOOL) return false;
    if (out) *out = v->bval != 0;
    return true;
}

static inline const char* json_get_str(const JsonObj* o, const char* key) {
    const JsonKV* v = json_get(o, key);
    if (!v || v->type != JSON_STR) return 0;
    return v->str;
}

// Writer: append-only into a caller buffer, always NUL-terminated.
struct JsonWriter {
    char* buf;
    int cap;
    int len;
    bool overflow;
};

static inline void jw_init(JsonWriter* w, char* buf, int cap) {
    w->buf = buf; w->cap = cap; w->len = 0; w->overflow = false;
    if (cap > 0) buf[0] = 0;
}
static inline void jw_ch(JsonWriter* w, char ch) {
    if (w->len < w->cap - 1) { w->buf[w->len++] = ch; w->buf[w->len] = 0; }
    else w->overflow = true;
}
static inline void jw_raw(JsonWriter* w, const char* s) {
    while (s && *s) jw_ch(w, *s++);
}
static inline void jw_escaped(JsonWriter* w, const char* s) {
    jw_ch(w, '"');
    while (s && *s) {
        char ch = *s++;
        if (ch == '"' || ch == '\\') { jw_ch(w, '\\'); jw_ch(w, ch); }
        else if (ch == '\n') jw_raw(w, "\\n");
        else if (ch == '\t') jw_raw(w, "\\t");
        else jw_ch(w, ch);
    }
    jw_ch(w, '"');
}
static inline void jw_key(JsonWriter* w, const char* key, bool first) {
    if (!first) jw_ch(w, ',');
    jw_escaped(w, key);
    jw_ch(w, ':');
}
static inline void jw_int(JsonWriter* w, i64 v) {
    char tmp[24];
    int t = 0;
    bool neg = v < 0;
    u64 uv = neg ? (u64)(-v) : (u64)v;
    if (uv == 0) tmp[t++] = '0';
    while (uv > 0) { tmp[t++] = (char)('0' + (uv % 10)); uv /= 10; }
    if (neg) jw_ch(w, '-');
    while (t > 0) jw_ch(w, tmp[--t]);
}
static inline void jw_bool(JsonWriter* w, bool v) { jw_raw(w, v ? "true" : "false"); }

} // namespace ps
#endif
