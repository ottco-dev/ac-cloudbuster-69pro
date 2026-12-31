#pragma once
/* Portable Port-Logik (ohne ESP-IDF), nach der Original-Firmware 3.2.56.
 * Siehe hardware/PORTS.md. Zeiten: Flanken in us, fg_tick10 alle 10 ms,
 * fg_tx_tick alle 500 us. */
#include <stdbool.h>
#include <stdint.h>

#define FG_MAX_BYTES 20

typedef enum { FG_FMT_NONE, FG_FMT_HELLO, FG_FMT_SHORT, FG_FMT_LONG } fg_fmt_t;

/* ---- Empfang ---- */
typedef struct {
    uint8_t st;            /* 0 Ruhe, 1 Startpuls, 2 Startpause, 3 low, 4 high, 7 fertig */
    fg_fmt_t fmt;
    uint32_t last_us;
    uint16_t count;
    uint8_t shift, n, want;
    uint8_t data[FG_MAX_BYTES + 1];
} fg_rx_t;

void fg_rx_reset(fg_rx_t *rx);
/* level = Pegel NACH der Flanke. true: Rahmen fertig (rx->fmt, data, n). */
bool fg_rx_edge(fg_rx_t *rx, int level, uint32_t t_us);

/* ---- Senden ---- */
typedef struct {
    uint8_t st, ticks, bit;
    uint8_t cmd;
    uint8_t line;          /* 0/1 */
} fg_tx_t;

void fg_tx_start(fg_tx_t *tx, uint8_t cmd);
/* Einen 500-us-Schritt; danach gilt tx->line. true: fertig. */
bool fg_tx_tick(fg_tx_t *tx);

/* ---- Kennwert / ADC ---- */
#define FG_ADC_SAMPLES 8
/* Gestutzter Mittelwert wie im Original; 0 = verworfen. s wird veraendert. */
uint16_t fg_adc_filter(uint16_t s[FG_ADC_SAMPLES]);
bool fg_adc_present(uint16_t raw_avg);              /* 410..3889 */
uint16_t fg_mv_to_ohm(int mv);                      /* 10k Pull-up an 3V3 (vermutet) */
uint16_t fg_snap_ohm(uint16_t ohm);                 /* auf Nennwerte runden */
uint8_t fg_type_code(uint16_t ohm);                 /* Klasse 1..9 */
uint16_t fg_smart_type_ohm(uint8_t dev_type);       /* Typbyte langer Rahmen; 0 = unbekannt */
int fg_duty(uint8_t code, int level);               /* 0..100 */
uint16_t fg_pwm_hz(uint16_t ohm);

/* ---- Port ---- */
typedef enum { FG_LINE_LISTEN, FG_LINE_TX, FG_LINE_HOLD_LOW } fg_line_t;

typedef struct {
    fg_line_t mode;
    fg_rx_t rx;
    fg_tx_t tx;
    bool frame_ready, tx_done, hello_ok, slow;
    uint8_t wait, hold;
    uint16_t silent;
    uint16_t announced;          /* vom Geraet gemeldeter Kennwert */

    bool present, smart;
    uint16_t ohm;
    uint8_t code, level;
    uint8_t fault_a, fault_b;

    uint16_t samples[FG_ADC_SAMPLES];
    uint8_t n_samples, ins_cnt, rm_cnt;
    uint16_t last_ohm;
} fg_port_t;

void fg_port_init(fg_port_t *p);
/* Flanke auf der Datenleitung (nur im Modus LISTEN wirksam). */
void fg_port_edge(fg_port_t *p, int level, uint32_t t_us);
void fg_port_tick10(fg_port_t *p);
/* Nur im Modus TX aufrufen; Leitung danach nach p->tx.line setzen. */
void fg_port_tx_tick(fg_port_t *p);
/* true, solange der ADC fuer diesen Port gefragt ist (kein smartes Geraet). */
bool fg_port_wants_adc(const fg_port_t *p);
/* Ein ADC-Rohwert samt Umrechnung; true, wenn ein 8er-Fenster voll war. */
bool fg_port_adc(fg_port_t *p, uint16_t raw, int (*raw_to_mv)(uint16_t raw, void *ctx), void *ctx);
bool fg_port_set_level(fg_port_t *p, int level);
int fg_port_duty(const fg_port_t *p);
