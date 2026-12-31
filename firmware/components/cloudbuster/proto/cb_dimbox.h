/* Mars Hydro MH-DIMBOX. Seine Meldungen enthalten WLAN-Name und Passwort: davon wird nichts gelesen. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CB_DIMBOX_ID 48
typedef struct {
    bool is_report;                      /* "upDevSta" */
    char pid[CB_DIMBOX_ID], uid[CB_DIMBOX_ID], msg_id[24];
    bool has_state; int on, pwm;         /* nur Meldung */
    bool has_code, ok;                   /* nur Antwort */
} cb_dimbox_msg_t;

bool cb_dimbox_match(const char *name, const uint8_t *mfg, size_t n, char hw[13]);
void cb_dimbox_parse(const uint8_t *data, size_t n, cb_dimbox_msg_t *m);
/* Einziger erlaubter Befehl: Helligkeit 0..100; bei 0 bleibt "last" gemerkt. Laenge oder -1. */
int cb_dimbox_command(char *out, size_t cap, const char *pid, const char *uid, int value, int last, const char *msg_id);
