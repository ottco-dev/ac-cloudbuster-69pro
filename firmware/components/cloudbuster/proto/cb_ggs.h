/* Spider Farmer GGS (AC5/AC10): Rahmenformat, Anfragen, Antworten. Ohne Schluessel im Code.
 * Nach ggs_codec.py (abgeleitet aus spider_farmer_bridge, MIT, siehe LICENSE-spider_farmer_bridge.txt). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cb_json.h"

#define CB_GGS_PART 150
#define CB_GGS_HEAD 20
#define CB_GGS_MAX 8192          /* groesste angenommene Nachricht (Python: 256 KiB) */
#define CB_GGS_CHANNELS 12       /* 0..9 Dosen, 10/11 Licht */

typedef struct { uint8_t key[16], iv[16]; bool set; } cb_key_t;
/* AES-128-CBC ohne Padding, len ist Vielfaches von 16 */
typedef bool (*cb_aes_fn)(const uint8_t key[16], const uint8_t iv[16], bool encrypt,
                          const uint8_t *in, uint8_t *out, size_t len);
typedef bool (*cb_emit_fn)(void *ctx, const uint8_t *data, size_t len);

uint16_t cb_crc16(const uint8_t *d, size_t n);
/* key == NULL: unverschluesselt (Version 1). emit bekommt je Rahmen einen Aufruf. */
bool cb_ggs_encode(const cb_key_t *key, cb_aes_fn aes, const uint8_t *payload, size_t len,
                   cb_emit_fn emit, void *ctx);

typedef struct cb_ggs_dec cb_ggs_dec_t;
cb_ggs_dec_t *cb_ggs_dec_new(void);
void cb_ggs_dec_free(cb_ggs_dec_t *d);
typedef void (*cb_msg_fn)(void *ctx, const char *json, size_t len);
void cb_ggs_dec_feed(cb_ggs_dec_t *d, const cb_key_t *key, cb_aes_fn aes,
                     const uint8_t *data, size_t len, cb_msg_fn on_msg, void *ctx);

typedef struct { int product; char hw[13]; } cb_ggs_id_t;   /* product 0 = nicht unterstuetzt */
/* mfg: Herstellerdaten wie im Werbepaket, inklusive 2 Byte Firmenkennung */
bool cb_ggs_match(const char *name, const uint8_t *mfg, size_t n, cb_ggs_id_t *out);

/* Laenge oder -1. Lesen: getDevSta/getSysSta/getConfigField. Schreiben nur eine Dose/ein Licht. */
int cb_ggs_request(char *out, size_t cap, const char *method, const char *mac, const char *uid,
                   const char *params /* JSON oder NULL */, const char *msg_id);

typedef struct {
    bool has_data, has_temp, has_rh;
    float temp, rh;
    bool present[CB_GGS_CHANNELS];
    int value[CB_GGS_CHANNELS];      /* Dose 0/1, Licht 0..100 */
    int mode[CB_GGS_CHANNELS];       /* -1: nicht gemeldet */
} cb_ggs_state_t;
void cb_ggs_state(cbj_t data, cb_ggs_state_t *s);

const char *cb_ggs_channel_name(int ch);                /* "O1".."O10", "light", "light2" */
/* Block eines Kanals mit modeType=0, mOnOff, ggf. mLevel (level < 0: unveraendert); on/level entfernt */
bool cb_ggs_patch_block(cbj_t block, int on, int level, char *out, size_t cap);

typedef enum { CB_BLOCK_OK, CB_BLOCK_ASK_ONE, CB_BLOCK_NONE } cb_block_t;
/* data einer getConfigField-Antwort. one: Antwort auf die Einzelabfrage einer Dose.
 * live: Kanal ist in den Messwerten sichtbar und in Handbetrieb (erlaubt leeren Block). */
cb_block_t cb_ggs_find_block(cbj_t data, int ch, bool one, bool live, cbj_t *block, int modes[CB_GGS_CHANNELS]);
