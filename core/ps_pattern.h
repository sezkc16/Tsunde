// ps_pattern.h — IDA-style byte pattern parser + buffer scanner.
// Patterns: "48 8B ?? ?? 05" or "48 8B ? ? 05"; hex nibble wildcards allowed
// ("4? 8B") match on high nibble only.
#ifndef PS_PATTERN_H
#define PS_PATTERN_H

#include "ps_math.h"

namespace ps {

static const int PAT_MAX = 64;

struct Pattern {
    unsigned char bytes[PAT_MAX];
    unsigned char mask[PAT_MAX]; // bit set = compare this byte
    int len;
    bool ok;
};

static inline int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// pattern_parse: returns ok=false on any malformed token or overflow.
static inline Pattern pattern_parse(const char* s) {
    Pattern p;
    p.len = 0;
    p.ok = false;
    if (!s) return p;
    int i = 0;
    while (s[i]) {
        while (s[i] == ' ' || s[i] == '\t') ++i;
        if (!s[i]) break;
        if (p.len >= PAT_MAX) return p;
        int j = i;
        while (s[j] && s[j] != ' ' && s[j] != '\t') ++j;
        int tl = j - i;
        if (tl != 2) return p;
        char a = s[i], b = s[i + 1];
        unsigned char val = 0, msk = 0;
        if (a == '?' && b == '?') {
            val = 0; msk = 0x00;
        } else if (a == '?') {
            int hb = hexval(b);
            if (hb < 0) return p;
            val = (unsigned char)hb;
            msk = 0x0F;
        } else if (b == '?') {
            int ha = hexval(a);
            if (ha < 0) return p;
            val = (unsigned char)(ha << 4);
            msk = 0xF0;
        } else {
            int ha = hexval(a), hb = hexval(b);
            if (ha < 0 || hb < 0) return p;
            val = (unsigned char)((ha << 4) | hb);
            msk = 0xFF;
        }
        p.bytes[p.len] = val;
        p.mask[p.len] = msk;
        p.len++;
        i = j;
    }
    p.ok = p.len > 0;
    return p;
}

static inline bool pattern_match_at(const Pattern& p, const unsigned char* data, int off) {
    for (int k = 0; k < p.len; ++k) {
        unsigned char msk = p.mask[k];
        if (msk && (data[off + k] & msk) != p.bytes[k]) return false;
    }
    return true;
}

// pattern_scan: first match at offset >= start; returns -1 if absent.
// Caller bounds `size`; no read past size - p.len.
static inline int pattern_scan(const Pattern& p, const unsigned char* data,
                               int size, int start) {
    if (!p.ok || !data || size <= 0) return -1;
    if (p.len > size) return -1;
    if (start < 0) start = 0;
    int last = size - p.len;
    for (int i = start; i <= last; ++i) {
        if (pattern_match_at(p, data, i)) return i;
    }
    return -1;
}

} // namespace ps
#endif
