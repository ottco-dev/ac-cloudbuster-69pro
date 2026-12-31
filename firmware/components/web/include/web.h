#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Weboberflaeche: Einrichtungs-WLAN (WPA2, 192.168.4.1) mit Captive Portal, dieselbe Seite im Heimnetz.
 * Voraussetzung: components/net hat vorher net_init() gerufen (netif, Event-Loop, esp_wifi_init).
 * web_init() und web_tick() aus derselben Task rufen wie ui_tick(): alle Zugriffe auf
 * ports_*, cb_*, rtc_*, sensor_read und die Hooks laufen nur in web_tick().
 *
 * Aufruf aus ui: web_setup_start(), wenn die beiden aeusseren Tasten (Vorschlag MODE + SETTING)
 * 5 s gehalten werden. web_setup_active() fuer eine Anzeige am LCD. */
void web_init(void);
bool web_setup_start(void);      /* false: WLAN noch nicht bereit oder kein Geheimnis-Header (tools/make_qr.py) */
void web_setup_stop(void);
bool web_setup_active(void);
void web_tick(void);             /* oft rufen (20..100 ms) */

/* ---- Hooks: schwache Vorgaben in web_hooks.c. Die echte Fassung muss in einer Objektdatei
 * stehen, die ohnehin gelinkt wird (sonst gewinnt die schwache Vorgabe). false = nicht unterstuetzt. */

/* WLAN. Vorgabe (ausreichend, net braucht nichts zu tun): esp_wifi_get_config / set_config und
 * kurz darauf neu verbinden. ssid leer = nicht eingerichtet. */
bool web_hook_wifi_get(char ssid[33]);
bool web_hook_wifi_set(const char *ssid, const char *pass);   /* pass "" = offenes Netz */

/* Betriebsart je Port 1..8 */
typedef enum { WEB_MODE_OFF, WEB_MODE_ON, WEB_MODE_AUTO, WEB_MODE_TIMER_ON, WEB_MODE_TIMER_OFF,
               WEB_MODE_CYCLE, WEB_MODE_SCHEDULE, WEB_MODE_VPD, WEB_MODE_COUNT } web_mode_id_t;
typedef struct {
    int mode;                               /* web_mode_id_t */
    int on_level, off_level;                /* 0..10 */
    int temp_hi, temp_lo;                   /* 0,1 Grad C */
    int rh_hi, rh_lo;                       /* 0,1 % */
    int vpd_hi, vpd_lo;                     /* 0,01 kPa */
    int timer_min;                          /* 1..1440 */
    int cycle_on_min, cycle_off_min;        /* 1..1440 */
    int sched_on_min, sched_off_min;        /* Minuten seit Mitternacht */
} web_mode_t;
bool web_hook_mode_get(int port, web_mode_t *m);
bool web_hook_mode_set(int port, const web_mode_t *m);

/* Automationen, Plaetze 0..WEB_RULES-1 */
#define WEB_RULES 8
typedef enum { WEB_SRC_TEMP, WEB_SRC_RH, WEB_SRC_VPD, WEB_SRC_COUNT } web_src_t;
typedef struct {
    bool used, enabled;
    int port;                               /* 1..8 */
    int source;                             /* web_src_t */
    bool above;                             /* true: Messwert > value */
    int value;                              /* Einheit wie in web_mode_t */
    int level;                              /* 0..10 solange erfuellt */
    int from_min, to_min;                   /* Zeitfenster; gleich = immer */
} web_rule_t;
bool web_hook_rule_get(int slot, web_rule_t *r);
bool web_hook_rule_set(int slot, const web_rule_t *r);   /* r->used == false loescht */

/* Spider-Farmer-Schluessel (cloudbuster). Nur schreiben, nie zuruecklesen. */
bool web_hook_sfkeys_set(int product, const char key[17], const char iv[17]);
int web_hook_sfkeys_count(void);            /* gespeicherte Produkte, -1 = nicht unterstuetzt */
