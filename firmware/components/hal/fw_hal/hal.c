/*
 * Hardwarezugriff, nachgebaut nach dem Original 3.2.56 (code/hersteller_app.c).
 * Die FUN_-Adressen nennen die jeweilige Vorlage.
 */
#include "hal.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/gpio_periph.h"
#include "soc/io_mux_reg.h"

static const char *TAG = "hal";

#define PIN_LCD_CS   35
#define PIN_LCD_CLK  45
#define PIN_LCD_DATA 48
#define PIN_SHT_SCL  21
#define PIN_SHT_SDA  14
#define PIN_RTC_SCL  36
#define PIN_RTC_SDA  37
#define PIN_BUZZER   9
#define PIN_LIGHT    38
#define PIN_AUX      47   /* Zweck unbekannt; das Original gibt dauerhaft 64 kHz, 50 % aus */

/* ------------------------------------------------------------------ LCD */

#define LCD_BYTES 44

static uint8_t s_fb[LCD_BYTES];
static uint8_t s_shown[LCD_BYTES];
static bool s_shown_valid;
static int64_t s_shown_at;
static SemaphoreHandle_t s_lcd_lock;

/* Alle drei Leitungen sind invertiert: CS=1 ist aktiv, der Chip uebernimmt das
 * Bit bei der fallenden Flanke am GPIO, DATA=0 bedeutet 1. (FUN_4202cdec) */
static void lcd_bits(uint8_t value, int count)
{
    for (int i = 0; i < count; i++) {
        gpio_set_level(PIN_LCD_CLK, 1);
        gpio_set_level(PIN_LCD_DATA, (value & 0x80) ? 0 : 1);
        value <<= 1;
        esp_rom_delay_us(10);
        gpio_set_level(PIN_LCD_CLK, 0);
        esp_rom_delay_us(10);
    }
}

static void lcd_command(uint8_t cmd)        /* FUN_4202ce44 */
{
    gpio_set_level(PIN_LCD_CS, 1);
    esp_rom_delay_us(5);
    lcd_bits(0x80, 4);                       /* 100 + fuehrendes 0-Bit */
    lcd_bits(cmd, 8);
    gpio_set_level(PIN_LCD_CS, 0);
    esp_rom_delay_us(5);
    gpio_set_level(PIN_LCD_DATA, 0);
}

static void lcd_write_all(const uint8_t *data)   /* FUN_4202ce78, Adresse 0 */
{
    gpio_set_level(PIN_LCD_CS, 1);
    esp_rom_delay_us(100);
    lcd_bits(0xA0, 3);                       /* 101 */
    lcd_bits(0x00, 7);
    for (int i = 0; i < LCD_BYTES; i++) {
        lcd_bits(data[i], 8);
    }
    gpio_set_level(PIN_LCD_CS, 0);
}

static void lcd_init(void)                  /* FUN_4202cec4 */
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_LCD_CS) | (1ULL << PIN_LCD_CLK) | (1ULL << PIN_LCD_DATA),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    gpio_set_level(PIN_LCD_CS, 0);
    gpio_set_level(PIN_LCD_CLK, 0);
    gpio_set_level(PIN_LCD_DATA, 0);
    esp_rom_delay_us(100);
    lcd_command(0x38);
    lcd_command(0x02);
    lcd_command(0x06);
    esp_rom_delay_us(100);
    memset(s_fb, 0, sizeof s_fb);
    lcd_write_all(s_fb);
}

void lcd_clear(void)
{
    xSemaphoreTake(s_lcd_lock, portMAX_DELAY);
    memset(s_fb, 0, sizeof s_fb);
    xSemaphoreGive(s_lcd_lock);
}

void lcd_set(uint8_t bit, uint8_t addr, bool on)
{
    if (bit < 1 || bit > 8 || addr < 1 || addr > LCD_BYTES) {
        return;
    }
    const int index = LCD_BYTES - addr;      /* 43 - (addr - 1), wie FUN_4202c90c */
    const uint8_t mask = 1u << (bit - 1);
    xSemaphoreTake(s_lcd_lock, portMAX_DELAY);
    if (on) {
        s_fb[index] |= mask;
    } else {
        s_fb[index] &= ~mask;
    }
    xSemaphoreGive(s_lcd_lock);
}

void lcd_flush(void)
{
    xSemaphoreTake(s_lcd_lock, portMAX_DELAY);
    const int64_t now = esp_timer_get_time();
    /* Uebertragung dauert rund 8 ms: nur bei Aenderung, sonst einmal je Sekunde */
    if (!s_shown_valid || now - s_shown_at >= 1000000 || memcmp(s_fb, s_shown, LCD_BYTES) != 0) {
        memcpy(s_shown, s_fb, LCD_BYTES);
        lcd_write_all(s_shown);
        s_shown_valid = true;
        s_shown_at = now;
    }
    xSemaphoreGive(s_lcd_lock);
}

void lcd_test(bool on)
{
    static uint8_t saved[LCD_BYTES];
    static bool active;
    if (on == active) {
        return;
    }
    active = on;
    xSemaphoreTake(s_lcd_lock, portMAX_DELAY);
    if (on) {
        memcpy(saved, s_fb, LCD_BYTES);
    } else {
        memcpy(s_fb, saved, LCD_BYTES);
    }
    xSemaphoreGive(s_lcd_lock);
    if (!on) {
        lcd_flush();
    }
}

/* ------------------------------------------------------------ Klimafuehler */

#define SHT_ADDR 0x44
#define SHT_HALF_US 5

typedef enum { SHT_NONE, SHT_3X, SHT_4X } sht_type_t;

static sht_type_t s_sht;
static SemaphoreHandle_t s_sht_lock;
static float s_temp, s_rh;
static bool s_climate_ok;
static int64_t s_climate_at = INT64_MIN / 2;

static void sda(int v) { gpio_set_level(PIN_SHT_SDA, v); esp_rom_delay_us(SHT_HALF_US); }
static void scl(int v) { gpio_set_level(PIN_SHT_SCL, v); esp_rom_delay_us(SHT_HALF_US); }

static void i2c_start(void) { sda(1); scl(1); sda(0); scl(0); }
static void i2c_stop(void)  { sda(0); scl(1); sda(1); }

static bool i2c_write(uint8_t byte)
{
    for (int i = 0; i < 8; i++, byte <<= 1) {
        sda((byte & 0x80) != 0);
        scl(1);
        scl(0);
    }
    sda(1);                                  /* freigeben, Fuehler quittiert */
    scl(1);
    const bool ack = gpio_get_level(PIN_SHT_SDA) == 0;
    scl(0);
    return ack;
}

static uint8_t i2c_read(bool ack)
{
    uint8_t byte = 0;
    sda(1);
    for (int i = 0; i < 8; i++) {
        scl(1);
        byte = (byte << 1) | gpio_get_level(PIN_SHT_SDA);
        scl(0);
    }
    sda(!ack);
    scl(1);
    scl(0);
    sda(1);
    return byte;
}

static bool sht_send(const uint8_t *cmd, int len)
{
    i2c_start();
    bool ok = i2c_write(SHT_ADDR << 1);
    for (int i = 0; ok && i < len; i++) {
        ok = i2c_write(cmd[i]);
    }
    i2c_stop();
    return ok;
}

static uint8_t sht_crc(const uint8_t *d)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < 2; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

/* zwei Worte mit je einer Pruefsumme */
static bool sht_recv(uint16_t *a, uint16_t *b)
{
    uint8_t d[6];
    i2c_start();
    if (!i2c_write((SHT_ADDR << 1) | 1)) {
        i2c_stop();
        return false;
    }
    for (int i = 0; i < 6; i++) {
        d[i] = i2c_read(i < 5);
    }
    i2c_stop();
    if (sht_crc(d) != d[2] || sht_crc(d + 3) != d[5]) {
        return false;
    }
    *a = (d[0] << 8) | d[1];
    *b = (d[3] << 8) | d[4];
    return true;
}

/* Erkennung wie FUN_4203592c: erst SHT3x (Seriennummer 0x3780), dann SHT4x */
static sht_type_t sht_detect(void)
{
    static const uint8_t reset3[] = {0x30, 0xA2}, serial3[] = {0x37, 0x80};
    static const uint8_t reset4[] = {0x94}, serial4[] = {0x89};
    uint16_t a, b;

    if (sht_send(reset3, 2)) {
        vTaskDelay(pdMS_TO_TICKS(5));
        if (sht_send(serial3, 2)) {
            vTaskDelay(pdMS_TO_TICKS(2));
            if (sht_recv(&a, &b)) {
                return SHT_3X;
            }
        }
    }
    if (sht_send(reset4, 1)) {
        vTaskDelay(pdMS_TO_TICKS(5));
        if (sht_send(serial4, 1)) {
            vTaskDelay(pdMS_TO_TICKS(2));
            if (sht_recv(&a, &b)) {
                return SHT_4X;
            }
        }
    }
    return SHT_NONE;
}

static bool sht_measure(float *t, float *rh)
{
    static const uint8_t single3[] = {0x24, 0x00}, single4[] = {0xFD};
    uint16_t rt, rr;

    if (s_sht == SHT_NONE) {
        s_sht = sht_detect();
        if (s_sht == SHT_NONE) {
            return false;
        }
    }
    const bool sent = s_sht == SHT_3X ? sht_send(single3, 2) : sht_send(single4, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!sent || !sht_recv(&rt, &rr)) {
        s_sht = SHT_NONE;
        return false;
    }
    *t = -45.0f + 175.0f * rt / 65535.0f;
    float h = s_sht == SHT_3X ? 100.0f * rr / 65535.0f : -6.0f + 125.0f * rr / 65535.0f;
    *rh = h < 0 ? 0 : h > 100 ? 100 : h;
    return true;
}

bool sensor_read(float *temp_c, float *rh)
{
    xSemaphoreTake(s_sht_lock, portMAX_DELAY);
    if (esp_timer_get_time() - s_climate_at >= 1000000) {   /* hoechstens 1x je Sekunde messen */
        s_climate_ok = sht_measure(&s_temp, &s_rh);
        s_climate_at = esp_timer_get_time();
    }
    const bool ok = s_climate_ok;
    if (ok && temp_c) *temp_c = s_temp;
    if (ok && rh) *rh = s_rh;
    xSemaphoreGive(s_sht_lock);
    return ok;
}

static void sht_init(void)
{
    const gpio_config_t clk = {.pin_bit_mask = 1ULL << PIN_SHT_SCL, .mode = GPIO_MODE_OUTPUT};
    const gpio_config_t dat = {
        .pin_bit_mask = 1ULL << PIN_SHT_SDA,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_set_level(PIN_SHT_SCL, 1);
    gpio_set_level(PIN_SHT_SDA, 1);
    ESP_ERROR_CHECK(gpio_config(&clk));
    ESP_ERROR_CHECK(gpio_config(&dat));
}

/* ------------------------------------------------------------------- Uhr */

static i2c_master_dev_handle_t s_rtc;

static uint8_t from_bcd(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
static uint8_t to_bcd(uint8_t v)   { return ((v / 10) << 4) | (v % 10); }

static void rtc_init(void)
{
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = PIN_RTC_SDA,
        .scl_io_num = PIN_RTC_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x51,              /* 0xA2 als 8-Bit-Schreibadresse */
        .scl_speed_hz = 100000,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK ||
        i2c_master_bus_add_device(bus, &dev_cfg, &s_rtc) != ESP_OK) {
        ESP_LOGE(TAG, "RTC: I2C nicht verfuegbar");
        s_rtc = NULL;
        return;
    }
    /* Steuerregister 0, 1 und CLKOUT (0x0D) auf 0, wie FUN_420365a4 */
    static const uint8_t regs[] = {0x00, 0x01, 0x0D};
    for (int i = 0; i < 3; i++) {
        const uint8_t w[2] = {regs[i], 0};
        if (i2c_master_transmit(s_rtc, w, 2, 50) != ESP_OK) {
            ESP_LOGW(TAG, "RTC antwortet nicht");
            break;
        }
    }
}

bool rtc_get(hal_time_t *t)
{
    const uint8_t reg = 2;
    uint8_t d[7];
    if (!t || !s_rtc || i2c_master_transmit_receive(s_rtc, &reg, 1, d, sizeof d, 50) != ESP_OK) {
        return false;
    }
    if (d[0] & 0x80) {                       /* VL: Spannung war weg, Zeit ungueltig */
        return false;
    }
    t->sec = from_bcd(d[0] & 0x7F);
    t->min = from_bcd(d[1] & 0x7F);
    t->hour = from_bcd(d[2] & 0x3F);
    t->day = from_bcd(d[3] & 0x3F);
    t->month = from_bcd(d[5] & 0x1F);
    t->year = 2000 + from_bcd(d[6]);
    return t->sec < 60 && t->min < 60 && t->hour < 24 &&
           t->day >= 1 && t->day <= 31 && t->month >= 1 && t->month <= 12;
}

bool rtc_set(const hal_time_t *t)
{
    if (!t || !s_rtc || t->year < 2000 || t->year > 2099 || t->month < 1 || t->month > 12 ||
        t->day < 1 || t->day > 31 || t->hour > 23 || t->min > 59 || t->sec > 59) {
        return false;
    }
    /* Wochentag nach Sakamoto, 0 = Sonntag */
    static const uint8_t off[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    const int y = t->year - (t->month < 3);
    const uint8_t wday = (y + y / 4 - y / 100 + y / 400 + off[t->month - 1] + t->day) % 7;
    const uint8_t w[8] = {
        2, to_bcd(t->sec), to_bcd(t->min), to_bcd(t->hour), to_bcd(t->day),
        wday, to_bcd(t->month), to_bcd(t->year - 2000),
    };
    return i2c_master_transmit(s_rtc, w, sizeof w, 50) == ESP_OK;
}

/* ------------------------------------------------- PWM, Summer, Licht */

#define DUTY_FULL 1024      /* 10 Bit */
#define CH_LIGHT  LEDC_CHANNEL_5
#define CH_BUZZER LEDC_CHANNEL_6
#define CH_AUX    LEDC_CHANNEL_7

static const struct { int gpio; ledc_channel_t ch; } s_port_pwm[4] = {
    {10, LEDC_CHANNEL_3}, {11, LEDC_CHANNEL_2}, {12, LEDC_CHANNEL_1}, {13, LEDC_CHANNEL_0},
};

static void pwm_timer(ledc_timer_t timer, uint32_t hz)
{
    const ledc_timer_config_t cfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = timer,
        .freq_hz = hz,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&cfg));
}

static void pwm_channel(int gpio, ledc_channel_t ch, ledc_timer_t timer, uint32_t duty)
{
    const ledc_channel_config_t cfg = {
        .gpio_num = gpio,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = ch,
        .timer_sel = timer,
        .duty = duty,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&cfg));
}

static void pwm_duty(ledc_channel_t ch, uint32_t duty)
{
    ledc_set_duty_and_update(LEDC_LOW_SPEED_MODE, ch, duty, 0);
}

static int clamp_percent(int p) { return p < 0 ? 0 : p > 100 ? 100 : p; }

static void pwm_init(void)                  /* FUN_4202fed8 */
{
    pwm_timer(LEDC_TIMER_0, 1000);           /* Ports 1-4 */
    pwm_timer(LEDC_TIMER_1, 5000);           /* Ports mit 5-kHz-Geraet */
    pwm_timer(LEDC_TIMER_2, 4000);           /* Summer und Licht */
    pwm_timer(LEDC_TIMER_3, 64000);          /* GPIO47 */
    for (int i = 0; i < 4; i++) {
        pwm_channel(s_port_pwm[i].gpio, s_port_pwm[i].ch, LEDC_TIMER_0, DUTY_FULL);  /* aus */
    }
    pwm_channel(PIN_AUX, CH_AUX, LEDC_TIMER_3, DUTY_FULL / 2);
    pwm_channel(PIN_BUZZER, CH_BUZZER, LEDC_TIMER_2, 0);
    pwm_channel(PIN_LIGHT, CH_LIGHT, LEDC_TIMER_2, 0);
    ESP_ERROR_CHECK(ledc_fade_func_install(0));   /* noetig fuer ledc_set_duty_and_update */
}

void port_pwm(int port, int percent)        /* FUN_42030084, invertiert */
{
    if (port < 1 || port > 4) {
        return;
    }
    pwm_duty(s_port_pwm[port - 1].ch, (100 - clamp_percent(percent)) * DUTY_FULL / 100);
}

void port_pwm_freq(int port, uint32_t hz)   /* FUN_4202ff3c / FUN_4202ff50 */
{
    if (port < 1 || port > 4) {
        return;
    }
    ledc_bind_channel_timer(LEDC_LOW_SPEED_MODE, s_port_pwm[port - 1].ch,
                            hz >= 3000 ? LEDC_TIMER_1 : LEDC_TIMER_0);
}

void buzzer(bool on)
{
    pwm_duty(CH_BUZZER, on ? DUTY_FULL / 2 : 0);
}

void backlight(int percent)
{
    pwm_duty(CH_LIGHT, clamp_percent(percent) * DUTY_FULL / 100);
}

/* ----------------------------------------------------------------- Tasten */

static const int s_keys[5] = {46, 2, 4, 1, 44};

static void keys_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << 46) | (1ULL << 2) | (1ULL << 4) | (1ULL << 1),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    /* GPIO44 ist auch UART0-RX: kein gpio_config, das wuerde die Konsole abhaengen.
     * Nur Pull-up und Eingang einschalten, dann ist der Pegel nebenbei lesbar. */
    ESP_ERROR_CHECK(gpio_pullup_en(GPIO_NUM_44));
    PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[44]);
}

uint8_t keys_read(void)
{
    uint8_t mask = 0;
    for (int i = 0; i < 5; i++) {
        if (gpio_get_level(s_keys[i]) == 0) {
            mask |= 1u << i;
        }
    }
    return mask;
}

void hal_init(void)
{
    s_lcd_lock = xSemaphoreCreateMutex();
    s_sht_lock = xSemaphoreCreateMutex();
    configASSERT(s_lcd_lock && s_sht_lock);

    pwm_init();         /* zuerst: Ports sicher aus */
    keys_init();
    lcd_init();
    sht_init();
    rtc_init();
}
