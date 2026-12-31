/* Einstellungen und Automatik: reine C-Logik, ohne Hardware. Herleitung: hardware/UI.md */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define UI_PORTS 9            /* 0 = "alle" (Ports 1-4), 1..4 Kabel, 5..8 Funk */
#define VAL_OFF  INT16_MIN

/* Reihenfolge = Durchschalten mit MODE, wie im Original (MODE_* in EnterOneMode) */
typedef enum {
    M_OFF, M_ON, M_AUTO_HT, M_AUTO_LT, M_AUTO_HH, M_AUTO_LH, M_VPD_HI, M_VPD_LO,
    M_TIMER_ON, M_TIMER_OFF, M_CYCLE_ON, M_CYCLE_OFF, M_SCHED_ON, M_SCHED_OFF, M_COUNT
} ui_mode_t;

typedef struct { int16_t c, f; } ui_temp_t;   /* c == VAL_OFF: aus */

typedef struct {
    uint8_t mode, off_lvl, on_lvl;
    uint8_t use_buffer;                     /* 1: Puffer zuletzt geaendert, 0: Uebergang */
    ui_temp_t t_hi, t_lo;
    int16_t h_hi, h_lo;                     /* % */
    int16_t v_hi, v_lo;                     /* 0,1 kPa */
    uint16_t timer_on, timer_off;           /* Minuten 0..1440 */
    uint16_t cyc_on, cyc_off;
    int16_t sch_on, sch_off;                /* Minuten ab 0:00 oder VAL_OFF */
    ui_temp_t tr_t, buf_t;                  /* 0 = OFF */
    uint8_t tr_h, tr_v, buf_h, buf_v;       /* %, 0,1 kPa; 0 = OFF */
} ui_port_cfg_t;

#define UI_RULES 8
typedef struct {                            /* wie web_rule_t: Werte in 0,1 C / 0,1 % / 0,01 kPa */
    uint8_t used, enabled, port, source /*0 T, 1 rH, 2 VPD*/, above, level;
    int16_t value, from_min, to_min;        /* von == bis: immer */
} ui_rule_t;

typedef struct {
    uint32_t magic;
    uint8_t unit_c, backlight /*1..5*/, locked, selected;
    int8_t cal_t_f, cal_t_c, cal_h, leaf_f, leaf_c;
    uint16_t managed;                       /* Bit n: Port n vom Nutzer eingestellt, sonst nie schreiben */
    ui_port_cfg_t port[UI_PORTS];
    ui_rule_t rule[UI_RULES];
} ui_cfg_t;

typedef struct {
    bool valid;                             /* Fuehler liefert */
    bool unit_c;                            /* Schwellen in dieser Einheit vergleichen */
    int16_t t_c100, t_f100;                 /* kalibriert, x100 */
    int16_t h100;
    int16_t vpd1000;                        /* kPa x1000 */
} ui_climate_t;

typedef struct {
    uint8_t auto_trig;                      /* 1 T hoch, 2 T tief, 4 H hoch, 8 H tief */
    uint8_t vpd_trig;                       /* 0x10 hoch, 0x20 tief */
    uint8_t family;                         /* Modusgruppe des letzten Schritts */
    bool phase_on;                          /* Cycle: gerade AN */
    bool latch;                             /* Schedule mit nur einer Zeit */
    bool counting;                          /* fuer die Countdown-Zeile */
    bool to_on;                             /* Countdown laeuft auf AN zu */
    uint32_t remain_s;
} ui_port_rt_t;

/* Hoechste Stufe aller erfuellten Regeln des Ports, -1 = keine. active: Merker je Regel (Hysterese). */
int ui_rules_level(const ui_rule_t *r, bool active[UI_RULES], int port, const ui_climate_t *cl, uint32_t now_s);
void ui_cfg_defaults(ui_cfg_t *c);
void ui_cfg_sanitize(ui_cfg_t *c);
void ui_climate_make(ui_climate_t *out, const ui_cfg_t *c, bool valid, float temp_c, float rh);
/* Timer/Cycle neu starten (nach Aendern der Dauer) */
void ui_rt_restart(ui_port_rt_t *rt);
/* Liefert die Sollstufe 0..10. elapsed_s = seit dem letzten Aufruf, now_s = Sekunde des Tages. */
int ui_port_step(const ui_port_cfg_t *p, ui_port_rt_t *rt, const ui_climate_t *cl, uint32_t now_s, uint32_t elapsed_s);
