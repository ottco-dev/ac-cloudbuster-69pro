#pragma once
/* Reine Logik ohne ESP-IDF, am PC getestet (test/web). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "web.h"

/* Laenge des Werts, -1 fehlt, -2 ungueltig oder zu lang */
int wl_form_get(const char *body, const char *key, char *out, size_t outlen);
bool wl_int(const char *s, int lo, int hi, int *out);
bool wl_ipv4(const char *s, uint8_t ip[4]);
bool wl_ssid_ok(const char *s);
bool wl_wifipass_ok(const char *s);         /* "" , 8..63 druckbar oder 64 Hex */
bool wl_pin_ok(const char *s);              /* 8..32 druckbare Zeichen */
bool wl_sfkey_ok(const char *s);            /* genau 16 druckbare Zeichen */
bool wl_date_ok(int y, int mo, int d, int h, int mi, int s);
bool wl_mode_ok(const web_mode_t *m);
bool wl_rule_ok(const web_rule_t *r);
bool wl_ct_equal(const void *a, const void *b, size_t n);
bool wl_host_is(const char *host, const uint8_t ip[4]);   /* "a.b.c.d" oder "a.b.c.d:80" */

typedef struct { int fails; int64_t locked_until_ms; } wl_limit_t;
bool wl_limit_allowed(const wl_limit_t *l, int64_t now_ms);
void wl_limit_result(wl_limit_t *l, bool ok, int64_t now_ms);

typedef struct { char *buf; size_t cap, len; bool overflow; } wl_out_t;
void wl_printf(wl_out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void wl_json_str(wl_out_t *o, const char *s);             /* mit Anfuehrungszeichen */

/* DNS: beantwortet jede A-Anfrage mit ip. Rueckgabe Antwortlaenge, 0 = verwerfen. */
size_t wl_dns_reply(const uint8_t *q, size_t qlen, uint8_t *out, size_t cap, const uint8_t ip[4]);
