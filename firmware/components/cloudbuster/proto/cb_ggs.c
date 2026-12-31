#include "cb_ggs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t MAGIC[4] = {0xAA, 0xAA, 0x00, 0x03};
#define STREAM_CAP (CB_GGS_MAX + 512)
#define OPEN 2
#define PARTS 64

uint16_t cb_crc16(const uint8_t *d, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0xA001) : (uint16_t)(c >> 1);
    }
    return c;
}

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xFFFF); }
static unsigned get16(const uint8_t *p) { return (unsigned)(p[0] << 8) | p[1]; }
static uint32_t get32(const uint8_t *p) { return ((uint32_t)get16(p) << 16) | get16(p + 2); }

bool cb_ggs_encode(const cb_key_t *key, cb_aes_fn aes, const uint8_t *payload, size_t len,
                   cb_emit_fn emit, void *ctx) {
    if (!len || len >= CB_GGS_MAX - 16) return false;
    size_t n = key ? len + (16 - len % 16) : len;
    uint8_t *data = malloc(n), *plain = malloc(n);
    bool ok = data && plain;
    if (ok) {
        memcpy(plain, payload, len);
        memset(plain + len, (int)(n - len), n - len);
        if (key) ok = key->set && aes && aes(key->key, key->iv, true, plain, data, n);
        else memcpy(data, plain, n);
    }
    if (ok) {
        uint16_t whole = cb_crc16(data, n);
        for (size_t at = 0; ok && at < n; at += CB_GGS_PART) {
            size_t part = n - at < CB_GGS_PART ? n - at : CB_GGS_PART;
            uint8_t f[CB_GGS_HEAD + CB_GGS_PART + 2];
            memcpy(f, MAGIC, 4);
            put16(f + 4, (unsigned)(part + CB_GGS_HEAD + 2 - 8));
            put16(f + 6, key ? 2 : 1);
            put16(f + 8, whole);
            put32(f + 10, (uint32_t)n);
            put32(f + 14, (uint32_t)at);
            put16(f + 18, (unsigned)part);
            memcpy(f + CB_GGS_HEAD, data + at, part);
            put16(f + CB_GGS_HEAD + part, cb_crc16(f, CB_GGS_HEAD + part));
            ok = emit(ctx, f, CB_GGS_HEAD + part + 2);
        }
    }
    free(data);
    free(plain);
    return ok;
}

typedef struct {
    bool used;
    unsigned version, whole, nparts;
    uint32_t size, age;
    struct { uint32_t at, len; } part[PARTS];
    uint8_t *data;
} open_t;

struct cb_ggs_dec {
    size_t len;
    uint32_t age;
    open_t open[OPEN];
    uint8_t buf[STREAM_CAP];
};

cb_ggs_dec_t *cb_ggs_dec_new(void) { return calloc(1, sizeof(cb_ggs_dec_t)); }

void cb_ggs_dec_free(cb_ggs_dec_t *d) {
    if (!d) return;
    for (int i = 0; i < OPEN; i++) free(d->open[i].data);
    free(d);
}

static void drop(cb_ggs_dec_t *d, size_t n) {
    memmove(d->buf, d->buf + n, d->len - n);
    d->len -= n;
}

static void part(cb_ggs_dec_t *d, const cb_key_t *key, cb_aes_fn aes, unsigned version, unsigned whole,
                 uint32_t size, uint32_t at, const uint8_t *bytes, uint32_t n, cb_msg_fn on_msg, void *ctx) {
    open_t *m = NULL, *spare = &d->open[0];
    for (int i = 0; i < OPEN; i++) {
        open_t *o = &d->open[i];
        if (o->used && o->version == version && o->whole == whole && o->size == size) { m = o; break; }
        if (!o->used || (spare->used && o->age < spare->age)) spare = o;
    }
    if (!m) {
        uint8_t *mem = realloc(spare->data, size);
        if (!mem) return;
        m = spare;
        *m = (open_t){.used = true, .version = version, .whole = whole, .size = size, .age = ++d->age, .data = mem};
    }
    unsigned i = 0;
    while (i < m->nparts && m->part[i].at != at) i++;
    if (i == PARTS) return;
    if (i == m->nparts) m->nparts++;
    m->part[i].at = at;
    m->part[i].len = n;
    memcpy(m->data + at, bytes, n);
    uint32_t have = 0;
    for (i = 0; i < m->nparts; i++) have += m->part[i].len;
    if (have < size) return;
    m->used = false;
    if (cb_crc16(m->data, size) != whole) return;
    if (version != 2) { on_msg(ctx, (const char *)m->data, size); return; }
    if (!key || !key->set || !aes || size % 16) return;
    uint8_t *out = malloc(size);
    if (!out) return;
    if (aes(key->key, key->iv, false, m->data, out, size)) {
        unsigned pad = out[size - 1];
        bool ok = pad >= 1 && pad <= 16 && pad <= size;
        for (unsigned k = 0; ok && k < pad; k++) ok = out[size - 1 - k] == pad;
        if (ok) on_msg(ctx, (const char *)out, size - pad);
    }
    free(out);
}

/* true: es wurde etwas verbraucht, weitermachen */
static bool next(cb_ggs_dec_t *d, const cb_key_t *key, cb_aes_fn aes, cb_msg_fn on_msg, void *ctx) {
    long start = -1, brace = -1;
    for (size_t i = 0; i < d->len && (start < 0 || brace < 0); i++) {
        if (start < 0 && i + 4 <= d->len && !memcmp(d->buf + i, MAGIC, 4)) start = (long)i;
        if (brace < 0 && d->buf[i] == '{') brace = (long)i;
    }
    if (brace >= 0 && (start < 0 || brace < start)) {          /* alte Firmware: JSON ohne Rahmen */
        cbj_t v = cbj_prefix((const char *)d->buf + brace, d->len - (size_t)brace);
        if (v.p) {
            on_msg(ctx, v.p, v.n);
            drop(d, (size_t)brace + v.n);
            return true;
        }
        if (start >= 0) { drop(d, (size_t)start); return true; }
        drop(d, (size_t)brace);
        if (d->len >= STREAM_CAP) d->len = 0;
        return false;
    }
    if (start < 0) {                                           /* das Magic kann zerschnitten sein */
        if (d->len > 3) drop(d, d->len - 3);
        return false;
    }
    drop(d, (size_t)start);
    if (d->len < CB_GGS_HEAD) return false;
    const uint8_t *f = d->buf;
    size_t end = get16(f + 4) + 8u;
    uint32_t size = get32(f + 10), at = get32(f + 14), n = get16(f + 18);
    if (end != CB_GGS_HEAD + n + 2u || !size || size > CB_GGS_MAX || at > size || n > size - at) {
        drop(d, 1);
        return true;
    }
    if (d->len < end) return false;
    if (cb_crc16(f, end - 2) != get16(f + end - 2)) { drop(d, 1); return true; }
    part(d, key, aes, get16(f + 6), get16(f + 8), size, at, f + CB_GGS_HEAD, n, on_msg, ctx);
    drop(d, end);
    return true;
}

void cb_ggs_dec_feed(cb_ggs_dec_t *d, const cb_key_t *key, cb_aes_fn aes,
                     const uint8_t *data, size_t len, cb_msg_fn on_msg, void *ctx) {
    while (len) {
        size_t take = STREAM_CAP - d->len < len ? STREAM_CAP - d->len : len;
        memcpy(d->buf + d->len, data, take);
        d->len += take;
        data += take;
        len -= take;
        while (next(d, key, aes, on_msg, ctx)) {}
        if (d->len >= STREAM_CAP) d->len = 0;
    }
}

bool cb_ggs_match(const char *name, const uint8_t *mfg, size_t n, cb_ggs_id_t *out) {
    if (strncmp(name, "SF-GGS-", 7)) return false;
    const uint8_t *data = NULL;
    size_t len = 0;
    if (n >= 2 && mfg[0] == 0xFF && mfg[1] == 0xFF) { data = mfg + 2; len = n - 2; }
    memset(out, 0, sizeof *out);
    if (len >= 9) {
        out->product = data[0] | (data[1] << 8);
        for (int i = 0; i < 6; i++) snprintf(out->hw + 2 * i, 3, "%02X", data[3 + i]);
    }
    if (out->product != 1002 && out->product != 1003)
        out->product = !strcmp(name, "SF-GGS-PS5") ? 1002 : !strcmp(name, "SF-GGS-PS10") ? 1003 : 0;
    return true;
}

const char *cb_ggs_channel_name(int ch) {
    static const char *const n[] = {"O1", "O2", "O3", "O4", "O5", "O6", "O7", "O8", "O9", "O10", "light", "light2"};
    return ch >= 0 && ch < CB_GGS_CHANNELS ? n[ch] : "";
}

/* params muss genau {"keyPath":[a,b], b:{...}} sein */
static bool write_allowed(const char *params) {
    cbj_t p = cbj_parse(params, strlen(params)), key, val, path = cbj_get(p, "keyPath"), a = {0}, b = {0}, v;
    cbj_iter_t it;
    int n = 0;
    if (!cbj_is_obj(p) || !path.p || *path.p != '[' || !cbj_iter(path, &it)) return false;
    while (cbj_next(&it, NULL, &v)) { if (n == 0) a = v; else if (n == 1) b = v; n++; }
    if (n != 2) return false;
    int target = -1;
    for (int ch = 0; ch < CB_GGS_CHANNELS; ch++)
        if (cbj_eq(b, cb_ggs_channel_name(ch)) && cbj_eq(a, ch < 10 ? "outlet" : "device")) target = ch;
    if (target < 0) return false;
    int keys = 0, targets = 0;
    cbj_iter(p, &it);
    while (cbj_next(&it, &key, &val)) {
        keys++;
        if (cbj_eq(key, cb_ggs_channel_name(target)) && cbj_is_obj(val)) targets++;
    }
    return keys == 2 && targets == 1;
}

static bool safe(const char *s) {      /* darf ungeaendert in einen JSON-String */
    for (; *s; s++) if (*s == '"' || (unsigned char)*s < 0x20) return false;
    return true;
}

int cb_ggs_request(char *out, size_t cap, const char *method, const char *mac, const char *uid,
                   const char *params, const char *msg_id) {
    if (!strcmp(method, "setConfigField")) {
        if (!params || !write_allowed(params)) return -1;
    } else if (strcmp(method, "getDevSta") && strcmp(method, "getSysSta") && strcmp(method, "getConfigField")) {
        return -1;
    }
    if (!safe(mac) || !safe(uid) || !safe(msg_id)) return -1;   /* uid bleibt wie empfangen (roh) */
    int n = snprintf(out, cap, "{\"method\":\"%s\",\"pid\":\"%s\",\"msgId\":\"%s\",\"uid\":\"%s\"%s%s}",
                     method, mac, msg_id, uid, params ? ",\"params\":" : "", params ? params : "");
    return n > 0 && (size_t)n < cap ? n : -1;
}

static bool ranged(cbj_t v, double lo, double hi, float *out) {
    double d;
    if (!cbj_number(v, &d) || d < lo || d > hi) return false;
    *out = (float)d;
    return true;
}

void cb_ggs_state(cbj_t data, cb_ggs_state_t *s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < CB_GGS_CHANNELS; i++) s->mode[i] = -1;
    cbj_t air = cbj_get(data, "sensor"), list = cbj_get(data, "sensors"), outlet = cbj_get(data, "outlet");
    s->has_data = cbj_nonempty(air) || cbj_nonempty(list) || cbj_nonempty(outlet) ||
                  cbj_nonempty(cbj_get(data, "light")) || cbj_nonempty(cbj_get(data, "light2"));
    if (!s->has_data) return;

    cbj_t avg = {0}, v;
    cbj_iter_t it;
    if (list.p && *list.p == '[' && cbj_iter(list, &it))
        while (cbj_next(&it, NULL, &v)) if (cbj_is_obj(v) && cbj_eq(cbj_get(v, "id"), "avg")) { avg = v; break; }
    cbj_t temp = cbj_get(air, "temp"), rh = cbj_get(air, "humi");
    double t, h;
    bool absent = cbj_number(temp, &t) && cbj_number(rh, &h) && t == 0 && h == 0;        /* kein Fuehler */
    if (cbj_get(avg, "temp").p) temp = cbj_get(avg, "temp");
    if (cbj_get(avg, "humi").p) rh = cbj_get(avg, "humi");
    if (absent) temp = rh = (cbj_t){0};
    s->has_temp = ranged(temp, -40, 85, &s->temp);
    s->has_rh = ranged(rh, 0, 100, &s->rh);

    for (int ch = 0; ch < CB_GGS_CHANNELS; ch++) {
        cbj_t b = ch < 10 ? cbj_get(outlet, cb_ggs_channel_name(ch)) : cbj_get(data, cb_ggs_channel_name(ch));
        if (!cbj_is_obj(b)) continue;
        double mode, on, level = 0;
        if (cbj_number(cbj_get(b, "modeType"), &mode)) s->mode[ch] = (int)mode;
        cbj_t o = cbj_get(b, "on"), l = cbj_get(b, "level");
        if (!o.p) o = cbj_get(b, "mOnOff");
        if (!l.p) l = cbj_get(b, "mLevel");
        bool has_level = cbj_number(l, &level), light = ch >= 10;
        if (!cbj_number(o, &on) || (light && on != 0 && !has_level)) continue;
        s->present[ch] = true;
        s->value[ch] = light ? (on != 0 && level > 0 ? (level > 100 ? 100 : (int)level) : 0) : on != 0;
    }
}

bool cb_ggs_patch_block(cbj_t block, int on, int level, char *out, size_t cap) {
    if (!cbj_is_obj(block) || cap < 64) return false;
    char num[16];
    struct { const char *name; int v; bool use, done; } set[] = {
        {"modeType", 0, true, false}, {"mOnOff", on != 0, true, false}, {"mLevel", level, level >= 0, false}};
    size_t len = 0;
    out[len++] = '{';
    cbj_iter_t it;
    cbj_t k, v;
    cbj_iter(block, &it);
    while (cbj_next(&it, &k, &v)) {
        if (cbj_eq(k, "on") || cbj_eq(k, "level")) continue;
        for (int i = 0; i < 3; i++)
            if (set[i].use && cbj_eq(k, set[i].name)) {
                snprintf(num, sizeof num, "%d", set[i].v);
                v = (cbj_t){num, strlen(num)};
                set[i].done = true;
            }
        if (len > 1) out[len++] = ',';
        if (!cbj_compact(k, out, cap - 2, &len)) return false;
        out[len++] = ':';
        if (!cbj_compact(v, out, cap - 2, &len)) return false;
    }
    for (int i = 0; i < 3; i++) {
        if (!set[i].use || set[i].done) continue;
        int n = snprintf(out + len, cap - len, "%s\"%s\":%d", len > 1 ? "," : "", set[i].name, set[i].v);
        if (n < 0 || (size_t)n >= cap - len - 2) return false;
        len += (size_t)n;
    }
    out[len++] = '}';
    out[len] = 0;
    return true;
}

static void note_mode(cbj_t b, int ch, int modes[CB_GGS_CHANNELS]) {
    double m = 0;
    if (!cbj_number(cbj_get(b, "modeType"), &m)) m = 0;
    modes[ch] = (int)m;
}

cb_block_t cb_ggs_find_block(cbj_t data, int ch, bool one, bool live, cbj_t *block, int modes[CB_GGS_CHANNELS]) {
    const char *name = cb_ggs_channel_name(ch);
    if (ch < 10) {
        cbj_t inner = cbj_get(data, "outlet");
        if (!cbj_is_obj(inner)) inner = data;
        *block = cbj_get(inner, name);
        if (!one) {
            for (int i = 0; i < 10; i++) {
                cbj_t b = cbj_get(inner, cb_ggs_channel_name(i));
                if (cbj_is_obj(b)) note_mode(b, i, modes);
            }
            return cbj_is_obj(*block) ? CB_BLOCK_OK : CB_BLOCK_ASK_ONE;
        }
        if (cbj_is_obj(*block)) { note_mode(*block, ch, modes); return CB_BLOCK_OK; }
        /* Dosen ohne eigene Einstellungen laesst die Leiste weg: nur dann leer neu anlegen */
        if (block->p || !live) return CB_BLOCK_NONE;
        cbj_iter_t it;
        cbj_t k, v;
        if (cbj_is_obj(inner) && cbj_iter(inner, &it))
            while (cbj_next(&it, &k, &v)) {
                bool outlet = false;
                for (int i = 0; i < 10; i++) outlet |= cbj_eq(k, cb_ggs_channel_name(i));
                if (!outlet) return CB_BLOCK_NONE;
            }
        modes[ch] = 0;
        *block = (cbj_t){"{}", 2};
        return CB_BLOCK_OK;
    }
    cbj_t inner = cbj_get(data, "device");
    if (!cbj_is_obj(inner)) inner = data;
    *block = cbj_get(inner, name);
    if (!cbj_is_obj(*block)) *block = cbj_get(inner, "modeType").p ? inner : (cbj_t){0};
    if (!cbj_is_obj(*block) || !cbj_nonempty(*block)) return CB_BLOCK_NONE;
    note_mode(*block, ch, modes);
    return CB_BLOCK_OK;
}
