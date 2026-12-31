#include "web_logic.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 32;
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

int wl_form_get(const char *body, const char *key, char *out, size_t outlen)
{
    size_t klen = strlen(key);
    if (!outlen) return -2;
    out[0] = 0;
    for (const char *p = body; p && *p; p = strchr(p, '&'), p = p ? p + 1 : NULL) {
        if (strncmp(p, key, klen) || p[klen] != '=') continue;
        size_t n = 0;
        for (p += klen + 1; *p && *p != '&'; p++) {
            int c = (unsigned char)*p;
            if (c == '+') c = ' ';
            else if (c == '%') {
                int h = hexv(p[1]), l = h < 0 ? -1 : hexv(p[2]);
                if (l < 0) goto bad;
                c = h * 16 + l;
                p += 2;
                if (!c) goto bad;
            }
            if (n + 1 >= outlen) goto bad;
            out[n++] = (char)c;
        }
        out[n] = 0;
        return (int)n;
    }
    return -1;
bad:
    out[0] = 0;
    return -2;
}

bool wl_int(const char *s, int lo, int hi, int *out)
{
    bool neg = *s == '-';
    long v = 0;
    int digits = 0;
    for (s += neg; *s; s++, digits++) {
        if (*s < '0' || *s > '9' || digits >= 7) return false;
        v = v * 10 + (*s - '0');
    }
    if (neg) v = -v;
    if (!digits || v < lo || v > hi) return false;
    *out = (int)v;
    return true;
}

bool wl_ipv4(const char *s, uint8_t ip[4])
{
    uint8_t r[4];
    for (int i = 0; i < 4; i++) {
        int v = 0, n = 0;
        while (*s >= '0' && *s <= '9' && n < 4) { v = v * 10 + (*s++ - '0'); n++; }
        if (!n || n > 3 || v > 255) return false;
        r[i] = (uint8_t)v;
        if (i < 3 && *s++ != '.') return false;
    }
    if (*s || r[0] == 0 || r[0] >= 224) return false;   /* 0.x und Multicast/Broadcast sind kein Broker */
    memcpy(ip, r, 4);
    return true;
}

static bool printable(const char *s)
{
    for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127) return false;
    return true;
}

bool wl_ssid_ok(const char *s) { size_t n = strlen(s); return n >= 1 && n <= 32 && printable(s); }

bool wl_wifipass_ok(const char *s)
{
    size_t n = strlen(s);
    if (!n) return true;
    if (n == 64) { for (; *s; s++) if (hexv(*s) < 0) return false; return true; }
    return n >= 8 && n <= 63 && printable(s);
}

bool wl_pin_ok(const char *s) { size_t n = strlen(s); return n >= 8 && n <= 32 && printable(s); }
bool wl_sfkey_ok(const char *s) { return strlen(s) == 16 && printable(s); }

bool wl_date_ok(int y, int mo, int d, int h, int mi, int s)
{
    static const int len[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (y < 2024 || y > 2099 || mo < 1 || mo > 12) return false;
    int leap = mo == 2 && y % 4 == 0;                   /* reicht fuer 2024..2099 */
    return d >= 1 && d <= len[mo - 1] + leap && h >= 0 && h < 24 && mi >= 0 && mi < 60 && s >= 0 && s < 60;
}

#define IN(v, lo, hi) ((v) >= (lo) && (v) <= (hi))

static bool value_ok(int src, int v)
{
    if (src == WEB_SRC_TEMP) return IN(v, -200, 600);
    if (src == WEB_SRC_RH) return IN(v, 0, 1000);
    return src == WEB_SRC_VPD && IN(v, 0, 999);
}

bool wl_mode_ok(const web_mode_t *m)
{
    return IN(m->mode, 0, WEB_MODE_COUNT - 1) && IN(m->on_level, 0, 10) && IN(m->off_level, 0, 10)
        && value_ok(WEB_SRC_TEMP, m->temp_lo) && value_ok(WEB_SRC_TEMP, m->temp_hi) && m->temp_lo <= m->temp_hi
        && value_ok(WEB_SRC_RH, m->rh_lo) && value_ok(WEB_SRC_RH, m->rh_hi) && m->rh_lo <= m->rh_hi
        && value_ok(WEB_SRC_VPD, m->vpd_lo) && value_ok(WEB_SRC_VPD, m->vpd_hi) && m->vpd_lo <= m->vpd_hi
        && IN(m->timer_min, 1, 1440) && IN(m->cycle_on_min, 1, 1440) && IN(m->cycle_off_min, 1, 1440)
        && IN(m->sched_on_min, 0, 1439) && IN(m->sched_off_min, 0, 1439);
}

bool wl_rule_ok(const web_rule_t *r)
{
    if (!r->used) return true;
    return IN(r->port, 1, 8) && value_ok(r->source, r->value) && IN(r->level, 0, 10)
        && IN(r->from_min, 0, 1439) && IN(r->to_min, 0, 1439);
}

bool wl_ct_equal(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    uint8_t d = 0;
    while (n--) d |= *x++ ^ *y++;
    return d == 0;
}

bool wl_host_is(const char *host, const uint8_t ip[4])
{
    char a[24], b[28];
    snprintf(a, sizeof a, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    snprintf(b, sizeof b, "%s:80", a);
    return ip[0] && (!strcmp(host, a) || !strcmp(host, b));
}

bool wl_limit_allowed(const wl_limit_t *l, int64_t now_ms) { return now_ms >= l->locked_until_ms; }

void wl_limit_result(wl_limit_t *l, bool ok, int64_t now_ms)
{
    if (ok) { l->fails = 0; l->locked_until_ms = 0; return; }
    if (l->fails < 20) l->fails++;
    if (l->fails >= 5) {                                 /* 30 s, verdoppelnd, hoechstens 15 min */
        int shift = l->fails - 5 < 5 ? l->fails - 5 : 5;
        int64_t wait = (int64_t)30000 << shift;
        l->locked_until_ms = now_ms + (wait > 900000 ? 900000 : wait);
    }
}

void wl_printf(wl_out_t *o, const char *fmt, ...)
{
    if (o->overflow) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->buf + o->len, o->cap - o->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= o->cap - o->len) o->overflow = true;
    else o->len += (size_t)n;
}

void wl_json_str(wl_out_t *o, const char *s)
{
    wl_printf(o, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') wl_printf(o, "\\%c", c);
        else if (c < 32 || c == '<') wl_printf(o, "\\u%04x", c);
        else wl_printf(o, "%c", c);
    }
    wl_printf(o, "\"");
}

size_t wl_dns_reply(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap, const uint8_t ip[4])
{
    if (qlen < 17 || (q[2] & 0xF8) || q[4] || q[5] != 1) return 0;   /* nur Anfrage, Opcode 0, eine Frage */
    size_t p = 12;
    while (p < qlen && q[p]) {
        if (q[p] > 63) return 0;
        p += q[p] + 1;
    }
    if (p + 5 > qlen) return 0;
    size_t end = p + 5;                                  /* Null + Typ + Klasse */
    bool a = q[p + 1] == 0 && q[p + 2] == 1 && q[p + 3] == 0 && q[p + 4] == 1;
    size_t total = end + (a ? 16 : 0);
    if (end > 12 + 255 + 4 || total > cap) return 0;
    memcpy(out, q, end);
    out[2] = 0x84 | (q[2] & 1);
    out[3] = 0;
    out[6] = 0; out[7] = a;
    memset(out + 8, 0, 4);
    if (a) {
        const uint8_t rr[16] = { 0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 0, 0, 4, ip[0], ip[1], ip[2], ip[3] };
        memcpy(out + end, rr, sizeof rr);
    }
    return total;
}
