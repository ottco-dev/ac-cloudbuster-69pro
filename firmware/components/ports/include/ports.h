#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Grundlage und Sicherheit je Aussage: ../../../../hardware/PORTS.md */
typedef struct { bool present; int type; int level; /* 0..10 */ } port_state_t;
/* type: Klassennummer der Original-Firmware (1..9, 0 = leer). Welches Geraet
 * dahinter steckt, steht nicht im Code. Klasse 8 wird nur ein/aus geschaltet. */
typedef struct {
    bool smart;        /* hat sich ueber die Datenleitung gemeldet */
    uint16_t ohm;      /* gemessener (ADC) oder vom Geraet gemeldeter Kennwert */
    uint8_t fault;     /* Rohwert aus dem Geraeterahmen, 0 = nichts; Bedeutung offen */
    uint16_t pwm_hz;   /* Frequenz, die das Original fuer dieses Geraet nutzt */
} port_info_t;

/* Nach hal_init() aufrufen. Startet eigene Tasks/Timer. */
void ports_init(void);
/* Bleibt aus Kompatibilitaet; die Arbeit laeuft in der eigenen Task. */
void ports_poll(void);
bool ports_get(int port /*1..4*/, port_state_t *out);
bool ports_get_info(int port, port_info_t *out);
/* false: Port/Stufe ungueltig oder nichts eingesteckt. */
bool ports_set_level(int port, int level /*0..10*/);
