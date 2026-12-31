/* Tasten, Menue und Anzeige: reine C-Logik. Hardware nur ueber ui_ops_t und den Bildspeicher. */
#pragma once
#include "ui_model.h"

#define UI_TICK_MS 20
#define UI_FRAME 45                        /* [adresse 1..44], Bit n-1 = bit n */

enum { K_MODE = 1, K_UP = 2, K_SET = 4, K_DOWN = 8, K_PORT = 16 };

enum { SCR_MAIN, SCR_SETTING, SCR_NET, SCR_RADIO };
enum { NET_EN, NET_IP1, NET_IP2, NET_IP3, NET_IP4, NET_PORT_HI, NET_PORT_LO, NET_HA, NET_ITEMS };

typedef struct { bool enabled, ha; uint8_t ip[4]; uint16_t port; } ui_net_t;

typedef struct {
    void (*net_load)(ui_net_t *n);
    bool (*net_save)(const ui_net_t *n);   /* false = abgelehnt */
    void (*pair)(int port);
    void (*forget)(int port);
    void (*set_clock)(uint32_t sec_of_day);
    void (*backlight)(int percent);
    bool (*web_start)(void);               /* Einrichtungs-WLAN */
} ui_ops_t;

typedef struct {
    bool present;                          /* gesteckt bzw. gekoppelt */
    bool online;
    uint8_t level;                         /* Istwert 0..10 */
} ui_port_in_t;

typedef struct {
    ui_cfg_t cfg;
    ui_port_rt_t rt[UI_PORTS];
    ui_climate_t cl;
    ui_port_in_t in[UI_PORTS];
    uint32_t clock_s;                      /* Sekunde des Tages */
    bool wifi_up, mqtt_up, web_active;
    bool pairing;                          /* Funksuche des gewaehlten Ports laeuft */
    int8_t trend[3];                       /* T, H, VPD: -1 faellt, 0 gleich, 1 steigt */
    const ui_ops_t *ops;

    uint32_t ms;                           /* laeuft mit jedem Tick */
    uint8_t screen, page;                  /* page: Einstellseite 1..14 bzw. NET_* */
    uint32_t idle_ms;                      /* seit dem letzten Tastendruck */
    uint32_t hold_ms;                      /* Automatik kurz anhalten (2 s) */
    bool dirty;                            /* cfg speichern */
    bool clock_edit;
    uint32_t edit_clock_s;
    ui_net_t net;
    uint32_t err_ms;                       /* "Err" anzeigen */

    /* Tastendekoder */
    uint8_t k_union;
    bool k_fired, k_swallow;
    uint32_t k_ms, k_rep_ms;
    bool dimmed;
} ui_t;

void ui_core_init(ui_t *u, const ui_ops_t *ops);
void ui_core_keys(ui_t *u, uint8_t mask);              /* jeden Tick */
void ui_core_remote_set(ui_t *u, int port, int level); /* aus MQTT */
bool ui_radio_shown(const ui_t *u, int port);
bool ui_managed(const ui_t *u, int port);
/* Nicht eingestellte Ports zeigen den Zustand des Geraets (ON/OFF mit dessen Stufe). */
void ui_core_adopt(ui_t *u);
void ui_core_unpaired(ui_t *u, int port);              /* Funkplatz wurde geleert */
/* Betriebsart/Regel von aussen setzen. false = abgelehnt (Geraet unbekannt und nie eingestellt). */
bool ui_core_web_port(ui_t *u, int port);
void ui_core_web_port_done(ui_t *u, int port);
void ui_draw(const ui_t *u, uint8_t frame[UI_FRAME]);
