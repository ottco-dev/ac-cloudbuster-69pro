#include "cb_dimbox.h"
#include <stdio.h>
#include <string.h>

/* Zeiger hinter das erste Vorkommen von s ab p */
static const uint8_t *after(const uint8_t *p, const uint8_t *e, const char *s) {
    size_t n = strlen(s);
    for (; p && (size_t)(e - p) >= n; p++) if (!memcmp(p, s, n)) return p + n;
    return NULL;
}

static void field(const uint8_t *p, const uint8_t *e, const char *mark, char *out, size_t cap) {
    out[0] = 0;
    const uint8_t *v = after(p, e, mark);
    if (!v) return;
    size_t n = 0;
    while (v + n < e && v[n] != '"') n++;
    if (v + n == e || n >= cap) return;
    memcpy(out, v, n);
    out[n] = 0;
}

static const uint8_t *integer(const uint8_t *p, const uint8_t *e, int *out) {
    const uint8_t *s = p;
    long v = 0;
    while (p < e && *p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); if (v > 100000) v = 100000; }
    *out = (int)v;
    return p == s ? NULL : p;
}

static const uint8_t *literal(const uint8_t *p, const uint8_t *e, const char *s) {
    size_t n = strlen(s);
    return p && (size_t)(e - p) >= n && !memcmp(p, s, n) ? p + n : NULL;
}

bool cb_dimbox_match(const char *name, const uint8_t *mfg, size_t n, char hw[13]) {
    if (strcmp(name, "MH-DIMBOX")) return false;
    hw[0] = 0;
    if (n >= 11 && mfg[0] == 0xFF && mfg[1] == 0xFF)
        for (int i = 0; i < 6; i++) snprintf(hw + 2 * i, 3, "%02X", mfg[5 + i]);
    return true;
}

void cb_dimbox_parse(const uint8_t *data, size_t n, cb_dimbox_msg_t *m) {
    const uint8_t *e = data + n;
    memset(m, 0, sizeof *m);
    field(data, e, "\"pid\":\"", m->pid, sizeof m->pid);
    field(data, e, "\"uid\":\"", m->uid, sizeof m->uid);
    field(data, e, "\"msgId\":\"", m->msg_id, sizeof m->msg_id);
    m->is_report = after(data, e, "\"upDevSta\"") != NULL;
    if (!m->is_report) {
        m->has_code = after(data, e, "\"code\"") != NULL;
        m->ok = after(data, e, "\"code\":200") != NULL;
        return;
    }
    for (const uint8_t *p = after(data, e, "\"mode\":"); p && !m->has_state; p = after(p, e, "\"mode\":")) {
        int mode, on, pwm;
        const uint8_t *q = integer(p, e, &mode);
        q = literal(q, e, ",\"on\":");
        if (q) q = integer(q, e, &on);
        q = literal(q, e, ",\"pwm\":");
        if (q) q = integer(q, e, &pwm);
        if (q) { m->has_state = true; m->on = on; m->pwm = pwm > 100 ? 100 : pwm; }
    }
}

static bool safe(const char *s) {
    for (; *s; s++) if (*s == '"' || *s == '\\' || (unsigned char)*s < 0x20) return false;
    return true;
}

int cb_dimbox_command(char *out, size_t cap, const char *pid, const char *uid, int value, int last, const char *msg_id) {
    if (value < 0 || value > 100 || !safe(pid) || !safe(uid) || !safe(msg_id)) return -1;
    int n = snprintf(out, cap, "{\"method\":\"outletCtrl\",\"params\":{\"pid\":\"%s\",\"num\":0,\"on\":%d,\"pwm\":%d},"
                     "\"pid\":\"%s\",\"msgId\":\"%s\",\"uid\":\"%s\"}", pid, value > 0, value ? value : last, pid, msg_id, uid);
    return n > 0 && (size_t)n < cap ? n : -1;
}
