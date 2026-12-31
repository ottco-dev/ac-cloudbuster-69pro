/* Uebersetzung zwischen den Modi der Weboberflaeche und den Einstellungen am Geraet (reine Logik). */
#pragma once
#include "ui_model.h"
#include "web.h"

void ui_web_mode_get(const ui_port_cfg_t *p, web_mode_t *m);
void ui_web_mode_set(ui_port_cfg_t *p, const web_mode_t *m);
