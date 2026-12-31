/* Schwache Ersatzfunktionen fuer noch fehlende Komponenten (siehe CMakeLists.txt). */
#include <stddef.h>

#ifdef STUB_UI
#include "ui.h"
__attribute__((weak)) void ui_init(void) {}
__attribute__((weak)) void ui_tick(void) {}
__attribute__((weak)) void ui_remote_set(int port, int level) {}
__attribute__((weak)) bool ui_climate_get(float *temp_c, float *rh, float *vpd_kpa) { return false; }
#endif

#ifdef STUB_PORTS
#include "ports.h"
__attribute__((weak)) void ports_init(void) {}
__attribute__((weak)) void ports_poll(void) {}
__attribute__((weak)) bool ports_get(int port, port_state_t *out) { return false; }
__attribute__((weak)) bool ports_set_level(int port, int level) { return false; }
#endif

#ifdef STUB_CLOUDBUSTER
#include "cloudbuster.h"
__attribute__((weak)) void cb_init(void) {}
__attribute__((weak)) void cb_poll(void) {}
__attribute__((weak)) bool cb_get(int port, cb_state_t *out) { return false; }
__attribute__((weak)) bool cb_set_level(int port, int level) { return false; }
__attribute__((weak)) void cb_scan_and_pair(int port) {}
__attribute__((weak)) void cb_forget(int port) {}
__attribute__((weak)) bool cb_console_command(const char *line) { return false; }
#endif

#ifdef STUB_NET
#include "net.h"
__attribute__((weak)) void net_init(net_set_cb_t on_set) {}
__attribute__((weak)) bool net_cfg_get(net_mqtt_cfg_t *c) { return false; }
__attribute__((weak)) bool net_cfg_set(const net_mqtt_cfg_t *c) { return false; }
__attribute__((weak)) bool net_wifi_up(void) { return false; }
__attribute__((weak)) bool net_mqtt_up(void) { return false; }
__attribute__((weak)) void net_publish_climate(float temp_c, float rh, float vpd_kpa) {}
__attribute__((weak)) void net_publish_port(int port, int level, bool present) {}
__attribute__((weak)) bool net_ha_get(void) { return false; }
__attribute__((weak)) bool net_ha_set(bool on) { return false; }
__attribute__((weak)) const char *net_device_id(void) { return ""; }
#endif

#ifdef STUB_WEB
#include "web.h"
__attribute__((weak)) void web_init(void) {}
__attribute__((weak)) void web_tick(void) {}
__attribute__((weak)) bool web_setup_start(void) { return false; }
__attribute__((weak)) void web_setup_stop(void) {}
__attribute__((weak)) bool web_setup_active(void) { return false; }
#endif

/* eine Uebersetzungseinheit darf nicht leer sein */
typedef int stubs_unit_t;
