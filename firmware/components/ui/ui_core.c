/* Tastenlogik wie im Original (FUN_42022c44 / KeyProcess), Erweiterungen: Funkports, lokales MQTT. */
#include "ui_core.h"
#include <string.h>

#define LONG_MS      1000
#define RESET_MS     2000
#define FACTORY_MS   4000
#define PORT_LONG_MS 5000
#define FAST_MS      5000      /* ab hier 10er-Schritte */

enum { EV_MODE, EV_UP, EV_DOWN, EV_SET, EV_PORT, EV_MODE_L, EV_SET_L, EV_PORT_L, EV_RESET, EV_FACTORY, EV_WEB };

#define WEB_MS 5000

static const uint8_t BL[6] = {0, 10, 40, 100, 40, 100};

static void apply_backlight(ui_t *u)
{
    if (u->ops->backlight) u->ops->backlight(u->dimmed ? 0 : BL[u->cfg.backlight]);
}

void ui_core_init(ui_t *u, const ui_ops_t *ops)
{
    ui_cfg_t cfg = u->cfg;
    memset(u, 0, sizeof *u);
    u->cfg = cfg;
    ui_cfg_sanitize(&u->cfg);
    u->ops = ops;
    u->k_swallow = true;       /* beim Start gehaltene Tasten ignorieren */
    apply_backlight(u);
}

static bool radio(int port) { return port >= 5; }

/* Funkplaetze: gekoppelte, dazu der erste freie (damit man koppeln kann) */
bool ui_radio_shown(const ui_t *u, int port)
{
    if (!radio(port)) return false;
    if (u->in[port].present) return true;
    for (int i = 5; i < port; i++)
        if (!u->in[i].present) return false;
    return true;
}

bool ui_managed(const ui_t *u, int port) { return u->cfg.managed >> port & 1; }

static void manage(ui_t *u, int port)
{
    u->cfg.managed |= (uint16_t)(1u << port);
    u->dirty = true;
}

/* neues oder entferntes Funkgeraet: alte Einstellungen gelten nicht fuer das naechste */
static void unmanage(ui_t *u, int port)
{
    ui_cfg_t d;
    ui_cfg_defaults(&d);
    u->cfg.port[port] = d.port[port];
    u->cfg.managed &= (uint16_t)~(1u << port);
    for (int i = 0; i < UI_RULES; i++)
        if (u->cfg.rule[i].port == port) memset(&u->cfg.rule[i], 0, sizeof u->cfg.rule[i]);
    ui_rt_restart(&u->rt[port]);
    u->dirty = true;
}

void ui_core_adopt(ui_t *u)
{
    for (int i = 1; i < UI_PORTS; i++) {
        if (ui_managed(u, i) || !u->in[i].online) continue;
        ui_port_cfg_t *p = &u->cfg.port[i];
        p->mode = u->in[i].level ? M_ON : M_OFF;
        if (u->in[i].level) p->on_lvl = u->in[i].level;
        else p->off_lvl = 0;
    }
}

void ui_core_unpaired(ui_t *u, int port) { unmanage(u, port); }

static void next_port(ui_t *u)
{
    int p = u->cfg.selected;
    for (int i = 0; i < UI_PORTS; i++) {
        p = (p + 1) % UI_PORTS;
        if (p == 0 || (p < 5 ? u->in[p].present : ui_radio_shown(u, p))) break;
    }
    u->cfg.selected = (uint8_t)p;
    u->dirty = true;
    u->hold_ms = 2000;
}

static int wrap(int v, int lo, int hi) { return v > hi ? lo : v < lo ? hi : v; }

/* Schwellwert mit AUS-Stellung zwischen Ende und Anfang */
static int16_t step_off(int16_t v, int d, int lo, int hi)
{
    if (v == VAL_OFF) return (int16_t)(d > 0 ? lo : hi);
    int n = v + d;
    return (n < lo || n > hi) ? VAL_OFF : (int16_t)n;
}

static int f_to_c(int f) { return ((f - 32) * 5 + (f >= 32 ? 4 : -4)) / 9; }
static int c_to_f(int c) { return (c * 18 + (c >= 0 ? 325 : 315)) / 10; }

static void temp_thr(ui_temp_t *t, bool unit_c, int d)
{
    if (unit_c) {
        t->c = step_off(t->c, d, 0, 90);
        t->f = t->c == VAL_OFF ? VAL_OFF : (int16_t)c_to_f(t->c);
    } else {
        t->f = step_off(t->f, d, 32, 194);
        t->c = t->f == VAL_OFF ? VAL_OFF : (int16_t)f_to_c(t->f);
    }
}

/* Differenzwerte (Uebergang/Puffer): 0 = OFF, F 1..20, C 1..10, C = F/2 */
static void temp_delta(ui_temp_t *t, bool unit_c, int d)
{
    if (unit_c) {
        t->c = (int16_t)wrap(t->c + d, 0, 10);
        t->f = (int16_t)(t->c * 2);
    } else {
        t->f = (int16_t)wrap(t->f + d, 0, 20);
        t->c = (int16_t)((t->f + 1) / 2);
    }
}

static void cal_temp(int8_t *f, int8_t *c, bool unit_c, int d)
{
    if (unit_c) { *c = (int8_t)wrap(*c + d, -10, 10); *f = (int8_t)(*c * 2); }
    else        { *f = (int8_t)wrap(*f + d, -20, 20); *c = (int8_t)(*f / 2); }
}

static uint16_t step_dur(uint16_t v, int d)     /* 0:00..24:00 */
{
    int n = v + d;
    if (n > 1440) n = v == 1440 ? 0 : 1440;
    if (n < 0) n = v == 0 ? 1440 : 0;
    return (uint16_t)n;
}

/* 0:00..23:59, "--:--" liegt wie im Original zwischen 11:59 und 12:00 */
static int16_t step_clocktime(int16_t v, int d)
{
    if (v == VAL_OFF) return d > 0 ? 720 : 719;
    int n = v + d;
    if ((d > 0 && v < 720 && n >= 720) || (d < 0 && v >= 720 && n < 720)) return VAL_OFF;
    return (int16_t)((n + 1440) % 1440);
}

/* Hoch/runter auf dem Startbildschirm: Wert des aktuellen Modus. d = +-1, big = 10er-Schritte */
static void edit_mode_value(ui_t *u, int d, bool big)
{
    ui_port_cfg_t *p = &u->cfg.port[u->cfg.selected];
    ui_port_rt_t *rt = &u->rt[u->cfg.selected];
    int t = d * (big ? 10 : 1);
    manage(u, u->cfg.selected);
    switch (p->mode) {
    case M_OFF:       p->off_lvl = (uint8_t)wrap(p->off_lvl + d, 0, 10); break;
    case M_ON:        p->on_lvl = (uint8_t)wrap(p->on_lvl + d, 0, 10); break;
    case M_AUTO_HT:   temp_thr(&p->t_hi, u->cfg.unit_c, d); break;
    case M_AUTO_LT:   temp_thr(&p->t_lo, u->cfg.unit_c, d); break;
    case M_AUTO_HH:   p->h_hi = step_off(p->h_hi, d, 0, 100); break;
    case M_AUTO_LH:   p->h_lo = step_off(p->h_lo, d, 0, 100); break;
    case M_VPD_HI:    p->v_hi = step_off(p->v_hi, d, 1, 99); break;
    case M_VPD_LO:    p->v_lo = step_off(p->v_lo, d, 0, 99); break;
    case M_TIMER_ON:  p->timer_on = step_dur(p->timer_on, t); ui_rt_restart(rt); break;
    case M_TIMER_OFF: p->timer_off = step_dur(p->timer_off, t); ui_rt_restart(rt); break;
    case M_CYCLE_ON:  p->cyc_on = step_dur(p->cyc_on, t); ui_rt_restart(rt); break;
    case M_CYCLE_OFF: p->cyc_off = step_dur(p->cyc_off, t); ui_rt_restart(rt); break;
    case M_SCHED_ON:  p->sch_on = step_clocktime(p->sch_on, t); ui_rt_restart(rt); break;
    case M_SCHED_OFF: p->sch_off = step_clocktime(p->sch_off, t); ui_rt_restart(rt); break;
    }
    u->dirty = true;
}

/* hoch+runter: Wert zuruecksetzen */
static void reset_mode_value(ui_t *u)
{
    manage(u, u->cfg.selected);
    ui_port_cfg_t *p = &u->cfg.port[u->cfg.selected];
    switch (p->mode) {
    case M_OFF:       p->off_lvl = 0; break;
    case M_ON:        p->on_lvl = 10; break;
    case M_AUTO_HT:   p->t_hi.c = p->t_hi.f = VAL_OFF; break;
    case M_AUTO_LT:   p->t_lo.c = p->t_lo.f = VAL_OFF; break;
    case M_AUTO_HH:   p->h_hi = VAL_OFF; break;
    case M_AUTO_LH:   p->h_lo = VAL_OFF; break;
    case M_VPD_HI:    p->v_hi = VAL_OFF; break;
    case M_VPD_LO:    p->v_lo = VAL_OFF; break;
    case M_TIMER_ON:  p->timer_on = 0; break;
    case M_TIMER_OFF: p->timer_off = 0; break;
    case M_CYCLE_ON:  p->cyc_on = 0; break;
    case M_CYCLE_OFF: p->cyc_off = 0; break;
    case M_SCHED_ON:  p->sch_on = VAL_OFF; break;
    case M_SCHED_OFF: p->sch_off = VAL_OFF; break;
    }
    ui_rt_restart(&u->rt[u->cfg.selected]);
    u->dirty = true;
}

static int next_page(int page)       /* 1,2,3,6..14 (4 und 5 gibt es nicht) */
{
    if (page == 3) return 6;
    return page >= 14 ? 0 : page + 1;
}

static void leave_setting(ui_t *u)
{
    if (u->clock_edit) {
        u->clock_s = u->edit_clock_s;
        if (u->ops->set_clock) u->ops->set_clock(u->edit_clock_s);
        u->clock_edit = false;
    }
    u->screen = SCR_MAIN;
}

/* d = +-1; 0 = Zuruecksetzen */
static void edit_setting(ui_t *u, int d, bool big)
{
    ui_cfg_t *c = &u->cfg;
    ui_port_cfg_t *p = &c->port[c->selected];
    switch (u->page) {
    case 1: c->backlight = (uint8_t)(d ? wrap(c->backlight + d, 1, 5) : 3); apply_backlight(u); break;
    case 2: c->unit_c = d ? !c->unit_c : 0; break;
    case 3:
        if (!u->clock_edit) u->edit_clock_s = u->clock_s - u->clock_s % 60;
        u->clock_edit = true;
        u->edit_clock_s = d ? (u->edit_clock_s + 86400 + d * (big ? 600 : 60)) % 86400 : 0;
        break;
    case 6: if (d) cal_temp(&c->cal_t_f, &c->cal_t_c, c->unit_c, d); else c->cal_t_f = c->cal_t_c = 0; break;
    case 7: c->cal_h = (int8_t)(d ? wrap(c->cal_h + d, -10, 10) : 0); break;
    case 8: if (d) cal_temp(&c->leaf_f, &c->leaf_c, c->unit_c, d); else c->leaf_f = c->leaf_c = 0; break;
    case 9:  if (d) temp_delta(&p->tr_t, c->unit_c, d); else p->tr_t = (ui_temp_t){0, 0}; p->use_buffer = 0; break;
    case 10: p->tr_h = (uint8_t)(d ? wrap(p->tr_h + d, 0, 10) : 0); p->use_buffer = 0; break;
    case 11: p->tr_v = (uint8_t)(d ? wrap(p->tr_v + d, 0, 10) : 0); p->use_buffer = 0; break;
    case 12: if (d) temp_delta(&p->buf_t, c->unit_c, d); else p->buf_t = (ui_temp_t){0, 0}; p->use_buffer = 1; break;
    case 13: p->buf_h = (uint8_t)(d ? wrap(p->buf_h + d, 0, 10) : 0); p->use_buffer = 1; break;
    case 14: p->buf_v = (uint8_t)(d ? wrap(p->buf_v + d, 0, 10) : 0); p->use_buffer = 1; break;
    }
    u->dirty = true;
}

static void edit_net(ui_t *u, int d, bool big)
{
    ui_net_t *n = &u->net;
    int step = d * (big ? 10 : 1);
    switch (u->page) {
    case NET_EN: n->enabled = d ? !n->enabled : 0; break;
    case NET_HA: n->ha = d ? !n->ha : 0; break;
    case NET_PORT_HI: {
        int hi = d ? wrap(n->port / 1000 + step, 0, 65) : 0;
        int v = hi * 1000 + n->port % 1000;
        n->port = (uint16_t)(v > 65535 ? 65535 : v);
        break;
    }
    case NET_PORT_LO: {
        int lo = d ? wrap(n->port % 1000 + step, 0, 999) : 0;
        int v = n->port / 1000 * 1000 + lo;
        n->port = (uint16_t)(v > 65535 ? 65535 : v);
        break;
    }
    default: {
        uint8_t *o = &n->ip[u->page - NET_IP1];
        *o = (uint8_t)(d ? wrap(*o + step, 0, 255) : 0);
        break;
    }
    }
}

static void open_net(ui_t *u)
{
    memset(&u->net, 0, sizeof u->net);
    if (u->ops->net_load) u->ops->net_load(&u->net);
    if (!(u->net.ip[0] | u->net.ip[1] | u->net.ip[2] | u->net.ip[3])) {
        u->net.ip[0] = 192; u->net.ip[1] = 168; u->net.ip[2] = 1; u->net.ip[3] = 1;
    }
    if (!u->net.port) u->net.port = 1883;
    u->screen = SCR_NET;
    u->page = NET_EN;
}

static void value_key(ui_t *u, int d, bool big)
{
    if (u->screen == SCR_MAIN) edit_mode_value(u, d, big);
    else if (u->screen == SCR_SETTING) edit_setting(u, d, big);
    else if (u->screen == SCR_NET) edit_net(u, d, big);
}

static void event(ui_t *u, int ev)
{
    ui_cfg_t *c = &u->cfg;
    ui_port_cfg_t *p = &c->port[c->selected];

    if (ev == EV_FACTORY) {
        ui_cfg_defaults(c);
        for (int i = 0; i < UI_PORTS; i++) ui_rt_restart(&u->rt[i]);
        u->screen = SCR_MAIN;
        u->clock_edit = false;
        u->dirty = true;
        apply_backlight(u);
        return;
    }
    if (c->locked) {                          /* gesperrt: nur SET lang entsperrt */
        if (ev == EV_SET_L) { c->locked = 0; u->dirty = true; }
        return;
    }
    if (ev == EV_WEB) {
        leave_setting(u);
        if (!u->ops->web_start || !u->ops->web_start()) u->err_ms = 2000;
        return;
    }
    switch (u->screen) {
    case SCR_MAIN:
        switch (ev) {
        case EV_MODE:   manage(u, c->selected); p->mode = (uint8_t)((p->mode + 1) % M_COUNT); u->dirty = true; u->hold_ms = 2000; break;
        case EV_MODE_L: manage(u, c->selected); p->mode = M_OFF; u->dirty = true; u->hold_ms = 2000; break;
        case EV_UP:     value_key(u, 1, false); break;
        case EV_DOWN:   value_key(u, -1, false); break;
        case EV_RESET:  reset_mode_value(u); break;
        case EV_SET:    u->screen = SCR_SETTING; u->page = 1; break;
        case EV_SET_L:  c->locked = 1; u->dirty = true; break;
        case EV_PORT:   next_port(u); break;
        case EV_PORT_L:
            if (radio(c->selected)) { u->screen = SCR_RADIO; u->page = 0; }
            else open_net(u);
            break;
        }
        break;
    case SCR_SETTING:
        switch (ev) {
        case EV_SET:
            if (u->clock_edit) leave_setting(u), u->screen = SCR_SETTING;
            u->page = (uint8_t)next_page(u->page);
            if (!u->page) u->screen = SCR_MAIN;
            break;
        case EV_MODE: case EV_MODE_L: leave_setting(u); break;
        case EV_UP:    value_key(u, 1, false); break;
        case EV_DOWN:  value_key(u, -1, false); break;
        case EV_RESET: edit_setting(u, 0, false); break;
        case EV_PORT:  leave_setting(u); next_port(u); break;
        }
        break;
    case SCR_NET:
        switch (ev) {
        case EV_MODE:  u->page = (uint8_t)((u->page + 1) % NET_ITEMS); break;
        case EV_UP:    value_key(u, 1, false); break;
        case EV_DOWN:  value_key(u, -1, false); break;
        case EV_RESET: edit_net(u, 0, false); break;
        case EV_SET:
            if (u->ops->net_save && u->ops->net_save(&u->net)) u->screen = SCR_MAIN;
            else u->err_ms = 2000;
            break;
        case EV_PORT: case EV_MODE_L: u->screen = SCR_MAIN; break;    /* verwerfen */
        }
        break;
    case SCR_RADIO:
        switch (ev) {
        case EV_SET:
            u->page = 1;                                /* sucht */
            unmanage(u, c->selected);
            if (u->ops->pair) u->ops->pair(c->selected);
            break;
        case EV_RESET:
            if (u->ops->forget) u->ops->forget(c->selected);
            unmanage(u, c->selected);
            u->screen = SCR_MAIN;
            break;
        case EV_MODE: case EV_PORT: case EV_MODE_L: u->screen = SCR_MAIN; break;
        }
        break;
    }
}

/* Wiederholabstand beim Halten, wie im Original: Werte 100 ms, Zeiten 200 ms, Einstellungen 500 ms */
static uint32_t repeat_ms(const ui_t *u)
{
    if (u->screen == SCR_SETTING) return u->page == 3 ? 100 : 500;
    if (u->screen == SCR_NET) return 100;
    uint8_t m = u->cfg.port[u->cfg.selected].mode;
    return (m >= M_AUTO_HT && m <= M_VPD_LO) || m >= M_SCHED_ON ? 100 : 200;
}

static void decode(ui_t *u, uint8_t mask)
{
    if (mask) {
        if (u->k_swallow) return;
        if (!u->k_union) {
            u->k_ms = 0;
            u->k_fired = false;
            u->idle_ms = 0;
            if (u->dimmed) {                  /* erster Druck weckt nur */
                u->dimmed = false;
                u->k_swallow = true;
                apply_backlight(u);
                return;
            }
        }
        u->idle_ms = 0;
        u->k_union |= mask;
        u->k_ms += UI_TICK_MS;
        uint8_t k = u->k_union;

        if (k == (K_MODE | K_SET)) {          /* 5 s: Einrichtungs-WLAN (Aufkleber) */
            if (!u->k_fired && u->k_ms >= WEB_MS) { u->k_fired = true; event(u, EV_WEB); }
        } else if (k == (K_UP | K_DOWN)) {
            if (!u->k_fired && u->k_ms >= RESET_MS) { u->k_fired = true; event(u, EV_RESET); }
        } else if (k == (K_MODE | K_UP | K_DOWN)) {
            if (!u->k_fired && u->k_ms >= FACTORY_MS) { u->k_fired = true; event(u, EV_FACTORY); u->k_swallow = true; u->k_union = 0; }
        } else if (k == K_PORT) {
            if (!u->k_fired && u->k_ms >= PORT_LONG_MS) { u->k_fired = true; event(u, EV_PORT_L); }
        } else if (k == K_MODE || k == K_SET) {
            if (!u->k_fired && u->k_ms >= LONG_MS) { u->k_fired = true; event(u, k == K_MODE ? EV_MODE_L : EV_SET_L); }
        } else if ((k == K_UP || k == K_DOWN) && mask == k && u->k_ms >= LONG_MS) {
            if (!u->k_fired) { u->k_fired = true; u->k_rep_ms = 0; }
            if (u->k_rep_ms == 0 && !u->cfg.locked) {
                value_key(u, k == K_UP ? 1 : -1, u->k_ms >= FAST_MS);
                u->k_rep_ms = repeat_ms(u);
            }
            u->k_rep_ms -= UI_TICK_MS;
        }
        return;
    }
    u->k_swallow = false;
    uint8_t k = u->k_union;
    u->k_union = 0;
    if (!k || u->k_fired || u->k_ms < 2 * UI_TICK_MS) return;       /* Prellen */
    /* MODE+SET ersetzt die PORT-Taste, solange hal sie nicht liefert: kurz = PORT, 1..5 s = PORT lang */
    if (k == (K_MODE | K_SET)) { event(u, u->k_ms < LONG_MS ? EV_PORT : EV_PORT_L); return; }
    if (k == K_PORT) { event(u, EV_PORT); return; }                 /* kurz bis 5 s */
    if (u->k_ms >= LONG_MS) return;
    if (k == K_MODE) event(u, EV_MODE);
    else if (k == K_UP) event(u, EV_UP);
    else if (k == K_DOWN) event(u, EV_DOWN);
    else if (k == K_SET) event(u, EV_SET);
}

void ui_core_keys(ui_t *u, uint8_t mask)
{
    u->ms += UI_TICK_MS;
    u->idle_ms += UI_TICK_MS;
    u->hold_ms = u->hold_ms > UI_TICK_MS ? u->hold_ms - UI_TICK_MS : 0;
    u->err_ms = u->err_ms > UI_TICK_MS ? u->err_ms - UI_TICK_MS : 0;
    decode(u, mask);

    /* Zeitueberschreitungen */
    if (u->screen == SCR_SETTING && u->idle_ms >= 5000) leave_setting(u);
    if (u->screen == SCR_NET && u->idle_ms >= 30000) u->screen = SCR_MAIN;
    if (u->screen == SCR_RADIO) {
        if (u->page == 1 && !u->pairing && u->in[u->cfg.selected].present && u->idle_ms >= 3000) u->screen = SCR_MAIN;
        if (u->idle_ms >= 60000) u->screen = SCR_MAIN;
    }
    if (!u->dimmed && u->cfg.backlight >= 4 && u->idle_ms >= 15000) {
        u->dimmed = true;
        apply_backlight(u);
    }
}

void ui_core_remote_set(ui_t *u, int port, int level)
{
    if (port < 1 || port >= UI_PORTS || level < 0 || level > 10) return;
    /* "alle" gewaehlt: Kabelports haengen an Port 0, deshalb auf den einzelnen Port umschalten */
    if (u->cfg.selected == 0 && port < 5) u->cfg.selected = (uint8_t)port;
    ui_port_cfg_t *p = &u->cfg.port[port];
    if (level) { p->mode = M_ON; p->on_lvl = (uint8_t)level; }
    else       { p->mode = M_OFF; p->off_lvl = 0; }
    ui_rt_restart(&u->rt[port]);
    manage(u, port);
}

bool ui_core_web_port(ui_t *u, int port)
{
    if (port < 1 || port >= UI_PORTS) return false;
    /* nie eingestellt und Zustand unbekannt: Vorgaben wuerden das Geraet ausschalten */
    return ui_managed(u, port) || u->in[port].online;
}

void ui_core_web_port_done(ui_t *u, int port)
{
    if (u->cfg.selected == 0 && port < 5) u->cfg.selected = (uint8_t)port;
    manage(u, port);
}
