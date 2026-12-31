#include "net_parse.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Dezimalzahl ohne Vorzeichen, Leerzeichen und fuehrende Nullen; liefert die Laenge, 0 = Fehler. */
static size_t parse_uint(const char *s, size_t len, unsigned max, unsigned *out)
{
    size_t i = 0;
    unsigned v = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        v = v * 10 + (unsigned)(s[i] - '0');
        if (v > max) return 0;
        i++;
    }
    if (i == 0 || (i > 1 && s[0] == '0')) return 0;
    *out = v;
    return i;
}

bool np_parse_ipv4(const char *s, uint8_t ip[4])
{
    if (!s || !ip) return false;
    size_t len = strlen(s), pos = 0;
    uint8_t tmp[4];
    for (int i = 0; i < 4; i++) {
        unsigned v;
        size_t used = parse_uint(s + pos, len - pos, 255, &v);
        if (!used) return false;
        pos += used;
        tmp[i] = (uint8_t)v;
        if (i < 3 && s[pos++] != '.') return false;
    }
    if (pos != len) return false;
    memcpy(ip, tmp, 4);
    return true;
}

bool np_parse_port_number(const char *s, uint16_t *port)
{
    unsigned v;
    if (!s || !port) return false;
    size_t len = strlen(s);
    if (!len || parse_uint(s, len, 65535, &v) != len || v == 0) return false;
    *port = (uint16_t)v;
    return true;
}

bool np_ip_is_local(const uint8_t ip[4])
{
    if (ip[0] == 10) return true;                                 /* 10/8 */
    if (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) return true;  /* 172.16/12 */
    if (ip[0] == 192 && ip[1] == 168) return true;                /* 192.168/16 */
    return ip[0] == 169 && ip[1] == 254;                          /* link-local */
}

static bool text_ok(const char *s, size_t cap)
{
    for (size_t i = 0; i < cap; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == 0) return true;
        if (ch < 0x20 || ch == 0x7f) return false;
    }
    return false; /* nicht nullterminiert */
}

bool np_cfg_valid(const net_mqtt_cfg_t *c)
{
    if (!c || !text_ok(c->user, sizeof c->user) || !text_ok(c->pass, sizeof c->pass)) return false;
    if (c->pass[0] && !c->user[0]) return false; /* MQTT 3.1.1: Passwort nur mit Benutzer */
    bool unset = !c->ip[0] && !c->ip[1] && !c->ip[2] && !c->ip[3];
    if (c->enabled) return c->port != 0 && np_ip_is_local(c->ip);
    return unset || np_ip_is_local(c->ip);
}

bool np_parse_level(const char *data, size_t len, int *level)
{
    unsigned v;
    if (!data || !level || len == 0 || len > 2) return false;
    if (parse_uint(data, len, NP_LEVEL_MAX, &v) != len) return false;
    *level = (int)v;
    return true;
}

bool np_parse_set_topic(const char *id, const char *topic, size_t len, int *port)
{
    char prefix[NP_TOPIC_MAX];
    if (!id || !*id || !topic || !port || !np_topic(prefix, sizeof prefix, id, "port/")) return false;
    size_t p = strlen(prefix);
    if (len != p + 5 || memcmp(topic, prefix, p) != 0) return false; /* "<n>/set" */
    char d = topic[p];
    if (d < '1' || d > '0' + NP_PORTS || memcmp(topic + p + 1, "/set", 4) != 0) return false;
    *port = d - '0';
    return true;
}

__attribute__((format(printf, 3, 4)))
static bool fmt(char *out, size_t n, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int r = vsnprintf(out, n, f, ap);
    va_end(ap);
    return r >= 0 && (size_t)r < n;
}

bool np_topic(char *out, size_t n, const char *id, const char *leaf)
{
    return fmt(out, n, "ac69/%s/%s", id, leaf);
}

bool np_topic_port_state(char *out, size_t n, const char *id, int port)
{
    if (port < 1 || port > NP_PORTS) return false;
    return fmt(out, n, "ac69/%s/port/%d/state", id, port);
}

bool np_fmt_climate(char *out, size_t n, float temp_c, float rh, float vpd_kpa)
{
    if (!isfinite(temp_c) || !isfinite(rh) || !isfinite(vpd_kpa)) return false;
    if (temp_c < -40 || temp_c > 125 || rh < 0 || rh > 100 || vpd_kpa < 0 || vpd_kpa > 300) return false;
    return fmt(out, n, "{\"temperature\":%.1f,\"humidity\":%.1f,\"vpd\":%.2f}",
               (double)temp_c, (double)rh, (double)vpd_kpa);
}

bool np_fmt_port(char *out, size_t n, int level, bool present)
{
    if (!present) level = 0;
    if (level < 0 || level > NP_LEVEL_MAX) return false;
    return fmt(out, n, "{\"present\":%s,\"level\":%d}", present ? "true" : "false", level);
}

#define DEVICE_JSON "\"device\":{\"identifiers\":[\"ac69_%s\"],\"name\":\"AC69 %s\",\"model\":\"69 Pro\"}"

bool np_discovery(int index, const char *id, char *topic, size_t tn, char *payload, size_t pn)
{
    static const struct { const char *key, *name, *unit, *cls; } sensor[3] = {
        { "temperature", "Temperatur", "\xc2\xb0""C", "\"device_class\":\"temperature\"," },
        { "humidity", "Luftfeuchte", "%", "\"device_class\":\"humidity\"," },
        { "vpd", "VPD", "kPa", "" },
    };
    if (index < 0 || index >= NP_DISCOVERY_COUNT || !id || !*id) return false;

    if (index < 3) {
        return fmt(topic, tn, "homeassistant/sensor/ac69_%s/%s/config", id, sensor[index].key) &&
               fmt(payload, pn,
                   "{\"name\":\"%s\",\"unique_id\":\"ac69_%s_%s\",\"state_topic\":\"ac69/%s/climate\","
                   "\"value_template\":\"{{ value_json.%s }}\",\"unit_of_measurement\":\"%s\",%s"
                   "\"state_class\":\"measurement\",\"availability_topic\":\"ac69/%s/status\","
                   DEVICE_JSON "}",
                   sensor[index].name, id, sensor[index].key, id, sensor[index].key,
                   sensor[index].unit, sensor[index].cls, id, id, id);
    }

    int port = index - 2;
    return fmt(topic, tn, "homeassistant/number/ac69_%s/port%d/config", id, port) &&
           fmt(payload, pn,
               "{\"name\":\"Port %d\",\"unique_id\":\"ac69_%s_port%d\","
               "\"state_topic\":\"ac69/%s/port/%d/state\",\"value_template\":\"{{ value_json.level }}\","
               "\"command_topic\":\"ac69/%s/port/%d/set\",\"command_template\":\"{{ value | int }}\","
               "\"min\":0,\"max\":%d,\"step\":1,\"retain\":false,\"availability_mode\":\"all\","
               "\"availability\":[{\"topic\":\"ac69/%s/status\"},{\"topic\":\"ac69/%s/port/%d/state\","
               "\"value_template\":\"{{ 'online' if value_json.present else 'offline' }}\"}],"
               DEVICE_JSON "}",
               port, id, port, id, port, id, port, NP_LEVEL_MAX, id, id, port, id, id);
}
