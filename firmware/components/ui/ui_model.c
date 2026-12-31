#include "ui_model.h"
#include <math.h>
#include <string.h>

#define CFG_MAGIC 0x55493033u   /* "UI03" */

enum { F_NONE, F_STATIC, F_AUTO, F_VPD, F_TIMER_ON, F_TIMER_OFF, F_CYCLE, F_SCHED };

static uint8_t family_of(uint8_t m)
{
    switch (m) {
    case M_OFF: case M_ON: return F_STATIC;
    case M_AUTO_HT: case M_AUTO_LT: case M_AUTO_HH: case M_AUTO_LH: return F_AUTO;
    case M_VPD_HI: case M_VPD_LO: return F_VPD;
    case M_TIMER_ON: return F_TIMER_ON;
    case M_TIMER_OFF: return F_TIMER_OFF;
    case M_CYCLE_ON: case M_CYCLE_OFF: return F_CYCLE;
    case M_SCHED_ON: case M_SCHED_OFF: return F_SCHED;
    default: return F_NONE;
    }
}

void ui_cfg_defaults(ui_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->magic = CFG_MAGIC;
    c->backlight = 3;
    c->selected = 1;
    for (int i = 0; i < UI_PORTS; i++) {
        ui_port_cfg_t *p = &c->port[i];
        p->on_lvl = 10;
        p->t_hi.c = p->t_hi.f = p->t_lo.c = p->t_lo.f = VAL_OFF;
        p->h_hi = p->h_lo = p->v_hi = p->v_lo = VAL_OFF;
        p->sch_on = p->sch_off = VAL_OFF;
    }
}

void ui_cfg_sanitize(ui_cfg_t *c)
{
    bool ok = c->magic == CFG_MAGIC && c->backlight >= 1 && c->backlight <= 5 && c->selected < UI_PORTS;
    for (int i = 0; ok && i < UI_PORTS; i++) {
        const ui_port_cfg_t *p = &c->port[i];
        ok = p->mode < M_COUNT && p->off_lvl <= 10 && p->on_lvl <= 10 &&
             p->timer_on <= 1440 && p->timer_off <= 1440 && p->cyc_on <= 1440 && p->cyc_off <= 1440;
    }
    if (!ok) ui_cfg_defaults(c);
}

static float es_kpa(float t) { return 0.61078f * expf(17.27f * t / (t + 237.3f)); }

void ui_climate_make(ui_climate_t *o, const ui_cfg_t *c, bool valid, float temp_c, float rh)
{
    memset(o, 0, sizeof *o);
    o->unit_c = c->unit_c;
    if (!valid || !isfinite(temp_c) || !isfinite(rh) || temp_c < -40 || temp_c > 125) return;
    float tc = temp_c + (c->unit_c ? c->cal_t_c : c->cal_t_f / 1.8f);
    float h = rh + c->cal_h;
    if (h < 0) h = 0;
    if (h > 100) h = 100;
    float leaf = tc + (c->unit_c ? c->leaf_c : c->leaf_f / 1.8f);
    float vpd = es_kpa(leaf) - es_kpa(tc) * h / 100.0f;
    if (vpd < 0) vpd = 0;
    if (vpd > 32) vpd = 32;
    o->valid = true;
    o->t_c100 = (int16_t)lroundf(tc * 100);
    o->t_f100 = (int16_t)lroundf((tc * 1.8f + 32) * 100);
    o->h100 = (int16_t)lroundf(h * 100);
    o->vpd1000 = (int16_t)lroundf(vpd * 1000);
}

/* Ausloeser wie FUN_420f75b8 / 420f773c: ein Wertepaar hoch/tief. Liefert Bit 1 = hoch, Bit 2 = tief. */
static int trig_pair(bool has_hi, int hi, bool has_lo, int lo, int v)
{
    if (has_hi && !has_lo) return v >= hi ? 1 : 0;
    if (!has_hi && has_lo) return v <= lo ? 2 : 0;
    if (!has_hi) return 0;
    if (lo < hi) return v >= hi ? 1 : v <= lo ? 2 : 0;
    return (v >= hi && v <= lo) ? 3 : 0;          /* tief >= hoch: Fenster */
}

/* Haltebereich (Puffer), FUN_420f7adc / 7c3c / 8210: true = Ausloeser loslassen */
static bool release_pair(int bits, bool has_hi, int hi, bool has_lo, int lo, int buf, int v)
{
    if (bits == 3) return !has_hi || !has_lo || hi > lo || v < hi - buf || v >= lo + buf;
    if (bits == 1) return !has_hi || v < hi - buf;
    if (bits == 2) return !has_lo || v >= lo + buf;
    return true;
}

/* Uebergang, FUN_420f7ffc: eine Stufe je angefangenem Schritt ueber der Schwelle */
static int ramp(int off, int on, int over, int step)
{
    if (over < 0) return off;
    if (step <= 0) return on;
    int l = off + over / step + 1;
    return l < on ? l : on;
}

static int imax(int a, int b) { return a > b ? a : b; }

static int step_auto(const ui_port_cfg_t *p, ui_port_rt_t *rt, const ui_climate_t *cl)
{
    /* c und f eines Wertes werden zusammen gesetzt; verglichen wird in der Anzeigeeinheit. */
    bool ht = p->t_hi.c != VAL_OFF, lt = p->t_lo.c != VAL_OFF;
    bool hh = p->h_hi != VAL_OFF, lh = p->h_lo != VAL_OFF;
    if (!ht && !lt && !hh && !lh) { rt->auto_trig = 0; return 0; }
    bool fahr = !cl->unit_c;
    int t = fahr ? cl->t_f100 : cl->t_c100;
    int hi = ht ? (fahr ? p->t_hi.f : p->t_hi.c) * 100 : 0;
    int lo = lt ? (fahr ? p->t_lo.f : p->t_lo.c) * 100 : 0;
    int bt = (fahr ? p->buf_t.f : p->buf_t.c) * 100;
    int tr = (fahr ? p->tr_t.f : p->tr_t.c) * 100;
    int now = trig_pair(ht, hi, lt, lo, t) | trig_pair(hh, p->h_hi * 100, lh, p->h_lo * 100, cl->h100) << 2;
    bool buffer = p->use_buffer;
    if (now) {
        rt->auto_trig = (uint8_t)now;
    } else if (rt->auto_trig) {
        int tb = rt->auto_trig & 3, hb = rt->auto_trig >> 2;
        bool rel_t = !tb || release_pair(tb, ht, hi, lt, lo, bt, t);
        bool rel_h = !hb || release_pair(hb, hh, p->h_hi * 100, lh, p->h_lo * 100, p->buf_h * 100, cl->h100);
        if (!buffer || (rel_t && rel_h)) rt->auto_trig = 0;
    }
    int on = p->on_lvl, off = p->off_lvl, b = rt->auto_trig;
    if (!b) return off;
    if (buffer || off >= on) return on;
    int lv_t = off, lv_h = off;
    if (b & 3) {
        int over = -1;
        if (b & 1) over = t - hi;
        if (b & 2) over = (b & 1) && over < lo - t ? over : lo - t;
        lv_t = ramp(off, on, over, tr);
    }
    if (b & 12) {
        int over = -1;
        if (b & 4) over = cl->h100 - p->h_hi * 100;
        if (b & 8) over = (b & 4) && over < p->h_lo * 100 - cl->h100 ? over : p->h_lo * 100 - cl->h100;
        lv_h = ramp(off, on, over, p->tr_h * 100);
    }
    return imax(lv_t, lv_h);
}

static int step_vpd(const ui_port_cfg_t *p, ui_port_rt_t *rt, const ui_climate_t *cl)
{
    bool has_hi = p->v_hi != VAL_OFF, has_lo = p->v_lo != VAL_OFF;
    if (!has_hi && !has_lo) { rt->vpd_trig = 0; return 0; }
    int hi = has_hi ? p->v_hi * 100 : 0, lo = has_lo ? p->v_lo * 100 : 0, v = cl->vpd1000;
    int now = trig_pair(has_hi, hi, has_lo, lo, v);
    bool buffer = p->use_buffer;
    int b = rt->vpd_trig >> 4;
    if (now) b = now;
    else if (b && (!buffer || release_pair(b, has_hi, hi, has_lo, lo, p->buf_v * 100, v))) b = 0;
    rt->vpd_trig = (uint8_t)(b << 4);
    int on = p->on_lvl, off = p->off_lvl;
    if (!b) return off;
    if (buffer || off >= on) return on;
    int over = -1;
    if (b & 1) over = v - hi;
    if (b & 2) over = (b & 1) && over < lo - v ? over : lo - v;
    return ramp(off, on, over, p->tr_v * 100);
}

int ui_rules_level(const ui_rule_t *r, bool active[UI_RULES], int port, const ui_climate_t *cl, uint32_t now_s)
{
    static const int HYST[3] = {50, 200, 50};     /* 0,5 C, 2 %, 0,05 kPa */
    int level = -1, now = (int)(now_s / 60);
    for (int i = 0; i < UI_RULES; i++) {
        const ui_rule_t *x = &r[i];
        if (x->port != port) continue;
        bool in_time = x->from_min == x->to_min ||
                       (x->from_min < x->to_min ? now >= x->from_min && now < x->to_min
                                                : now >= x->from_min || now < x->to_min);
        if (!x->used || !x->enabled || x->source > 2 || !cl->valid || !in_time) { active[i] = false; continue; }
        int v = x->source == 0 ? cl->t_c100 : x->source == 1 ? cl->h100 : cl->vpd1000;
        int diff = v - x->value * 10;
        if (!x->above) diff = -diff;
        active[i] = diff > 0 || (active[i] && diff > -HYST[x->source]);
        if (active[i] && x->level > level) level = x->level;
    }
    return level;
}

void ui_rt_restart(ui_port_rt_t *rt)
{
    rt->family = F_NONE;
    rt->latch = false;
}

static void cycle_advance(const ui_port_cfg_t *p, ui_port_rt_t *rt, uint32_t dt)
{
    uint32_t on = p->cyc_on * 60u, off = p->cyc_off * 60u;
    if (!on || !off) {                        /* eine Seite 0: dauerhaft die andere */
        rt->phase_on = on != 0;
        rt->remain_s = 0;
        return;
    }
    dt %= on + off;
    while (dt >= rt->remain_s) {
        dt -= rt->remain_s;
        rt->phase_on = !rt->phase_on;
        rt->remain_s = rt->phase_on ? on : off;
    }
    rt->remain_s -= dt;
}

static uint32_t until(uint32_t at_s, uint32_t now_s) { return (at_s + 86400u - now_s) % 86400u; }

static int step_sched(const ui_port_cfg_t *p, ui_port_rt_t *rt, uint32_t now_s, bool fresh)
{
    bool has_on = p->sch_on != VAL_OFF, has_off = p->sch_off != VAL_OFF;
    uint32_t on = has_on ? p->sch_on * 60u : 0, off = has_off ? p->sch_off * 60u : 0;
    bool active = false;
    if (has_on && has_off) {
        if (on < off) active = now_s >= on && now_s < off;
        else if (on > off) active = now_s >= on || now_s < off;
        rt->counting = on != off;
        rt->to_on = !active;
        rt->remain_s = on == off ? 0 : until(active ? off : on, now_s);
    } else if (has_on || has_off) {
        uint32_t at = has_on ? on : off;
        if (fresh) rt->latch = false;
        if (now_s / 60 == at / 60) rt->latch = true;
        active = has_on ? rt->latch : !rt->latch;
        rt->to_on = has_on;
        rt->counting = !rt->latch;
        rt->remain_s = rt->latch ? 0 : until(at, now_s);
    }
    return active ? p->on_lvl : p->off_lvl;
}

int ui_port_step(const ui_port_cfg_t *p, ui_port_rt_t *rt, const ui_climate_t *cl, uint32_t now_s, uint32_t elapsed_s)
{
    uint8_t fam = family_of(p->mode);
    bool fresh = fam != rt->family;
    if (fresh) {
        rt->family = fam;
        rt->auto_trig = rt->vpd_trig = 0;
        rt->latch = false;
        rt->phase_on = true;
        rt->remain_s = fam == F_TIMER_ON ? p->timer_on * 60u : fam == F_TIMER_OFF ? p->timer_off * 60u :
                       fam == F_CYCLE ? p->cyc_on * 60u : 0;
        elapsed_s = 0;
    }
    rt->counting = rt->to_on = false;
    switch (fam) {
    case F_STATIC:
        return p->mode == M_ON ? p->on_lvl : p->off_lvl;
    case F_AUTO:
        if (!cl->valid) { rt->auto_trig = 0; return 0; }
        return step_auto(p, rt, cl);
    case F_VPD:
        if (!cl->valid) { rt->vpd_trig = 0; return 0; }
        return step_vpd(p, rt, cl);
    case F_TIMER_ON:
    case F_TIMER_OFF: {
        rt->remain_s = elapsed_s < rt->remain_s ? rt->remain_s - elapsed_s : 0;
        rt->counting = rt->remain_s > 0;
        rt->to_on = fam == F_TIMER_ON;
        bool done = rt->remain_s == 0;
        return (fam == F_TIMER_ON) == done ? p->on_lvl : p->off_lvl;
    }
    case F_CYCLE:
        if (!p->cyc_on && !p->cyc_off) return p->off_lvl;
        cycle_advance(p, rt, elapsed_s);
        rt->counting = rt->remain_s > 0;
        rt->to_on = !rt->phase_on;
        return rt->phase_on ? p->on_lvl : p->off_lvl;
    case F_SCHED:
        return step_sched(p, rt, now_s, fresh);
    default:
        return 0;
    }
}
