#include "ui_web.h"

/* Die Weboberflaeche kennt kein "OFF" je Schwelle: der Bereichsrand bedeutet aus. */
#define T_MAX 600
#define T_MIN (-200)
#define H_MAX 1000
#define V_MAX 999

static int round10(int v) { return (v + (v < 0 ? -5 : 5)) / 10; }
static int c_to_f(int c) { return (c * 18 + (c >= 0 ? 325 : 315)) / 10; }

void ui_web_mode_get(const ui_port_cfg_t *p, web_mode_t *m)
{
    static const uint8_t MAP[M_COUNT] = {
        WEB_MODE_OFF, WEB_MODE_ON, WEB_MODE_AUTO, WEB_MODE_AUTO, WEB_MODE_AUTO, WEB_MODE_AUTO, WEB_MODE_VPD,
        WEB_MODE_VPD, WEB_MODE_TIMER_ON, WEB_MODE_TIMER_OFF, WEB_MODE_CYCLE, WEB_MODE_CYCLE,
        WEB_MODE_SCHEDULE, WEB_MODE_SCHEDULE,
    };
    int timer = p->mode == M_TIMER_OFF ? p->timer_off : p->timer_on;
    *m = (web_mode_t){
        .mode = MAP[p->mode], .on_level = p->on_lvl, .off_level = p->off_lvl,
        .temp_hi = p->t_hi.c == VAL_OFF ? T_MAX : p->t_hi.c * 10,
        .temp_lo = p->t_lo.c == VAL_OFF ? T_MIN : p->t_lo.c * 10,
        .rh_hi = p->h_hi == VAL_OFF ? H_MAX : p->h_hi * 10,
        .rh_lo = p->h_lo == VAL_OFF ? 0 : p->h_lo * 10,
        .vpd_hi = p->v_hi == VAL_OFF ? V_MAX : p->v_hi * 10,
        .vpd_lo = p->v_lo == VAL_OFF ? 0 : p->v_lo * 10,
        .timer_min = timer ? timer : 1,
        .cycle_on_min = p->cyc_on ? p->cyc_on : 1,
        .cycle_off_min = p->cyc_off ? p->cyc_off : 1,
        .sched_on_min = p->sch_on == VAL_OFF ? 0 : p->sch_on,
        .sched_off_min = p->sch_off == VAL_OFF ? 0 : p->sch_off,
    };
}

static void set_temp(ui_temp_t *t, int v, int none)
{
    if (v == none) { t->c = t->f = VAL_OFF; return; }
    int c = round10(v);
    c = c < 0 ? 0 : c > 90 ? 90 : c;
    t->c = (int16_t)c;
    t->f = (int16_t)c_to_f(c);
}

static int16_t set_val(int v, int none, int lo, int hi)
{
    if (v == none) return VAL_OFF;
    int x = round10(v);
    return (int16_t)(x < lo ? lo : x > hi ? hi : x);
}

void ui_web_mode_set(ui_port_cfg_t *p, const web_mode_t *m)
{
    /* Nur Geaendertes uebernehmen: sonst verschiebt das Runden die am Geraet gesetzten Werte. */
    web_mode_t old;
    ui_web_mode_get(p, &old);
    if (m->temp_hi != old.temp_hi) set_temp(&p->t_hi, m->temp_hi, T_MAX);
    if (m->temp_lo != old.temp_lo) set_temp(&p->t_lo, m->temp_lo, T_MIN);
    if (m->rh_hi != old.rh_hi) p->h_hi = set_val(m->rh_hi, H_MAX, 0, 100);
    if (m->rh_lo != old.rh_lo) p->h_lo = set_val(m->rh_lo, 0, 0, 100);
    if (m->vpd_hi != old.vpd_hi) p->v_hi = set_val(m->vpd_hi, V_MAX, 1, 99);
    if (m->vpd_lo != old.vpd_lo) p->v_lo = set_val(m->vpd_lo, 0, 0, 99);
    if (m->cycle_on_min != old.cycle_on_min || (m->mode == WEB_MODE_CYCLE && !p->cyc_on)) p->cyc_on = (uint16_t)m->cycle_on_min;
    if (m->cycle_off_min != old.cycle_off_min || (m->mode == WEB_MODE_CYCLE && !p->cyc_off)) p->cyc_off = (uint16_t)m->cycle_off_min;
    if (m->mode == WEB_MODE_TIMER_ON) p->timer_on = (uint16_t)m->timer_min;
    if (m->mode == WEB_MODE_TIMER_OFF) p->timer_off = (uint16_t)m->timer_min;
    if (m->mode == WEB_MODE_SCHEDULE) { p->sch_on = (int16_t)m->sched_on_min; p->sch_off = (int16_t)m->sched_off_min; }
    p->on_lvl = (uint8_t)m->on_level;
    p->off_lvl = (uint8_t)m->off_level;

    static const uint8_t BACK[WEB_MODE_COUNT] = {
        M_OFF, M_ON, M_AUTO_HT, M_TIMER_ON, M_TIMER_OFF, M_CYCLE_ON, M_SCHED_ON, M_VPD_HI,
    };
    if (m->mode != old.mode) p->mode = BACK[m->mode];
}
