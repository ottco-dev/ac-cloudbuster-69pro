#include "cb_core.h"
#include "cb_dimbox.h"
#include "cb_vivosun.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEEN 12
#define SEEN_FRESH 60000
#define PAIR_COLLECT 5000
#define PAIR_LIMIT 30000
#define CONNECT_LIMIT 35000
#define GGS_REQ 3072
#define CHR_NOTIFY 0xff01
#define CHR_WRITE 0xff02
#define CHR_VIVO_STATUS 0xfff3
#define CHR_VIVO_CMD 0xfff5

enum { D_NONE, D_GGS, D_DIMBOX, D_VIVOSUN };
enum { L_FREE, L_WAIT, L_CONNECTING, L_UP };
enum { OP_IDLE, OP_READ, OP_READ_ONE, OP_HOLD, OP_SET, OP_CONFIRM, OP_PAUSE };

/* gespeichert im NVS: nur uint8/char, keine Fuellbytes */
typedef struct { uint8_t driver, channel, readonly, addr_type, addr[6], product[2]; char hw[13]; } port_conf_t;
typedef struct { uint8_t version; port_conf_t port[CB_PORTS]; } conf_t;
typedef struct { cb_key_t k[2]; } keys_t;    /* [0] = 1002, [1] = 1003 */

typedef struct {
    cb_addr_t addr;
    char name[24];
    uint8_t mfg[32], mfg_len;
    int rssi;
    int64_t at;
    bool used;
} seen_t;

typedef struct {
    int state, driver, product;
    cb_addr_t addr;
    char hw[13];
    int64_t next_try, since, rx, data_at, asked;
    int backoff;
    bool online, has_climate;
    float temp, rh;
    char err[64];
    /* GGS */
    cb_ggs_dec_t *dec;
    cb_ggs_state_t st;
    int modes[CB_GGS_CHANNELS];
    char uid[64];
    bool answered, plain;
    int64_t version_since, config_at, last_set;
    int op, op_ch, op_level, op_tries;     /* op_level -1: nur lesen */
    char op_id[24], op_method[20];
    int64_t op_deadline;
    char *params;
    /* Dimbox */
    char pid[CB_DIMBOX_ID], duid[CB_DIMBOX_ID];
    int level, keep;                       /* level -1: unbekannt */
    int dim_state, dim_target;             /* 0 frei, 1 wartet auf Antwort, 2 auf Meldung */
} link_t;

struct cb_hub {
    cb_env_t env;
    conf_t conf;
    keys_t keys;
    link_t link[CB_PORTS];
    int port_link[CB_PORTS];
    int pending[CB_PORTS];                 /* gewuenschte Stufe 0..10 oder -1 */
    seen_t seen[SEEN];
    int pair_port;                         /* -1: keine Suche */
    int64_t pair_since, now;
    uint64_t msg_seq;
    bool scanning, pair_fresh;
    char err[CB_PORTS][64];
};

static void note(cb_hub_t *h, const char *msg) { if (h->env.log) h->env.log(h->env.store_ctx, msg); }
static void port_error(cb_hub_t *h, int i, const char *msg) { snprintf(h->err[i], sizeof h->err[i], "%s", msg); if (*msg) note(h, msg); }
static void link_error(cb_hub_t *h, link_t *l, const char *msg) { snprintf(l->err, sizeof l->err, "%s", msg); note(h, msg); }
static void save(cb_hub_t *h) { if (h->env.save) h->env.save(h->env.store_ctx, "ports", &h->conf, sizeof h->conf); }
static int product_of(const port_conf_t *c) { return c->product[0] | (c->product[1] << 8); }
static const cb_key_t *key_for(cb_hub_t *h, int product) {
    return product == 1002 && h->keys.k[0].set ? &h->keys.k[0] : product == 1003 && h->keys.k[1].set ? &h->keys.k[1] : NULL;
}

static void next_id(cb_hub_t *h, char out[24]) {
    uint64_t v = 1700000000000ULL + (uint64_t)h->now;
    if (v <= h->msg_seq) v = h->msg_seq + 1;
    h->msg_seq = v;
    snprintf(out, 24, "%" PRIu64, v);
}

/* ---- Verbindungen ------------------------------------------------------ */
static void session_reset(cb_hub_t *h, link_t *l) {
    (void)h;
    cb_ggs_dec_free(l->dec);
    l->dec = NULL;
    free(l->params);
    l->params = NULL;
    memset(&l->st, 0, sizeof l->st);
    for (int i = 0; i < CB_GGS_CHANNELS; i++) l->modes[i] = 0;
    l->answered = l->plain = false;
    l->op = OP_IDLE;
    l->level = -1;
    l->dim_state = 0;
    l->uid[0] = l->pid[0] = l->duid[0] = 0;
    l->config_at = 0;
}

static int link_index(cb_hub_t *h, link_t *l) { return (int)(l - h->link); }

static void drop_pending(cb_hub_t *h, link_t *l) {
    for (int i = 0; i < CB_PORTS; i++) if (h->port_link[i] == link_index(h, l)) h->pending[i] = -1;
}

static void lost(cb_hub_t *h, link_t *l, const char *why) {
    if (l->driver != D_VIVOSUN) l->online = false;
    bool lasted = l->state == L_UP && h->now - l->since > 60000;
    l->backoff = lasted ? 3000 : (l->backoff ? l->backoff * 2 : 6000);
    if (l->backoff > 60000) l->backoff = 60000;
    l->state = L_WAIT;
    l->next_try = h->now + l->backoff;
    session_reset(h, l);
    drop_pending(h, l);
    link_error(h, l, why);
}

static void cut(cb_hub_t *h, link_t *l, const char *why) {
    h->env.radio.disconnect(h->env.radio.ctx, link_index(h, l));
    lost(h, l, why);
}

static void link_free(cb_hub_t *h, link_t *l) {
    if (l->state == L_UP || l->state == L_CONNECTING) h->env.radio.disconnect(h->env.radio.ctx, link_index(h, l));
    session_reset(h, l);
    memset(l, 0, sizeof *l);
}

/* Links zu den gespeicherten Ports herstellen; bestehende bleiben */
static void rebuild(cb_hub_t *h) {
    bool used[CB_PORTS] = {false};
    int map[CB_PORTS];
    for (int i = 0; i < CB_PORTS; i++) {
        const port_conf_t *c = &h->conf.port[i];
        map[i] = -1;
        if (!c->driver) continue;
        for (int k = 0; k < CB_PORTS; k++) {
            link_t *l = &h->link[k];
            if (l->state != L_FREE && l->driver == c->driver && l->addr.type == c->addr_type && !memcmp(l->addr.val, c->addr, 6)) { map[i] = k; used[k] = true; }
        }
    }
    for (int k = 0; k < CB_PORTS; k++) if (!used[k] && h->link[k].state != L_FREE) link_free(h, &h->link[k]);
    for (int i = 0; i < CB_PORTS; i++) {
        const port_conf_t *c = &h->conf.port[i];
        if (!c->driver || map[i] >= 0) continue;
        for (int j = 0; j < i; j++) {
            const port_conf_t *o = &h->conf.port[j];
            if (o->driver == c->driver && o->addr_type == c->addr_type && !memcmp(o->addr, c->addr, 6)) map[i] = map[j];
        }
        if (map[i] >= 0) continue;
        for (int k = 0; k < CB_PORTS; k++) {
            link_t *l = &h->link[k];
            if (l->state != L_FREE) continue;
            l->state = L_WAIT;
            l->driver = c->driver;
            l->product = product_of(c);
            l->addr.type = c->addr_type;
            memcpy(l->addr.val, c->addr, 6);
            memcpy(l->hw, c->hw, sizeof l->hw);
            l->hw[12] = 0;
            l->next_try = h->now;
            l->level = -1;
            l->keep = 100;
            map[i] = k;
            break;
        }
    }
    memcpy(h->port_link, map, sizeof map);
}

/* ---- Werbung und Kopplung ---------------------------------------------- */
typedef struct { int driver, product; char hw[13]; } found_t;

static bool recognize(const seen_t *s, found_t *f) {
    cb_ggs_id_t g;
    memset(f, 0, sizeof *f);
    if (cb_ggs_match(s->name, s->mfg, s->mfg_len, &g)) {
        f->driver = D_GGS;
        f->product = g.product;
        memcpy(f->hw, g.hw, sizeof f->hw);
        return g.product != 0;
    }
    if (cb_dimbox_match(s->name, s->mfg, s->mfg_len, f->hw)) { f->driver = D_DIMBOX; return true; }
    if (cb_vivosun_match(s->name)) { f->driver = D_VIVOSUN; return true; }
    return false;
}

void cb_hub_adv(cb_hub_t *h, const cb_addr_t *a, const char *name, const uint8_t *mfg, size_t n, int rssi) {
    seen_t *s = NULL, *old = &h->seen[0];
    for (int i = 0; i < SEEN; i++) {
        seen_t *x = &h->seen[i];
        if (x->used && x->addr.type == a->type && !memcmp(x->addr.val, a->val, 6)) { s = x; break; }
        if (!x->used || (old->used && x->at < old->at)) old = x;
    }
    cb_ggs_id_t g;
    char hw[13];
    if (!s) {
        /* nur unterstuetzte Namen (oder Daten dazu) belegen Plaetze */
        bool mine = name && (cb_ggs_match(name, mfg, n, &g) || cb_dimbox_match(name, mfg, n, hw) || cb_vivosun_match(name));
        if (!mine && !(n >= 2 && mfg[0] == 0xFF && mfg[1] == 0xFF)) return;
        if (!mine && old->used && old->name[0]) return;
        s = old;
        memset(s, 0, sizeof *s);
        s->used = true;
        s->addr = *a;
    }
    if (name && *name) snprintf(s->name, sizeof s->name, "%s", name);
    if (mfg && n) {
        s->mfg_len = (uint8_t)(n > sizeof s->mfg ? sizeof s->mfg : n);
        memcpy(s->mfg, mfg, s->mfg_len);
    }
    s->rssi = rssi;
    s->at = h->now;
}

static bool bound(cb_hub_t *h, const found_t *f, const cb_addr_t *a) {
    for (int i = 0; i < CB_PORTS; i++) {
        const port_conf_t *c = &h->conf.port[i];
        if (c->driver != f->driver) continue;
        if (c->hw[0] && f->hw[0] ? !strncmp(c->hw, f->hw, 12) : (c->addr_type == a->type && !memcmp(c->addr, a->val, 6))) return true;
    }
    return false;
}

static void pair_step(cb_hub_t *h) {
    if (h->pair_port < 0 || h->now - h->pair_since < PAIR_COLLECT) return;
    seen_t *best = NULL;
    found_t f, bf;
    bool nokey = false;
    for (int i = 0; i < SEEN; i++) {
        seen_t *s = &h->seen[i];
        if (!s->used || s->at < h->pair_since || !recognize(s, &f) || bound(h, &f, &s->addr)) continue;
        if (f.driver == D_GGS && !key_for(h, f.product)) { nokey = true; continue; }
        if (!best || s->rssi > best->rssi) { best = s; bf = f; }
    }
    int p = h->pair_port;
    if (!best) {
        if (h->now - h->pair_since < PAIR_LIMIT) return;
        port_error(h, p, nokey ? "Bluetooth-Schluessel fehlt (ggskey)" : "Kein Geraet gefunden");
        h->pair_port = -1;
        return;
    }
    port_conf_t *c = &h->conf.port[p];
    memset(c, 0, sizeof *c);
    c->driver = (uint8_t)bf.driver;
    c->channel = 10;
    c->readonly = bf.driver == D_VIVOSUN;
    c->addr_type = best->addr.type;
    memcpy(c->addr, best->addr.val, 6);
    c->product[0] = (uint8_t)bf.product;
    c->product[1] = (uint8_t)(bf.product >> 8);
    memcpy(c->hw, bf.hw, sizeof c->hw);
    h->pending[p] = -1;
    h->pair_port = -1;
    port_error(h, p, "");
    save(h);
    rebuild(h);
}

/* Wunsch entspricht schon dem gemeldeten Stand: nichts schreiben (die Oberflaeche wiederholt ihre Stufen) */
static int level_of(cb_hub_t *h, int i, const link_t *l);
static bool already(cb_hub_t *h, int i, const link_t *l) {
    int want = h->pending[i];
    if (l->driver == D_GGS && h->conf.port[i].channel < 10) want = want ? 10 : 0;
    if (level_of(h, i, l) != want) return false;
    h->pending[i] = -1;
    return true;
}

/* ---- GGS --------------------------------------------------------------- */
typedef struct { cb_hub_t *h; int conn; } emit_t;
static bool emit(void *ctx, const uint8_t *d, size_t n) {
    emit_t *e = ctx;
    return e->h->env.radio.write(e->h->env.radio.ctx, e->conn, CHR_WRITE, d, n);
}

static bool ggs_send(cb_hub_t *h, link_t *l, const char *method, const char *params, const char *id) {
    char *req = malloc(GGS_REQ);
    if (!req) return false;
    int n = cb_ggs_request(req, GGS_REQ, method, l->hw, l->uid, params, id);
    const cb_key_t *key = l->plain ? NULL : key_for(h, l->product);
    emit_t e = {h, link_index(h, l)};
    bool ok = n > 0 && (l->plain || key) && cb_ggs_encode(key, h->env.aes, (const uint8_t *)req, (size_t)n, emit, &e);
    free(req);
    return ok;
}

static void op_end(cb_hub_t *h, link_t *l, const char *err) {
    l->op = OP_IDLE;
    free(l->params);
    l->params = NULL;
    if (err) link_error(h, l, err);
    else if (l->op_level >= 0) l->err[0] = 0;
}

static void ggs_ask(cb_hub_t *h, link_t *l, int op, const char *method, const char *params, int limit) {
    next_id(h, l->op_id);
    snprintf(l->op_method, sizeof l->op_method, "%s", method);
    l->op = op;
    l->op_deadline = h->now + limit;
    if (!ggs_send(h, l, method, params, l->op_id)) op_end(h, l, "Anfrage nicht sendbar");
}

static void ggs_read(cb_hub_t *h, link_t *l, int ch, int level) {
    l->op_ch = ch;
    l->op_level = level;
    char p[64];
    if (ch < 10) snprintf(p, sizeof p, "{\"keyPath\":[\"outlet\"]}");
    else snprintf(p, sizeof p, "{\"keyPath\":[\"device\",\"%s\"]}", cb_ggs_channel_name(ch));
    ggs_ask(h, l, OP_READ, "getConfigField", p, 12000);
}

static int target_value(const link_t *l) { return l->op_ch < 10 ? l->op_level > 0 : l->op_level * 10; }

static void ggs_block(cb_hub_t *h, link_t *l, cbj_t data, bool one) {
    bool live = l->st.present[l->op_ch] && !l->modes[l->op_ch];
    cbj_t block;
    cb_block_t r = cb_ggs_find_block(data, l->op_ch, one, live, &block, l->modes);
    if (r == CB_BLOCK_ASK_ONE) {
        char p[48];
        snprintf(p, sizeof p, "{\"keyPath\":[\"outlet\",\"%s\"]}", cb_ggs_channel_name(l->op_ch));
        ggs_ask(h, l, OP_READ_ONE, "getConfigField", p, 12000);
        return;
    }
    if (l->op_level < 0) { op_end(h, l, NULL); return; }
    if (r != CB_BLOCK_OK) { op_end(h, l, "Einstellungen nicht lesbar, nicht geschaltet"); return; }
    if (l->modes[l->op_ch]) { op_end(h, l, "Laeuft nach Zeitplan der Leiste, nicht geschaltet"); return; }
    const char *name = cb_ggs_channel_name(l->op_ch);
    l->params = malloc(GGS_REQ);
    char *b = malloc(GGS_REQ);
    bool ok = l->params && b && cb_ggs_patch_block(block, l->op_level > 0,
              l->op_ch >= 10 && l->op_level ? l->op_level * 10 : -1, b, GGS_REQ - 256);
    if (ok) ok = snprintf(l->params, GGS_REQ, "{\"keyPath\":[\"%s\",\"%s\"],\"%s\":%s}",
                          l->op_ch < 10 ? "outlet" : "device", name, name, b) < GGS_REQ;
    free(b);
    if (!ok) { op_end(h, l, "Einstellungen zu gross, nicht geschaltet"); return; }
    l->op = OP_HOLD;                                   /* hoechstens ein Schreiben je Sekunde */
}

static void ggs_message(void *ctx, const char *json, size_t len) {
    emit_t *e = ctx;
    cb_hub_t *h = e->h;
    link_t *l = &h->link[e->conn];
    cbj_t m = cbj_parse(json, len);
    if (!cbj_is_obj(m)) return;
    l->rx = h->now;
    char uid[sizeof l->uid], id[24] = "";
    if (cbj_text(cbj_get(m, "uid"), uid, sizeof uid) && uid[0]) memcpy(l->uid, uid, sizeof uid);
    cbj_t method = cbj_get(m, "method"), data = cbj_get(m, "data");
    if (cbj_eq(method, "getDevSta") && cbj_is_obj(data)) {
        cb_ggs_state_t st;
        cb_ggs_state(data, &st);
        if (st.has_data) {
            l->st = st;
            for (int i = 0; i < CB_GGS_CHANNELS; i++) if (st.mode[i] >= 0) l->modes[i] = st.mode[i];
            l->has_climate = st.has_temp && st.has_rh;
            l->temp = st.temp;
            l->rh = st.rh;
            l->online = true;
            l->answered = true;
            l->data_at = h->now;
        }
    }
    if (l->op != OP_READ && l->op != OP_READ_ONE && l->op != OP_SET && l->op != OP_CONFIRM) return;
    bool has_id = cbj_text(cbj_get(m, "msgId"), id, sizeof id) && id[0];
    if (has_id ? strcmp(id, l->op_id) : !cbj_eq(method, l->op_method)) return;
    double code = 200;
    if (cbj_get(m, "code").p && !cbj_number(cbj_get(m, "code"), &code)) code = 0;
    if (code != 200) { if (l->op == OP_CONFIRM) l->op = OP_PAUSE; else op_end(h, l, "Leiste lehnt ab"); return; }
    if (!cbj_is_obj(data)) data = (cbj_t){"{}", 2};
    if (l->op == OP_READ || l->op == OP_READ_ONE) ggs_block(h, l, data, l->op == OP_READ_ONE);
    else if (l->op == OP_SET) {
        l->modes[l->op_ch] = 0;
        l->op = OP_PAUSE;
        l->op_tries = 0;
        l->op_deadline = h->now + 700;
    } else {
        if (l->st.present[l->op_ch] && l->st.value[l->op_ch] == target_value(l)) op_end(h, l, NULL);
        else { l->op = OP_PAUSE; l->op_deadline = h->now + 700; }
    }
}

static void ggs_poll(cb_hub_t *h, link_t *l) {
    int k = link_index(h, l);
    if (h->now - l->rx > 60000) { cut(h, l, "Verbunden, aber die Leiste antwortet nicht"); return; }
    if (!l->answered && h->now - l->version_since > 20000) {   /* aeltere Firmware: unverschluesselt */
        l->plain = !l->plain;
        l->version_since = h->now;
    }
    if (l->asked < 0 || (!l->answered && h->now - l->asked >= 5000) || (l->answered && h->now - l->data_at >= 10000 && h->now - l->asked >= 5000)) {
        char id[24];
        next_id(h, id);
        l->asked = h->now;
        if (!ggs_send(h, l, "getDevSta", NULL, id)) { cut(h, l, "Senden fehlgeschlagen"); return; }
    }
    switch (l->op) {
    case OP_HOLD:
        if (h->now - l->last_set >= 1000) {
            l->last_set = h->now;
            ggs_ask(h, l, OP_SET, "setConfigField", l->params, 12000);
        }
        return;
    case OP_READ: case OP_READ_ONE: case OP_SET:
        if (h->now > l->op_deadline) op_end(h, l, "Leiste antwortet nicht");
        return;
    case OP_PAUSE:
        if (h->now < l->op_deadline) return;
        if (l->op_tries++ >= 6) { op_end(h, l, "Schaltung nicht bestaetigt, am Geraet nachsehen"); return; }
        ggs_ask(h, l, OP_CONFIRM, "getDevSta", NULL, 4000);
        return;
    case OP_CONFIRM:
        if (h->now > l->op_deadline) { l->op = OP_PAUSE; l->op_deadline = h->now; }
        return;
    default:
        break;
    }
    if (!l->answered) return;
    for (int i = 0; i < CB_PORTS; i++)
        if (h->port_link[i] == k && h->pending[i] >= 0 && !already(h, i, l)) {
            int level = h->pending[i];
            h->pending[i] = -1;
            ggs_read(h, l, h->conf.port[i].channel, level);
            return;
        }
    /* Betriebsart der belegten Kanaele alle 5 Minuten lesen (nur lesen) */
    if (!l->config_at || h->now - l->config_at > 300000) {
        int n = (int)(h->now / 2);      /* bei mehreren Ports reihum */
        for (int j = 0; j < CB_PORTS; j++) {
            int i = (j + n) % CB_PORTS;
            if (h->port_link[i] == k) { l->config_at = h->now; ggs_read(h, l, h->conf.port[i].channel, -1); return; }
        }
    }
}

/* ---- Dimbox ------------------------------------------------------------ */
static void dimbox_notify(cb_hub_t *h, link_t *l, const uint8_t *d, size_t n) {
    cb_dimbox_msg_t m;
    cb_dimbox_parse(d, n, &m);
    if (!m.is_report) {
        if (l->dim_state == 1 && m.has_code && !strcmp(m.msg_id, l->op_id)) {
            if (m.ok) { l->dim_state = 2; l->op_deadline = h->now + 10000; }
            else { l->dim_state = 0; link_error(h, l, "Dimmer lehnt ab"); }
        }
    } else {
        l->rx = h->now;
        if (m.pid[0]) memcpy(l->pid, m.pid, sizeof l->pid);
        if (m.uid[0]) memcpy(l->duid, m.uid, sizeof l->duid);
        if (m.has_state) {
            if (m.pwm) l->keep = m.pwm;
            l->level = m.on ? m.pwm : 0;
            l->online = true;
            l->data_at = h->now;
        }
    }
    if (l->dim_state == 2 && l->level == l->dim_target) { l->dim_state = 0; l->err[0] = 0; }
}

static void dimbox_poll(cb_hub_t *h, link_t *l) {
    int k = link_index(h, l);
    if (h->now - l->rx > 30000) { cut(h, l, "Dimmer meldet sich nicht"); return; }
    if (l->dim_state) {
        if (h->now > l->op_deadline) {
            link_error(h, l, l->dim_state == 1 ? "Dimmer antwortet nicht" : "Dimmstufe nicht bestaetigt");
            l->dim_state = 0;
        }
        return;
    }
    if (l->level < 0 || !l->pid[0]) return;
    for (int i = 0; i < CB_PORTS; i++)
        if (h->port_link[i] == k && h->pending[i] >= 0 && !already(h, i, l)) {
            char cmd[320];
            next_id(h, l->op_id);
            l->dim_target = h->pending[i] * 10;
            h->pending[i] = -1;
            int n = cb_dimbox_command(cmd, sizeof cmd, l->pid, l->duid, l->dim_target, l->keep, l->op_id);
            if (n < 0 || !h->env.radio.write(h->env.radio.ctx, k, CHR_WRITE, (const uint8_t *)cmd, (size_t)n)) {
                link_error(h, l, "Befehl nicht sendbar");
                return;
            }
            l->dim_state = 1;
            l->op_deadline = h->now + 8000;
            return;
        }
}

/* ---- Ereignisse -------------------------------------------------------- */
void cb_hub_ready(cb_hub_t *h, int conn) {
    if (conn < 0 || conn >= CB_PORTS || h->link[conn].state != L_CONNECTING) return;
    link_t *l = &h->link[conn];
    cb_radio_t *r = &h->env.radio;
    session_reset(h, l);
    l->state = L_UP;
    l->since = l->rx = l->version_since = h->now;
    l->asked = -1;
    l->err[0] = 0;
    bool ok;
    if (l->driver == D_VIVOSUN) {
        static const uint8_t cmd = 0x0D;
        ok = r->subscribe(r->ctx, conn, CHR_VIVO_STATUS) && r->write(r->ctx, conn, CHR_VIVO_CMD, &cmd, 1);
    } else {
        ok = r->subscribe(r->ctx, conn, CHR_NOTIFY);
        if (ok && l->driver == D_GGS) ok = (l->dec = cb_ggs_dec_new()) != NULL;
    }
    if (!ok) cut(h, l, "Verbindung nicht nutzbar");
}

void cb_hub_gone(cb_hub_t *h, int conn) {
    if (conn < 0 || conn >= CB_PORTS) return;
    link_t *l = &h->link[conn];
    if (l->state == L_UP || l->state == L_CONNECTING) lost(h, l, "Verbindung getrennt");
}

void cb_hub_notify(cb_hub_t *h, int conn, uint16_t chr, const uint8_t *d, size_t n) {
    if (conn < 0 || conn >= CB_PORTS || h->link[conn].state != L_UP) return;
    link_t *l = &h->link[conn];
    if (l->driver == D_GGS && chr == CHR_NOTIFY && l->dec) {
        emit_t e = {h, conn};
        cb_ggs_dec_feed(l->dec, key_for(h, l->product), h->env.aes, d, n, ggs_message, &e);
    } else if (l->driver == D_DIMBOX && chr == CHR_NOTIFY) {
        dimbox_notify(h, l, d, n);
    } else if (l->driver == D_VIVOSUN && chr == CHR_VIVO_STATUS && n && d[0] == 0x0D) {
        cb_vivosun_t v;
        if (!cb_vivosun_decode(d, n, &v)) { cut(h, l, "Unbekannte Antwort"); return; }
        l->has_climate = v.has[0];
        l->temp = v.temp[0];
        l->rh = v.rh[0];
        l->online = true;
        l->data_at = h->now;
        l->err[0] = 0;
        h->env.radio.disconnect(h->env.radio.ctx, conn);   /* fertig, in 45 s wieder */
        l->state = L_WAIT;
        l->backoff = 0;
        l->next_try = h->now + 45000;
    }
}

static seen_t *look(cb_hub_t *h, const link_t *l) {
    for (int i = 0; i < SEEN; i++) {
        seen_t *s = &h->seen[i];
        found_t f;
        if (!s->used || h->now - s->at >= SEEN_FRESH || !recognize(s, &f) || f.driver != l->driver) continue;
        if (l->hw[0] && f.hw[0] ? !strcmp(l->hw, f.hw) : (s->addr.type == l->addr.type && !memcmp(s->addr.val, l->addr.val, 6))) return s;
    }
    return NULL;
}

void cb_hub_poll(cb_hub_t *h, int64_t now) {
    h->now = now;
    if (h->pair_port >= 0 && h->pair_fresh) { h->pair_since = now; h->pair_fresh = false; }
    pair_step(h);
    bool connecting = false, seeking = h->pair_port >= 0;
    for (int k = 0; k < CB_PORTS; k++) connecting |= h->link[k].state == L_CONNECTING;
    for (int k = 0; k < CB_PORTS; k++) {
        link_t *l = &h->link[k];
        if (l->state == L_FREE) continue;
        if (l->online && now - l->data_at >= (l->driver == D_VIVOSUN ? 180000 : 90000)) l->online = false;
        if (l->state == L_CONNECTING) {
            if (now - l->since > CONNECT_LIMIT) cut(h, l, "Verbindungsaufbau dauert zu lange");
        } else if (l->state == L_UP) {
            if (l->driver == D_GGS) ggs_poll(h, l);
            else if (l->driver == D_DIMBOX) dimbox_poll(h, l);
            else if (now - l->since > 10000) cut(h, l, "Fuehler antwortet nicht");
        } else if (now >= l->next_try) {
            if (l->driver == D_GGS && !key_for(h, l->product)) { snprintf(l->err, sizeof l->err, "Bluetooth-Schluessel fehlt (ggskey)"); continue; }
            seen_t *s = look(h, l);
            if (!s) seeking = true;
            else if (!connecting) {
                if (h->scanning) { h->env.radio.scan(h->env.radio.ctx, false); h->scanning = false; }
                l->addr = s->addr;
                s->used = false;                       /* naechstes Mal neue Werbung abwarten */
                l->state = L_CONNECTING;
                l->since = now;
                connecting = true;
                if (!h->env.radio.connect(h->env.radio.ctx, k, &l->addr)) lost(h, l, "Verbindungsaufbau fehlgeschlagen");
                if (l->state != L_CONNECTING) connecting = false;
            }
        }
    }
    bool want = seeking && !connecting;
    if (want != h->scanning) { h->scanning = want; h->env.radio.scan(h->env.radio.ctx, want); }
}

/* ---- Schnittstelle ----------------------------------------------------- */
static int idx(int port) { return port >= CB_FIRST_PORT && port < CB_FIRST_PORT + CB_PORTS ? port - CB_FIRST_PORT : -1; }

static link_t *link_of(cb_hub_t *h, int i) { return i >= 0 && h->port_link[i] >= 0 ? &h->link[h->port_link[i]] : NULL; }

/* 0..10; -1: dieser Ausgang wird (gerade) nicht gemeldet */
static int level_of(cb_hub_t *h, int i, const link_t *l) {
    if (l->driver == D_DIMBOX) return l->level < 0 ? -1 : l->level ? (l->level + 5) / 10 > 0 ? (l->level + 5) / 10 : 1 : 0;
    if (l->driver != D_GGS) return -1;
    int ch = h->conf.port[i].channel;
    if (!l->st.present[ch]) return -1;
    int v = l->st.value[ch];
    if (ch < 10) return v ? 10 : 0;
    return v ? (v + 5) / 10 > 0 ? (v + 5) / 10 : 1 : 0;
}

bool cb_hub_get(cb_hub_t *h, int port, cb_state_t *out) {
    int i = idx(port);
    link_t *l = link_of(h, i);
    memset(out, 0, sizeof *out);
    if (!l) return false;
    out->online = l->online;
    const char *kind = l->driver == D_DIMBOX ? "Dimmer" : l->driver == D_VIVOSUN ? "THB-1S" : l->product == 1002 ? "GGS AC5" : "GGS AC10";
    snprintf(out->kind, sizeof out->kind, "%s", kind);
    if (!l->online) return true;
    int level = level_of(h, i, l);
    out->level = level < 0 ? 0 : level;
    out->has_climate = l->has_climate;
    if (l->has_climate) { out->temp_c = l->temp; out->rh = l->rh; }
    return true;
}

bool cb_hub_set_level(cb_hub_t *h, int port, int level) {
    int i = idx(port);
    link_t *l = link_of(h, i);
    if (!l || level < 0 || level > 10 || h->conf.port[i].readonly || l->driver == D_VIVOSUN) return false;
    if (l->state != L_UP || !l->online || level_of(h, i, l) < 0) return false;
    if (l->driver == D_GGS && l->modes[h->conf.port[i].channel]) { port_error(h, i, "Laeuft nach Zeitplan der Leiste, nicht geschaltet"); return false; }
    h->err[i][0] = 0;
    l->err[0] = 0;
    h->pending[i] = level;              /* der letzte Wunsch gewinnt */
    return true;
}

void cb_hub_pair(cb_hub_t *h, int port) {
    int i = idx(port);
    if (i < 0) return;
    h->pair_port = i;
    h->pair_fresh = true;               /* Zeit beginnt beim naechsten poll */
    h->pair_since = INT64_MAX / 2;
    h->err[i][0] = 0;
}

void cb_hub_forget(cb_hub_t *h, int port) {
    int i = idx(port);
    if (i < 0) return;
    if (h->pair_port == i) h->pair_port = -1;
    memset(&h->conf.port[i], 0, sizeof h->conf.port[i]);
    h->pending[i] = -1;
    h->err[i][0] = 0;
    save(h);
    rebuild(h);
}

bool cb_hub_bind(cb_hub_t *h, int port, int from, int channel) {
    int i = idx(port), j = idx(from);
    if (i < 0 || j < 0 || i == j || channel < 0 || channel >= CB_GGS_CHANNELS || h->conf.port[j].driver != D_GGS) return false;
    h->conf.port[i] = h->conf.port[j];
    h->conf.port[i].channel = (uint8_t)channel;
    h->pending[i] = -1;
    if (h->pair_port == i) h->pair_port = -1;
    save(h);
    rebuild(h);
    return true;
}

bool cb_hub_set_channel(cb_hub_t *h, int port, int channel) {
    int i = idx(port);
    if (i < 0 || h->conf.port[i].driver != D_GGS || channel < 0 || channel >= CB_GGS_CHANNELS) return false;
    h->conf.port[i].channel = (uint8_t)channel;
    h->pending[i] = -1;
    link_t *l = link_of(h, i);
    if (l) l->config_at = 0;
    save(h);
    return true;
}

int cb_hub_get_channel(cb_hub_t *h, int port) {
    int i = idx(port);
    return i >= 0 && h->conf.port[i].driver == D_GGS ? h->conf.port[i].channel : -1;
}

bool cb_hub_set_readonly(cb_hub_t *h, int port, bool ro) {
    int i = idx(port);
    if (i < 0 || !h->conf.port[i].driver || (!ro && h->conf.port[i].driver == D_VIVOSUN)) return false;
    h->conf.port[i].readonly = ro;
    h->pending[i] = -1;
    save(h);
    return true;
}

bool cb_hub_is_readonly(cb_hub_t *h, int port) {
    int i = idx(port);
    return i < 0 || !h->conf.port[i].driver || h->conf.port[i].readonly;
}

bool cb_hub_pairing(cb_hub_t *h, int port) { return idx(port) >= 0 && h->pair_port == idx(port); }

const char *cb_hub_error(cb_hub_t *h, int port) {
    int i = idx(port);
    if (i < 0) return "";
    if (h->err[i][0]) return h->err[i];
    link_t *l = link_of(h, i);
    return l ? l->err : "";
}

static int slot_of(int product) { return product == 1002 ? 0 : product == 1003 ? 1 : -1; }

bool cb_hub_set_key(cb_hub_t *h, int product, const char *key, const char *iv) {
    int s = slot_of(product);
    if (s < 0 || !key || !iv || strlen(key) != 16 || strlen(iv) != 16) return false;
    memcpy(h->keys.k[s].key, key, 16);
    memcpy(h->keys.k[s].iv, iv, 16);
    h->keys.k[s].set = true;
    return !h->env.save || h->env.save(h->env.store_ctx, "keys", &h->keys, sizeof h->keys);
}

void cb_hub_clear_keys(cb_hub_t *h) {
    memset(&h->keys, 0, sizeof h->keys);
    if (h->env.save) h->env.save(h->env.store_ctx, "keys", &h->keys, sizeof h->keys);
    for (int k = 0; k < CB_PORTS; k++)
        if (h->link[k].driver == D_GGS && (h->link[k].state == L_UP || h->link[k].state == L_CONNECTING)) cut(h, &h->link[k], "Schluessel geloescht");
}

bool cb_hub_has_key(cb_hub_t *h, int product) { return key_for(h, product) != NULL; }

bool cb_hub_console(cb_hub_t *h, const char *line) {
    char cmd[8], a[8], key[20], iv[20], rest[2];
    int n = line ? sscanf(line, "%7s %7s %19s %19s %1s", cmd, a, key, iv, rest) : 0;
    bool ok = false;
    if (n >= 2 && !strcmp(cmd, "ggskey")) {
        if (n == 2 && !strcmp(a, "clear")) { cb_hub_clear_keys(h); ok = true; }
        else if (n == 4) ok = cb_hub_set_key(h, atoi(a), key, iv);
    }
    memset(key, 0, sizeof key);
    memset(iv, 0, sizeof iv);
    return ok;
}

cb_hub_t *cb_hub_new(const cb_env_t *env) {
    cb_hub_t *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->env = *env;
    h->pair_port = -1;
    for (int i = 0; i < CB_PORTS; i++) h->pending[i] = h->port_link[i] = -1;
    if (!env->load || !env->load(env->store_ctx, "keys", &h->keys, sizeof h->keys)) memset(&h->keys, 0, sizeof h->keys);
    if (!env->load || !env->load(env->store_ctx, "ports", &h->conf, sizeof h->conf) || h->conf.version != 1) memset(&h->conf, 0, sizeof h->conf);
    h->conf.version = 1;
    for (int i = 0; i < CB_PORTS; i++) {
        port_conf_t *c = &h->conf.port[i];
        if (c->driver > D_VIVOSUN || c->channel >= CB_GGS_CHANNELS) memset(c, 0, sizeof *c);
        c->hw[12] = 0;
    }
    rebuild(h);
    return h;
}

void cb_hub_free(cb_hub_t *h) {
    if (!h) return;
    for (int k = 0; k < CB_PORTS; k++) link_free(h, &h->link[k]);
    free(h);
}
