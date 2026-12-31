/* Minimaler JSON-Leser auf Textausschnitten (kein Heap, keine Kopie der Werte). */
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct { const char *p; size_t n; } cbj_t;   /* ein Wert; p == NULL: fehlt */
typedef struct { const char *p, *end; bool object; } cbj_iter_t;

cbj_t cbj_parse(const char *s, size_t n);            /* genau ein gueltiger Wert, sonst leer */
cbj_t cbj_prefix(const char *s, size_t n);           /* gueltiger Wert am Anfang, Rest egal */
cbj_t cbj_get(cbj_t obj, const char *key);
bool cbj_iter(cbj_t v, cbj_iter_t *it);              /* Objekt oder Array */
bool cbj_next(cbj_iter_t *it, cbj_t *key /* nur Objekt */, cbj_t *val);
bool cbj_is_obj(cbj_t v);
bool cbj_nonempty(cbj_t v);                          /* wie Python bool(v) */
bool cbj_eq(cbj_t str, const char *s);               /* String ohne Escapes gleich s */
bool cbj_text(cbj_t v, char *out, size_t cap);       /* Stringinhalt (roh) oder Zahl */
bool cbj_number(cbj_t v, double *out);               /* Zahl oder Zahl im String */
bool cbj_compact(cbj_t v, char *out, size_t cap, size_t *len); /* haengt ohne Leerraum an */
