/* Serielle Konsole: Segmente ausmessen, WLAN eintragen, Hardware pruefen. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_console.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "linenoise/linenoise.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "app.h"
#include "cloudbuster.h"
#include "hal.h"

#define SEG_COUNT (44 * 8)

static int s_seg;       /* 0..351: (addr-1)*8 + (bit-1) */

/* Zeilen mit Passwort oder Schluessel sofort aus der Eingabe-History verdraengen
 * (die History fasst nur einen Eintrag). */
static void forget_line(void)
{
    linenoiseHistoryAdd("help");
}

static void seg_show(void)
{
    const int addr = s_seg / 8 + 1, bit = s_seg % 8 + 1;
    lcd_clear();
    lcd_set(bit, addr, true);
    lcd_flush();
    printf("Segment [bit %d, addr %d]\n", bit, addr);
}

static void test_mode_enter(void)
{
    if (!g_display_test) {
        g_display_test = true;
        vTaskDelay(pdMS_TO_TICKS(100));     /* laufendes ui_tick abwarten */
        lcd_test(true);
        printf("Testmodus: Bedienung und Automatik stehen bis \"seg exit\"\n");
        backlight(100);
    }
}

static int cmd_seg(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "exit") == 0) {
        lcd_test(false);
        g_display_test = false;
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "all") == 0) {
        test_mode_enter();
        for (int i = 0; i < SEG_COUNT; i++) {
            lcd_set(i % 8 + 1, i / 8 + 1, true);
        }
        lcd_flush();
        return 0;
    }
    if (argc == 2 && (strcmp(argv[1], "n") == 0 || strcmp(argv[1], "p") == 0)) {
        test_mode_enter();
        s_seg = (s_seg + (argv[1][0] == 'n' ? 1 : SEG_COUNT - 1)) % SEG_COUNT;
        seg_show();
        return 0;
    }
    if (argc == 3) {
        const int bit = atoi(argv[1]), addr = atoi(argv[2]);
        if (bit >= 1 && bit <= 8 && addr >= 1 && addr <= 44) {
            test_mode_enter();
            s_seg = (addr - 1) * 8 + bit - 1;
            seg_show();
            return 0;
        }
    }
    printf("seg <bit 1..8> <addr 1..44> | seg n | seg p | seg all | seg exit\n");
    return 1;
}

/* Speichert im NVS des WLAN-Treibers, also dort, wo auch das Original liest. */
static int cmd_wifi(int argc, char **argv)
{
    if (argc > 2) {
        forget_line();
    }
    wifi_config_t wc = {0};
    esp_err_t err = esp_wifi_get_config(WIFI_IF_STA, &wc);
    if (err != ESP_OK) {
        printf("WLAN nicht bereit: %s\n", esp_err_to_name(err));
        return 1;
    }
    if (argc == 1) {
        wifi_ap_record_t ap;
        printf("SSID: %.32s\n", wc.sta.ssid[0] ? (const char *)wc.sta.ssid : "(keine)");
        printf("Verbunden: %s\n", esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? "ja" : "nein");
        return 0;
    }
    if (argc > 3 || strlen(argv[1]) > sizeof wc.sta.ssid ||
        (argc == 3 && strlen(argv[2]) >= sizeof wc.sta.password)) {
        printf("wifi [<ssid> [<passwort>]]  (mit Leerzeichen in Anfuehrungszeichen)\n");
        return 1;
    }
    memset(&wc, 0, sizeof wc);
    memcpy(wc.sta.ssid, argv[1], strlen(argv[1]));
    if (argc == 3) {
        memcpy(wc.sta.password, argv[2], strlen(argv[2]));
    }
    err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err == ESP_OK) {
        err = esp_wifi_start();             /* noetig, wenn beim Start keine SSID da war */
    }
    if (err == ESP_OK) {
        esp_wifi_disconnect();              /* net verbindet danach selbst neu */
    }
    printf("%s\n", err == ESP_OK ? "gespeichert" : esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static int cmd_hw(int argc, char **argv)
{
    float t, rh;
    hal_time_t now;
    if (sensor_read(&t, &rh)) {
        printf("Fuehler: %.2f C, %.1f %%\n", t, rh);
    } else {
        printf("Fuehler: keine Antwort\n");
    }
    if (rtc_get(&now)) {
        printf("Uhr: %04u-%02u-%02u %02u:%02u:%02u\n",
               now.year, now.month, now.day, now.hour, now.min, now.sec);
    } else {
        printf("Uhr: ungueltig\n");
    }
    printf("Tasten: 0x%x (Bit0=MODE/46, 1=UP/2, 2=SET/4, 3=DOWN/1, 4=PORT/44)\n", keys_read());
    return 0;
}

static int cmd_rtc(int argc, char **argv)
{
    unsigned y, mo, d, h, mi, s;
    if (argc == 3 && sscanf(argv[1], "%u-%u-%u", &y, &mo, &d) == 3 &&
        sscanf(argv[2], "%u:%u:%u", &h, &mi, &s) == 3 &&
        y <= 2099 && mo <= 12 && d <= 31 && h < 24 && mi < 60 && s < 60) {
        const hal_time_t t = {y, mo, d, h, mi, s};
        if (rtc_set(&t)) {
            return 0;
        }
    }
    printf("rtc JJJJ-MM-TT HH:MM:SS\n");
    return 1;
}

static int cmd_beep(int argc, char **argv)
{
    buzzer(true);
    vTaskDelay(pdMS_TO_TICKS(100));
    buzzer(false);
    return 0;
}

static int cmd_bl(int argc, char **argv)
{
    if (argc != 2) {
        printf("bl <0..100>\n");
        return 1;
    }
    backlight(atoi(argv[1]));
    return 0;
}

/* Spider-Farmer-Schluessel; Auswertung in der Cloudbuster-Komponente. */
static int cmd_ggskey(int argc, char **argv)
{
    char line[128] = "";
    forget_line();
    for (int i = 0; i < argc; i++) {
        if (i) {
            strlcat(line, " ", sizeof line);
        }
        if (strlcat(line, argv[i], sizeof line) >= sizeof line) {
            break;
        }
    }
    const bool ok = cb_console_command(line);
    memset(line, 0, sizeof line);
    printf("%s\n", ok ? "ok" : "ggskey <1002|1003> <key> <iv> | ggskey clear");
    return ok ? 0 : 1;
}

/* Das Starten selbst passiert in der Hauptschleife (web.h: gleiche Task wie web_tick). */
static int cmd_setup(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "stop") == 0) {
        g_setup_request = -1;
    } else {
        g_setup_request = 1;
    }
    return 0;
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    cfg.prompt = "ac69>";
    cfg.task_stack_size = 6144;
    cfg.max_history_len = 1;

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    const esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_usb_serial_jtag(&dev, &cfg, &repl);
#else
    const esp_console_dev_uart_config_t dev = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_uart(&dev, &cfg, &repl);
#endif
    if (err != ESP_OK) {
        ESP_LOGE("console", "%s", esp_err_to_name(err));
        return;
    }

    static const esp_console_cmd_t cmds[] = {
        {.command = "seg", .help = "Einzelne LCD-Segmente: seg <bit> <addr> | n | p | all | exit", .func = cmd_seg},
        {.command = "wifi", .help = "WLAN anzeigen oder setzen: wifi [<ssid> [<passwort>]]", .func = cmd_wifi},
        {.command = "ggskey", .help = "Spider-Farmer-Schluessel: ggskey <1002|1003> <key> <iv> | clear", .func = cmd_ggskey},
        {.command = "setup", .help = "Einrichtungs-WLAN starten: setup | setup stop", .func = cmd_setup},
        {.command = "hw", .help = "Fuehler, Uhr, Tasten anzeigen", .func = cmd_hw},
        {.command = "rtc", .help = "Uhr stellen: rtc JJJJ-MM-TT HH:MM:SS", .func = cmd_rtc},
        {.command = "beep", .help = "Summer kurz an", .func = cmd_beep},
        {.command = "bl", .help = "Hintergrundlicht 0..100", .func = cmd_bl},
    };
    esp_console_register_help_command();
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
