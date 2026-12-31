/* Verbindet die Bedienlogik mit HAL, Ports, Cloudbuster, Netz und NVS. */
#include "ui.h"
#include "ui_core.h"
#include "ui_web.h"
#include "web.h"
#include "hal.h"
#include "ports.h"
#include "cloudbuster.h"
#include "net.h"
#include <string.h>
#ifdef ESP_PLATFORM
#include "nvs.h"
#include "nvs_flash.h"
#endif

#ifndef ESP_PLATFORM
unsigned char ui_host_nvs[sizeof(ui_cfg_t)];     /* Host-Tests: Ersatz fuer NVS */
size_t ui_host_nvs_len;
#endif

#define HIST 600                  /* alle 6 s ein Wert = 1 h, fuer die Trendpfeile */

static ui_t U;
static uint8_t s_shown[UI_FRAME];
static volatile uint8_t s_remote[UI_PORTS];       /* Stufe + 1, 0 = nichts */
static uint32_t s_sec_ms, s_save_ms, s_hist_n;
static bool s_had_climate, s_was_paired[UI_PORTS], s_rule_on[UI_RULES];
static int16_t s_hist[HIST][3];

/* ---- Speicher ---- */

static void cfg_load(ui_cfg_t *c)
{
    ui_cfg_defaults(c);
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    nvs_flash_init();                              /* mehrfach aufrufen ist erlaubt */
    if (nvs_open("ui", NVS_READONLY, &h) != ESP_OK) return;
    ui_cfg_t tmp;
    size_t n = sizeof tmp;
    if (nvs_get_blob(h, "cfg", &tmp, &n) == ESP_OK && n == sizeof tmp) *c = tmp;
    nvs_close(h);
#else
    if (ui_host_nvs_len == sizeof *c) memcpy(c, ui_host_nvs, sizeof *c);
#endif
}

static void cfg_save(const ui_cfg_t *c)
{
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "cfg", c, sizeof *c) == ESP_OK) nvs_commit(h);
    nvs_close(h);
#else
    memcpy(ui_host_nvs, c, sizeof *c);
    ui_host_nvs_len = sizeof *c;
#endif
}

/* ---- Rueckrufe ---- */

static void op_net_load(ui_net_t *n)
{
    net_mqtt_cfg_t c;
    net_cfg_get(&c);                               /* liefert auch ohne Eintrag Vorgaben */
    n->enabled = c.enabled;
    memcpy(n->ip, c.ip, 4);
    n->port = c.port;
    n->ha = net_ha_get();
}

static bool op_net_save(const ui_net_t *n)
{
    net_mqtt_cfg_t c;
    net_cfg_get(&c);                               /* Benutzer/Passwort behalten */
    c.enabled = n->enabled;
    memcpy(c.ip, n->ip, 4);
    c.port = n->port;
    return net_cfg_set(&c) && net_ha_set(n->ha);
}

static void op_clock(uint32_t s)
{
    hal_time_t t;
    if (!rtc_get(&t)) t = (hal_time_t){ .year = 2026, .month = 1, .day = 1 };
    t.hour = (uint8_t)(s / 3600);
    t.min = (uint8_t)(s / 60 % 60);
    t.sec = 0;
    rtc_set(&t);
}

static const ui_ops_t OPS = { op_net_load, op_net_save, cb_scan_and_pair, cb_forget, op_clock, backlight, web_setup_start };

/* ---- Zyklus ---- */

static void read_ports(void)
{
    for (int p = 1; p < UI_PORTS; p++) {
        ui_port_in_t *in = &U.in[p];
        if (p < CB_FIRST_PORT) {
            port_state_t s = {0};
            bool ok = ports_get(p, &s);
            in->present = in->online = ok && s.present;
            in->level = in->present ? (uint8_t)s.level : 0;
        } else {
            cb_state_t s = {0};
            in->present = cb_get(p, &s);
            /* nur der Wechsel gekoppelt -> leer zaehlt, nicht "beim Start noch nichts da" */
            if (s_was_paired[p] && !in->present) ui_core_unpaired(&U, p);
            s_was_paired[p] = in->present;
            in->online = in->present && s.online;
            in->level = in->online ? (uint8_t)s.level : 0;
        }
    }
    U.in[0].present = U.in[0].online = true;
    U.pairing = U.cfg.selected >= CB_FIRST_PORT && cb_pairing(U.cfg.selected);
}

static void trend_update(void)
{
    if (!U.cl.valid) { memset(U.trend, 0, sizeof U.trend); return; }
    int16_t now[3] = { U.cl.t_c100, U.cl.h100, U.cl.vpd1000 };
    int16_t *slot = s_hist[s_hist_n % HIST];       /* aeltester Wert, sobald der Ring voll ist */
    for (int i = 0; i < 3; i++)
        U.trend[i] = s_hist_n < HIST ? 0 : (int8_t)((now[i] > slot[i]) - (now[i] < slot[i]));
    memcpy(slot, now, sizeof now);
    s_hist_n++;
}

/* Einmal pro Sekunde: messen, Automatik rechnen, Stufen setzen */
static void second_step(void)
{
    float t = 0, rh = 0;
    bool ok = sensor_read(&t, &rh);
    ui_climate_make(&U.cl, &U.cfg, ok, t, rh);
    s_had_climate |= U.cl.valid;
    hal_time_t now;
    if (rtc_get(&now)) U.clock_s = now.hour * 3600u + now.min * 60u + now.sec;
    else U.clock_s = (U.clock_s + 1) % 86400;
    U.wifi_up = net_wifi_up();
    U.mqtt_up = net_mqtt_up();
    if (s_sec_ms / 1000 % 6 == 0) trend_update();

    int want[UI_PORTS], all = -1;
    if (U.cfg.selected == 0 && ui_managed(&U, 0)) all = ui_port_step(&U.cfg.port[0], &U.rt[0], &U.cl, U.clock_s, 1);
    for (int p = 1; p < UI_PORTS; p++) {
        if (all >= 0 && p < CB_FIRST_PORT) { want[p] = all; continue; }
        want[p] = -1;                                   /* -1 = nicht anfassen */
        if (!ui_managed(&U, p)) continue;
        int rule = ui_rules_level(U.cfg.rule, s_rule_on, p, &U.cl, U.clock_s);
        /* direkt nach dem Start ohne Messwert nichts schalten */
        uint8_t m = U.cfg.port[p].mode;
        if (!s_had_climate && m >= M_AUTO_HT && m <= M_VPD_LO) continue;
        want[p] = ui_port_step(&U.cfg.port[p], &U.rt[p], &U.cl, U.clock_s, 1);
        if (rule >= 0) want[p] = rule;                  /* Regel hat Vorrang vor dem Modus */
    }
    /* Veroeffentlicht wird in main.c. */
    for (int p = 1; p < UI_PORTS; p++) {
        const ui_port_in_t *in = &U.in[p];
        if (want[p] < 0 || !in->present || !in->online || U.hold_ms || in->level == want[p]) continue;
        if (p < CB_FIRST_PORT) ports_set_level(p, want[p]);
        else cb_set_level(p, want[p]);
    }
}

void ui_init(void)
{
    cfg_load(&U.cfg);
    ui_core_init(&U, &OPS);
    memset(s_shown, 0xff, sizeof s_shown);
    s_sec_ms = 0;
    s_hist_n = 0;
    s_had_climate = false;
    memset(s_was_paired, 0, sizeof s_was_paired);
    memset(s_rule_on, 0, sizeof s_rule_on);
    read_ports();
    ui_core_adopt(&U);
}

void ui_remote_set(int port, int level)
{
    if (port >= 1 && port < UI_PORTS && level >= 0 && level <= 10) s_remote[port] = (uint8_t)(level + 1);
}

bool ui_climate_get(float *temp_c, float *rh, float *vpd_kpa)
{
    if (!U.cl.valid) return false;
    *temp_c = U.cl.t_c100 / 100.0f;
    *rh = U.cl.h100 / 100.0f;
    *vpd_kpa = U.cl.vpd1000 / 1000.0f;
    return true;
}

void ui_tick(void)
{
    bool was_dirty = U.dirty;
    U.web_active = web_setup_active();
    ui_core_keys(&U, keys_read());
    for (int p = 1; p < UI_PORTS; p++) {
        uint8_t v = s_remote[p];
        if (v) { s_remote[p] = 0; ui_core_remote_set(&U, p, v - 1); }
    }
    read_ports();
    ui_core_adopt(&U);

    /* erst 3 s nach der letzten Aenderung schreiben (Flash schonen) */
    if (U.dirty && (!was_dirty || U.k_union)) s_save_ms = 0;
    if (U.dirty && (s_save_ms += UI_TICK_MS) >= 3000) {
        cfg_save(&U.cfg);
        U.dirty = false;
    }

    s_sec_ms += UI_TICK_MS;
    if (s_sec_ms % 1000 == 0) second_step();

    uint8_t f[UI_FRAME];
    ui_draw(&U, f);
    if (memcmp(f, s_shown, sizeof f)) {
        memcpy(s_shown, f, sizeof f);
        lcd_clear();
        for (int a = 1; a < UI_FRAME; a++)
            for (int b = 1; b <= 8; b++)
                if (f[a] & (1u << (b - 1))) lcd_set((uint8_t)b, (uint8_t)a, true);
        lcd_flush();
    }
}

/* ---- Hooks der Weboberflaeche (ersetzen die schwachen Vorgaben). Laufen in web_tick(),
 * also in derselben Task wie ui_tick(). ---- */

bool web_hook_mode_get(int port, web_mode_t *m)
{
    if (port < 1 || port >= UI_PORTS) return false;
    ui_web_mode_get(&U.cfg.port[port], m);
    return true;
}

bool web_hook_mode_set(int port, const web_mode_t *m)
{
    if (!ui_core_web_port(&U, port) || m->mode < 0 || m->mode >= WEB_MODE_COUNT) return false;
    ui_web_mode_set(&U.cfg.port[port], m);
    ui_rt_restart(&U.rt[port]);
    ui_core_web_port_done(&U, port);
    return true;
}

bool web_hook_rule_get(int slot, web_rule_t *r)
{
    if (slot < 0 || slot >= UI_RULES || slot >= WEB_RULES) return false;
    const ui_rule_t *x = &U.cfg.rule[slot];
    *r = (web_rule_t){ .used = x->used, .enabled = x->enabled, .port = x->port, .source = x->source,
                       .above = x->above, .value = x->value, .level = x->level,
                       .from_min = x->from_min, .to_min = x->to_min };
    return true;
}

bool web_hook_rule_set(int slot, const web_rule_t *r)
{
    if (slot < 0 || slot >= UI_RULES) return false;
    if (!r->used) {
        memset(&U.cfg.rule[slot], 0, sizeof U.cfg.rule[slot]);
    } else {
        if (!ui_core_web_port(&U, r->port)) return false;
        U.cfg.rule[slot] = (ui_rule_t){ .used = 1, .enabled = r->enabled, .port = (uint8_t)r->port,
            .source = (uint8_t)r->source, .above = r->above, .level = (uint8_t)r->level,
            .value = (int16_t)r->value, .from_min = (int16_t)r->from_min, .to_min = (int16_t)r->to_min };
        ui_core_web_port_done(&U, r->port);
    }
    s_rule_on[slot] = false;
    U.dirty = true;
    return true;
}

/* web_hook_sfkeys_set/count stehen in main/main.c. */
