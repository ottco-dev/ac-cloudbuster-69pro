#include "port_logic.h"
#include <string.h>

static bool in(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }

/* ---------------- Empfang (ISR 0x403778b8 + FUN_4201fec8) ---------------- */

void fg_rx_reset(fg_rx_t *rx)
{
    rx->st = 0;
}

static bool rx_done(fg_rx_t *rx)
{
    rx->st = 7;
    return true;
}

bool fg_rx_edge(fg_rx_t *rx, int level, uint32_t t_us)
{
    uint32_t d = t_us - rx->last_us;
    rx->last_us = t_us;

    switch (rx->st) {
    case 0:
        if (!level) rx->st = 1;
        return false;
    case 1:                                   /* Startpuls low */
        if (!level) return false;
        rx->st = 0;
        if (in(d, 1700, 2300))      { rx->fmt = FG_FMT_HELLO; rx->st = 2; }
        else if (in(d, 5400, 6600)) { rx->fmt = FG_FMT_SHORT; rx->st = 2; }
        return false;
    case 2:                                   /* Startpause high */
        if (level) return false;
        rx->st = 0;
        if (rx->fmt == FG_FMT_HELLO) {
            if (in(d, 1700, 2300))    rx->st = 3;
            else if (in(d, 400, 600)) { rx->fmt = FG_FMT_LONG; rx->st = 3; }
        } else if (in(d, 3600, 4400)) {
            rx->st = 3;
        }
        rx->count = 0;
        rx->shift = 0;
        rx->n = 0;
        rx->want = 3;
        return false;
    case 3:                                   /* Datenpuls low */
    case 4:                                   /* Trennpause high */
        break;
    default:
        return false;                         /* fertig, bis reset */
    }

    if (d < 301) { rx->st = 0; return false; }

    if (rx->st == 4) {
        if (rx->fmt == FG_FMT_HELLO) {
            if (in(d, 1700, 2300)) { rx->count++; rx->st = 3; }
            else rx->st = d > 3400 ? 1 : 0;
        } else {
            rx->st = in(d, 400, 600) ? 3 : 0;
        }
        return false;
    }

    if (rx->fmt == FG_FMT_HELLO) {
        if (!in(d, 1700, 2300)) { rx->st = 0; return false; }
        if (++rx->count >= 7) return rx_done(rx);
        rx->st = 4;
        return false;
    }

    bool is_long = rx->fmt == FG_FMT_LONG;
    rx->shift = (uint8_t)(rx->shift << 1);
    if (is_long ? in(d, 350, 650) : in(d, 400, 600)) {
        rx->st = 4;
    } else if (is_long ? in(d, 800, 1200) : in(d, 1350, 1650)) {
        rx->shift |= 1;
        rx->st = 4;
    } else if (is_long && in(d, 1200, 1800)) {    /* Endemarke */
        uint8_t sum = 0;
        for (int i = 0; i + 1 < rx->n; i++) sum = (uint8_t)(sum + rx->data[i]);
        if (rx->n >= 2 && rx->data[rx->n - 1] == sum) return rx_done(rx);
        rx->st = 0;
        return false;
    } else {
        rx->st = 0;
        return false;
    }

    if (++rx->count & 7) return false;
    if (rx->n >= FG_MAX_BYTES) { rx->st = 0; return false; }
    rx->data[rx->n++] = rx->shift;
    rx->shift = 0;
    if (is_long) return false;

    if (rx->n == 1) rx->want = rx->data[0] == 0x66 ? 4 : 3;
    if (rx->n == rx->want) {
        uint8_t sum = 0;
        for (int i = 0; i + 1 < rx->n; i++) sum = (uint8_t)(sum + rx->data[i]);
        if (rx->data[rx->n - 1] == sum) return rx_done(rx);
        rx->st = 0;
    }
    return false;
}

/* ---------------- Senden (FUN_420204d8) ---------------- */

void fg_tx_start(fg_tx_t *tx, uint8_t cmd)
{
    tx->st = 0;
    tx->ticks = 0;
    tx->bit = 0;
    tx->cmd = cmd;
    tx->line = 1;
}

static void tx_next(fg_tx_t *tx, uint8_t st, uint8_t line)
{
    tx->st = st;
    tx->ticks = 0;
    tx->line = line;
}

bool fg_tx_tick(fg_tx_t *tx)
{
    bool hello = tx->cmd == 0xAA;
    /* Rahmen: cmd, 0x00, Summe (= cmd) */
    const uint8_t bytes[3] = { tx->cmd, 0x00, tx->cmd };

    switch (tx->st) {
    case 0:
        tx_next(tx, 1, 0);
        break;
    case 1:                                   /* Startpuls low */
        if (++tx->ticks >= (hello ? 4 : 12)) tx_next(tx, 2, 1);
        break;
    case 2:                                   /* Startpause high */
        if (++tx->ticks >= (hello ? 4 : 8)) tx_next(tx, 3, 0);
        break;
    case 3: {                                 /* Datenpuls low */
        uint8_t len = hello ? 4
                    : ((bytes[tx->bit >> 3] >> (7 - (tx->bit & 7))) & 1) ? 3 : 1;
        if (++tx->ticks >= len) {
            tx_next(tx, 4, 1);
            if (hello) tx->bit++;
        }
        break;
    }
    case 4:                                   /* Trennpause high */
        if (++tx->ticks < (hello ? 4 : 1)) break;
        tx->bit++;
        if (tx->bit < (hello ? 8 : 24)) tx_next(tx, 3, 0);
        else tx_next(tx, 7, 1);
        break;
    default:
        return true;
    }
    return tx->st == 7;
}

/* ---------------- Kennwert / ADC ---------------- */

static bool jump(uint16_t a, uint16_t b) { return (uint32_t)b > (uint32_t)a * 101 / 100; }

uint16_t fg_adc_filter(uint16_t s[FG_ADC_SAMPLES])
{
    if (s[0] < 10 || s[0] > 4090 || s[7] < 10 || s[7] > 4090)
        memset(s, 0, FG_ADC_SAMPLES * sizeof s[0]);
    for (int i = 1; i < FG_ADC_SAMPLES; i++) {
        uint16_t v = s[i];
        int j = i;
        while (j > 0 && s[j - 1] > v) { s[j] = s[j - 1]; j--; }
        s[j] = v;
    }
    /* Eigenheit des Originals: unruhige Fenster verwerfen */
    if (jump(s[5], s[6]) && jump(s[4], s[5])) return 0;
    if (jump(s[3], s[4]) && jump(s[2], s[3]) && jump(s[1], s[2])) return 0;
    return (uint16_t)((s[2] + s[3] + s[4] + s[5]) / 4);
}

bool fg_adc_present(uint16_t raw) { return in(raw, 410, 3889); }

uint16_t fg_mv_to_ohm(int mv)
{
    if (mv < 0) mv = 0;
    if (mv >= 3300) return 0xFFFF;
    int32_t r = mv * 10000 / (3300 - mv);
    return r > 0xFFFF ? 0xFFFF : (uint16_t)r;
}

uint16_t fg_snap_ohm(uint16_t r)
{
    static const struct { uint16_t max, nominal; } t[] = {
        {999, 3300},   {2000, 1500},   {3465, 3300},   {5355, 5100},
        {6510, 6200},  {7875, 7500},   {10500, 10000}, {13492, 12000},
        {16590, 15800},{18900, 18000}, {21525, 20500}, {26000, 23700},
        {42900, 39000},
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (r <= t[i].max) return t[i].nominal;
    return r;
}

uint8_t fg_type_code(uint16_t r)
{
    if (r == 400) return 1;
    if (in(r, 1350, 1650)) return 9;
    if (in(r, 3135, 3465)) return 1;
    if (in(r, 4845, 10500)) return 6;
    if (in(r, 10501, 13492)) return 2;
    if (in(r, 13494, 16590)) return 8;
    if (in(r, 16591, 18900)) return 4;
    if (in(r, 18901, 21525)) return 5;
    if (in(r, 35100, 42900)) return 3;
    return 7;
}

uint16_t fg_smart_type_ohm(uint8_t t)
{
    switch (t) {               /* FUN_4201e86c */
    case 2:  return 400;
    case 3:  return 3300;
    case 4:  return 5100;
    case 5:  return 6200;
    case 6:  return 7500;
    case 7:  return 10000;
    case 8:  return 12000;
    case 9:  return 39000;
    case 10: return 15800;
    case 11: return 18000;
    case 12: return 20500;
    case 13: return 23700;
    case 15: return 1500;
    default: return 0;
    }
}

int fg_duty(uint8_t code, int level)
{
    static const uint8_t t[11] = {0, 22, 30, 38, 47, 55, 63, 71, 80, 88, 100};
    if (level < 0) level = 0;
    if (level > 10) level = 10;
    if (code == 8) return level ? 100 : 0;    /* nur ein/aus */
    if (code == 1 && level == 0) return 13;   /* Standby wie im Original */
    return t[level];
}

uint16_t fg_pwm_hz(uint16_t ohm) { return ohm > 3999 ? 5000 : 1000; }

/* ---------------- Port ---------------- */

static void listen(fg_port_t *p)
{
    p->mode = FG_LINE_LISTEN;
    p->frame_ready = false;
    p->tx_done = false;
    p->wait = 0;
    fg_rx_reset(&p->rx);
}

/* Geraet weg (port_remove): alles vergessen, Leitung wieder Eingang. */
static void removed(fg_port_t *p)
{
    memset(p, 0, sizeof *p);
}

void fg_port_init(fg_port_t *p) { removed(p); }

static void attach(fg_port_t *p, uint16_t ohm, bool smart)
{
    if (!p->present) p->level = 0;
    p->present = true;
    p->smart = smart;
    p->ohm = ohm;
    p->code = fg_type_code(ohm);
}

static void announce(fg_port_t *p)
{
    if (p->announced == 0 || p->announced == 0xFFFF) {
        if (p->present && p->smart) removed(p);
        return;
    }
    attach(p, p->announced, true);
}

static void send(fg_port_t *p, uint8_t cmd)
{
    p->mode = FG_LINE_TX;
    p->frame_ready = false;
    p->tx_done = false;
    fg_tx_start(&p->tx, cmd);
}

/* FUN_420f7d80 */
static uint8_t short_fault(uint8_t cmd, uint8_t code, uint8_t v)
{
    if (cmd == 0x55) {
        if (code == 2) return (v & 1) ? 1 : (v >> 5) == 0;
        if (code >= 3 && code <= 5) return v != 0;
        return 0;
    }
    return code == 5 && v != 0;
}

static void long_frame(fg_port_t *p)
{
    const uint8_t *d = p->rx.data;
    int n = p->rx.n;
    if (n < 10) return;
    uint16_t ohm = fg_smart_type_ohm(d[4]);
    if (ohm) p->announced = ohm;
    if (p->announced == 400) p->slow = true;
    int len = n - 10 > 10 ? 10 : n - 10;
    uint8_t page = d[8] & 0x7F, any = 0;
    for (int i = 0; i < len; i++) any |= d[9 + i];
    uint8_t a = p->fault_a, b = p->fault_b;
    if (page == 0x25) a = any;
    if (page == 0x2B) b = any;
    if (p->announced) announce(p);
    p->fault_a = a;
    p->fault_b = b;
}

static void frame(fg_port_t *p)
{
    const uint8_t *d = p->rx.data;
    switch (p->rx.fmt) {
    case FG_FMT_HELLO:
        if (!p->hello_ok && !p->present) {    /* unbekannt: Geraet anstossen */
            p->mode = FG_LINE_HOLD_LOW;
            p->frame_ready = false;
            p->hold = 0;
        } else {
            send(p, 0xAA);
        }
        break;
    case FG_FMT_SHORT:
        if (d[0] >= 0x55 && d[0] <= 0x58) {
            p->fault_a = short_fault(d[0], p->code, d[1]);
            if (p->present) send(p, d[0]);
            else listen(p);
        } else if (d[0] == 0x66) {
            p->announced = (uint16_t)(((d[1] << 8) | d[2]) * 100);
            if (p->announced == 400) p->slow = true;
            send(p, 0x66);
        } else {
            listen(p);
        }
        break;
    case FG_FMT_LONG:
        long_frame(p);
        listen(p);
        break;
    default:
        listen(p);
    }
}

void fg_port_edge(fg_port_t *p, int level, uint32_t t_us)
{
    if (p->mode != FG_LINE_LISTEN || p->frame_ready) return;
    p->silent = 0;
    if (fg_rx_edge(&p->rx, level, t_us)) {
        p->frame_ready = true;
        p->wait = 0;
    }
}

void fg_port_tick10(fg_port_t *p)
{
    switch (p->mode) {
    case FG_LINE_LISTEN:
        if (p->frame_ready) {
            /* kurze Rahmen: 30 ms warten, dann antworten */
            if (p->rx.fmt == FG_FMT_LONG || ++p->wait >= 3) {
                p->silent = 0;
                frame(p);
            }
        } else if (p->smart) {
            if (++p->silent >= (p->slow ? 400 : 160)) removed(p);
        }
        break;
    case FG_LINE_TX:
        if (p->tx_done) {
            uint8_t cmd = p->tx.cmd;
            listen(p);
            if (cmd == 0x66) p->hello_ok = true;
            else if (cmd == 0xAA && p->hello_ok) announce(p);
        }
        break;
    case FG_LINE_HOLD_LOW:
        if (++p->hold >= 55) listen(p);
        break;
    }
}

void fg_port_tx_tick(fg_port_t *p)
{
    if (p->mode == FG_LINE_TX && !p->tx_done) p->tx_done = fg_tx_tick(&p->tx);
}

bool fg_port_wants_adc(const fg_port_t *p) { return !p->smart; }

bool fg_port_adc(fg_port_t *p, uint16_t raw, int (*raw_to_mv)(uint16_t, void *), void *ctx)
{
    if (p->smart) return false;
    p->samples[p->n_samples++] = raw;
    if (p->n_samples < FG_ADC_SAMPLES) return false;
    p->n_samples = 0;
    uint16_t avg = fg_adc_filter(p->samples);

    if (!fg_adc_present(avg)) {               /* 5 Fenster bis "gezogen" */
        p->ins_cnt = 0;
        if (p->present) {
            if (p->rm_cnt < 4) p->rm_cnt++;
            else removed(p);
        }
        return true;
    }
    p->rm_cnt = 0;
    if (p->ins_cnt < 2) { p->ins_cnt++; return true; }

    uint16_t ohm = fg_snap_ohm(fg_mv_to_ohm(raw_to_mv(avg, ctx)));
    if (!p->present) {
        p->last_ohm = ohm;
        attach(p, ohm, false);
    } else if (ohm != p->last_ohm) {          /* Wechsel muss sich bestaetigen */
        p->last_ohm = ohm;
        p->ins_cnt = 0;
    } else if (ohm != p->ohm) {
        removed(p);
        p->last_ohm = ohm;
        p->ins_cnt = 2;
        attach(p, ohm, false);
    }
    return true;
}

bool fg_port_set_level(fg_port_t *p, int level)
{
    if (!p->present || level < 0 || level > 10) return false;
    p->level = (uint8_t)level;
    return true;
}

int fg_port_duty(const fg_port_t *p)
{
    return p->present ? fg_duty(p->code, p->level) : 0;
}
