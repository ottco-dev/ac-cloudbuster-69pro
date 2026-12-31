/* Vivosun THB-1S (ThermoBeacon2), nur Messwerte. Nach vivosun-thermo (MIT). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { bool valid, has[2]; float temp[2], rh[2]; float vpd; /* kPa, aus Fuehler 1 */ } cb_vivosun_t;
bool cb_vivosun_match(const char *name);
/* false: unbekannte Antwort */
bool cb_vivosun_decode(const uint8_t *d, size_t n, cb_vivosun_t *out);
