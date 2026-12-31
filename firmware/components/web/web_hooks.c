/* Schwache Vorgaben. Siehe include/web.h. */
#include <string.h>
#include "esp_timer.h"
#include "esp_wifi.h"
#include "web.h"

#define WEAK __attribute__((weak))

WEAK bool web_hook_wifi_get(char ssid[33])
{
    wifi_config_t c;
    ssid[0] = 0;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return false;
    memcpy(ssid, c.sta.ssid, 32);
    ssid[32] = 0;
    return true;
}

static void reconnect(void *arg)
{
    (void)arg;
    esp_wifi_disconnect();       /* net meldet sich danach ohnehin neu an */
    esp_wifi_connect();
}

WEAK bool web_hook_wifi_set(const char *ssid, const char *pass)
{
    static esp_timer_handle_t timer;
    wifi_config_t c = { 0 };
    memcpy(c.sta.ssid, ssid, strnlen(ssid, sizeof c.sta.ssid));
    memcpy(c.sta.password, pass, strnlen(pass, sizeof c.sta.password));
    bool ok = esp_wifi_set_config(WIFI_IF_STA, &c) == ESP_OK;   /* dauerhaft im NVS des WLAN-Treibers */
    memset(&c, 0, sizeof c);
    if (!ok || esp_wifi_start() != ESP_OK) return false;        /* net startet ohne SSID nicht selbst */
    const esp_timer_create_args_t a = { .callback = reconnect, .name = "web_wifi" };
    if (!timer && esp_timer_create(&a, &timer) != ESP_OK) return false;
    esp_timer_stop(timer);
    return esp_timer_start_once(timer, 1500 * 1000) == ESP_OK;  /* erst antworten, dann trennen */
}

WEAK bool web_hook_mode_get(int port, web_mode_t *m) { (void)port; (void)m; return false; }
WEAK bool web_hook_mode_set(int port, const web_mode_t *m) { (void)port; (void)m; return false; }
WEAK bool web_hook_rule_get(int slot, web_rule_t *r) { (void)slot; (void)r; return false; }
WEAK bool web_hook_rule_set(int slot, const web_rule_t *r) { (void)slot; (void)r; return false; }
WEAK bool web_hook_sfkeys_set(int product, const char key[17], const char iv[17]) { (void)product; (void)key; (void)iv; return false; }
WEAK int web_hook_sfkeys_count(void) { return -1; }
