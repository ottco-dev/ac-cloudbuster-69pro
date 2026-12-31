# Hardware des 69 Pro, aus der Firmware 3.2.56 gelesen

ESP32-S3, 16 MB Flash. „Sicher“ = steht so im Code. „Vermutet“ = gedeutet, am Gerät zu prüfen.

| Funktion | GPIO | Details | Stand |
|---|---|---|---|
| LCD CS / CLK / DATA | 35 / 45 / 48 | Segment-LCD, HT162x-Protokoll, Signale invertiert, 44 Byte Bildspeicher, Kommandos `100`+8 Bit, Daten `101`+7 Bit Adresse | sicher (Chiptyp vermutet) |
| Fühler SCL / SDA | 21 / 14 | Software-I2C, Adresse 0x44, Sensirion SHT3x (Befehle 0x2400er/0x30A2) oder SHT4x (0x94/0xFD) | sicher |
| Uhr SCL / SDA | 36 / 37 | I2C1, 100 kHz, Adresse 0xA2, Register ab 2, 7 Byte BCD (PCF8563-Art) | sicher (Chiptyp vermutet) |
| Port 1–4 Leistung (PWM) | 10, 11, 12, 13 | LEDC Kanal 3, 2, 1, 0, 10 Bit, **invertiert** (0 % = 1024) | sicher |
| Port 1–4 Datenleitung | 15, 16, 17, 18 | Pulsweiten-Protokoll zu „smarten“ Geräten, Interrupt + 500-µs-Timer | sicher, Protokoll offen |
| Port 1–4 Erkennung (ADC1) | 5–8 | Kanäle 4–7, je 8 Messungen; gültig ab 410 bis 3887 | sicher, Zuordnung zu Gerätearten offen |
| Summer | 9 | LEDC Kanal 6, an = 50 % | sicher |
| Hintergrundlicht | 38 | LEDC Kanal 5, Stufen 0/10/40/100 % | vermutet |
| Tasten | 46, 2, 4, 1 (evtl. 44) | low = gedrückt | Pins sicher, Beschriftung offen |
| unbekannt | 47 | LEDC Kanal 7 | offen |

## Display
`lcd_segmente.json` enthält, welche Bits jede Zifferngruppe und jedes Symbol setzt, und die 7-Segment-Schrift. Die Schlüssel sind Funktionsadressen. **Wo** eine Gruppe auf dem Glas liegt, steht nicht im Code: dafür einmal Segment für Segment am Gerät einschalten und zuschauen.

## Noch offen
1. Lage der Segmente auf dem Display (Prüfprogramm am Gerät)
2. Protokoll auf den Datenleitungen 15–18 (`fg_…` in hersteller_app.c, `FUN_4201fec8`, `FUN_420204d8`)
3. Welcher ADC-Wert welche Geräteart ist, und wie alte Geräte ohne Datenleitung geschaltet werden
4. Tastenbeschriftung
