#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "app.h"
#include "cloudbuster.h"
#include "hal.h"
#include "net.h"
#include "ports.h"
#include "ui.h"
#include "web.h"

static const char *TAG = "main";

#define TICK_MS     20
#define PUBLISH_US  (5 * 1000000LL)

volatile bool g_display_test;

/* Ausloeser am Geraet (MODE + SET 5 s) sitzt in der Bedienung; hier nur die Konsole. */
volatile int g_setup_request;

static void setup_control(void)
{
    const int req = g_setup_request;
    g_setup_request = 0;
    if (req < 0) {
        web_setup_stop();
    } else if (req > 0 && !web_setup_start()) {
        ESP_LOGW(TAG, "Einrichtungs-WLAN nicht gestartet");
    }
}

#ifndef STUB_WEB
/* Die Weboberflaeche darf Spider-Farmer-Schluessel nur schreiben (web.h). */
bool web_hook_sfkeys_set(int product, const char key[17], const char iv[17])
{
    return cb_ggs_set_key(product, key, iv);
}

int web_hook_sfkeys_count(void)
{
    return cb_ggs_has_key(1002) + cb_ggs_has_key(1003);
}
#endif

static void publish(void)
{
    float t, rh, vpd;
    if (ui_climate_get(&t, &rh, &vpd)) {     /* dieselben Werte wie auf dem Display */
        net_publish_climate(t, rh, vpd);
    }
    for (int p = 1; p < CB_FIRST_PORT; p++) {
        port_state_t s;
        const bool ok = ports_get(p, &s);
        net_publish_port(p, ok ? s.level : 0, ok && s.present);
    }
    for (int p = CB_FIRST_PORT; p < CB_FIRST_PORT + CB_PORTS; p++) {
        cb_state_t s;
        const bool ok = cb_get(p, &s);
        net_publish_port(p, ok ? s.level : 0, ok && s.online);
    }
}

void app_main(void)
{
    hal_init();

    /* NVS haelt die WLAN-Daten des Originals: bei Fehlern NIE loeschen. */
    const esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS: %s (nicht geloescht)", esp_err_to_name(err));
    }

    ports_init();
    cb_init();
    ui_init();
    /* MQTT-Befehle gehen ueber die Bedienlogik (threadsicher, Uebernahme in ui_tick),
     * sonst wuerde deren Automatik die Stufe gleich wieder ueberschreiben. */
    net_init(ui_remote_set);
    web_init();
    console_start();

    TickType_t last = xTaskGetTickCount();
    int64_t published = 0;
    for (;;) {
        ports_poll();
        cb_poll();
        if (!g_display_test) {
            ui_tick();
        }
        web_tick();
        setup_control();
        if (esp_timer_get_time() - published >= PUBLISH_US) {
            publish();
            published = esp_timer_get_time();
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TICK_MS));
    }
}
