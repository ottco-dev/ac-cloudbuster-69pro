/* Zentrale ohne Plattformcode: Kopplung, Verbindungen, Sitzungen. Funk hinter cb_radio_t.
 * Nicht thread-sicher: alle Aufrufe aus einem Kontext (bzw. unter einer Sperre). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cloudbuster.h"
#include "cb_ggs.h"

typedef struct { uint8_t type, val[6]; } cb_addr_t;

/* conn 0..CB_PORTS-1. Nach disconnect() darf fuer diese conn kein Ereignis mehr kommen. */
typedef struct {
    void *ctx;
    void (*scan)(void *ctx, bool on);
    bool (*connect)(void *ctx, int conn, const cb_addr_t *a);  /* spaeter: cb_hub_ready oder cb_hub_gone */
    void (*disconnect)(void *ctx, int conn);
    /* werden der Reihe nach ausgefuehrt; scheitert eines, trennt der Funk und meldet cb_hub_gone */
    bool (*subscribe)(void *ctx, int conn, uint16_t chr);
    bool (*write)(void *ctx, int conn, uint16_t chr, const uint8_t *d, size_t n);
} cb_radio_t;

typedef struct {
    cb_radio_t radio;
    cb_aes_fn aes;
    void *store_ctx;
    bool (*load)(void *ctx, const char *name, void *buf, size_t len);
    bool (*save)(void *ctx, const char *name, const void *buf, size_t len);
    void (*log)(void *ctx, const char *msg);   /* darf NULL sein; bekommt nie Geheimnisse */
} cb_env_t;

typedef struct cb_hub cb_hub_t;
cb_hub_t *cb_hub_new(const cb_env_t *env);
void cb_hub_free(cb_hub_t *h);
void cb_hub_poll(cb_hub_t *h, int64_t now_ms);
/* name/mfg duerfen leer sein (Werbung und Scan-Antwort getrennt) */
void cb_hub_adv(cb_hub_t *h, const cb_addr_t *a, const char *name, const uint8_t *mfg, size_t n, int rssi);
void cb_hub_ready(cb_hub_t *h, int conn);       /* verbunden, Dienste und MTU bekannt */
void cb_hub_gone(cb_hub_t *h, int conn);
void cb_hub_notify(cb_hub_t *h, int conn, uint16_t chr, const uint8_t *d, size_t n);

bool cb_hub_get(cb_hub_t *h, int port, cb_state_t *out);
bool cb_hub_set_level(cb_hub_t *h, int port, int level);
void cb_hub_pair(cb_hub_t *h, int port);
void cb_hub_forget(cb_hub_t *h, int port);
bool cb_hub_bind(cb_hub_t *h, int port, int from, int channel);
bool cb_hub_set_channel(cb_hub_t *h, int port, int channel);
int  cb_hub_get_channel(cb_hub_t *h, int port);
bool cb_hub_set_readonly(cb_hub_t *h, int port, bool ro);
bool cb_hub_is_readonly(cb_hub_t *h, int port);
bool cb_hub_pairing(cb_hub_t *h, int port);
const char *cb_hub_error(cb_hub_t *h, int port);
bool cb_hub_set_key(cb_hub_t *h, int product, const char *key, const char *iv);
void cb_hub_clear_keys(cb_hub_t *h);
bool cb_hub_has_key(cb_hub_t *h, int product);
bool cb_hub_console(cb_hub_t *h, const char *line);
