/* HTTP-Server, Anmeldung, Einrichtungs-WLAN und Captive-DNS. */
#include <stdio.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/sha256.h"
#include "nvs.h"

#include "cloudbuster.h"
#include "hal.h"
#include "net.h"
#include "ports.h"
#include "ui.h"
#include "web.h"
#include "web_logic.h"

#if __has_include("secrets/web_secret.h")
#include "secrets/web_secret.h"     /* erzeugt von tools/make_qr.py, nie einchecken */
#define HAVE_SECRET 1
#else
#define HAVE_SECRET 0
#define WEB_AP_SSID ""
#define WEB_AP_PASS ""
#define WEB_PIN ""
#endif

#define AP_IDLE_MS   (15 * 60 * 1000)
#define AP_MAX_MS    (60 * 60 * 1000)
#define SESSION_MS   (30 * 60 * 1000)
#define SESSIONS     3
#define BODY_MAX     1024
#define HASH_ROUNDS  5000

static const char *TAG = "web";
extern const char page_start[] asm("_binary_index_html_start");

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* ---------- Auftraege: Hardware nur in web_tick() ---------- */
typedef bool (*job_fn)(void *);
static SemaphoreHandle_t job_lock, job_done;
static job_fn job;
static void *job_arg;
static bool job_ok;

/* Nur aus der httpd-Task (eine Task, also nie zwei Auftraege gleichzeitig). */
static bool run_on_main(job_fn fn, void *arg)
{
    xSemaphoreTake(job_done, 0);
    xSemaphoreTake(job_lock, portMAX_DELAY);
    job = fn; job_arg = arg; job_ok = false;
    xSemaphoreGive(job_lock);
    bool done = xSemaphoreTake(job_done, pdMS_TO_TICKS(3000)) == pdTRUE;
    xSemaphoreTake(job_lock, portMAX_DELAY);        /* wartet, falls web_tick gerade arbeitet */
    job = NULL;
    bool ok = job_ok;
    xSemaphoreGive(job_lock);
    if (!done) ESP_LOGW(TAG, "web_tick antwortet nicht");
    return ok;
}

/* ---------- Einrichtungs-WLAN ---------- */
static volatile bool ap_on;
static int64_t ap_started, ap_touched;
static esp_netif_t *ap_netif;
static TaskHandle_t dns_task;
static const uint8_t AP_IP[4] = { 192, 168, 4, 1 };     /* Vorgabe von esp_netif */

static void dns_run(void *arg)
{
    (void)arg;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons(53) };
    memcpy(&me.sin_addr, AP_IP, 4);                     /* nur im Einrichtungsnetz */
    struct timeval tv = { .tv_sec = 1 };
    vTaskDelay(pdMS_TO_TICKS(500));                     /* AP-Netif braucht einen Moment */
    if (s >= 0 && bind(s, (struct sockaddr *)&me, sizeof me) == 0) {
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        uint8_t q[320], a[340];
        while (ap_on) {
            struct sockaddr_in from;
            socklen_t len = sizeof from;
            int n = recvfrom(s, q, sizeof q, 0, (struct sockaddr *)&from, &len);
            if (n <= 0) continue;
            size_t m = wl_dns_reply(q, (size_t)n, a, sizeof a, AP_IP);
            if (m) sendto(s, a, m, 0, (struct sockaddr *)&from, len);
        }
    } else {
        ESP_LOGE(TAG, "DNS-Port nicht verfuegbar");
    }
    if (s >= 0) close(s);
    dns_task = NULL;
    vTaskDelete(NULL);
}

bool web_setup_start(void)
{
    wifi_mode_t mode;
    if (!HAVE_SECRET) { ESP_LOGE(TAG, "kein secrets/web_secret.h: tools/make_qr.py ausfuehren und neu bauen"); return false; }
    if (esp_wifi_get_mode(&mode) != ESP_OK) return false;       /* net hat WLAN noch nicht initialisiert */
    ap_touched = now_ms();
    if (ap_on) return true;
    if (!ap_netif) ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (!ap_netif) ap_netif = esp_netif_create_default_wifi_ap();
    wifi_config_t c = { .ap = { .max_connection = 2, .channel = 1, .authmode = WIFI_AUTH_WPA2_PSK } };
    strlcpy((char *)c.ap.ssid, WEB_AP_SSID, sizeof c.ap.ssid);
    strlcpy((char *)c.ap.password, WEB_AP_PASS, sizeof c.ap.password);
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || esp_wifi_set_config(WIFI_IF_AP, &c) != ESP_OK
        || esp_wifi_start() != ESP_OK) {
        ESP_LOGE(TAG, "Einrichtungs-WLAN laesst sich nicht starten");
        return false;
    }
    ap_on = true;
    ap_started = ap_touched;
    if (!dns_task) xTaskCreate(dns_run, "web_dns", 3072, NULL, 4, &dns_task);
    ESP_LOGI(TAG, "Einrichtungs-WLAN an");
    return true;
}

void web_setup_stop(void)
{
    if (!ap_on) return;
    ap_on = false;
    esp_wifi_set_mode(WIFI_MODE_STA);
    ESP_LOGI(TAG, "Einrichtungs-WLAN aus");
}

bool web_setup_active(void) { return ap_on; }

/* ---------- PIN ---------- */
typedef struct { uint8_t salt[16], hash[32]; } pin_rec_t;

static void pin_hash(const char *pin, const uint8_t salt[16], uint8_t out[32])
{
    uint8_t buf[16 + 32 + 32] = { 0 };
    memcpy(buf, salt, 16);
    memcpy(buf + 16, pin, strnlen(pin, 32));
    mbedtls_sha256(buf, sizeof buf, out, 0);
    for (int i = 1; i < HASH_ROUNDS; i++) {
        memcpy(buf + 48, out, 32);
        mbedtls_sha256(buf, sizeof buf, out, 0);
    }
}

static bool pin_stored(pin_rec_t *r)
{
    nvs_handle_t h;
    size_t n = sizeof *r;
    if (nvs_open("web", NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvs_get_blob(h, "pin", r, &n) == ESP_OK && n == sizeof *r;
    nvs_close(h);
    return ok;
}

static bool pin_store(const char *pin)
{
    pin_rec_t r;
    esp_fill_random(r.salt, sizeof r.salt);
    pin_hash(pin, r.salt, r.hash);
    nvs_handle_t h;
    if (nvs_open("web", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, "pin", &r, sizeof r) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

/* from_ap: der Aufkleber-PIN gilt im Einrichtungsnetz immer (Weg zurueck bei vergessenem PIN). */
static bool pin_check(const char *pin, bool from_ap)
{
    if (strlen(pin) > 32) return false;
    char a[33] = { 0 }, b[33] = { 0 };
    memcpy(a, pin, strnlen(pin, 32));
    strlcpy(b, WEB_PIN, sizeof b);
    bool factory = HAVE_SECRET && wl_ct_equal(a, b, sizeof a);
    pin_rec_t r;
    if (!pin_stored(&r)) return factory;
    uint8_t h[32];
    pin_hash(pin, r.salt, h);
    return wl_ct_equal(h, r.hash, 32) || (from_ap && factory);
}

/* ---------- Sitzungen ---------- */
typedef struct { char sid[33], csrf[33]; int64_t used; } session_t;
static session_t sessions[SESSIONS];
static wl_limit_t limit_lan, limit_ap;     /* getrennt: Raten im Heimnetz sperrt die Einrichtung nicht */

static void random_hex(char out[33])
{
    uint8_t r[16];
    esp_fill_random(r, sizeof r);
    for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", r[i]);
}

static session_t *session_of(httpd_req_t *req)
{
    char sid[40];
    size_t n = sizeof sid;
    if (httpd_req_get_cookie_val(req, "sid", sid, &n) != ESP_OK || strlen(sid) != 32) return NULL;
    for (int i = 0; i < SESSIONS; i++) {
        session_t *s = &sessions[i];
        if (s->sid[0] && now_ms() - s->used < SESSION_MS && wl_ct_equal(s->sid, sid, 32)) {
            s->used = now_ms();
            return s;
        }
    }
    return NULL;
}

/* ---------- Herkunft einer Anfrage ---------- */
static bool v4_of(const struct sockaddr_storage *a, uint8_t ip[4])
{
    if (a->ss_family == AF_INET) { memcpy(ip, &((const struct sockaddr_in *)a)->sin_addr, 4); return true; }
    if (a->ss_family == AF_INET6) { memcpy(ip, (const uint8_t *)&((const struct sockaddr_in6 *)a)->sin6_addr + 12, 4); return true; }
    return false;
}

static bool sta_ip(uint8_t ip[4])
{
    esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t i;
    if (!n || esp_netif_get_ip_info(n, &i) != ESP_OK || !i.ip.addr) return false;
    memcpy(ip, &i.ip.addr, 4);
    return true;
}

static bool from_ap(httpd_req_t *req)
{
    struct sockaddr_storage me, peer;
    socklen_t ml = sizeof me, pl = sizeof peer;
    uint8_t m[4], p[4], s[4];
    int fd = httpd_req_to_sockfd(req);
    if (!ap_on || getsockname(fd, (struct sockaddr *)&me, &ml) || getpeername(fd, (struct sockaddr *)&peer, &pl)) return false;
    if (!v4_of(&me, m) || !v4_of(&peer, p)) return false;
    if (sta_ip(s) && !memcmp(s, AP_IP, 3)) return false;       /* Heimnetz nutzt dasselbe Subnetz */
    return !memcmp(m, AP_IP, 4) && !memcmp(p, AP_IP, 3);
}

/* Schutz gegen DNS-Rebinding: nur eigene IP-Adressen als Host. */
static bool host_ok(httpd_req_t *req)
{
    char host[48];
    uint8_t s[4];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof host) != ESP_OK) return false;
    return (ap_on && wl_host_is(host, AP_IP)) || (sta_ip(s) && wl_host_is(host, s));
}

/* ---------- Antworten ---------- */
static esp_err_t reply(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t fail(httpd_req_t *req, const char *status, const char *msg)
{
    char b[200];
    wl_out_t o = { b, sizeof b, 0, false };
    wl_printf(&o, "{\"error\":");
    wl_json_str(&o, msg);
    wl_printf(&o, "}");
    return reply(req, status, b);
}

#define OK(req)          reply(req, "200 OK", "{\"ok\":true}")
#define BAD(req, msg)    fail(req, "400 Bad Request", msg)
#define UNSUP(req)       fail(req, "501 Not Implemented", "Die Firmware kann das noch nicht (oder das Geraet antwortet nicht).")

/* ---------- Stand lesen ---------- */
typedef struct {
    bool has_sensor, has_clock, wifi_up, mqtt_up, ha;
    float temp, rh;
    hal_time_t t;
    char ssid[33], id[16];
    net_mqtt_cfg_t mqtt;
    bool haspass;
    struct { bool present, has_mode; int level; char kind[16]; web_mode_t mode; } port[8];
    bool has_rules;
    web_rule_t rule[WEB_RULES];
    int sfkeys;
} snap_t;

static bool job_snapshot(void *arg)
{
    snap_t *s = arg;
    memset(s, 0, sizeof *s);
    s->has_sensor = sensor_read(&s->temp, &s->rh);
    s->has_clock = rtc_get(&s->t);
    s->wifi_up = net_wifi_up();
    s->mqtt_up = net_mqtt_up();
    s->ha = net_ha_get();
    strlcpy(s->id, net_device_id(), sizeof s->id);
    web_hook_wifi_get(s->ssid);
    net_cfg_get(&s->mqtt);                          /* liefert auch ohne Gespeichertes Vorgaben */
    s->haspass = s->mqtt.pass[0] != 0;
    memset(s->mqtt.pass, 0, sizeof s->mqtt.pass);   /* das Passwort verlaesst diese Funktion nicht */
    for (int i = 0; i < 8; i++) {
        if (i + 1 < CB_FIRST_PORT) {
            port_state_t p = { 0 };
            if (ports_get(i + 1, &p)) { s->port[i].present = p.present; s->port[i].level = p.level; }
        } else {
            cb_state_t c = { 0 };
            if (cb_get(i + 1, &c)) {
                s->port[i].present = c.online;
                s->port[i].level = c.level;
                memcpy(s->port[i].kind, c.kind, sizeof c.kind - 1);
            }
        }
        s->port[i].has_mode = web_hook_mode_get(i + 1, &s->port[i].mode);
    }
    for (int i = 0; i < WEB_RULES; i++)
        if (web_hook_rule_get(i, &s->rule[i])) s->has_rules = true;
        else s->rule[i].used = false;
    s->sfkeys = web_hook_sfkeys_count();
    return true;
}

#define B(x) ((x) ? "true" : "false")

static esp_err_t get_state(httpd_req_t *req, const session_t *ses)
{
    static snap_t s;                      /* httpd ist eine einzige Task */
    static char buf[6144];
    if (!run_on_main(job_snapshot, &s)) return fail(req, "503 Service Unavailable", "Geraet beschaeftigt");
    wl_out_t o = { buf, sizeof buf, 0, false };
    wl_printf(&o, "{\"csrf\":\"%s\",\"wifi\":{\"up\":%s,\"ssid\":", ses->csrf, B(s.wifi_up));
    wl_json_str(&o, s.ssid);
    wl_printf(&o, "}");
    if (s.has_sensor) wl_printf(&o, ",\"climate\":{\"t\":%.1f,\"rh\":%.1f}", s.temp, s.rh);
    if (s.has_clock) wl_printf(&o, ",\"clock\":\"%02u.%02u.%04u %02u:%02u\"", s.t.day, s.t.month, s.t.year, s.t.hour, s.t.min);
    wl_printf(&o, ",\"mqtt\":{\"up\":%s,\"enabled\":%s,\"ha\":%s,\"ip\":\"%u.%u.%u.%u\",\"port\":%u,\"haspass\":%s,\"id\":",
              B(s.mqtt_up), B(s.mqtt.enabled), B(s.ha), s.mqtt.ip[0], s.mqtt.ip[1], s.mqtt.ip[2], s.mqtt.ip[3],
              s.mqtt.port, B(s.haspass));
    wl_json_str(&o, s.id);
    wl_printf(&o, ",\"user\":");
    s.mqtt.user[sizeof s.mqtt.user - 1] = 0;
    wl_json_str(&o, s.mqtt.user);
    wl_printf(&o, "},\"ports\":[");
    for (int i = 0; i < 8; i++) {
        wl_printf(&o, "%s{\"present\":%s,\"level\":%d,\"kind\":", i ? "," : "", B(s.port[i].present), s.port[i].level);
        wl_json_str(&o, s.port[i].kind);
        const web_mode_t *m = &s.port[i].mode;
        if (s.port[i].has_mode)
            wl_printf(&o, ",\"mode\":[%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]", m->mode, m->on_level, m->off_level,
                      m->temp_hi, m->temp_lo, m->rh_hi, m->rh_lo, m->vpd_hi, m->vpd_lo, m->timer_min,
                      m->cycle_on_min, m->cycle_off_min, m->sched_on_min, m->sched_off_min);
        wl_printf(&o, "}");
    }
    wl_printf(&o, "],\"rules\":");
    if (!s.has_rules) wl_printf(&o, "null");
    else {
        wl_printf(&o, "[");
        for (int i = 0; i < WEB_RULES; i++) {
            const web_rule_t *r = &s.rule[i];
            wl_printf(&o, "%s", i ? "," : "");
            if (!r->used) wl_printf(&o, "null");
            else wl_printf(&o, "{\"enabled\":%d,\"port\":%d,\"source\":%d,\"above\":%d,\"value\":%d,\"level\":%d,\"from\":%d,\"to\":%d}",
                           r->enabled, r->port, r->source, r->above, r->value, r->level, r->from_min, r->to_min);
        }
        wl_printf(&o, "]");
    }
    wl_printf(&o, ",\"sfkeys\":%d}", s.sfkeys);
    if (o.overflow) return fail(req, "500 Internal Server Error", "Antwort zu gross");
    return reply(req, "200 OK", buf);
}

/* ---------- Aenderungen ---------- */
static bool field(const char *body, const char *key, char *out, size_t n) { return wl_form_get(body, key, out, n) >= 0; }

static bool num(const char *body, const char *key, int lo, int hi, int *out)
{
    char b[12];
    return field(body, key, b, sizeof b) && wl_int(b, lo, hi, out);
}

typedef struct { char ssid[34], pass[66]; } wifi_job_t;
typedef struct { net_mqtt_cfg_t c; bool ha; } mqtt_job_t;
typedef struct { int port, val; } pv_job_t;
typedef struct { int port; web_mode_t m; } mode_job_t;
typedef struct { int slot; web_rule_t r; } rule_job_t;
typedef struct { int product; char key[18], iv[18]; } key_job_t;

static bool job_wifi(void *a) { wifi_job_t *j = a; return web_hook_wifi_set(j->ssid, j->pass); }
static bool job_mqtt(void *a) { mqtt_job_t *j = a; return net_cfg_set(&j->c) && (j->ha == net_ha_get() || net_ha_set(j->ha)); }
/* Ueber die Bedienlogik, sonst ueberschreibt deren Automatik die Stufe nach einer Sekunde. */
static bool job_level(void *a)
{
    pv_job_t *j = a;
    port_state_t p = { 0 };
    cb_state_t r = { 0 };
    const bool there = j->port < CB_FIRST_PORT ? ports_get(j->port, &p) && p.present : cb_get(j->port, &r);
    if (there) ui_remote_set(j->port, j->val);
    return there;
}
static bool job_radio(void *a) { pv_job_t *j = a; if (j->val) cb_scan_and_pair(j->port); else cb_forget(j->port); return true; }
static bool job_mode(void *a) { mode_job_t *j = a; return web_hook_mode_set(j->port, &j->m); }
static bool job_rule(void *a) { rule_job_t *j = a; return web_hook_rule_set(j->slot, &j->r); }
static bool job_key(void *a) { key_job_t *j = a; return web_hook_sfkeys_set(j->product, j->key, j->iv); }
static bool job_clock(void *a) { return rtc_set(a); }

/* Auftragsdaten sind static: sie muessen gueltig bleiben, solange web_tick laeuft. */
static esp_err_t post_api(httpd_req_t *req, const char *path, const char *body, bool ap)
{
    if (!strcmp(path, "wifi")) {
        static wifi_job_t j;
        if (!field(body, "ssid", j.ssid, sizeof j.ssid) || !wl_ssid_ok(j.ssid)) return BAD(req, "Netzwerkname: 1 bis 32 Zeichen");
        if (!field(body, "pass", j.pass, sizeof j.pass) || !wl_wifipass_ok(j.pass)) return BAD(req, "WLAN-Passwort: leer oder 8 bis 63 Zeichen");
        char open[4];
        if (!j.pass[0] && !field(body, "open", open, sizeof open)) return BAD(req, "Passwort eingeben oder \"Offenes Netz\" anhaken");
        bool ok = run_on_main(job_wifi, &j);
        memset(j.pass, 0, sizeof j.pass);
        return ok ? OK(req) : UNSUP(req);
    }
    if (!strcmp(path, "mqtt")) {
        static mqtt_job_t j;
        static net_mqtt_cfg_t old;
        memset(&j, 0, sizeof j);
        char ip[20], user[sizeof j.c.user], pass[sizeof j.c.pass], flag[4];
        int port;
        j.c.enabled = field(body, "enabled", flag, sizeof flag);
        j.ha = field(body, "ha", flag, sizeof flag);
        if (!field(body, "ip", ip, sizeof ip) || (!wl_ipv4(ip, j.c.ip) && (j.c.enabled || ip[0]))) return BAD(req, "Broker: IPv4-Adresse, z. B. 192.168.1.10");
        if (!num(body, "port", 1, 65535, &port)) return BAD(req, "Port: 1 bis 65535");
        if (!field(body, "user", user, sizeof user)) return BAD(req, "Benutzername zu lang");
        if (!field(body, "pass", pass, sizeof pass)) return BAD(req, "Passwort zu lang");
        j.c.port = (uint16_t)port;
        strlcpy(j.c.user, user, sizeof j.c.user);
        if (pass[0]) strlcpy(j.c.pass, pass, sizeof j.c.pass);
        else if (!field(body, "clearpass", flag, sizeof flag) && net_cfg_get(&old)) memcpy(j.c.pass, old.pass, sizeof j.c.pass);
        bool ok = run_on_main(job_mqtt, &j);
        memset(&j, 0, sizeof j);
        memset(&old, 0, sizeof old);
        memset(pass, 0, sizeof pass);
        return ok ? OK(req) : BAD(req, "Abgelehnt: Broker muss im lokalen Netz liegen, ein Passwort braucht einen Benutzer.");
    }
    if (!strcmp(path, "level")) {
        static pv_job_t j;
        if (!num(body, "port", 1, 8, &j.port) || !num(body, "level", 0, 10, &j.val)) return BAD(req, "Port 1-8, Stufe 0-10");
        return run_on_main(job_level, &j) ? OK(req) : fail(req, "409 Conflict", "Geraet an diesem Port nicht erreichbar");
    }
    if (!strcmp(path, "pair") || !strcmp(path, "forget")) {
        static pv_job_t j;
        if (!num(body, "port", CB_FIRST_PORT, CB_FIRST_PORT + CB_PORTS - 1, &j.port)) return BAD(req, "Funkport 5-8");
        j.val = path[0] == 'p';
        return run_on_main(job_radio, &j) ? OK(req) : UNSUP(req);
    }
    if (!strcmp(path, "mode")) {
        static mode_job_t j;
        web_mode_t *m = &j.m;
        int *v[] = { &m->mode, &m->on_level, &m->off_level, &m->temp_hi, &m->temp_lo, &m->rh_hi, &m->rh_lo,
                     &m->vpd_hi, &m->vpd_lo, &m->timer_min, &m->cycle_on_min, &m->cycle_off_min,
                     &m->sched_on_min, &m->sched_off_min };
        static const char *k[] = { "mode", "on", "off", "thi", "tlo", "hhi", "hlo", "vhi", "vlo", "timer", "con", "coff", "son", "soff" };
        if (!num(body, "port", 1, 8, &j.port)) return BAD(req, "Port 1-8");
        for (int i = 0; i < 14; i++)
            if (!num(body, k[i], -1000, 2000, v[i])) return BAD(req, "Wert fehlt oder ist ungueltig");
        if (!wl_mode_ok(m)) return BAD(req, "Werte ausserhalb des Bereichs (unterer Grenzwert darf nicht ueber dem oberen liegen)");
        return run_on_main(job_mode, &j) ? OK(req) : UNSUP(req);
    }
    if (!strcmp(path, "rule")) {
        static rule_job_t j;
        web_rule_t *r = &j.r;
        memset(&j, 0, sizeof j);
        int en = 0, above = 0, del = 0;
        if (!num(body, "slot", 0, WEB_RULES - 1, &j.slot)) return BAD(req, "Platz ungueltig");
        num(body, "del", 0, 1, &del);
        if (!del) {
            r->used = true;
            if (!num(body, "enabled", 0, 1, &en) || !num(body, "port", 1, 8, &r->port) || !num(body, "source", 0, WEB_SRC_COUNT - 1, &r->source)
                || !num(body, "above", 0, 1, &above) || !num(body, "value", -1000, 2000, &r->value) || !num(body, "level", 0, 10, &r->level)
                || !num(body, "from", 0, 1439, &r->from_min) || !num(body, "to", 0, 1439, &r->to_min)) return BAD(req, "Wert fehlt oder ist ungueltig");
            r->enabled = en;
            r->above = above;
            if (!wl_rule_ok(r)) return BAD(req, "Grenzwert passt nicht zum Messwert");
        }
        return run_on_main(job_rule, &j) ? OK(req) : UNSUP(req);
    }
    if (!strcmp(path, "sfkey")) {
        static key_job_t j;
        if (!num(body, "product", 1, 999999, &j.product)) return BAD(req, "Produktnummer, z. B. 1003");
        if (!field(body, "key", j.key, sizeof j.key) || !field(body, "iv", j.iv, sizeof j.iv) || !wl_sfkey_ok(j.key) || !wl_sfkey_ok(j.iv))
            return BAD(req, "Schluessel und IV: je genau 16 Zeichen");
        bool ok = run_on_main(job_key, &j);
        memset(j.key, 0, sizeof j.key);
        memset(j.iv, 0, sizeof j.iv);
        return ok ? OK(req) : UNSUP(req);
    }
    if (!strcmp(path, "clock")) {
        static hal_time_t t;
        int y, mo, d, h, mi, s;
        if (!num(body, "y", 0, 9999, &y) || !num(body, "mo", 0, 99, &mo) || !num(body, "d", 0, 99, &d) || !num(body, "h", 0, 99, &h)
            || !num(body, "mi", 0, 99, &mi) || !num(body, "s", 0, 99, &s) || !wl_date_ok(y, mo, d, h, mi, s)) return BAD(req, "Datum oder Uhrzeit ungueltig");
        t = (hal_time_t){ .year = y, .month = mo, .day = d, .hour = h, .min = mi, .sec = s };
        return run_on_main(job_clock, &t) ? OK(req) : UNSUP(req);
    }
    if (!strcmp(path, "pin")) {
        char old[66], neu[66];
        wl_limit_t *l = ap ? &limit_ap : &limit_lan;
        if (!wl_limit_allowed(l, now_ms())) return fail(req, "429 Too Many Requests", "Zu viele Versuche, bitte warten");
        if (!field(body, "old", old, sizeof old) || !field(body, "new", neu, sizeof neu) || !wl_pin_ok(neu)) return BAD(req, "Neuer PIN: 8 bis 32 Zeichen");
        bool right = pin_check(old, ap);
        wl_limit_result(l, right, now_ms());
        if (!right) return fail(req, "403 Forbidden", "Alter PIN falsch");
        if (!pin_store(neu)) return UNSUP(req);
        session_t *me = session_of(req);
        for (int i = 0; i < SESSIONS; i++) if (&sessions[i] != me) sessions[i].sid[0] = 0;
        return OK(req);
    }
    return fail(req, "404 Not Found", "Unbekannt");
}

static esp_err_t login(httpd_req_t *req, const char *body, bool ap)
{
    static char cookie[96];
    char pin[66], json[64];
    wl_limit_t *l = ap ? &limit_ap : &limit_lan;
    if (!wl_limit_allowed(l, now_ms())) return fail(req, "429 Too Many Requests", "Zu viele Versuche, bitte warten");
    bool ok = field(body, "pin", pin, sizeof pin) && pin_check(pin, ap);
    memset(pin, 0, sizeof pin);
    wl_limit_result(l, ok, now_ms());
    if (!ok) return fail(req, "403 Forbidden", "PIN falsch");
    session_t *s = &sessions[0];
    for (int i = 1; i < SESSIONS; i++) if (sessions[i].used < s->used) s = &sessions[i];
    random_hex(s->sid);
    random_hex(s->csrf);
    s->used = now_ms();
    snprintf(cookie, sizeof cookie, "sid=%s; HttpOnly; SameSite=Strict; Path=/", s->sid);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    snprintf(json, sizeof json, "{\"csrf\":\"%s\"}", s->csrf);
    return reply(req, "200 OK", json);
}

static esp_err_t on_get(httpd_req_t *req)
{
    bool ap = from_ap(req);
    if (ap) ap_touched = now_ms();
    if (!host_ok(req)) {
        if (!ap) return fail(req, "403 Forbidden", "Bitte ueber die IP-Adresse aufrufen");
        httpd_resp_set_status(req, "302 Found");                 /* Captive Portal */
        httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
        return httpd_resp_send(req, "Weiter", HTTPD_RESP_USE_STRLEN);
    }
    if (!strcmp(req->uri, "/api/state")) {
        session_t *s = session_of(req);
        return s ? get_state(req, s) : fail(req, "401 Unauthorized", "Anmelden");
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; form-action 'none'");
    return httpd_resp_send(req, page_start, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t on_post(httpd_req_t *req)
{
    static char body[BODY_MAX + 1];
    bool ap = from_ap(req);
    if (ap) ap_touched = now_ms();
    char x[40] = "";
    /* Eigener Header erzwingt bei fremden Seiten eine CORS-Vorabfrage, die nie beantwortet wird. */
    if (!host_ok(req) || httpd_req_get_hdr_value_str(req, "X-CSRF", x, sizeof x) != ESP_OK)
        return fail(req, "403 Forbidden", "Abgelehnt");
    if (req->content_len > BODY_MAX) return fail(req, "413 Payload Too Large", "Zu gross");
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += (size_t)n;
    }
    body[got] = 0;
    esp_err_t r;
    if (!strcmp(req->uri, "/api/login")) r = login(req, body, ap);
    else {
        session_t *s = session_of(req);
        if (!s) r = fail(req, "401 Unauthorized", "Anmelden");
        else if (strlen(x) != 32 || !wl_ct_equal(x, s->csrf, 32)) r = fail(req, "403 Forbidden", "Seite neu laden");
        else if (!strcmp(req->uri, "/api/logout")) { s->sid[0] = 0; r = OK(req); }
        else if (!strncmp(req->uri, "/api/", 5)) r = post_api(req, req->uri + 5, body, ap);
        else r = fail(req, "404 Not Found", "Unbekannt");
    }
    memset(body, 0, sizeof body);
    return r;
}

void web_init(void)
{
    if (job_lock) return;
    job_lock = xSemaphoreCreateMutex();
    job_done = xSemaphoreCreateBinary();
    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode) != ESP_OK) {       /* ohne net_init gibt es keinen IP-Stack */
        ESP_LOGE(TAG, "WLAN nicht initialisiert, keine Weboberflaeche");
        return;
    }
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.lru_purge_enable = true;
    c.max_open_sockets = 4;
    c.stack_size = 8192;
    httpd_handle_t h;
    if (httpd_start(&h, &c) != ESP_OK) { ESP_LOGE(TAG, "Webserver startet nicht"); return; }
    const httpd_uri_t get = { .uri = "/*", .method = HTTP_GET, .handler = on_get };
    const httpd_uri_t post = { .uri = "/api/*", .method = HTTP_POST, .handler = on_post };
    httpd_register_uri_handler(h, &get);
    httpd_register_uri_handler(h, &post);
}

void web_tick(void)
{
    static bool checked_unconfigured;
    static int64_t next_check;
    int64_t now = now_ms();
    if (!job_lock) return;
    if (xSemaphoreTake(job_lock, 0) == pdTRUE) {
        if (job) {
            job_ok = job(job_arg);
            job = NULL;
            xSemaphoreGive(job_done);
        }
        xSemaphoreGive(job_lock);
    }
    if (now < next_check) return;
    next_check = now + 1000;
    if (!checked_unconfigured) {                     /* einmal pro Start */
        char ssid[33];
        if (web_hook_wifi_get(ssid))
            checked_unconfigured = ssid[0] || web_setup_start() || !HAVE_SECRET;
    }
    if (ap_on) {
        wifi_mode_t mode;
        if (now - ap_touched > AP_IDLE_MS || now - ap_started > AP_MAX_MS) web_setup_stop();
        else if (esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_APSTA) esp_wifi_set_mode(WIFI_MODE_APSTA);
    }
}
