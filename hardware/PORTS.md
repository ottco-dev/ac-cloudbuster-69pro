# Ports 1-4 des 69 Pro (aus Firmware 3.2.56 gelesen)

Sicherheit: **A** = so im Code gelesen; **B** = aus dem Code gedeutet; **C** = Vermutung.
Nichts davon ist am Geraet gemessen. "Pegel" meint den Pegel am ESP32-Pin; ob dazwischen
ein Treiber invertiert, ist unbekannt (C: nein, da Senden und Empfangen dieselbe Polaritaet nutzen).

## Pins

| Port | Leistung (PWM) | Daten | Erkennung | Stand |
|---|---|---|---|---|
| 1 | GPIO10, LEDC Kanal 3 | GPIO15 | GPIO5 = ADC1 Kanal 4 | A |
| 2 | GPIO11, LEDC Kanal 2 | GPIO16 | GPIO6 = ADC1 Kanal 5 | A |
| 3 | GPIO12, LEDC Kanal 1 | GPIO17 | GPIO7 = ADC1 Kanal 6 | A |
| 4 | GPIO13, LEDC Kanal 0 | GPIO18 | GPIO8 = ADC1 Kanal 7 | A |

## Leistung

| Aussage | Stand |
|---|---|
| 10 Bit, invertiert: Duty = (100 - Prozent) * 1024 / 100 (0 % = Pin dauerhaft high) | A |
| Stufe 0..10 = 0, 22, 30, 38, 47, 55, 63, 71, 80, 88, 100 % | A |
| Klasse 1 (3,3 kOhm bzw. Meldung 400) laeuft auf Stufe 0 mit 13 % | A |
| Klasse 8 (15,8 kOhm): Pin als normaler GPIO, low = ein, nur ein/aus | A |
| PWM 1 kHz bei Kennwert bis 3999, sonst 5 kHz; die App kann 1000/5000 erzwingen | A |
| Beim Ziehen wird der Ausgang abgeschaltet | A |

`ports.c` stellt die Frequenz aus der Messung ueber `port_pwm_freq()` (hal.h) ein. Das Erzwingen
von 1000/5000 Hz durch die App gibt es nicht.

## Erkennung alter Geraete (ADC)

| Aussage | Stand |
|---|---|
| 12 Bit, 11/12 dB, eFuse-Kalibrierung auf mV | A |
| Alle 10 ms ein Messwert, 8 je Port, dann naechster Port | A |
| Fenster: erster/letzter Wert ausserhalb 10..4090 verwirft alles; sortieren; Werte 3-6 mitteln; "unruhige" Fenster zaehlen als leer | A |
| Gueltig: Rohwert 410..3889 (HARDWARE.md nennt 3887; der Code rechnet 410 + 3479) | A |
| Kennwert R = mV * 10000 / (3300 - mV) | A |
| Physisch: Widerstand im Stecker gegen Masse, 10 kOhm Pull-up an 3,3 V | C |
| Eingesteckt nach 3 guten Fenstern, gezogen nach 5 schlechten | A |
| Anderer Wert bei vorhandenem Geraet muss sich bestaetigen, dann ab- und neu anmelden | A |
| Hat sich ein Geraet ueber die Datenleitung gemeldet, ruht der ADC fuer den Port | A |

Nennwerte und Klassen (A; welches Geraet dahinter steckt: offen):

| Ohm (gerundet) | 1500 | 3300 | 5100 / 6200 / 7500 / 10000 | 12000 | 15800 | 18000 | 20500 | 23700 | 39000 |
|---|---|---|---|---|---|---|---|---|---|
| Klasse | 9 | 1 | 6 | 2 | 8 | 4 | 5 | 7 | 3 |

## Datenleitung

ISR `0x403778b8` (per Ghidra nachdekompiliert), Auswertung `FUN_4201fec8`, Senden `FUN_420204d8`.
Zeitbasis 1 us (Timer mit Teiler 80), Sendetakt 500 us. Ruhepegel high. Bits stecken in der
Laenge der low-Pulse, MSB zuerst. Eingang ohne internen Pull-up (A).

| Rahmen | Start low / high | Bit 0 / 1 (low) | Trenner high | Ende | Stand |
|---|---|---|---|---|---|
| "Hallo" | 2 ms / 2 ms | weitere 2 ms / 2 ms (Rechteck) | - | 4. low-Puls insgesamt | A |
| kurz | 6 ms / 4 ms | 0,5 ms / 1,5 ms | 0,5 ms | feste Laenge | A |
| lang | 2 ms / 0,5 ms | 0,5 ms / 1 ms | 0,5 ms | 1,5 ms low | A |

Empfangsfenster: Start 1700-2300 bzw. 5400-6600, Pulse unter 301 us brechen ab.
Pruefsumme immer letztes Byte = Summe aller vorherigen mod 256 (A).

**Kurze Rahmen, Geraet an Controller** (A)
- `66 hi lo sum`: Kennung; Kennwert = (hi<<8|lo) * 100, gleiche Skala wie die Widerstaende.
- `55..58 wert sum`: Zustand/Fehlerbyte (Deutung je Klasse: B).

**Controller an Geraet** (A): 30 ms nach dem Rahmen; 3 Byte `cmd 00 cmd` als kurzer Rahmen
(Echo von 66 bzw. 55..58), oder `AA` als Hallo-Rechteck (8 ms Startteil + 4 Perioden 2/2 ms).

**Ablauf "kurzes" smartes Geraet** (Code A, Rolle der Schritte B)
1. Geraet sendet Hallo. Unbekannt: Controller zieht die Leitung 550 ms low (Neustart anstossen).
2. Geraet sendet `66 ...`, Controller echot. Damit ist der Port "begruesst".
3. Naechstes Hallo: Controller antwortet `AA`, Port gilt als eingesteckt.
4. Keine Flanke fuer 1,6 s (Kennung 400: 4 s): abgemeldet.

**Lange Rahmen** (Geraet sendet nur, Controller antwortet nicht; Regelung ueber PWM, B)
Mindestens 10, hoechstens 20 Byte: Byte 4 = Geraetetyp, Byte 5 = Flags, Byte 8 = Seite
(Bit 7 abziehen, 0x25..0x2B), ab Byte 9 Nutzdaten, letztes Byte Summe.

| Typ | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 15 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| entspricht Ohm | 400 | 3300 | 5100 | 6200 | 7500 | 10000 | 12000 | 39000 | 15800 | 18000 | 20500 | 23700 | 1500 |

(A)

## Umsetzung (`firmware/components/ports`)

- `port_logic.c`: portabel, Host-Tests in `firmware/test/ports` (`run.sh`).
- `ports.c`: GPIO-ISR, 500-us-Timer, ADC, eigene Task. **Nicht mit ESP-IDF uebersetzt, nicht am Geraet getestet.**

Bewusste Abweichungen: ISR reagiert auf beide Flanken statt die Flankenart umzuschalten;
bei falscher Pruefsumme eines kurzen Rahmens wird sofort neu begonnen.

Nicht nachgebaut: Auswertung der Nutzdaten langer Rahmen (Seiten 0x25..0x2B, Sonderfaelle
Typ 8/11; nur "ungleich 0" wird als `fault` gemeldet), Last-/Fehlerprotokoll, Sonderseiten
der App (Geraetetypen 0x0E..0x10).

## Am Geraet zu pruefen
1. Vor dem Anschliessen von Geraeten: PWM-Polaritaet an GPIO10-13 mit Messgeraet/Oszilloskop.
2. Mit Logikanalysator an GPIO15-18 unter Originalfirmware die Rahmen mitschneiden.
3. ADC-Rohwerte je vorhandenem Geraet notieren, Klasse einem Namen zuordnen.
4. Ob ein Geraet mit 15,8 kOhm wirklich nur geschaltet werden darf.
