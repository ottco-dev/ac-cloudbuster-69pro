#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Nur lokales Netz. Broker wird am Geraet eingetragen (IP + Port), gespeichert in NVS. */
typedef struct { bool enabled; uint8_t ip[4]; uint16_t port; char user[32]; char pass[64]; } net_mqtt_cfg_t;
/* Laeuft im MQTT-Task, nicht in der Hauptschleife: bei Bedarf in eine Queue legen.
 * port 1..8, level 0..10 sind bereits geprueft. */
typedef void (*net_set_cb_t)(int port, int level);
void net_init(net_set_cb_t on_set);
/* false = noch nichts gespeichert; *c ist dann: aus, IP 0.0.0.0, Port 1883. */
bool net_cfg_get(net_mqtt_cfg_t *c);
/* false = abgelehnt (keine private IPv4, Port 0, ...) oder Speichern fehlgeschlagen. */
bool net_cfg_set(const net_mqtt_cfg_t *c);
bool net_wifi_up(void);
bool net_mqtt_up(void);
/* Die publish-Funktionen blockieren nicht; gesendet wird bei Aenderung und nach jedem Verbinden. */
void net_publish_climate(float temp_c, float rh, float vpd_kpa);
void net_publish_port(int port, int level, bool present);
/* Home-Assistant-Discovery am lokalen Broker, Standard: aus. */
bool net_ha_get(void);
bool net_ha_set(bool on);
/* 12 Hex-Zeichen (WLAN-MAC); leer vor net_init. */
const char *net_device_id(void);
