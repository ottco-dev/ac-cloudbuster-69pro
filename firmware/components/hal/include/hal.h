#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Hardware: siehe ../../../../hardware/HARDWARE.md */
/* Die WLAN-Bibliothek von Espressif hat selbst ein Symbol hal_init (libpp.a),
 * darum heisst unseres beim Linken anders. Im Quelltext bleibt hal_init(). */
#define hal_init fw_hal_init
void hal_init(void);
/* LCD: 44 Byte Bildspeicher. addr 1..44, bit 1..8 wie in lcd_segmente.json */
void lcd_clear(void);
void lcd_set(uint8_t bit, uint8_t addr, bool on);
void lcd_flush(void);
/* true: Bildspeicher merken (Segmenttest), false: gemerkten Stand zurueck und anzeigen */
void lcd_test(bool on);
bool sensor_read(float *temp_c, float *rh);
typedef struct { uint16_t year; uint8_t month, day, hour, min, sec; } hal_time_t;
bool rtc_get(hal_time_t *t);
bool rtc_set(const hal_time_t *t);
/* port 1..4, percent 0..100 (Invertierung macht die HAL) */
void port_pwm(int port, int percent);
/* PWM-Frequenz je Port: 1000 (Vorgabe) oder 5000 Hz; ab 3000 gilt 5000. */
void port_pwm_freq(int port, uint32_t hz);
void buzzer(bool on);
void backlight(int percent);
/* Bitmaske: Bit0=GPIO46 (MODE), Bit1=GPIO2 (UP), Bit2=GPIO4 (SET), Bit3=GPIO1 (DOWN),
 * Bit4=GPIO44 (PORT, zugleich UART0-RX der Konsole); 1 = gedrueckt */
uint8_t keys_read(void);
