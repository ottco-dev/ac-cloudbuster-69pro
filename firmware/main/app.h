#pragma once
#include <stdbool.h>

/* true: Segmenttest laeuft, die Bedienoberflaeche zeichnet nicht */
extern volatile bool g_display_test;

/* 1: Einrichtungs-WLAN starten, -1: beenden; die Hauptschleife fuehrt es aus */
extern volatile int g_setup_request;

void console_start(void);
