/* ESP-IDF 5.x: NimBLE als Zentrale, NVS, mbedTLS. Die Logik steckt in proto/cb_core.c.
 * NimBLE-Rueckrufe legen nur Ereignisse in eine Warteschlange; cb_poll verarbeitet sie. */
#include <stdlib.h>
#include <string.h>
#include "cb_core.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "mbedtls/aes.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"

#if CONFIG_BT_NIMBLE_MAX_CONNECTIONS < 4
#warning "cloudbuster: CONFIG_BT_NIMBLE_MAX_CONNECTIONS < 4, siehe sdkconfig.defaults der Komponente"
#endif

static const char *TAG = "cb";

#define CHRS 4
#define OPS 48
#define OP_MAX 340          /* groesster Schreibvorgang: Dimbox-Befehl; GGS-Rahmen 172 */

typedef struct { bool subscribe; uint16_t chr, len; uint8_t data[OP_MAX]; } op_t;
typedef struct {
    uint8_t gen;            /* alte Rueckrufe werden daran erkannt */
    bool used, ready, busy;
    uint16_t handle, mtu;
    struct { uint16_t uuid, val, cccd, end; } chr[CHRS];
    int nchr, dsc_at;
    op_t *ops[OPS];
    int head, count;
} conn_t;

enum { EV_ADV, EV_READY, EV_GONE, EV_NOTIFY };
typedef struct {
    uint8_t type, conn, gen;
    cb_addr_t addr;
    char name[24];
    uint8_t mfg[32];
    uint16_t chr, len;
    int8_t rssi;
    uint8_t *data;
} ev_t;

static conn_t s_conn[CB_PORTS];
static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;      /* Hub */
static SemaphoreHandle_t s_radio;     /* s_conn */
static cb_hub_t *s_hub;
static volatile bool s_synced, s_want_scan;
static uint8_t s_own_addr;

#define ARG(c) ((void *)(uintptr_t)((uint32_t)(c) | ((uint32_t)s_conn[c].gen << 8)))
static int arg_conn(void *arg) {
    int c = (uintptr_t)arg & 0xFF;
    return c < CB_PORTS && s_conn[c].used && s_conn[c].gen == (((uintptr_t)arg >> 8) & 0xFF) ? c : -1;
}

static void post(ev_t *e) {
    /* Werbung darf die Plaetze fuer Verbindungsereignisse nicht belegen */
    if (e->type == EV_ADV && uxQueueSpacesAvailable(s_queue) < 16) return;
    if (xQueueSend(s_queue, e, 0) != pdTRUE) {
        free(e->data);
        if (e->type != EV_ADV) ESP_LOGW(TAG, "Warteschlange voll");
    }
}

static void post_simple(int type, int c) {
    ev_t e = {.type = (uint8_t)type, .conn = (uint8_t)c, .gen = s_conn[c].gen};
    post(&e);
}

/* s_radio gehalten */
static void release(int c) {
    conn_t *k = &s_conn[c];
    while (k->count) { free(k->ops[k->head]); k->head = (k->head + 1) % OPS; k->count--; }
    k->used = k->ready = k->busy = false;
    k->gen++;
}

static void fail(int c) {          /* s_radio gehalten */
    post_simple(EV_GONE, c);
    if (s_conn[c].handle != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn[c].handle, BLE_ERR_REM_USER_CONN_TERM);
    else ble_gap_conn_cancel();
    release(c);
}

static void pump(int c);

static int on_written(uint16_t handle, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    int c = arg_conn(arg);
    if (c >= 0) {
        s_conn[c].busy = false;
        if (err->status) fail(c);
        else pump(c);
    }
    xSemaphoreGiveRecursive(s_radio);
    return 0;
}

static void pump(int c) {          /* s_radio gehalten: immer nur ein Schreibvorgang unterwegs */
    conn_t *k = &s_conn[c];
    if (!k->ready || k->busy || !k->count) return;
    op_t *op = k->ops[k->head];
    k->head = (k->head + 1) % OPS;
    k->count--;
    int i = 0;
    while (i < k->nchr && k->chr[i].uuid != op->chr) i++;
    int rc = BLE_HS_ENOENT;
    static const uint8_t on[2] = {1, 0};
    const uint8_t *data = op->subscribe ? on : op->data;
    uint16_t len = op->subscribe ? 2 : op->len;
    uint16_t at = i < k->nchr ? (op->subscribe ? k->chr[i].cccd : k->chr[i].val) : 0;
    if (at) {
        if (len <= k->mtu - 3) {
            rc = ble_gattc_write_flat(k->handle, at, data, len, on_written, ARG(c));
        } else {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
            rc = om ? ble_gattc_write_long(k->handle, at, 0, om, on_written, ARG(c)) : BLE_HS_ENOMEM;
        }
    }
    free(op);
    if (rc) fail(c);
    else k->busy = true;
}

static bool queue_op(int c, bool subscribe, uint16_t chr, const uint8_t *d, size_t n) {
    bool ok = false;
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    conn_t *k = &s_conn[c];
    if (k->used && k->ready && k->count < OPS && n <= OP_MAX) {
        op_t *op = malloc(sizeof *op);
        if (op) {
            op->subscribe = subscribe;
            op->chr = chr;
            op->len = (uint16_t)n;
            if (n) memcpy(op->data, d, n);
            k->ops[(k->head + k->count++) % OPS] = op;
            /* ein Fehler beim Anstossen kommt als EV_GONE */
            pump(c);
            ok = true;
        }
    }
    xSemaphoreGiveRecursive(s_radio);
    return ok;
}

/* ---- Dienste suchen: MTU -> Merkmale -> CCCDs -------------------------- */
static void next_dsc(int c);

static int on_dsc(uint16_t handle, const struct ble_gatt_error *err, uint16_t chr_val, const struct ble_gatt_dsc *dsc, void *arg) {
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    int c = arg_conn(arg);
    if (c >= 0) {
        conn_t *k = &s_conn[c];
        if (err->status == 0) {
            if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16 && !k->chr[k->dsc_at].cccd)
                k->chr[k->dsc_at].cccd = dsc->handle;
        } else if (err->status == BLE_HS_EDONE) {
            k->dsc_at++;
            next_dsc(c);
        } else {
            fail(c);
        }
    }
    xSemaphoreGiveRecursive(s_radio);
    return 0;
}

static void next_dsc(int c) {
    conn_t *k = &s_conn[c];
    while (k->dsc_at < k->nchr) {
        uint16_t from = k->chr[k->dsc_at].val, to = k->chr[k->dsc_at].end;
        if ((k->chr[k->dsc_at].uuid == 0xff01 || k->chr[k->dsc_at].uuid == 0xfff3) && to > from) {
            if (ble_gattc_disc_all_dscs(k->handle, from, to, on_dsc, ARG(c))) fail(c);
            return;
        }
        k->dsc_at++;
    }
    k->ready = true;
    post_simple(EV_READY, c);
}

static int on_chr(uint16_t handle, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg) {
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    int c = arg_conn(arg);
    if (c >= 0) {
        conn_t *k = &s_conn[c];
        static bool s_open[CB_PORTS];   /* letztes gemerktes Merkmal wartet auf sein Ende */
        if (err->status == 0) {
            if (s_open[c]) { k->chr[k->nchr - 1].end = chr->def_handle - 1; s_open[c] = false; }
            uint16_t u = ble_uuid_u16(&chr->uuid.u);
            if (!u && chr->uuid.u.type == BLE_UUID_TYPE_128) u = chr->uuid.u128.value[12] | (chr->uuid.u128.value[13] << 8);
            if ((u == 0xff01 || u == 0xff02 || u == 0xfff3 || u == 0xfff5) && k->nchr < CHRS) {
                k->chr[k->nchr].uuid = u;
                k->chr[k->nchr].val = chr->val_handle;
                k->chr[k->nchr].cccd = 0;
                k->chr[k->nchr].end = 0xFFFF;
                k->nchr++;
                s_open[c] = true;
            }
        } else if (err->status == BLE_HS_EDONE) {
            s_open[c] = false;
            k->dsc_at = 0;
            next_dsc(c);
        } else {
            s_open[c] = false;
            fail(c);
        }
    }
    xSemaphoreGiveRecursive(s_radio);
    return 0;
}

static int on_mtu(uint16_t handle, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    int c = arg_conn(arg);
    if (c >= 0) {
        if (!err->status) s_conn[c].mtu = mtu;
        s_conn[c].nchr = 0;
        if (ble_gattc_disc_all_chrs(handle, 1, 0xFFFF, on_chr, ARG(c))) fail(c);
    }
    xSemaphoreGiveRecursive(s_radio);
    return 0;
}

static int on_gap(struct ble_gap_event *ev, void *arg) {
    if (ev->type == BLE_GAP_EVENT_DISC) {
        struct ble_hs_adv_fields f;
        if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data)) return 0;
        if (!f.name_len && !f.mfg_data_len) return 0;
        ev_t e = {.type = EV_ADV, .rssi = ev->disc.rssi};
        e.addr.type = ev->disc.addr.type;
        memcpy(e.addr.val, ev->disc.addr.val, 6);
        if (f.name_len) memcpy(e.name, f.name, f.name_len < sizeof e.name - 1 ? f.name_len : sizeof e.name - 1);
        e.len = f.mfg_data_len < sizeof e.mfg ? f.mfg_data_len : sizeof e.mfg;
        if (e.len) memcpy(e.mfg, f.mfg_data, e.len);
        post(&e);
        return 0;
    }
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    int c = arg_conn(arg);
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (c < 0) {                                /* inzwischen verworfen */
            if (!ev->connect.status) ble_gap_terminate(ev->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        } else if (ev->connect.status) {
            fail(c);
        } else {
            s_conn[c].handle = ev->connect.conn_handle;
            if (ble_gattc_exchange_mtu(ev->connect.conn_handle, on_mtu, ARG(c))) fail(c);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        if (c >= 0) { post_simple(EV_GONE, c); release(c); }
        break;
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (c >= 0) {
            conn_t *k = &s_conn[c];
            for (int i = 0; i < k->nchr; i++) {
                if (k->chr[i].val != ev->notify_rx.attr_handle) continue;
                uint16_t n = OS_MBUF_PKTLEN(ev->notify_rx.om);
                ev_t e = {.type = EV_NOTIFY, .conn = (uint8_t)c, .gen = k->gen, .chr = k->chr[i].uuid, .len = n};
                e.data = malloc(n ? n : 1);
                if (e.data && !os_mbuf_copydata(ev->notify_rx.om, 0, n, e.data)) post(&e);
                else free(e.data);
                break;
            }
        }
        break;
    default:
        break;
    }
    xSemaphoreGiveRecursive(s_radio);
    return 0;
}

/* ---- cb_radio_t --------------------------------------------------------- */
static void apply_scan(void) {
    if (!s_synced) return;
    if (!s_want_scan) {
        if (ble_gap_disc_active()) ble_gap_disc_cancel();
        return;
    }
    if (ble_gap_disc_active() || ble_gap_conn_active()) return;
    struct ble_gap_disc_params p = {.passive = 0, .filter_duplicates = 0, .itvl = 160, .window = 80};
    int rc = ble_gap_disc(s_own_addr, BLE_HS_FOREVER, &p, on_gap, NULL);
    if (rc && rc != BLE_HS_EALREADY && rc != BLE_HS_EBUSY) ESP_LOGW(TAG, "Suche: %d", rc);
}

static void r_scan(void *ctx, bool on) { s_want_scan = on; apply_scan(); }

static bool r_connect(void *ctx, int c, const cb_addr_t *a) {
    if (!s_synced) return false;
    if (ble_gap_disc_active()) ble_gap_disc_cancel();
    ble_addr_t peer = {.type = a->type};
    memcpy(peer.val, a->val, 6);
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    release(c);
    s_conn[c].used = true;
    s_conn[c].handle = BLE_HS_CONN_HANDLE_NONE;
    s_conn[c].mtu = 23;
    s_conn[c].nchr = 0;
    int rc = ble_gap_connect(s_own_addr, &peer, 30000, NULL, on_gap, ARG(c));
    if (rc) release(c);
    xSemaphoreGiveRecursive(s_radio);
    return rc == 0;
}

static void r_disconnect(void *ctx, int c) {
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    if (s_conn[c].used) {
        if (s_conn[c].handle != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn[c].handle, BLE_ERR_REM_USER_CONN_TERM);
        else ble_gap_conn_cancel();
        release(c);
    }
    xSemaphoreGiveRecursive(s_radio);
}

static bool r_subscribe(void *ctx, int c, uint16_t chr) { return queue_op(c, true, chr, NULL, 0); }
static bool r_write(void *ctx, int c, uint16_t chr, const uint8_t *d, size_t n) { return queue_op(c, false, chr, d, n); }

/* ---- NVS, AES, Log ------------------------------------------------------ */
static bool nv_load(void *ctx, const char *name, void *buf, size_t len) {
    nvs_handle_t n;
    if (nvs_open("cloudbuster", NVS_READONLY, &n)) return false;
    size_t got = len;
    bool ok = !nvs_get_blob(n, name, buf, &got) && got == len;
    nvs_close(n);
    return ok;
}

static bool nv_save(void *ctx, const char *name, const void *buf, size_t len) {
    nvs_handle_t n;
    if (nvs_open("cloudbuster", NVS_READWRITE, &n)) return false;
    bool ok = !nvs_set_blob(n, name, buf, len) && !nvs_commit(n);
    nvs_close(n);
    return ok;
}

static bool aes_cbc(const uint8_t key[16], const uint8_t iv[16], bool encrypt, const uint8_t *in, uint8_t *out, size_t len) {
    mbedtls_aes_context a;
    uint8_t v[16];
    memcpy(v, iv, 16);
    mbedtls_aes_init(&a);
    int rc = encrypt ? mbedtls_aes_setkey_enc(&a, key, 128) : mbedtls_aes_setkey_dec(&a, key, 128);
    if (!rc) rc = mbedtls_aes_crypt_cbc(&a, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, len, v, in, out);
    mbedtls_aes_free(&a);
    return rc == 0;
}

static void say(void *ctx, const char *msg) { ESP_LOGI(TAG, "%s", msg); }

static void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    s_synced = ble_hs_id_infer_auto(0, &s_own_addr) == 0;
}

static void on_reset(int reason) {
    s_synced = false;
    xSemaphoreTakeRecursive(s_radio, portMAX_DELAY);
    for (int c = 0; c < CB_PORTS; c++) if (s_conn[c].used) { post_simple(EV_GONE, c); release(c); }
    xSemaphoreGiveRecursive(s_radio);
}

static void host_task(void *arg) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ---- oeffentliche Schnittstelle ----------------------------------------- */
void cb_init(void) {
    if (s_hub) return;
    s_queue = xQueueCreate(64, sizeof(ev_t));
    s_lock = xSemaphoreCreateMutex();
    s_radio = xSemaphoreCreateRecursiveMutex();
    if (!s_queue || !s_lock || !s_radio) { ESP_LOGE(TAG, "kein Speicher"); return; }
    cb_env_t env = {
        .radio = {.scan = r_scan, .connect = r_connect, .disconnect = r_disconnect, .subscribe = r_subscribe, .write = r_write},
        .aes = aes_cbc, .load = nv_load, .save = nv_save, .log = say,
    };
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) { ESP_LOGE(TAG, "NimBLE: %s", esp_err_to_name(err)); return; }
    s_hub = cb_hub_new(&env);
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_att_set_preferred_mtu(517);
    nimble_port_freertos_init(host_task);
}

#define LOCKED(call) do { xSemaphoreTake(s_lock, portMAX_DELAY); call; xSemaphoreGive(s_lock); } while (0)

void cb_poll(void) {
    if (!s_hub) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t now = esp_timer_get_time() / 1000;
    cb_hub_poll(s_hub, now);
    ev_t e;
    for (int i = 0; i < 64 && xQueueReceive(s_queue, &e, 0) == pdTRUE; i++) {
        /* GONE traegt die Generation vor release(); neuere Verbindungen derselben conn bleiben unberuehrt */
        bool stale = e.type != EV_ADV && e.gen != (e.type == EV_GONE ? (uint8_t)(s_conn[e.conn].gen - 1) : s_conn[e.conn].gen);
        if (!stale) {
            if (e.type == EV_ADV) cb_hub_adv(s_hub, &e.addr, e.name, e.mfg, e.len, e.rssi);
            else if (e.type == EV_READY) cb_hub_ready(s_hub, e.conn);
            else if (e.type == EV_GONE) cb_hub_gone(s_hub, e.conn);
            else cb_hub_notify(s_hub, e.conn, e.chr, e.data, e.len);
        }
        if (e.data) { memset(e.data, 0, e.len); free(e.data); }  /* Dimbox-Meldungen enthalten WLAN-Daten */
    }
    cb_hub_poll(s_hub, now);
    apply_scan();                     /* nach Verbindungsaufbau oder Sync neu anstossen */
    xSemaphoreGive(s_lock);
}

bool cb_get(int port, cb_state_t *out) {
    bool r = false;
    if (!s_hub) { memset(out, 0, sizeof *out); return false; }
    LOCKED(r = cb_hub_get(s_hub, port, out));
    return r;
}
bool cb_set_level(int port, int level) { bool r = false; if (s_hub) LOCKED(r = cb_hub_set_level(s_hub, port, level)); return r; }
void cb_scan_and_pair(int port) { if (s_hub) LOCKED(cb_hub_pair(s_hub, port)); }
void cb_forget(int port) { if (s_hub) LOCKED(cb_hub_forget(s_hub, port)); }
bool cb_bind_output(int port, int from, int ch) { bool r = false; if (s_hub) LOCKED(r = cb_hub_bind(s_hub, port, from, ch)); return r; }
bool cb_set_channel(int port, int ch) { bool r = false; if (s_hub) LOCKED(r = cb_hub_set_channel(s_hub, port, ch)); return r; }
int cb_get_channel(int port) { int r = -1; if (s_hub) LOCKED(r = cb_hub_get_channel(s_hub, port)); return r; }
bool cb_set_readonly(int port, bool ro) { bool r = false; if (s_hub) LOCKED(r = cb_hub_set_readonly(s_hub, port, ro)); return r; }
bool cb_is_readonly(int port) { bool r = true; if (s_hub) LOCKED(r = cb_hub_is_readonly(s_hub, port)); return r; }
bool cb_pairing(int port) { bool r = false; if (s_hub) LOCKED(r = cb_hub_pairing(s_hub, port)); return r; }
const char *cb_error(int port) {
    static char out[CB_PORTS][64];
    int i = port - CB_FIRST_PORT;
    if (!s_hub || i < 0 || i >= CB_PORTS) return "";
    LOCKED(strlcpy(out[i], cb_hub_error(s_hub, port), sizeof out[i]));
    return out[i];
}
bool cb_ggs_set_key(int product, const char *key, const char *iv) { bool r = false; if (s_hub) LOCKED(r = cb_hub_set_key(s_hub, product, key, iv)); return r; }
void cb_ggs_clear_keys(void) { if (s_hub) LOCKED(cb_hub_clear_keys(s_hub)); }
bool cb_ggs_has_key(int product) { bool r = false; if (s_hub) LOCKED(r = cb_hub_has_key(s_hub, product)); return r; }
bool cb_console_command(const char *line) { bool r = false; if (s_hub) LOCKED(r = cb_hub_console(s_hub, line)); return r; }
