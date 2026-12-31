/* Zeichnet den Bildschirm in den Bildspeicher. Segmentbelegung: ui_segments.h, Deutung: hardware/UI.md */
#include "ui_core.h"
#include "ui_segments.h"
#include <string.h>

enum { C_BLANK = 10, C_E = 11, C_L = 12, C_O = 13, C_H = 14, C_I = 15, C_F = 16, C_N = 17, C_r = 18, C_d = 19 };

static void on(uint8_t *f, int bit, int addr) { f[addr] |= (uint8_t)(1u << (bit - 1)); }

static void put(uint8_t *f, int group, int ch)
{
    for (int i = 0; i < 7; i++)
        if (UI_FONT[ch][i]) on(f, UI_GROUPS[group][i][0], UI_GROUPS[group][i][1]);
}

/* Zeichen ausserhalb der Schrift: Bit 0..6 = Segment a..g */
static void glyph(uint8_t *f, int group, unsigned segs)
{
    for (int i = 0; i < 7; i++)
        if (segs & (1u << i)) on(f, UI_GROUPS[group][i][0], UI_GROUPS[group][i][1]);
}

static void dash(uint8_t *f, int group) { on(f, UI_GROUPS[group][6][0], UI_GROUPS[group][6][1]); }

/* zwei Stellen, fuehrende Null nur wenn zero */
static void two(uint8_t *f, int gz, int ge, int v, bool zero)
{
    if (v >= 10 || zero) put(f, gz, v / 10 % 10);
    put(f, ge, v % 10);
}

/* ---- grosses Einstellfeld (4 Stellen) ---- */

static void big_off(uint8_t *f) { put(f, G_M_2, C_O); put(f, G_M_3, C_F); put(f, G_M_4, C_F); }

static void big_num(uint8_t *f, int v)                 /* 0..9999 */
{
    if (v >= 1000) put(f, G_M_1, v / 1000 % 10);
    if (v >= 100) put(f, G_M_2, v / 100 % 10);
    if (v >= 10) put(f, G_M_3, v / 10 % 10);
    put(f, G_M_4, v % 10);
}

static void big_signed(uint8_t *f, int v)              /* -99..199 */
{
    if (v <= -10) dash(f, G_M_2);
    else if (v < 0) dash(f, G_M_3);
    big_num(f, v < 0 ? -v : v);
}

static void big_temp(uint8_t *f, ui_temp_t t, bool unit_c)
{
    if (t.c == VAL_OFF) { big_off(f); return; }
    big_signed(f, unit_c ? t.c : t.f);
    on(f, 4, 8);
}

static void big_hum(uint8_t *f, int v)
{
    if (v == VAL_OFF) { big_off(f); return; }
    big_num(f, v);
    on(f, 4, 8); on(f, 5, 8);
}

static void big_vpd(uint8_t *f, int v)                 /* 0,1 kPa: x.x */
{
    if (v == VAL_OFF) { big_off(f); return; }
    if (v >= 100) put(f, G_M_2, v / 100 % 10);
    put(f, G_M_3, v / 10 % 10);
    put(f, G_M_4, v % 10);
    on(f, 8, 6); on(f, 8, 3);
}

static void big_duration(uint8_t *f, int min)          /* HH:MM */
{
    two(f, G_M_1, G_M_2, min / 60, false);
    two(f, G_M_3, G_M_4, min % 60, true);
    on(f, 8, 4);
}

static void big_clocktime(uint8_t *f, int min)         /* 12-h mit AM/PM, VAL_OFF = --:-- */
{
    if (min == VAL_OFF) {
        dash(f, G_M_1); dash(f, G_M_2); dash(f, G_M_3); dash(f, G_M_4);
        on(f, 8, 4);
        return;
    }
    int h = min / 60, h12 = h % 12 ? h % 12 : 12;
    two(f, G_M_1, G_M_2, h12, false);
    two(f, G_M_3, G_M_4, min % 60, true);
    on(f, 8, 4);
    on(f, h < 12 ? 6 : 7, 8);
}

/* ---- feste Bereiche ---- */

static void draw_clock(uint8_t *f, uint32_t s)
{
    int h = (int)(s / 3600) % 24, m = (int)(s / 60) % 60, h12 = h % 12 ? h % 12 : 12;
    if (h12 >= 10) on(f, 1, 14);
    put(f, G_CLK_H, h12 % 10);
    put(f, G_CLK_MZ, m / 10);
    put(f, G_CLK_ME, m % 10);
    on(f, 1, 12);
    on(f, h < 12 ? 5 : 1, 9);
}

static void arrow(uint8_t *f, int trend, int bit_up, int bit_down, int addr)
{
    if (trend > 0) on(f, bit_up, addr);
    else if (trend < 0) on(f, bit_down, addr);
}

static void draw_climate(const ui_t *u, uint8_t *f)
{
    bool c = u->cfg.unit_c;
    on(f, 1, c ? 35 : 33);
    on(f, 1, 42);
    on(f, 5, 37);
    on(f, 8, 33);
    if (!u->cl.valid) {
        dash(f, G_T_Z); dash(f, G_T_E); dash(f, G_H_Z); dash(f, G_H_E);
        dash(f, G_V_1); dash(f, G_V_2); dash(f, G_V_3);
        return;
    }
    int raw = c ? u->cl.t_c100 : u->cl.t_f100;
    int t = (raw + (raw < 0 ? -50 : 50)) / 100;
    if (t < -19 || (!c && t < -9)) { put(f, G_T_Z, C_L); put(f, G_T_E, C_O); }
    else if (t >= 200) { put(f, G_T_Z, C_H); put(f, G_T_E, C_I); }
    else {
        if (t < 0) { on(f, 3, 31); t = -t; }
        if (t >= 100) on(f, 1, 31);
        two(f, G_T_Z, G_T_E, t % 100, t >= 100);
    }
    int h = (u->cl.h100 + 50) / 100;
    if (h >= 100) on(f, 8, 38);
    two(f, G_H_Z, G_H_E, h % 100, h >= 100);
    int v = (u->cl.vpd1000 + 50) / 100;              /* 0,1 kPa */
    if (v >= 100) put(f, G_V_1, v / 100 % 10);
    put(f, G_V_2, v / 10 % 10);
    put(f, G_V_3, v % 10);
    arrow(f, u->trend[0], 2, 4, 35);                 /* 2 steigt, 1 faellt (Original) */
    if (u->trend[1] > 0) on(f, 2, 42); else if (u->trend[1] < 0) on(f, 3, 43);
    arrow(f, u->trend[2], 6, 8, 37);
}

static void draw_mode_icon(uint8_t *f, int mode)
{
    static const uint8_t ICON[M_COUNT][5][2] = {
        [M_OFF]       = {{1, 27}},
        [M_ON]        = {{1, 28}},
        [M_AUTO_HT]   = {{5, 27}},
        [M_AUTO_LT]   = {{6, 27}},
        [M_AUTO_HH]   = {{7, 27}},
        [M_AUTO_LH]   = {{8, 27}},
        [M_VPD_HI]    = {{1, 29}, {5, 27}, {5, 28}, {6, 28}},
        [M_VPD_LO]    = {{1, 29}, {6, 27}, {5, 28}, {6, 28}},
        [M_TIMER_ON]  = {{2, 27}, {4, 27}},
        [M_TIMER_OFF] = {{2, 27}, {4, 29}},
        [M_CYCLE_ON]  = {{2, 29}, {4, 27}, {4, 29}, {3, 27}},
        [M_CYCLE_OFF] = {{2, 29}, {4, 27}, {4, 29}, {4, 28}},
        [M_SCHED_ON]  = {{3, 28}, {4, 27}, {4, 29}, {3, 27}},
        [M_SCHED_OFF] = {{3, 28}, {4, 27}, {4, 29}, {4, 28}},
    };
    static const uint8_t AUTO_COMMON[7][2] = {{2, 28}, {5, 28}, {6, 28}, {5, 29}, {6, 29}, {7, 28}, {7, 29}};
    on(f, 4, 2);
    for (int i = 0; i < 5 && ICON[mode][i][0]; i++) on(f, ICON[mode][i][0], ICON[mode][i][1]);
    if (mode >= M_AUTO_HT && mode <= M_AUTO_LH)
        for (int i = 0; i < 7; i++) on(f, AUTO_COMMON[i][0], AUTO_COMMON[i][1]);
}

static void draw_mode_value(const ui_t *u, uint8_t *f, const ui_port_cfg_t *p)
{
    bool c = u->cfg.unit_c;
    switch (p->mode) {
    case M_OFF:       big_num(f, p->off_lvl); break;
    case M_ON:        big_num(f, p->on_lvl); break;
    case M_AUTO_HT:   big_temp(f, p->t_hi, c); break;
    case M_AUTO_LT:   big_temp(f, p->t_lo, c); break;
    case M_AUTO_HH:   big_hum(f, p->h_hi); break;
    case M_AUTO_LH:   big_hum(f, p->h_lo); break;
    case M_VPD_HI:    big_vpd(f, p->v_hi); break;
    case M_VPD_LO:    big_vpd(f, p->v_lo); break;
    case M_TIMER_ON:  big_duration(f, p->timer_on); break;
    case M_TIMER_OFF: big_duration(f, p->timer_off); break;
    case M_CYCLE_ON:  big_duration(f, p->cyc_on); break;
    case M_CYCLE_OFF: big_duration(f, p->cyc_off); break;
    case M_SCHED_ON:  big_clocktime(f, p->sch_on); break;
    case M_SCHED_OFF: big_clocktime(f, p->sch_off); break;
    }
}

/* Countdown-Zeile wie FUN_4202e4c8: ab 1 min H:MM (aufgerundet), darunter Sekunden */
static void draw_countdown(uint8_t *f, const ui_port_rt_t *rt)
{
    uint32_t s = rt->remain_s;
    if (s > 60 && s % 60) s += 60 - s % 60;
    int h = (int)(s / 3600), m = (int)(s % 3600 / 60);
    if (rt->counting) on(f, 1, 8);
    on(f, rt->to_on ? 2 : 3, 8);
    if (!h && !m) {
        two(f, G_CD_3, G_CD_4, (int)(s % 60), false);
        return;
    }
    two(f, G_CD_1, G_CD_2, h, false);
    two(f, G_CD_3, G_CD_4, m, true);
    on(f, 1, 4);
}

/* Port-Kachel 0..4 (FUN_4202f394 / f434): Stufe, "--" (Funk ohne Verbindung) oder leer */
static void draw_tile(const ui_t *u, uint8_t *f, int tile, int port)
{
    int g = G_TL0_0 + tile * 3;
    if (!u->in[port].present) return;
    if (port >= 5 && !u->in[port].online) { dash(f, g); dash(f, g + 1); return; }
    two(f, g, g + 1, u->in[port].level, false);
}

static void draw_ports(const ui_t *u, uint8_t *f)
{
    static const uint8_t MARK[5][2] = {{4, 24}, {5, 24}, {4, 18}, {4, 15}, {8, 12}};
    int sel = u->cfg.selected;
    bool bank2 = sel >= 5;
    for (int t = 1; t <= 4; t++) draw_tile(u, f, t, bank2 ? t + 4 : t);
    if (sel == 0) two(f, G_TL0_0, G_TL0_1, u->cfg.port[0].mode == M_OFF ? u->cfg.port[0].off_lvl : u->cfg.port[0].on_lvl, false);
    int tile = bank2 ? sel - 4 : sel;
    if (!bank2 || (u->ms / 500) % 2 == 0) on(f, MARK[tile][0], MARK[tile][1]);   /* Funk: blinkt */

    /* grosse Stufe oben links */
    on(f, 1, 36);
    int level = sel ? u->in[sel].level : u->in[1].level;
    if (sel >= 5 && !u->in[sel].online) { dash(f, G_LV_Z); dash(f, G_LV_E); }
    else if (level >= 10) { put(f, G_LV_Z, 1); put(f, G_LV_E, 0); }
    else put(f, G_LV_E, level);
}

/* Seitensymbole der Einstellungen (FUN_4202e0cc) */
static void draw_page_icon(uint8_t *f, int page)
{
    static const uint8_t I[15][2][2] = {
        [1] = {{8, 28}}, [2] = {{8, 29}}, [3] = {{8, 31}},
        [6] = {{8, 30}, {6, 30}}, [7] = {{8, 30}, {5, 30}}, [8] = {{2, 30}, {1, 30}},
        [9] = {{7, 30}, {6, 30}}, [10] = {{7, 30}, {5, 30}}, [11] = {{7, 30}, {4, 30}},
        [12] = {{3, 30}, {6, 30}}, [13] = {{3, 30}, {5, 30}}, [14] = {{3, 30}, {4, 30}},
    };
    for (int i = 0; i < 2 && I[page][i][0]; i++) on(f, I[page][i][0], I[page][i][1]);
}

static void delta_temp(uint8_t *f, ui_temp_t t, bool c)
{
    int v = c ? t.c : t.f;
    if (!v) big_off(f); else { big_num(f, v); on(f, 4, 8); }
}

static void draw_setting(const ui_t *u, uint8_t *f)
{
    const ui_cfg_t *c = &u->cfg;
    const ui_port_cfg_t *p = &c->port[c->selected];
    draw_page_icon(f, u->page);
    switch (u->page) {
    case 1:
        if (c->backlight <= 3) big_num(f, c->backlight);
        else { glyph(f, G_M_3, 0x77); put(f, G_M_4, c->backlight - 2); }          /* "A2", "A3" */
        break;
    case 2: if (c->unit_c) glyph(f, G_M_4, 0x39); else put(f, G_M_4, C_F); break;  /* "C" / "F" */
    case 3: big_clocktime(f, (int)((u->clock_edit ? u->edit_clock_s : u->clock_s) / 60)); break;
    case 6: big_signed(f, c->unit_c ? c->cal_t_c : c->cal_t_f); on(f, 4, 8); break;
    case 7: big_signed(f, c->cal_h); on(f, 4, 8); on(f, 5, 8); break;
    case 8: big_signed(f, c->unit_c ? c->leaf_c : c->leaf_f); on(f, 4, 8); break;
    case 9:  delta_temp(f, p->tr_t, c->unit_c); break;
    case 10: big_hum(f, p->tr_h ? p->tr_h : VAL_OFF); break;
    case 11: big_vpd(f, p->tr_v ? p->tr_v : VAL_OFF); break;
    case 12: delta_temp(f, p->buf_t, c->unit_c); break;
    case 13: big_hum(f, p->buf_h ? p->buf_h : VAL_OFF); break;
    case 14: big_vpd(f, p->buf_v ? p->buf_v : VAL_OFF); break;
    }
}

/* MQTT-Menue: Punktnummer 1..8 in der Feuchte-Zeile, Wert gross, Verbindung (0/1) unten */
static void draw_net(const ui_t *u, uint8_t *f)
{
    const ui_net_t *n = &u->net;
    put(f, G_H_E, u->page + 1);
    if (u->err_ms) { put(f, G_M_2, C_E); put(f, G_M_3, C_r); put(f, G_M_4, C_r); return; }
    switch (u->page) {
    case NET_EN:
    case NET_HA:
        if (u->page == NET_EN ? n->enabled : n->ha) { put(f, G_M_3, C_O); put(f, G_M_4, C_N); }
        else big_off(f);
        break;
    case NET_PORT_HI: big_num(f, n->port / 1000); break;
    case NET_PORT_LO: { int lo = n->port % 1000; put(f, G_M_2, lo / 100); put(f, G_M_3, lo / 10 % 10); put(f, G_M_4, lo % 10); break; }
    default: big_num(f, n->ip[u->page - NET_IP1]); break;
    }
    put(f, G_CD_4, u->mqtt_up ? 1 : 0);
}

void ui_draw(const ui_t *u, uint8_t f[UI_FRAME])
{
    memset(f, 0, UI_FRAME);
    on(f, 4, 26); on(f, 5, 26); on(f, 4, 20); on(f, 5, 20); on(f, 8, 14);   /* feste Rahmen */
    if (u->cfg.locked) on(f, 6, 42);
    if (u->web_active ? (u->ms / 500) % 2 : u->wifi_up) { on(f, 4, 43); on(f, 4, 42); on(f, 3, 42); }

    if (u->screen == SCR_NET) { draw_net(u, f); return; }

    draw_clock(f, u->screen == SCR_SETTING && u->clock_edit ? u->edit_clock_s : u->clock_s);
    draw_climate(u, f);
    draw_ports(u, f);

    if (u->screen == SCR_SETTING) { draw_setting(u, f); return; }
    if (u->screen == SCR_RADIO) {                       /* Portnummer gross; sucht: Sanduhr blinkt */
        if (u->pairing && (u->ms / 250) % 2) on(f, 1, 8);
        if (u->page == 1 && !u->pairing && !u->in[u->cfg.selected].present && u->idle_ms >= 1000) {
            put(f, G_M_2, C_E); put(f, G_M_3, C_r); put(f, G_M_4, C_r);      /* nichts gefunden */
        } else {
            big_num(f, u->cfg.selected);
        }
        return;
    }
    const ui_port_cfg_t *p = &u->cfg.port[u->cfg.selected];
    const ui_port_rt_t *rt = &u->rt[u->cfg.selected];
    draw_mode_icon(f, p->mode);
    if (u->err_ms) { put(f, G_M_2, C_E); put(f, G_M_3, C_r); put(f, G_M_4, C_r); }
    else draw_mode_value(u, f, p);
    if (p->mode >= M_TIMER_ON) draw_countdown(f, rt);
    else if (u->cfg.selected >= 5) put(f, G_CD_4, u->cfg.selected);   /* Nummer des Funkports */
}
