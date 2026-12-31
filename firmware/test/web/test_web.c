#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "web_logic.h"

int main(void)
{
    char v[9];
    assert(wl_form_get("a=1&ssid=My+Net%21", "ssid", v, sizeof v) == 7 && !strcmp(v, "My Net!"));
    assert(wl_form_get("xssid=1", "ssid", v, sizeof v) == -1);
    assert(wl_form_get("k=%00", "k", v, sizeof v) == -2);
    assert(wl_form_get("k=%4", "k", v, sizeof v) == -2);
    assert(wl_form_get("k=%zz", "k", v, sizeof v) == -2);
    assert(wl_form_get("k=123456789", "k", v, sizeof v) == -2 && v[0] == 0);
    assert(wl_form_get("k=12345678", "k", v, sizeof v) == 8);
    assert(wl_form_get("k=&j=2", "k", v, sizeof v) == 0);

    int n;
    assert(wl_int("-5", -10, 10, &n) && n == -5);
    assert(!wl_int("", 0, 9, &n) && !wl_int("-", -9, 9, &n) && !wl_int("1x", 0, 99, &n) && !wl_int("99999999999", 0, 99, &n) && !wl_int("11", 0, 10, &n));

    uint8_t ip[4];
    assert(wl_ipv4("192.168.1.10", ip) && ip[3] == 10);
    assert(!wl_ipv4("192.168.1", ip) && !wl_ipv4("1.2.3.256", ip) && !wl_ipv4("1.2.3.4.5", ip) && !wl_ipv4("0.0.0.0", ip) && !wl_ipv4("255.255.255.255", ip) && !wl_ipv4("mqtt.local", ip));

    assert(wl_ssid_ok("a") && !wl_ssid_ok("") && !wl_ssid_ok("123456789012345678901234567890123") && !wl_ssid_ok("a\n"));
    assert(wl_wifipass_ok("") && wl_wifipass_ok("12345678") && !wl_wifipass_ok("1234567"));
    char hex[65]; memset(hex, 'a', 64); hex[64] = 0;
    assert(wl_wifipass_ok(hex));
    hex[0] = 'g';
    assert(!wl_wifipass_ok(hex));
    assert(wl_pin_ok("12345678") && !wl_pin_ok("1234"));
    assert(wl_sfkey_ok("0123456789abcdef") && !wl_sfkey_ok("short"));
    assert(wl_date_ok(2028, 2, 29, 0, 0, 0) && !wl_date_ok(2027, 2, 29, 0, 0, 0) && !wl_date_ok(2027, 4, 31, 0, 0, 0) && !wl_date_ok(2027, 1, 1, 24, 0, 0));

    web_mode_t m = { .mode = 2, .on_level = 10, .temp_hi = 280, .temp_lo = 200, .rh_hi = 700, .rh_lo = 400,
                     .vpd_hi = 160, .vpd_lo = 80, .timer_min = 60, .cycle_on_min = 1, .cycle_off_min = 1 };
    assert(wl_mode_ok(&m));
    m.temp_lo = 300; assert(!wl_mode_ok(&m));
    m.temp_lo = 200; m.mode = WEB_MODE_COUNT; assert(!wl_mode_ok(&m));

    web_rule_t r = { .used = true, .port = 8, .source = WEB_SRC_RH, .value = 700, .level = 3 };
    assert(wl_rule_ok(&r));
    r.value = 1001; assert(!wl_rule_ok(&r));
    r.value = 500; r.port = 9; assert(!wl_rule_ok(&r));
    r.used = false; assert(wl_rule_ok(&r));

    assert(wl_ct_equal("abc", "abc", 3) && !wl_ct_equal("abc", "abd", 3));
    const uint8_t dev[4] = { 192, 168, 4, 1 }, none[4] = { 0 };
    assert(wl_host_is("192.168.4.1", dev) && wl_host_is("192.168.4.1:80", dev));
    assert(!wl_host_is("evil.example", dev) && !wl_host_is("192.168.4.10", dev) && !wl_host_is("0.0.0.0", none));

    wl_limit_t l = { 0 };
    for (int i = 0; i < 4; i++) wl_limit_result(&l, false, 1000);
    assert(wl_limit_allowed(&l, 1000));
    wl_limit_result(&l, false, 1000);
    assert(!wl_limit_allowed(&l, 30999) && wl_limit_allowed(&l, 31000));
    for (int i = 0; i < 50; i++) wl_limit_result(&l, false, 0);
    assert(l.locked_until_ms == 900000);
    wl_limit_result(&l, true, 0);
    assert(wl_limit_allowed(&l, 0));

    char buf[64];
    wl_out_t o = { buf, sizeof buf, 0, false };
    wl_json_str(&o, "a\"b\\c\n<");
    assert(!o.overflow && !strcmp(buf, "\"a\\\"b\\\\c\\u000a\\u003c\""));
    wl_out_t small = { buf, 4, 0, false };
    wl_json_str(&small, "abcdef");
    assert(small.overflow);

    /* DNS: A-Anfrage fuer "a.de" */
    uint8_t q[] = { 0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 'a', 2, 'd', 'e', 0, 0, 1, 0, 1 }, a[64];
    size_t len = wl_dns_reply(q, sizeof q, a, sizeof a, dev);
    assert(len == sizeof q + 16 && a[0] == 0x12 && (a[2] & 0x80) && a[7] == 1 && !memcmp(a + len - 4, dev, 4));
    q[19] = 28;                                             /* AAAA: leere Antwort */
    assert(wl_dns_reply(q, sizeof q, a, sizeof a, dev) == sizeof q && a[7] == 0);
    q[2] = 0x80; assert(!wl_dns_reply(q, sizeof q, a, sizeof a, dev));   /* Antwort statt Anfrage */
    q[2] = 1; q[12] = 200; assert(!wl_dns_reply(q, sizeof q, a, sizeof a, dev));
    q[12] = 60; assert(!wl_dns_reply(q, sizeof q, a, sizeof a, dev));    /* Label laeuft ueber das Ende */
    assert(!wl_dns_reply(q, 5, a, sizeof a, dev));

    puts("web: alle Tests bestanden");
    return 0;
}
