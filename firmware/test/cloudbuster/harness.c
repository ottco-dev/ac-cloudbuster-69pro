/* Zeilenprotokoll um Protokollcode und Zentrale, damit test.py gegen die Python-Treiber pruefen kann.
 * Funk und NVS sind nachgebaut, AES kommt von CommonCrypto (macOS). Kein Bluetooth. */
#include <CommonCrypto/CommonCryptor.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cb_core.h"
#include "cb_dimbox.h"
#include "cb_vivosun.h"

static bool aes(const uint8_t key[16], const uint8_t iv[16], bool enc, const uint8_t *in, uint8_t *out, size_t len) {
    size_t done = 0;
    return CCCrypt(enc ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, 0, key, 16, iv, in, len, out, len, &done) == kCCSuccess && done == len;
}

static void hex(const uint8_t *d, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", d[i]); }
static size_t unhex(const char *s, uint8_t *out) {   /* "-" = leer */
    size_t n = 0;
    unsigned v;
    while (s[0] && s[1] && sscanf(s, "%2x", &v) == 1) { out[n++] = (uint8_t)v; s += 2; }
    return n;
}

static struct { char name[8]; uint8_t data[512]; size_t len; } nv[2] = {{"keys", {0}, 0}, {"ports", {0}, 0}};
static bool load(void *c, const char *name, void *buf, size_t len) {
    for (int i = 0; i < 2; i++) if (!strcmp(nv[i].name, name) && nv[i].len == len) { memcpy(buf, nv[i].data, len); return true; }
    return false;
}
static bool save(void *c, const char *name, const void *buf, size_t len) {
    for (int i = 0; i < 2; i++) if (!strcmp(nv[i].name, name) && len <= sizeof nv[i].data) { memcpy(nv[i].data, buf, len); nv[i].len = len; return true; }
    return false;
}
static void r_scan(void *c, bool on) { printf("SCAN %d\n", on); }
static bool r_connect(void *c, int k, const cb_addr_t *a) { printf("CONNECT %d ", k); hex(a->val, 6); puts(""); return true; }
static void r_disconnect(void *c, int k) { printf("DISCONNECT %d\n", k); }
static bool r_sub(void *c, int k, uint16_t chr) { printf("SUB %d %04x\n", k, chr); return true; }
static bool r_write(void *c, int k, uint16_t chr, const uint8_t *d, size_t n) { printf("WRITE %d %04x ", k, chr); hex(d, n); puts(""); return true; }
static bool emit(void *c, const uint8_t *d, size_t n) { printf("FRAME "); hex(d, n); puts(""); return true; }
static void on_msg(void *c, const char *j, size_t n) { printf("MSG "); hex((const uint8_t *)j, n); puts(""); }

int main(void) {
    static char line[70000], a[8][33000];
    static uint8_t b[33000], b2[33000];
    static char out[20000];
    cb_env_t env = {.radio = {NULL, r_scan, r_connect, r_disconnect, r_sub, r_write}, .aes = aes, .load = load, .save = save};
    cb_hub_t *h = cb_hub_new(&env);
    cb_ggs_dec_t *dec = NULL;
    cb_key_t key = {.set = true};
    int64_t now = 1000;
    while (fgets(line, sizeof line, stdin)) {
        for (int i = 0; i < 8; i++) a[i][0] = 0;
        int n = sscanf(line, "%32999s %32999s %32999s %32999s %32999s %32999s", a[0], a[1], a[2], a[3], a[4], a[5]);
        if (n < 1) continue;
        const char *c = a[0];
        if (!strcmp(c, "testkey")) { unhex(a[1], key.key); unhex(a[2], key.iv); }
        else if (!strcmp(c, "crc")) { size_t l = unhex(a[1], b); printf("%u\n", cb_crc16(b, l)); }
        else if (!strcmp(c, "enc")) {          /* enc <version> <hex> */
            size_t l = unhex(a[2], b);
            if (!cb_ggs_encode(atoi(a[1]) == 2 ? &key : NULL, aes, b, l, emit, NULL)) puts("ERR");
        } else if (!strcmp(c, "decnew")) { cb_ggs_dec_free(dec); dec = cb_ggs_dec_new(); }
        else if (!strcmp(c, "dec")) { size_t l = unhex(a[1], b); cb_ggs_dec_feed(dec, &key, aes, b, l, on_msg, NULL); }
        else if (!strcmp(c, "req")) {          /* req method mac uid params|- msgid */
            size_t l = unhex(a[4], b); b[l] = 0;
            int r = cb_ggs_request(out, sizeof out, a[1], a[2], a[3], l ? (char *)b : NULL, a[5]);
            if (r < 0) puts("ERR"); else { hex((uint8_t *)out, (size_t)r); puts(""); }
        } else if (!strcmp(c, "state")) {
            size_t l = unhex(a[1], b);
            cb_ggs_state_t s;
            cb_ggs_state(cbj_parse((char *)b, l), &s);
            printf("%d %d %.2f %d %.2f", s.has_data, s.has_temp, s.has_temp ? s.temp : 0, s.has_rh, s.has_rh ? s.rh : 0);
            for (int i = 0; i < CB_GGS_CHANNELS; i++) printf(" %d:%d:%d", s.present[i], s.present[i] ? s.value[i] : 0, s.mode[i]);
            puts("");
        } else if (!strcmp(c, "patch")) {      /* patch hex on level */
            size_t l = unhex(a[1], b);
            if (cb_ggs_patch_block(cbj_parse((char *)b, l), atoi(a[2]), atoi(a[3]), out, sizeof out)) puts(out); else puts("ERR");
        } else if (!strcmp(c, "ggsmatch")) {
            size_t l = unhex(a[2], b);
            cb_ggs_id_t g;
            if (cb_ggs_match(a[1], b, l, &g)) printf("%d %s\n", g.product, g.hw[0] ? g.hw : "-"); else puts("NO");
        } else if (!strcmp(c, "vivo")) {
            size_t l = unhex(a[1], b);
            cb_vivosun_t v;
            if (!cb_vivosun_decode(b, l, &v)) puts("ERR");
            else {
                for (int i = 0; i < 2; i++) if (v.has[i]) printf("%d:%.1f:%.1f ", i, v.temp[i], v.rh[i]);
                if (v.has[0]) printf("vpd:%.2f", v.vpd);
                puts("");
            }
        } else if (!strcmp(c, "dimcmd")) {     /* dimcmd pid uid value last msgid */
            int r = cb_dimbox_command(out, sizeof out, a[1], a[2], atoi(a[3]), atoi(a[4]), a[5]);
            puts(r < 0 ? "ERR" : out);
        } else if (!strcmp(c, "dimparse")) {
            size_t l = unhex(a[1], b);
            cb_dimbox_msg_t m;
            cb_dimbox_parse(b, l, &m);
            printf("%d [%s] [%s] [%s] %d %d %d %d %d\n", m.is_report, m.pid, m.uid, m.msg_id, m.has_state, m.on, m.pwm, m.has_code, m.ok);
        }
        /* Zentrale */
        else if (!strcmp(c, "tick")) { now += atoll(a[1]); cb_hub_poll(h, now); }
        else if (!strcmp(c, "adv")) {          /* adv addr name|- mfg rssi */
            cb_addr_t ad = {0};
            unhex(a[1], ad.val);
            size_t l = unhex(a[3], b2);
            cb_hub_adv(h, &ad, strcmp(a[2], "-") ? a[2] : "", b2, l, atoi(a[4]));
        } else if (!strcmp(c, "ready")) cb_hub_ready(h, atoi(a[1]));
        else if (!strcmp(c, "gone")) cb_hub_gone(h, atoi(a[1]));
        else if (!strcmp(c, "notify")) { size_t l = unhex(a[3], b); cb_hub_notify(h, atoi(a[1]), (uint16_t)strtoul(a[2], NULL, 16), b, l); }
        else if (!strcmp(c, "pair")) cb_hub_pair(h, atoi(a[1]));
        else if (!strcmp(c, "forget")) cb_hub_forget(h, atoi(a[1]));
        else if (!strcmp(c, "set")) printf("%d\n", cb_hub_set_level(h, atoi(a[1]), atoi(a[2])));
        else if (!strcmp(c, "bind")) printf("%d\n", cb_hub_bind(h, atoi(a[1]), atoi(a[2]), atoi(a[3])));
        else if (!strcmp(c, "channel")) printf("%d\n", cb_hub_set_channel(h, atoi(a[1]), atoi(a[2])));
        else if (!strcmp(c, "ro")) printf("%d\n", cb_hub_set_readonly(h, atoi(a[1]), atoi(a[2])));
        else if (!strcmp(c, "console")) printf("%d\n", cb_hub_console(h, strchr(line, ' ') + 1));
        else if (!strcmp(c, "err")) printf("[%s]\n", cb_hub_error(h, atoi(a[1])));
        else if (!strcmp(c, "reboot")) { cb_hub_free(h); h = cb_hub_new(&env); }
        else if (!strcmp(c, "get")) {
            cb_state_t s;
            bool ok = cb_hub_get(h, atoi(a[1]), &s);
            printf("%d %d %d %d %.2f %.2f %s\n", ok, s.online, s.level, s.has_climate, s.temp_c, s.rh, s.kind);
        }
        puts(".");
        fflush(stdout);
    }
    cb_hub_free(h);
    cb_ggs_dec_free(dec);
    return 0;
}
