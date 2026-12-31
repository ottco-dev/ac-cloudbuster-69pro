/*
 * WLAN-Station + lokales MQTT. Zugangsdaten sind die, die der WLAN-Treiber schon in NVS hat.
 * Kein SNTP, kein OTA, keine Namensaufloesung: der Broker ist immer eine private IPv4.
 * Alle MQTT-Client-Aufrufe ausser subscribe laufen im net-Task.
 */
#include "net.h"
#include "net_parse.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "net";

#define NVS_NS "ac69_net"
#define CFG_VERSION 1

typedef struct { uint8_t version; net_mqtt_cfg_t cfg; } stored_cfg_t;

static SemaphoreHandle_t s_lock;          /* schuetzt cfg, ha, Zwischenspeicher */
static TaskHandle_t s_task;
static net_set_cb_t s_on_set;
static esp_mqtt_client_handle_t s_client; /* nur net-Task */
static char s_id[13];
static char s_status_topic[NP_TOPIC_MAX];

static net_mqtt_cfg_t s_cfg = { .port = 1883 };
static bool s_cfg_stored;
static bool s_ha;

static char s_climate[96];
static bool s_climate_dirty;
static struct { bool known, dirty, present; int level; } s_port[NP_PORTS];

static atomic_bool s_wifi_up, s_mqtt_up, s_wifi_retry;
static atomic_bool s_reconfigure, s_connected_event, s_ha_changed;

static void wake(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

/* ---------- Konfiguration ---------- */

static void cfg_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    stored_cfg_t st;
    size_t len = sizeof st;
    if (nvs_get_blob(h, "mqtt", &st, &len) == ESP_OK && len == sizeof st &&
        st.version == CFG_VERSION && np_cfg_valid(&st.cfg)) {
        s_cfg = st.cfg;
        s_cfg_stored = true;
    }
    uint8_t ha = 0;
    if (nvs_get_u8(h, "ha", &ha) == ESP_OK) s_ha = ha != 0;
    nvs_close(h);
}

static bool nvs_put(const char *key, const void *data, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, key, data, len) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

static bool nvs_flag(const char *key, bool *value, bool write)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, write ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) return false;
    bool ok;
    if (write) {
        ok = nvs_set_u8(h, key, *value) == ESP_OK && nvs_commit(h) == ESP_OK;
    } else {
        uint8_t v = 0;
        ok = nvs_get_u8(h, key, &v) == ESP_OK;
        *value = v != 0;
    }
    nvs_close(h);
    return ok;
}

bool net_cfg_get(net_mqtt_cfg_t *c)
{
    if (!c) return false;
    if (!s_lock) {
        *c = (net_mqtt_cfg_t){ .port = 1883 };
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *c = s_cfg;
    bool stored = s_cfg_stored;
    xSemaphoreGive(s_lock);
    return stored;
}

bool net_cfg_set(const net_mqtt_cfg_t *c)
{
    if (!s_lock || !np_cfg_valid(c)) return false;
    stored_cfg_t st;
    memset(&st, 0, sizeof st);
    st.version = CFG_VERSION;
    st.cfg.enabled = c->enabled;
    memcpy(st.cfg.ip, c->ip, 4);
    st.cfg.port = c->port;
    strcpy(st.cfg.user, c->user); /* Laenge durch np_cfg_valid geprueft */
    strcpy(st.cfg.pass, c->pass);
    if (!nvs_put("mqtt", &st, sizeof st)) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = st.cfg;
    s_cfg_stored = true;
    xSemaphoreGive(s_lock);
    s_reconfigure = true;
    wake();
    return true;
}

bool net_ha_get(void)
{
    return s_ha;
}

bool net_ha_set(bool on)
{
    if (!s_lock || !nvs_flag("ha", &on, true)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ha = on;
    xSemaphoreGive(s_lock);
    s_ha_changed = true;
    wake();
    return true;
}

const char *net_device_id(void) { return s_id; }
bool net_wifi_up(void) { return s_wifi_up; }
bool net_mqtt_up(void) { return s_mqtt_up; }

/* ---------- Werte ---------- */

void net_publish_climate(float temp_c, float rh, float vpd_kpa)
{
    char json[sizeof s_climate];
    if (!s_lock || !np_fmt_climate(json, sizeof json, temp_c, rh, vpd_kpa)) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool changed = strcmp(json, s_climate) != 0;
    if (changed) {
        strcpy(s_climate, json);
        s_climate_dirty = true;
    }
    xSemaphoreGive(s_lock);
    if (changed) wake();
}

void net_publish_port(int port, int level, bool present)
{
    if (!s_lock || port < 1 || port > NP_PORTS) return;
    if (!present) level = 0;
    if (level < 0 || level > NP_LEVEL_MAX) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool changed = !s_port[port - 1].known || s_port[port - 1].level != level ||
                   s_port[port - 1].present != present;
    if (changed) {
        s_port[port - 1].known = true;
        s_port[port - 1].dirty = true;
        s_port[port - 1].level = level;
        s_port[port - 1].present = present;
    }
    xSemaphoreGive(s_lock);
    if (changed) wake();
}

/* ---------- MQTT ---------- */

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        char filter[NP_TOPIC_MAX];
        if (np_topic(filter, sizeof filter, s_id, "port/+/set"))
            esp_mqtt_client_subscribe(ev->client, filter, 1);
        s_mqtt_up = true;
        s_connected_event = true;
        wake();
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_up = false;
        break;
    case MQTT_EVENT_DATA: {
        int port, level;
        /* Gespeicherte (retained) Befehle wuerden bei jedem Verbinden erneut schalten. */
        if (ev->retain || ev->current_data_offset != 0 || ev->data_len != ev->total_data_len) break;
        if (ev->topic_len <= 0 || ev->data_len <= 0) break;
        if (!np_parse_set_topic(s_id, ev->topic, (size_t)ev->topic_len, &port) ||
            !np_parse_level(ev->data, (size_t)ev->data_len, &level)) {
            ESP_LOGW(TAG, "Befehl verworfen");
            break;
        }
        if (s_on_set) s_on_set(port, level);
        break;
    }
    default:
        break;
    }
}

static bool send_retained(const char *topic, const char *payload)
{
    return esp_mqtt_client_publish(s_client, topic, payload, 0, 1, 1) >= 0;
}

static void client_stop(void)
{
    if (!s_client) return;
    /* Sauberes Trennen loest den Last Will nicht aus, also selbst abmelden. */
    if (s_mqtt_up) send_retained(s_status_topic, "offline");
    esp_mqtt_client_stop(s_client);
    esp_mqtt_client_destroy(s_client);
    s_client = NULL;
    s_mqtt_up = false;
}

static void client_start(const net_mqtt_cfg_t *c)
{
    char host[16], client_id[24];
    snprintf(host, sizeof host, "%u.%u.%u.%u", c->ip[0], c->ip[1], c->ip[2], c->ip[3]);
    snprintf(client_id, sizeof client_id, "ac69-%s", s_id);

    /* esp-mqtt kopiert die Zeichenketten. */
    const esp_mqtt_client_config_t mc = {
        .broker.address = { .hostname = host, .port = c->port, .transport = MQTT_TRANSPORT_OVER_TCP },
        .credentials = {
            .client_id = client_id,
            .username = c->user[0] ? c->user : NULL,
            .authentication.password = c->pass[0] ? c->pass : NULL,
        },
        .session = {
            .keepalive = 30,
            .last_will = { .topic = s_status_topic, .msg = "offline", .qos = 1, .retain = 1 },
        },
        .network.reconnect_timeout_ms = 10000,
    };
    s_client = esp_mqtt_client_init(&mc);
    if (!s_client) return;
    if (esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_mqtt, NULL) != ESP_OK ||
        esp_mqtt_client_start(s_client) != ESP_OK) {
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
}

/* HA an: Eintraege senden. HA aus: frueher gesendete Eintraege mit leerer Nachricht loeschen. */
static void sync_discovery(void)
{
    static char topic[NP_TOPIC_MAX], payload[NP_PAYLOAD_MAX];
    bool ha = s_ha, published = false;
    nvs_flag("ha_pub", &published, false);
    if (!ha && !published) return;
    if (ha && !published) {
        bool yes = true;
        nvs_flag("ha_pub", &yes, true);
    }
    bool ok = true;
    for (int i = 0; i < NP_DISCOVERY_COUNT && s_mqtt_up; i++) {
        if (!np_discovery(i, s_id, topic, sizeof topic, payload, sizeof payload)) {
            ok = false;
            continue;
        }
        ok = send_retained(topic, ha ? payload : "") && ok;
    }
    if (!ha && ok && s_mqtt_up) {
        bool no = false;
        nvs_flag("ha_pub", &no, true);
    }
}

static void flush_values(void)
{
    char topic[NP_TOPIC_MAX], payload[sizeof s_climate];

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool dirty = s_climate_dirty;
    s_climate_dirty = false;
    strcpy(payload, s_climate);
    xSemaphoreGive(s_lock);
    if (dirty && np_topic(topic, sizeof topic, s_id, "climate") && !send_retained(topic, payload)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_climate_dirty = true;
        xSemaphoreGive(s_lock);
    }

    for (int i = 0; i < NP_PORTS; i++) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        dirty = s_port[i].dirty;
        s_port[i].dirty = false;
        int level = s_port[i].level;
        bool present = s_port[i].present;
        xSemaphoreGive(s_lock);
        if (dirty && np_topic_port_state(topic, sizeof topic, s_id, i + 1) &&
            np_fmt_port(payload, sizeof payload, level, present) && !send_retained(topic, payload)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_port[i].dirty = true;
            xSemaphoreGive(s_lock);
        }
    }
}

static void mark_all_dirty(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_climate_dirty = s_climate[0] != 0;
    for (int i = 0; i < NP_PORTS; i++) s_port[i].dirty = s_port[i].known;
    xSemaphoreGive(s_lock);
}

static void net_task(void *arg)
{
    int64_t retry_at = 0;
    uint32_t backoff_s = 1;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        int64_t now = esp_timer_get_time();

        if (s_wifi_up) backoff_s = 1;
        if (s_wifi_retry) {
            if (!retry_at) {
                retry_at = now + (int64_t)backoff_s * 1000000;
            } else if (now >= retry_at) {
                s_wifi_retry = false;
                retry_at = 0;
                backoff_s = backoff_s < 16 ? backoff_s * 2 : 30;
                if (esp_wifi_connect() != ESP_OK) s_wifi_retry = true;
            }
        }

        if (atomic_exchange(&s_reconfigure, false)) client_stop();

        net_mqtt_cfg_t cfg;
        net_cfg_get(&cfg);
        if (!s_client && cfg.enabled && s_wifi_up) client_start(&cfg);

        if (!s_client || !s_mqtt_up) continue;
        bool connected = atomic_exchange(&s_connected_event, false);
        bool ha_changed = atomic_exchange(&s_ha_changed, false);
        if (connected) {
            send_retained(s_status_topic, "online");
            mark_all_dirty();
        }
        if (connected || ha_changed) sync_discovery();
        flush_values();
    }
}

/* ---------- WLAN ---------- */

/* Ohne gespeichertes WLAN nicht verbinden: die Versuche wuerden das Einrichtungs-WLAN stoeren. */
static bool sta_configured(void)
{
    wifi_config_t wc;
    return esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK && wc.sta.ssid[0];
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (sta_configured() && esp_wifi_connect() != ESP_OK) s_wifi_retry = true;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_wifi_up = false;
        s_wifi_retry = sta_configured();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_wifi_up = true;
        s_wifi_retry = false;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        s_wifi_up = false;
    }
    wake();
}

static esp_err_t wifi_start(void)
{
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    if (!esp_netif_create_default_wifi_sta()) return ESP_FAIL;

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if ((err = esp_wifi_init(&init)) != ESP_OK) return err;
    if ((err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL)) != ESP_OK) return err;
    if ((err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL)) != ESP_OK) return err;
    if ((err = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK) return err;

    /* Nur lesen: die gespeicherten Zugangsdaten werden nie ueberschrieben. */
    wifi_config_t wc;
    if ((err = esp_wifi_get_config(WIFI_IF_STA, &wc)) != ESP_OK) return err;
    if (!wc.sta.ssid[0]) {
        ESP_LOGW(TAG, "kein WLAN in NVS gespeichert");
        return ESP_ERR_NOT_FOUND;
    }
    return esp_wifi_start();
}

void net_init(net_set_cb_t on_set)
{
    if (s_lock) return;
    s_on_set = on_set;

    /* Bei Fehlern NIE nvs_flash_erase(): das wuerde die WLAN-Daten loeschen. */
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS: %s, Netz bleibt aus", esp_err_to_name(err));
        return;
    }

    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_id, sizeof s_id, "%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    np_topic(s_status_topic, sizeof s_status_topic, s_id, "status");

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return;
    cfg_load();

    if (xTaskCreate(net_task, "net", 4096, NULL, 4, &s_task) != pdPASS) {
        ESP_LOGE(TAG, "Task-Start fehlgeschlagen");
        return;
    }
    err = wifi_start();
    if (err != ESP_OK) ESP_LOGE(TAG, "WLAN: %s", esp_err_to_name(err));
}
