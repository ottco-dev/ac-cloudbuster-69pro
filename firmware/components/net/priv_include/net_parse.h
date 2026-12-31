#pragma once
/* Reine Logik ohne ESP-IDF, am PC getestet (firmware/test/net). */
#include <stddef.h>
#include "net.h"

#define NP_PORTS 8
#define NP_LEVEL_MAX 10
#define NP_TOPIC_MAX 96
#define NP_PAYLOAD_MAX 768
#define NP_DISCOVERY_COUNT (3 + NP_PORTS)

bool np_parse_ipv4(const char *s, uint8_t ip[4]);
bool np_parse_port_number(const char *s, uint16_t *port);
bool np_ip_is_local(const uint8_t ip[4]);
bool np_cfg_valid(const net_mqtt_cfg_t *c);

/* data/topic sind nicht nullterminiert. */
bool np_parse_level(const char *data, size_t len, int *level);
bool np_parse_set_topic(const char *id, const char *topic, size_t len, int *port);

/* Alle Formatierer: false bei ungueltigem Wert oder zu kleinem Puffer. */
bool np_topic(char *out, size_t n, const char *id, const char *leaf);
bool np_topic_port_state(char *out, size_t n, const char *id, int port);
bool np_fmt_climate(char *out, size_t n, float temp_c, float rh, float vpd_kpa);
bool np_fmt_port(char *out, size_t n, int level, bool present);
/* index 0..NP_DISCOVERY_COUNT-1: 3 Sensoren, dann Ports 1..8. */
bool np_discovery(int index, const char *id, char *topic, size_t tn, char *payload, size_t pn);
