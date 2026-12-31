/* Anbindung der portablen Port-Logik an den ESP32-S3.
 * Datenleitungen GPIO15..18, Erkennung ADC1 Kanal 4..7 (GPIO5..8),
 * Leistung ueber hal port_pwm(). */
#include "ports.h"
#include "port_logic.h"
#include "hal.h"

#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define NPORTS 4

typedef struct { uint32_t t_us; uint8_t port, level; } edge_t;

static const gpio_num_t DATA_PIN[NPORTS] = {
    GPIO_NUM_15, GPIO_NUM_16, GPIO_NUM_17, GPIO_NUM_18 };
static const adc_channel_t ADC_CH[NPORTS] = {
    ADC_CHANNEL_4, ADC_CHANNEL_5, ADC_CHANNEL_6, ADC_CHANNEL_7 };

static fg_port_t s_port[NPORTS];
static fg_line_t s_applied[NPORTS];
static int s_duty[NPORTS];
static uint16_t s_hz[NPORTS];
static QueueHandle_t s_edges;
static SemaphoreHandle_t s_lock;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;

static void IRAM_ATTR edge_isr(void *arg)
{
    int i = (int)arg;
    edge_t e = {
        .t_us = (uint32_t)esp_timer_get_time(),
        .port = (uint8_t)i,
        .level = (uint8_t)gpio_get_level(DATA_PIN[i]),
    };
    BaseType_t woke = pdFALSE;
    xQueueSendFromISR(s_edges, &e, &woke);
    if (woke) portYIELD_FROM_ISR();
}

/* Leitung an den Zustand der Logik angleichen (Lock gehalten). */
static void apply_line(int i)
{
    fg_port_t *p = &s_port[i];
    gpio_num_t pin = DATA_PIN[i];
    if (p->mode != s_applied[i]) {
        if (p->mode == FG_LINE_LISTEN) {
            gpio_set_direction(pin, GPIO_MODE_INPUT);
            gpio_intr_enable(pin);
            fg_rx_reset(&p->rx);
        } else {
            gpio_intr_disable(pin);
            gpio_set_level(pin, p->mode == FG_LINE_TX);
            gpio_set_direction(pin, GPIO_MODE_OUTPUT);
        }
        s_applied[i] = p->mode;
    }
    if (p->mode == FG_LINE_TX) gpio_set_level(pin, p->tx.line);
}

static void apply_power(int i)
{
    uint16_t hz = s_port[i].present ? fg_pwm_hz(s_port[i].ohm) : 1000;
    if (hz != s_hz[i]) {
        s_hz[i] = hz;
        port_pwm_freq(i + 1, hz);
    }
    int duty = fg_port_duty(&s_port[i]);
    if (duty != s_duty[i]) {
        s_duty[i] = duty;
        port_pwm(i + 1, duty);
    }
}

static void tx_timer(void *arg)
{
    (void)arg;
    /* warten statt auslassen: ein verpasster Schritt verfaelscht die Pulsbreite */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < NPORTS; i++) {
        if (s_port[i].mode != FG_LINE_TX) continue;
        fg_port_tx_tick(&s_port[i]);
        apply_line(i);
    }
    xSemaphoreGive(s_lock);
}

static int raw_to_mv(uint16_t raw, void *ctx)
{
    (void)ctx;
    int mv = 0;
    if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) return mv;
    return raw * 3100 / 4095;            /* grobe Naeherung ohne eFuse-Kalibrierung */
}

static void port_task(void *arg)
{
    (void)arg;
    int adc_port = 0;
    int64_t next = esp_timer_get_time() + 10000;
    for (;;) {
        int64_t left = next - esp_timer_get_time();
        edge_t e;
        if (left > 0 &&
            xQueueReceive(s_edges, &e,
                          (TickType_t)((left * configTICK_RATE_HZ + 999999) / 1000000)) == pdTRUE) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            fg_port_edge(&s_port[e.port], e.level, e.t_us);
            xSemaphoreGive(s_lock);
            continue;
        }
        if (esp_timer_get_time() < next) continue;
        next += 10000;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < NPORTS; i++) {
            fg_port_tick10(&s_port[i]);
            apply_line(i);
        }
        /* ein Messwert je 10 ms, 8 je Port, dann der naechste */
        for (int k = 0; k < NPORTS && !fg_port_wants_adc(&s_port[adc_port]); k++)
            adc_port = (adc_port + 1) % NPORTS;
        int raw;
        if (fg_port_wants_adc(&s_port[adc_port]) &&
            adc_oneshot_read(s_adc, ADC_CH[adc_port], &raw) == ESP_OK &&
            fg_port_adc(&s_port[adc_port], (uint16_t)raw, raw_to_mv, NULL))
            adc_port = (adc_port + 1) % NPORTS;
        for (int i = 0; i < NPORTS; i++) apply_power(i);
        xSemaphoreGive(s_lock);
    }
}

void ports_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_edges = xQueueCreate(128, sizeof(edge_t));
    configASSERT(s_lock && s_edges);

    adc_oneshot_unit_init_cfg_t unit = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &s_adc));
    adc_oneshot_chan_cfg_t ch = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    for (int i = 0; i < NPORTS; i++)
        ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, ADC_CH[i], &ch));
    adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    if (adc_cali_create_scheme_curve_fitting(&cal, &s_cali) != ESP_OK) s_cali = NULL;

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_ERR_INVALID_STATE) ESP_ERROR_CHECK(err);
    for (int i = 0; i < NPORTS; i++) {
        fg_port_init(&s_port[i]);
        s_applied[i] = FG_LINE_LISTEN;
        s_duty[i] = 0;
        port_pwm(i + 1, 0);
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << DATA_PIN[i],
            .mode = GPIO_MODE_INPUT,
            .intr_type = GPIO_INTR_ANYEDGE,
        };
        ESP_ERROR_CHECK(gpio_config(&io));
        ESP_ERROR_CHECK(gpio_isr_handler_add(DATA_PIN[i], edge_isr, (void *)i));
    }

    const esp_timer_create_args_t args = { .callback = tx_timer, .name = "port_tx" };
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 500));
    configASSERT(xTaskCreate(port_task, "ports", 4096, NULL, 10, NULL) == pdPASS);
}

void ports_poll(void) {}

static bool valid(int port) { return port >= 1 && port <= NPORTS && s_lock; }

bool ports_get(int port, port_state_t *out)
{
    if (!valid(port) || !out) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const fg_port_t *p = &s_port[port - 1];
    *out = (port_state_t){ .present = p->present, .type = p->code, .level = p->level };
    xSemaphoreGive(s_lock);
    return true;
}

bool ports_get_info(int port, port_info_t *out)
{
    if (!valid(port) || !out) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const fg_port_t *p = &s_port[port - 1];
    *out = (port_info_t){
        .smart = p->smart,
        .ohm = p->ohm,
        .fault = p->fault_a ? p->fault_a : p->fault_b,
        .pwm_hz = p->present ? fg_pwm_hz(p->ohm) : 0,
    };
    xSemaphoreGive(s_lock);
    return true;
}

bool ports_set_level(int port, int level)
{
    if (!valid(port)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = fg_port_set_level(&s_port[port - 1], level);
    if (ok) apply_power(port - 1);
    xSemaphoreGive(s_lock);
    return ok;
}
