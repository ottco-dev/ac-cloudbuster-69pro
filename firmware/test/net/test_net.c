#include <math.h>
#include <stdio.h>
#include <string.h>
#include "net_parse.h"

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FEHLER %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static bool local(const char *s)
{
    uint8_t ip[4];
    return np_parse_ipv4(s, ip) && np_ip_is_local(ip);
}

static bool level(const char *s, int *v) { return np_parse_level(s, strlen(s), v); }
static bool topic(const char *s, int *p) { return np_parse_set_topic("aabbccddeeff", s, strlen(s), p); }

int main(void)
{
    uint8_t ip[4];
    CHECK(np_parse_ipv4("192.168.1.20", ip) && ip[0] == 192 && ip[3] == 20);
    const char *bad_ip[] = { "", "1.2.3", "1.2.3.4.5", "256.1.1.1", "1..2.3", " 10.0.0.1",
        "10.0.0.1 ", "010.0.0.1", "10.0.0.1:1883", "-1.0.0.1", "broker.local", "::1", "10.0.0.99999999999" };
    for (size_t i = 0; i < sizeof bad_ip / sizeof *bad_ip; i++) CHECK(!np_parse_ipv4(bad_ip[i], ip));

    const char *good[] = { "10.0.0.1", "10.255.1.1", "172.16.0.1", "172.31.255.1", "192.168.0.1", "169.254.3.4" };
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) CHECK(local(good[i]));
    const char *pub[] = { "8.8.8.8", "172.15.0.1", "172.32.0.1", "192.167.1.1", "192.169.1.1", "169.253.1.1",
        "100.64.0.1", "127.0.0.1", "0.0.0.0", "224.0.0.1", "255.255.255.255", "11.0.0.1" };
    for (size_t i = 0; i < sizeof pub / sizeof *pub; i++) CHECK(!local(pub[i]));

    uint16_t port;
    CHECK(np_parse_port_number("1883", &port) && port == 1883);
    CHECK(np_parse_port_number("65535", &port));
    const char *bad_port[] = { "", "0", "65536", "01883", "1883x", " 1883", "-1" };
    for (size_t i = 0; i < sizeof bad_port / sizeof *bad_port; i++) CHECK(!np_parse_port_number(bad_port[i], &port));

    net_mqtt_cfg_t c = { .enabled = true, .ip = { 192, 168, 1, 2 }, .port = 1883 };
    CHECK(np_cfg_valid(&c));
    c.port = 0; CHECK(!np_cfg_valid(&c)); c.port = 1883;
    c.ip[0] = 8; CHECK(!np_cfg_valid(&c));
    c.enabled = false; CHECK(!np_cfg_valid(&c));
    memset(c.ip, 0, 4); CHECK(np_cfg_valid(&c));
    c.enabled = true; CHECK(!np_cfg_valid(&c));
    c = (net_mqtt_cfg_t){ .enabled = true, .ip = { 10, 0, 0, 2 }, .port = 1883 };
    strcpy(c.pass, "x"); CHECK(!np_cfg_valid(&c));
    strcpy(c.user, "u"); CHECK(np_cfg_valid(&c));
    strcpy(c.user, "a\nb"); CHECK(!np_cfg_valid(&c));
    memset(c.user, 'a', sizeof c.user); CHECK(!np_cfg_valid(&c));

    int v = -1, p = -1;
    CHECK(level("0", &v) && v == 0);
    CHECK(level("10", &v) && v == 10);
    const char *bad_level[] = { "", "11", "-1", "+1", "01", "00", "5.0", " 5", "5\n", "ON", "100", "1e1", "{\"level\":5}" };
    for (size_t i = 0; i < sizeof bad_level / sizeof *bad_level; i++) CHECK(!level(bad_level[i], &v));
    CHECK(!np_parse_level("5\0", 2, &v));
    CHECK(np_parse_level("7999", 1, &v) && v == 7); /* nur len Bytes lesen */

    CHECK(topic("ac69/aabbccddeeff/port/1/set", &p) && p == 1);
    CHECK(topic("ac69/aabbccddeeff/port/8/set", &p) && p == 8);
    const char *bad_topic[] = { "ac69/aabbccddeeff/port/0/set", "ac69/aabbccddeeff/port/9/set",
        "ac69/aabbccddeeff/port/10/set", "ac69/aabbccddeeff/port/1/state", "ac69/000000000000/port/1/set",
        "ac69/aabbccddeeff/port/1/set/", "xc69/aabbccddeeff/port/1/set", "ac69/aabbccddeeff/port//set", "" };
    for (size_t i = 0; i < sizeof bad_topic / sizeof *bad_topic; i++) CHECK(!topic(bad_topic[i], &p));

    char out[NP_PAYLOAD_MAX], t[NP_TOPIC_MAX];
    CHECK(np_fmt_climate(out, sizeof out, 23.44f, 55.06f, 1.234f));
    CHECK(!strcmp(out, "{\"temperature\":23.4,\"humidity\":55.1,\"vpd\":1.23}"));
    CHECK(!np_fmt_climate(out, sizeof out, NAN, 50, 1));
    CHECK(!np_fmt_climate(out, sizeof out, 20, INFINITY, 1));
    CHECK(!np_fmt_climate(out, sizeof out, 20, 101, 1));
    CHECK(!np_fmt_climate(out, 10, 20, 50, 1));
    CHECK(np_fmt_port(out, sizeof out, 5, true) && !strcmp(out, "{\"present\":true,\"level\":5}"));
    CHECK(np_fmt_port(out, sizeof out, 7, false) && !strcmp(out, "{\"present\":false,\"level\":0}"));
    CHECK(!np_fmt_port(out, sizeof out, 11, true));
    CHECK(np_topic_port_state(t, sizeof t, "aabbccddeeff", 8) && !strcmp(t, "ac69/aabbccddeeff/port/8/state"));
    CHECK(!np_topic_port_state(t, sizeof t, "aabbccddeeff", 9));

    /* Ausgabe als Zeilen fuer die JSON-Pruefung in run.sh */
    FILE *f = fopen("discovery.jsonl", "w");
    CHECK(f != NULL);
    for (int i = 0; i < NP_DISCOVERY_COUNT; i++) {
        CHECK(np_discovery(i, "aabbccddeeff", t, sizeof t, out, sizeof out));
        CHECK(!strncmp(t, "homeassistant/", 14));
        if (f) fprintf(f, "%s\n", out);
    }
    if (f) fclose(f);
    CHECK(!np_discovery(NP_DISCOVERY_COUNT, "aabbccddeeff", t, sizeof t, out, sizeof out));
    CHECK(!np_discovery(-1, "aabbccddeeff", t, sizeof t, out, sizeof out));
    CHECK(!np_discovery(0, "aabbccddeeff", t, sizeof t, out, 20));

    printf("%d Pruefungen, %d Fehler\n", checks, fails);
    return fails != 0;
}
