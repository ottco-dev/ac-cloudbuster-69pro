/* Host-Tests der Bedienlogik mit nachgebauter Hardware. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "ui_core.h"
#include "ui_segments.h"
#include "hal.h"
#include "ports.h"
#include "cloudbuster.h"
#include "net.h"
#include "web.h"

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FEHLER %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

/* ---- Attrappen ---- */
static uint8_t g_keys, g_lcd[UI_FRAME];
static float g_t = 25, g_rh = 50;
static bool g_sensor = true;
static int g_level[9], g_paired[9], g_pair_calls, g_forget_calls, g_bl, g_searching, g_writes[9];
extern size_t ui_host_nvs_len;
static net_mqtt_cfg_t g_mqtt = { .port = 1883, .user = "u", .pass = "p" };
static bool g_ha;
static hal_time_t g_time = { .year = 2026, .month = 1, .day = 1, .hour = 12 };

void hal_init(void) {}
void lcd_clear(void) { memset(g_lcd, 0, sizeof g_lcd); }
void lcd_set(uint8_t b, uint8_t a, bool on) { if (on) g_lcd[a] |= 1u << (b - 1); }
void lcd_flush(void) {}
bool sensor_read(float *t, float *h) { *t = g_t; *h = g_rh; return g_sensor; }
bool rtc_get(hal_time_t *t) { *t = g_time; return true; }
bool rtc_set(const hal_time_t *t) { g_time = *t; return true; }
void backlight(int p) { g_bl = p; }
uint8_t keys_read(void) { return g_keys; }
bool ports_get(int p, port_state_t *o) { *o = (port_state_t){ .present = p <= 2, .level = g_level[p] }; return true; }
bool ports_set_level(int p, int l) { g_writes[p]++; g_level[p] = l; return true; }
bool cb_get(int p, cb_state_t *o) { memset(o, 0, sizeof *o); o->online = true; o->level = g_level[p]; return g_paired[p]; }
bool cb_set_level(int p, int l) { g_writes[p]++; g_level[p] = l; return true; }
void cb_scan_and_pair(int p) { g_pair_calls++; g_paired[p] = !g_searching; }
bool cb_pairing(int p) { (void)p; return g_searching; }
void cb_forget(int p) { g_forget_calls++; g_paired[p] = 0; }
bool net_cfg_get(net_mqtt_cfg_t *c) { *c = g_mqtt; return true; }
bool net_cfg_set(const net_mqtt_cfg_t *c) { if (c->enabled && c->ip[0] != 192 && c->ip[0] != 10) return false; g_mqtt = *c; return true; }
bool net_wifi_up(void) { return false; }
bool net_mqtt_up(void) { return false; }
bool net_ha_get(void) { return g_ha; }
bool net_ha_set(bool on) { g_ha = on; return true; }

static int g_web_starts;
bool web_setup_start(void) { g_web_starts++; return true; }
bool web_setup_active(void) { return false; }

/* ---- Bedienhilfen (ueber die oeffentliche Schnittstelle) ---- */
static void run(int ms) { for (int i = 0; i < ms / UI_TICK_MS; i++) ui_tick(); }
static void press(uint8_t k, int ms) { g_keys = k; run(ms); g_keys = 0; run(60); }
static void tap(uint8_t k) { press(k, 100); }
static void taps(uint8_t k, int n) { while (n--) tap(k); }

/* liest eine Ziffer vom LCD zurueck; -1 = leer, -2 = unbekannt */
static int digit(int group)
{
    uint8_t seg[7];
    int any = 0;
    for (int i = 0; i < 7; i++) {
        seg[i] = (g_lcd[UI_GROUPS[group][i][1]] >> (UI_GROUPS[group][i][0] - 1)) & 1;
        any |= seg[i];
    }
    if (!any) return -1;
    for (int d = 0; d < 10; d++)
        if (!memcmp(seg, UI_FONT[d], 7)) return d;
    return -2;
}
static int num(const int *g, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) { int d = digit(g[i]); if (d == -1) d = 0; if (d < 0) return -999; v = v * 10 + d; }
    return v;
}
static int big(void) { const int g[] = {G_M_1, G_M_2, G_M_3, G_M_4}; return num(g, 4); }
static int lit(int bit, int addr) { return (g_lcd[addr] >> (bit - 1)) & 1; }

static void fresh(void)
{
    memset(g_level, 0, sizeof g_level);
    memset(g_paired, 0, sizeof g_paired);
    memset(g_writes, 0, sizeof g_writes);
    ui_host_nvs_len = 0;
    g_keys = 0; g_t = 25; g_rh = 50; g_sensor = true; g_time.hour = 12; g_time.min = 0; g_time.sec = 0;
    ui_init();
    run(1100);
}

/* ---- Automatik (reine Logik) ---- */
static ui_climate_t clim(float t, float rh, bool unit_c)
{
    ui_cfg_t c; ui_cfg_defaults(&c); c.unit_c = unit_c;
    ui_climate_t o; ui_climate_make(&o, &c, true, t, rh);
    return o;
}
static int stp(const ui_port_cfg_t *p, ui_port_rt_t *rt, float t, float rh, uint32_t now, uint32_t dt)
{
    ui_climate_t cl = clim(t, rh, true);
    return ui_port_step(p, rt, &cl, now, dt);
}
static ui_port_cfg_t port_default(ui_mode_t m)
{
    ui_cfg_t c; ui_cfg_defaults(&c);
    c.port[1].mode = m;
    return c.port[1];
}

static void test_auto(void)
{
    ui_port_cfg_t p = port_default(M_AUTO_HT);
    ui_port_rt_t rt = {0};
    CHECK(stp(&p, &rt, 40, 99, 0, 1) == 0);                 /* alles OFF -> Port aus */
    p.t_hi = (ui_temp_t){28, 82}; p.off_lvl = 2; p.on_lvl = 8;
    CHECK(stp(&p, &rt, 27.9f, 50, 0, 1) == 2);
    CHECK(stp(&p, &rt, 28.0f, 50, 0, 1) == 8);
    CHECK(stp(&p, &rt, 27.9f, 50, 0, 1) == 2);              /* ohne Puffer sofort zurueck */
    p.buf_t = (ui_temp_t){2, 4}; p.use_buffer = 1;
    CHECK(stp(&p, &rt, 28.5f, 50, 0, 1) == 8);
    CHECK(stp(&p, &rt, 26.5f, 50, 0, 1) == 8);              /* im Puffer */
    CHECK(stp(&p, &rt, 25.9f, 50, 0, 1) == 2);
    p.use_buffer = 0; p.tr_t = (ui_temp_t){1, 2};
    CHECK(stp(&p, &rt, 28.0f, 50, 0, 1) == 3);              /* Uebergang: off+1 */
    CHECK(stp(&p, &rt, 30.5f, 50, 0, 1) == 5);
    CHECK(stp(&p, &rt, 45.0f, 50, 0, 1) == 8);              /* gedeckelt */

    /* tief und Feuchte */
    p = port_default(M_AUTO_LT); p.t_lo = (ui_temp_t){18, 64}; p.h_hi = 70; p.h_lo = 40;
    memset(&rt, 0, sizeof rt);
    CHECK(stp(&p, &rt, 22, 55, 0, 1) == 0);
    CHECK(stp(&p, &rt, 17, 55, 0, 1) == 10);
    CHECK(stp(&p, &rt, 22, 71, 0, 1) == 10);
    CHECK(stp(&p, &rt, 22, 39, 0, 1) == 10);
    p.h_lo = VAL_OFF; p.t_lo = (ui_temp_t){VAL_OFF, VAL_OFF}; p.buf_h = 5; p.use_buffer = 1;
    CHECK(stp(&p, &rt, 22, 71, 0, 1) == 10);
    CHECK(stp(&p, &rt, 22, 66, 0, 1) == 10);
    CHECK(stp(&p, &rt, 22, 64, 0, 1) == 0);

    /* Fenster: tief >= hoch */
    p = port_default(M_AUTO_HT); p.t_hi = (ui_temp_t){20, 68}; p.t_lo = (ui_temp_t){25, 77};
    memset(&rt, 0, sizeof rt);
    CHECK(stp(&p, &rt, 22, 50, 0, 1) == 10);
    CHECK(stp(&p, &rt, 27, 50, 0, 1) == 0);

    /* Fuehlerausfall */
    ui_climate_t bad = {0};
    CHECK(ui_port_step(&p, &rt, &bad, 0, 1) == 0);
    ui_cfg_t c; ui_cfg_defaults(&c);
    ui_climate_make(&bad, &c, true, NAN, 50);
    CHECK(!bad.valid);
    c.magic = 1; c.backlight = 99; ui_cfg_sanitize(&c);
    CHECK(c.backlight == 3);
}

static void test_vpd(void)
{
    ui_climate_t cl = clim(25, 60, true);
    CHECK(cl.vpd1000 > 1240 && cl.vpd1000 < 1290);          /* Tetens: 3,17 kPa * 0,4 */
    ui_port_cfg_t p = port_default(M_VPD_HI); p.v_hi = 14;
    ui_port_rt_t rt = {0};
    CHECK(stp(&p, &rt, 25, 60, 0, 1) == 0);
    CHECK(stp(&p, &rt, 25, 40, 0, 1) == 10);
    p.v_hi = VAL_OFF; p.v_lo = 8; p.tr_v = 1;
    CHECK(stp(&p, &rt, 25, 80, 0, 1) == 2);                 /* 0,63 kPa: zweite Stufe */
    CHECK(stp(&p, &rt, 25, 60, 0, 1) == 0);
}

static void test_time(void)
{
    ui_port_cfg_t p = port_default(M_TIMER_ON); p.timer_on = 2;
    ui_port_rt_t rt = {0};
    CHECK(stp(&p, &rt, 25, 50, 0, 1) == 0 && rt.remain_s == 120);
    CHECK(stp(&p, &rt, 25, 50, 0, 119) == 0 && rt.remain_s == 1);
    CHECK(stp(&p, &rt, 25, 50, 0, 1) == 10 && !rt.counting);
    p.mode = M_TIMER_OFF; p.timer_off = 1;
    CHECK(stp(&p, &rt, 25, 50, 0, 1) == 10);
    CHECK(stp(&p, &rt, 25, 50, 0, 60) == 0);

    p = port_default(M_CYCLE_ON); p.cyc_on = 1; p.cyc_off = 2; memset(&rt, 0, sizeof rt);
    CHECK(stp(&p, &rt, 25, 50, 0, 1) == 10);
    CHECK(stp(&p, &rt, 25, 50, 0, 60) == 0 && rt.remain_s == 120 && rt.to_on);
    p.mode = M_CYCLE_OFF;                                   /* Seite wechseln startet nicht neu */
    CHECK(stp(&p, &rt, 25, 50, 0, 20) == 0 && rt.remain_s == 100);
    CHECK(stp(&p, &rt, 25, 50, 0, 100) == 10);
    CHECK(stp(&p, &rt, 25, 50, 0, 180 * 1000 + 60) == 0);   /* grosse Luecke */
    p.cyc_off = 0; CHECK(stp(&p, &rt, 25, 50, 0, 1) == 10);

    p = port_default(M_SCHED_ON); p.sch_on = 22 * 60; p.sch_off = 6 * 60; memset(&rt, 0, sizeof rt);
    CHECK(stp(&p, &rt, 25, 50, 23 * 3600, 1) == 10);
    CHECK(stp(&p, &rt, 25, 50, 5 * 3600, 1) == 10 && rt.remain_s == 3600);
    CHECK(stp(&p, &rt, 25, 50, 6 * 3600, 1) == 0);
    p.sch_off = VAL_OFF; ui_rt_restart(&rt);
    CHECK(stp(&p, &rt, 25, 50, 21 * 3600, 1) == 0);
    CHECK(stp(&p, &rt, 25, 50, 22 * 3600, 1) == 10);
    CHECK(stp(&p, &rt, 25, 50, 23 * 3600, 1) == 10);
}

/* ---- Bedienung und Anzeige ---- */
static void test_main_screen(void)
{
    fresh();
    CHECK(lit(1, 27));                                      /* OFF-Symbol */
    CHECK(digit(G_T_Z) == 7 && digit(G_T_E) == 7);          /* 25 C = 77 F */
    CHECK(digit(G_H_Z) == 5 && digit(G_H_E) == 0);
    CHECK(digit(G_CLK_H) == 2 && lit(1, 14) && lit(1, 9));  /* 12:00 PM */
    tap(K_MODE); CHECK(lit(1, 28) && big() == 10);
    run(3100); CHECK(g_level[1] == 10);
    tap(K_DOWN); tap(K_DOWN); CHECK(big() == 8);
    run(1100); CHECK(g_level[1] == 8);
    tap(K_UP); taps(K_UP, 2); CHECK(big() == 0);            /* 10 -> 0 */
    press(K_UP | K_DOWN, 2200); CHECK(big() == 10);         /* zuruecksetzen */
    tap(K_MODE);                                            /* AUTO hoch: OFF */
    CHECK(lit(5, 27) && lit(2, 28) && digit(G_M_3) == -2);
    tap(K_UP); CHECK(big() == 32);
    tap(K_DOWN); CHECK(digit(G_M_3) == -2);
    tap(K_DOWN); CHECK(big() == 194);
    press(K_MODE, 1200); CHECK(lit(1, 27));                 /* MODE lang -> OFF */
    taps(K_MODE, M_COUNT); CHECK(lit(1, 27));               /* einmal ganz herum */
}

static void test_hold_and_times(void)
{
    fresh();
    taps(K_MODE, M_TIMER_ON);
    CHECK(lit(2, 27) && lit(4, 27) && lit(8, 4));
    g_keys = K_UP; run(7000); g_keys = 0; run(100);
    CHECK(big() >= 100);                                    /* Halten: erst 1er, dann 10er */
    press(K_UP | K_DOWN, 2200); CHECK(big() == 0);
    tap(K_UP); tap(K_UP); CHECK(big() == 2);
    run(1100);
    CHECK(lit(1, 8));                                       /* Countdown laeuft */
    run(125000); CHECK(g_level[1] == 10);
}

static void test_ports_settings_lock(void)
{
    fresh();
    tap(K_PORT); CHECK(lit(4, 18));                         /* Port 2 */
    tap(K_PORT); CHECK(digit(G_CD_4) == 5);                 /* 3/4 nicht gesteckt -> Funk 5 */
    tap(K_PORT); CHECK(lit(4, 24));                         /* "alle" */
    tap(K_PORT); CHECK(lit(5, 24));
    press(K_MODE | K_SET, 100); CHECK(lit(4, 18));          /* Ersatztaste fuer PORT */

    tap(K_SET); CHECK(lit(8, 28) && big() == 3);
    tap(K_UP); CHECK(g_bl == 40);
    press(K_UP | K_DOWN, 2200); CHECK(big() == 3 && g_bl == 100);
    tap(K_SET); tap(K_UP); CHECK(lit(1, 35));               /* Celsius */
    CHECK(digit(G_T_Z) == 2 && digit(G_T_E) == 5);
    tap(K_SET); CHECK(lit(8, 31));                          /* Uhr */
    tap(K_UP); tap(K_UP); tap(K_SET); CHECK(g_time.min == 2);
    CHECK(lit(8, 30) && lit(6, 30));                        /* Seite 6 */
    taps(K_UP, 3); CHECK(big() == 3 && digit(G_T_E) == 5);
    run(1100); CHECK(digit(G_T_E) == 8);                    /* Kalibrierung wirkt */
    run(5000); CHECK(!lit(8, 30));                          /* Zeitueberschreitung */
    tap(K_SET); taps(K_SET, 12); CHECK(!lit(3, 30) && !lit(8, 28));

    press(K_SET, 1200); CHECK(lit(6, 42));                  /* gesperrt */
    tap(K_MODE); CHECK(lit(1, 27));
    press(K_SET, 1200); CHECK(!lit(6, 42));
    press(K_MODE | K_UP | K_DOWN, 4300); CHECK(!lit(1, 35)); /* Werkseinstellung */
}

static void test_radio(void)
{
    fresh();
    taps(K_PORT, 2); CHECK(digit(G_CD_4) == 5);
    press(K_PORT, 5200); CHECK(big() == 5);
    g_searching = 1; tap(K_SET); run(4000); CHECK(big() == 5);   /* sucht noch */
    g_searching = 0; run(1000); CHECK(digit(G_M_2) == -2);       /* nichts gefunden */
    g_pair_calls = 0;
    tap(K_SET); CHECK(g_pair_calls == 1);
    run(4000); CHECK(lit(1, 27));                           /* zurueck */
    tap(K_MODE); run(3000); CHECK(g_level[5] == 10);
    tap(K_PORT); CHECK(digit(G_CD_4) == 6);                 /* naechster freier Platz */
    taps(K_PORT, 4); CHECK(digit(G_CD_4) == 5);
    press(K_PORT, 5200); press(K_UP | K_DOWN, 2200); CHECK(g_forget_calls == 1);
}

static void test_mqtt_menu(void)
{
    fresh();
    press(K_PORT, 5200);
    CHECK(digit(G_H_E) == 1);
    tap(K_UP);                                              /* ein */
    tap(K_MODE); CHECK(digit(G_H_E) == 2 && big() == 192);
    tap(K_MODE); CHECK(big() == 168);
    tap(K_MODE); taps(K_UP, 2); CHECK(big() == 3);
    tap(K_MODE); tap(K_DOWN); tap(K_DOWN); CHECK(big() == 255);
    tap(K_MODE); CHECK(big() == 1); tap(K_UP);              /* Port Tausender */
    tap(K_MODE); CHECK(big() == 883); tap(K_DOWN);
    tap(K_SET);
    CHECK(g_mqtt.enabled && g_mqtt.ip[0] == 192 && g_mqtt.ip[2] == 3 && g_mqtt.ip[3] == 255);
    CHECK(g_mqtt.port == 2882 && !strcmp(g_mqtt.pass, "p"));

    press(K_PORT, 5200); tap(K_MODE); tap(K_UP);            /* 193.x: abgelehnt */
    tap(K_SET); CHECK(digit(G_M_2) == -2);                  /* "Err" */
    tap(K_PORT); CHECK(g_mqtt.ip[0] == 192);                /* verworfen */
}

static void test_remote_and_all(void)
{
    fresh();
    ui_remote_set(2, 4); run(3000); CHECK(g_level[2] == 4 && g_level[1] == 0);
    ui_remote_set(2, 0); ui_remote_set(9, 4); ui_remote_set(1, 99); run(2000); CHECK(g_level[2] == 0);
    taps(K_PORT, 3); CHECK(lit(4, 24));
    tap(K_MODE); run(3100); CHECK(g_level[1] == 10 && g_level[2] == 10);
}

static void test_screen_dim(void)
{
    fresh();
    tap(K_SET); taps(K_UP, 2); CHECK(g_bl == 100);          /* A3 */
    run(16000); CHECK(g_bl == 0);
    tap(K_MODE); CHECK(g_bl == 100 && lit(1, 27));          /* weckt nur */
    press(K_MODE | K_UP | K_DOWN, 4300);
}

static int writes(void) { int n = 0; for (int p = 1; p < 9; p++) n += g_writes[p]; return n; }

static void test_never_push_defaults(void)
{
    /* frisches Geraet, Lampen laufen bereits (Funk 5 und 6, Kabel 1) */
    fresh();
    g_paired[5] = 1; g_level[5] = 7; g_level[1] = 6;
    run(10000);
    CHECK(writes() == 0 && g_level[5] == 7 && g_level[1] == 6);

    /* frisch gekoppelt: nichts schreiben, Stufe des Geraets uebernehmen */
    taps(K_PORT, 3); CHECK(digit(G_CD_4) == 6);
    g_level[6] = 9;
    press(K_PORT, 5200); tap(K_SET); run(8000);
    CHECK(g_paired[6] && writes() == 0 && g_level[6] == 9);
    CHECK(lit(1, 28) && big() == 9);                        /* ON 9 angezeigt */

    /* Funkabriss und Neustart: weiterhin nichts */
    ui_init(); run(10000);
    CHECK(writes() == 0);

    /* erst die Einstellung durch den Nutzer schaltet, und nur diesen Port */
    tap(K_DOWN); run(3100);
    CHECK(g_level[6] == 8 && g_writes[6] == 1 && writes() == 1);

    /* Neustart: gespeicherte Einstellung gilt wieder, andere Ports bleiben unberuehrt */
    run(3100); g_level[6] = 2; memset(g_writes, 0, sizeof g_writes);
    ui_init(); run(3100);
    CHECK(g_level[6] == 8 && writes() == 1);

    /* Geraet entfernt (z. B. Konsole) und neues gekoppelt: alte Einstellung verfaellt */
    g_paired[6] = 0; run(200); g_paired[6] = 1; g_level[6] = 4; memset(g_writes, 0, sizeof g_writes);
    run(5000);
    CHECK(writes() == 0 && g_level[6] == 4);
}

static void test_boot_without_sensor(void)
{
    fresh();
    tap(K_MODE); taps(K_MODE, 1); tap(K_UP); run(6000);     /* Port 1: AUTO hoch 32 F */
    CHECK(g_level[1] == 10);
    g_sensor = false; g_level[1] = 5; memset(g_writes, 0, sizeof g_writes);
    ui_init(); run(5000);
    CHECK(g_writes[1] == 0);                                /* noch kein Messwert */
    g_sensor = true; run(2000); CHECK(g_level[1] == 10);
}

static void test_web(void)
{
    web_mode_t m;
    fresh();
    press(K_MODE | K_SET, 5200); CHECK(g_web_starts == 1);
    CHECK(!lit(5, 27) && lit(5, 24));                       /* sonst nichts verstellt */
    press(K_MODE | K_SET, 1500); CHECK(digit(G_H_E) == 1);  /* Ersatz fuer PORT lang: MQTT-Menue */
    tap(K_PORT);

    /* Funkgeraet unbekannt und offline: ablehnen */
    CHECK(web_hook_mode_get(6, &m) && !web_hook_mode_set(6, &m));
    g_paired[5] = 1; g_level[5] = 7; run(2000);
    CHECK(web_hook_mode_get(5, &m) && m.mode == WEB_MODE_ON && m.on_level == 7);
    CHECK(g_writes[5] == 0);

    /* Regel: nur waehrend erfuellt, danach der vorherige Zustand */
    web_rule_t r = { .used = true, .enabled = true, .port = 5, .source = WEB_SRC_TEMP, .above = true, .value = 280, .level = 3 };
    CHECK(web_hook_rule_set(0, &r));
    run(3000); CHECK(g_level[5] == 7 && g_writes[5] == 0);
    g_t = 29; run(2000); CHECK(g_level[5] == 3);
    g_t = 27.8f; run(2000); CHECK(g_level[5] == 3);         /* Hysterese */
    g_t = 27; run(2000); CHECK(g_level[5] == 7);
    web_rule_t back;
    CHECK(web_hook_rule_get(0, &back) && back.used && back.value == 280 && back.port == 5);
    ui_init(); CHECK(web_hook_rule_get(0, &back) && back.used);   /* uebersteht den Neustart */
    g_paired[5] = 0; run(200); CHECK(web_hook_rule_get(0, &back) && !back.used);

    /* Modus schreiben und zuruecklesen */
    web_hook_mode_get(1, &m);
    m.mode = WEB_MODE_AUTO; m.temp_hi = 240; m.on_level = 6; m.off_level = 1;
    CHECK(web_hook_mode_set(1, &m));
    run(3000); CHECK(g_level[1] == 6);
    web_hook_mode_get(1, &m);
    CHECK(m.mode == WEB_MODE_AUTO && m.temp_hi == 240 && m.temp_lo == -200 && m.rh_hi == 1000);
    m.mode = WEB_MODE_SCHEDULE; m.sched_on_min = 360; m.sched_off_min = 0;
    CHECK(web_hook_mode_set(1, &m));
    web_hook_mode_get(1, &m); CHECK(m.mode == WEB_MODE_SCHEDULE && m.sched_on_min == 360);

}

int main(void)
{
    test_web();
    test_never_push_defaults();
    test_boot_without_sensor();
    test_auto();
    test_vpd();
    test_time();
    test_main_screen();
    test_hold_and_times();
    test_ports_settings_lock();
    test_radio();
    test_mqtt_menu();
    test_remote_and_all();
    test_screen_dim();
    printf("%d Pruefungen, %d Fehler\n", checks, fails);
    return fails != 0;
}
