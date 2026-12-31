#pragma once
#include <stdbool.h>
void ui_init(void);   /* nach hal_init(), ports_init(), cb_init(); net_init() davor oder danach */
void ui_tick(void);   /* alle 20 ms: Tasten lesen, Menue, Anzeige, Automatik (ports_poll/cb_poll ruft main) */
/* Fuer net_init(ui_remote_set): Stufe per MQTT (Port 1..8, 0..10). Aus jedem Task aufrufbar;
 * der Port geht auf ON mit dieser Stufe bzw. auf OFF. */
void ui_remote_set(int port, int level);
/* Messwerte wie auf dem Display (Kalibrierung, Blatt-Offset im VPD). false = noch keine.
 * Aus derselben Task wie ui_tick() rufen. */
bool ui_climate_get(float *temp_c, float *rh, float *vpd_kpa);
