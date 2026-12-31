#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Funkgeraete erscheinen als Port 5..8. Reine C-Logik, Funk hinter cb_radio_t (am PC testbar). */
#define CB_FIRST_PORT 5
#define CB_PORTS 4
typedef struct { bool online; int level /*0..10*/; bool has_climate; float temp_c, rh; char kind[16]; } cb_state_t;
void cb_init(void);
void cb_poll(void);
bool cb_get(int port, cb_state_t *out);
bool cb_set_level(int port, int level);
void cb_scan_and_pair(int port);
void cb_forget(int port);

/* ---- Ergaenzungen ----------------------------------------------------------
 * cb_init() erwartet ein bereits initialisiertes NVS (nvs_flash_init).
 * Alle Funktionen sind thread-sicher und blockieren nicht auf den Funk.
 * cb_set_level: true heisst "angenommen"; Ergebnis spaeter ueber cb_get / cb_error.
 * Nur gekoppelte Ports werden verbunden und geschaltet. */
bool cb_bind_output(int port, int from_port, int channel); /* weiterer Ausgang derselben GGS-Leiste */
bool cb_set_channel(int port, int channel);  /* GGS: 0..9 = Dose 1..10, 10/11 = Licht 1/2 (Vorgabe 10) */
int  cb_get_channel(int port);               /* -1 wenn kein GGS */
bool cb_set_readonly(int port, bool readonly);
bool cb_is_readonly(int port);
bool cb_pairing(int port);                   /* Suche laeuft noch */
const char *cb_error(int port);              /* letzter Fehler, "" wenn keiner */
/* Spider-Farmer-Schluessel (je genau 16 Zeichen) liegen nur im NVS. product: 1002 = AC5, 1003 = AC10 */
bool cb_ggs_set_key(int product, const char *key, const char *iv);
void cb_ggs_clear_keys(void);
bool cb_ggs_has_key(int product);
/* Fuer die serielle Konsole: "ggskey 1003 <key> <iv>" oder "ggskey clear". false = nicht erkannt/ungueltig.
 * Die Konsole darf die Zeile nicht loggen oder in die History schreiben. */
bool cb_console_command(const char *line);
