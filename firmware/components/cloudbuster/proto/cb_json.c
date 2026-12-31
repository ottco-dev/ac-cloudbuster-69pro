#include "cb_json.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEPTH 16

static const char *ws(const char *p, const char *e) {
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *str(const char *p, const char *e) {   /* p zeigt auf " */
    for (p++; p < e; p++) {
        if (*p == '\\') p++;
        else if (*p == '"') return p + 1;
        else if ((unsigned char)*p < 0x20) return NULL;
    }
    return NULL;
}

static const char *skip(const char *p, const char *e, int depth) {
    if (p >= e || depth > DEPTH) return NULL;
    if (*p == '"') return str(p, e);
    if (*p == '{' || *p == '[') {
        bool obj = *p == '{';
        char close = obj ? '}' : ']';
        p = ws(p + 1, e);
        if (p < e && *p == close) return p + 1;
        while (p < e) {
            if (obj) {
                if (*p != '"' || !(p = str(p, e))) return NULL;
                p = ws(p, e);
                if (p >= e || *p != ':') return NULL;
                p = ws(p + 1, e);
            }
            if (!(p = skip(p, e, depth + 1))) return NULL;
            p = ws(p, e);
            if (p >= e) return NULL;
            if (*p == close) return p + 1;
            if (*p != ',') return NULL;
            p = ws(p + 1, e);
        }
        return NULL;
    }
    static const char *const words[] = {"true", "false", "null"};
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(words[i]);
        if ((size_t)(e - p) >= n && !memcmp(p, words[i], n)) return p + n;
    }
    const char *q = p;
    if (*q == '-') q++;
    if (q >= e || *q < '0' || *q > '9') return NULL;
    while (q < e && *q && strchr("0123456789.eE+-", *q)) q++;
    return q;
}

cbj_t cbj_prefix(const char *s, size_t n) {
    const char *e = s + n, *p = ws(s, e), *q = skip(p, e, 0);
    return q ? (cbj_t){p, (size_t)(q - p)} : (cbj_t){NULL, 0};
}

cbj_t cbj_parse(const char *s, size_t n) {
    cbj_t v = cbj_prefix(s, n);
    if (v.p && ws(v.p + v.n, s + n) != s + n) v = (cbj_t){NULL, 0};
    return v;
}

bool cbj_is_obj(cbj_t v) { return v.p && v.n >= 2 && *v.p == '{'; }

bool cbj_iter(cbj_t v, cbj_iter_t *it) {
    if (!v.p || v.n < 2 || (*v.p != '{' && *v.p != '[')) return false;
    it->object = *v.p == '{';
    it->end = v.p + v.n - 1;
    it->p = ws(v.p + 1, it->end);
    return true;
}

/* Der Wert wurde schon geprueft, hier wird nur noch gelaufen. */
bool cbj_next(cbj_iter_t *it, cbj_t *key, cbj_t *val) {
    const char *p = it->p, *e = it->end, *q;
    if (p >= e) return false;
    if (it->object) {
        if (!(q = str(p, e))) return false;
        if (key) *key = (cbj_t){p, (size_t)(q - p)};
        p = ws(q, e);
        p = ws(p + 1, e);
    }
    if (!(q = skip(p, e, 0))) return false;
    *val = (cbj_t){p, (size_t)(q - p)};
    p = ws(q, e);
    if (p < e && *p == ',') p = ws(p + 1, e);
    it->p = p;
    return true;
}

bool cbj_eq(cbj_t v, const char *s) {
    size_t n = strlen(s);
    return v.p && v.n == n + 2 && *v.p == '"' && !memcmp(v.p + 1, s, n);
}

cbj_t cbj_get(cbj_t obj, const char *key) {
    cbj_iter_t it;
    cbj_t k, v, found = {NULL, 0};
    if (!cbj_is_obj(obj) || !cbj_iter(obj, &it)) return found;
    while (cbj_next(&it, &k, &v)) if (cbj_eq(k, key)) found = v;   /* letzter gewinnt */
    return found;
}

bool cbj_nonempty(cbj_t v) {
    if (!v.p) return false;
    if (*v.p == '{' || *v.p == '[') return ws(v.p + 1, v.p + v.n) < v.p + v.n - 1;
    if (*v.p == '"') return v.n > 2;
    if (*v.p == 't') return true;
    if (*v.p == 'f' || *v.p == 'n') return false;
    double d;
    return cbj_number(v, &d) && d != 0;
}

bool cbj_text(cbj_t v, char *out, size_t cap) {
    if (!v.p) return false;
    const char *p = v.p;
    size_t n = v.n;
    if (*p == '"') { p++; n -= 2; }
    else if (*p != '-' && (*p < '0' || *p > '9')) return false;
    if (n >= cap) return false;
    memcpy(out, p, n);
    out[n] = 0;
    return true;
}

bool cbj_number(cbj_t v, double *out) {
    char b[40], *end;
    if (!cbj_text(v, b, sizeof b) || !b[0]) return false;
    double d = strtod(b, &end);
    while (*end == ' ') end++;
    if (end == b || *end || !isfinite(d)) return false;
    *out = d;
    return true;
}

bool cbj_compact(cbj_t v, char *out, size_t cap, size_t *len) {
    bool in = false;
    for (size_t i = 0; i < v.n; i++) {
        char c = v.p[i];
        if (!in && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) continue;
        if (*len + 3 > cap) return false;
        out[(*len)++] = c;
        if (in && c == '\\' && i + 1 < v.n) out[(*len)++] = v.p[++i];
        else if (c == '"') in = !in;
    }
    out[*len] = 0;
    return true;
}
