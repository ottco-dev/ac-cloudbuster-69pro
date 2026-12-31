#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "port_logic.h"

static uint32_t now;
static int line = 1;

static void set(fg_port_t *p, int level, uint32_t after_us)
{
    now += after_us;
    if (level != line) { line = level; fg_port_edge(p, level, now); }
}

/* Puls: low fuer lo us, dann high fuer hi us */
static void pulse(fg_port_t *p, uint32_t lo, uint32_t hi)
{
    set(p, 0, 0);
    set(p, 1, lo);
    now += hi;
}

static void dev_hello(fg_port_t *p)
{
    line = 1;
    now += 20000;
    for (int i = 0; i < 5; i++) pulse(p, 2000, 2000);
}

static void dev_short(fg_port_t *p, const uint8_t *d, int n)
{
    line = 1;
    now += 20000;
    pulse(p, 6000, 4000);
    for (int i = 0; i < n * 8; i++)
        pulse(p, (d[i / 8] >> (7 - i % 8)) & 1 ? 1500 : 500, 500);
    set(p, 0, 0);       /* Abschlussflanke der letzten Pause */
    set(p, 1, 100);
}

static void dev_long(fg_port_t *p, const uint8_t *d, int n)
{
    line = 1;
    now += 20000;
    pulse(p, 2000, 500);
    for (int i = 0; i < n * 8; i++)
        pulse(p, (d[i / 8] >> (7 - i % 8)) & 1 ? 1000 : 500, 500);
    pulse(p, 1500, 1000);
}

/* Controller sendet; dieselbe Wellenform muss der Empfaenger verstehen. */
static int run(fg_port_t *p, fg_rx_t *peer)
{
    int got = 0, level = 1, guard = 0;
    for (int i = 0; i < 10 && p->mode == FG_LINE_LISTEN; i++) fg_port_tick10(p);
    if (p->mode != FG_LINE_TX) return 0;
    fg_rx_reset(peer);
    uint32_t t = 100000;
    while (!p->tx_done && guard++ < 1000) {
        fg_port_tx_tick(p);
        t += 500;
        if (p->tx.line != level) {
            level = p->tx.line;
            if (fg_rx_edge(peer, level, t)) got = 1;
        }
    }
    assert(p->tx_done);
    fg_port_tick10(p);
    return got;
}

static int identity(uint16_t raw, void *ctx) { (void)ctx; return raw; }

static void window(fg_port_t *p, uint16_t v)
{
    for (int i = 0; i < 7; i++) assert(!fg_port_adc(p, v, identity, NULL));
    assert(fg_port_adc(p, v, identity, NULL));
}

static void test_values(void)
{
    assert(fg_mv_to_ohm(1650) == 10000);
    assert(fg_mv_to_ohm(3300) == 0xFFFF);
    assert(fg_snap_ohm(9800) == 10000);
    assert(fg_snap_ohm(1100) == 1500);
    assert(fg_snap_ohm(15000) == 15800);
    assert(fg_snap_ohm(40000) == 39000);
    assert(fg_type_code(3300) == 1 && fg_type_code(15800) == 8);
    assert(fg_type_code(39000) == 3 && fg_type_code(23700) == 7);
    assert(fg_duty(6, 0) == 0 && fg_duty(6, 10) == 100 && fg_duty(6, 1) == 22);
    assert(fg_duty(1, 0) == 13 && fg_duty(8, 3) == 100 && fg_duty(8, 0) == 0);
    assert(fg_duty(6, 99) == 100);
    assert(fg_pwm_hz(3300) == 1000 && fg_pwm_hz(5100) == 5000);
    uint16_t s[8] = {1000, 1000, 1001, 999, 1000, 1000, 1000, 1000};
    assert(fg_adc_filter(s) == 1000);
    uint16_t bad[8] = {4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095};
    assert(fg_adc_filter(bad) == 0);
    assert(!fg_adc_present(409) && fg_adc_present(410));
    assert(fg_adc_present(3889) && !fg_adc_present(3890));
}

static void test_legacy(void)
{
    fg_port_t p;
    fg_port_init(&p);
    assert(!fg_port_set_level(&p, 5));
    window(&p, 1650);
    window(&p, 1650);
    assert(!p.present);
    window(&p, 1650);
    assert(p.present && !p.smart && p.ohm == 10000 && p.code == 6);
    assert(fg_port_set_level(&p, 10) && fg_port_duty(&p) == 100);
    assert(!fg_port_set_level(&p, 11));

    window(&p, 819);                         /* anderer Widerstand (3,3k) */
    assert(p.ohm == 10000);
    for (int i = 0; i < 4 && p.ohm == 10000; i++) window(&p, 819);
    assert(p.present && p.ohm == 3300 && p.level == 0);

    for (int i = 0; i < 4; i++) window(&p, 4095);
    assert(p.present);
    window(&p, 4095);
    assert(!p.present && fg_port_duty(&p) == 0);
}

static void test_smart_short(void)
{
    fg_port_t p;
    fg_rx_t peer;
    memset(&peer, 0, sizeof peer);
    fg_port_init(&p);

    dev_hello(&p);                            /* unbekannt -> Leitung halten */
    for (int i = 0; i < 3; i++) fg_port_tick10(&p);
    assert(p.mode == FG_LINE_HOLD_LOW);
    for (int i = 0; i < 55; i++) fg_port_tick10(&p);
    assert(p.mode == FG_LINE_LISTEN);

    const uint8_t id[4] = {0x66, 0x00, 0x64, 0xCA};
    dev_short(&p, id, 4);
    assert(p.frame_ready && p.rx.fmt == FG_FMT_SHORT && p.rx.n == 4);
    run(&p, &peer);        /* Antwort hat 3 Byte; Geraeterahmen 0x66 haette 4 */
    assert(peer.fmt == FG_FMT_SHORT && peer.n == 3);
    assert(peer.data[0] == 0x66 && peer.data[1] == 0 && peer.data[2] == 0x66);
    assert(p.hello_ok && !p.present);

    dev_hello(&p);
    assert(run(&p, &peer) && peer.fmt == FG_FMT_HELLO);
    assert(p.present && p.smart && p.ohm == 10000 && !fg_port_wants_adc(&p));

    const uint8_t st[3] = {0x56, 0x00, 0x56};
    dev_short(&p, st, 3);
    assert(run(&p, &peer) && peer.data[0] == 0x56);

    for (int i = 0; i < 159; i++) fg_port_tick10(&p);
    assert(p.present);
    fg_port_tick10(&p);
    assert(!p.present && !p.smart);
}

static void test_smart_long(void)
{
    fg_port_t p;
    fg_port_init(&p);
    uint8_t f[12] = {0, 0, 0, 0, 8, 0, 0, 0, 0xA5, 0x00, 0x04, 0};
    for (int i = 0; i < 11; i++) f[11] = (uint8_t)(f[11] + f[i]);

    f[11] ^= 1;                               /* Pruefsumme falsch */
    dev_long(&p, f, 12);
    assert(!p.frame_ready);
    f[11] ^= 1;
    dev_long(&p, f, 12);
    assert(p.frame_ready && p.rx.fmt == FG_FMT_LONG && p.rx.n == 12);
    fg_port_tick10(&p);
    assert(p.present && p.smart && p.ohm == 12000 && p.code == 2 && p.fault_a == 4);
    assert(p.mode == FG_LINE_LISTEN);
}

static void test_garbage(void)
{
    fg_port_t p;
    fg_port_init(&p);
    uint32_t x = 12345;
    line = 1;
    for (int i = 0; i < 200000; i++) {
        x = x * 1103515245u + 12345u;
        set(&p, !line, (x >> 8) % 7000);
        if ((i & 63) == 0) fg_port_tick10(&p);
        if (p.mode == FG_LINE_TX) fg_port_tx_tick(&p);
        assert(p.rx.n <= FG_MAX_BYTES);
    }
    fg_port_init(&p);                         /* ueberlanger Rahmen */
    uint8_t big[32] = {0};
    dev_long(&p, big, 32);
    assert(!p.frame_ready);
}

int main(void)
{
    test_values();
    test_legacy();
    test_smart_short();
    test_smart_long();
    test_garbage();
    puts("ports: ok");
    return 0;
}
