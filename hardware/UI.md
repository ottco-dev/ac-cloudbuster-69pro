# Bedienung und Anzeige des 69 Pro (aus Firmware 3.2.56 gelesen)

Quelle: `code/hersteller_app.c` (Vergleichsfunktionen in `code/bibliotheken.c`), Adressen in Klammern.
Sicherheit: **A** = steht so im Code, **B** = aus Aufruf/Variablennutzung gedeutet, **C** = geraten. Nichts davon wurde am Geraet geprueft.

## Tasten (42022c44, KeyProcess 4202c0f8)

| Taste | GPIO | Bit in `keys_read` | Sicher |
|---|---|---|---|
| MODE | 46 | 0 | A (Log "mode key") |
| UP | 2 | 1 | A |
| DOWN | 1 | 3 | A |
| SET | 4 | 2 | A |
| PORT | **44** | fehlt in `hal` | A im Code, B ob wirklich bestueckt |

Low = gedrueckt, Abfrage alle 10 ms. `hal.c` liest nur vier Tasten. Bis GPIO44 ergaenzt ist, ersetzt MODE+SET die PORT-Taste.

| Eingabe | Wirkung im Original | Sicher |
|---|---|---|
| MODE kurz / 1 s | naechster Modus / OFF | A |
| UP, DOWN kurz / halten | Wert +-1 / wiederholen, nach 5 s groebere Schritte | A |
| UP+DOWN 2 s | angezeigten Wert zuruecksetzen | A |
| SET kurz / 1 s | naechste Einstellseite / Tastensperre | A |
| PORT kurz / 5 s | naechster Port / Bluetooth-Kopplung ein/aus | A |
| MODE+UP+DOWN 4 s | Werkseinstellung | A |
| erste Taste bei gedimmtem Licht | weckt nur | B |

## Modi (EnterOneMode 42023e94, Weiterschalten 42024978)
Reihenfolge (A): OFF, ON, AUTO hoch-T, tief-T, hoch-H, tief-H, VPD hoch, VPD tief, TIMER ON, TIMER OFF, CYCLE ON, CYCLE OFF, SCHEDULE ON, SCHEDULE OFF.
Die Ziel-Modi (A_TG, A_TGS, V_TG) schaltet im Code nur ein App-Befehl ein (B); nicht nachgebaut.

- OFF/ON: Stufe 0..10, je Modus getrennt (A).
- AUTO/VPD-Schwellen: 32..194 F bzw. 0..90 C, 0..100 %, VPD bis 9,9 kPa; jede einzeln "OFF" (A). Sind alle OFF, ist der Port aus (A).
- Schwelle erreicht: ON-Stufe. Mit "Uebergang": OFF-Stufe + 1 je angefangenem Schritt ueber der Schwelle. Mit "Puffer": bleibt an, bis der Wert um den Puffer zurueck ist. Zuletzt geaendert gewinnt (A, 420f75b8..420f8320).
- TIMER: HH:MM bis 24:00, TIMER ON schaltet nach Ablauf ein, TIMER OFF aus (B).
- CYCLE: AN- und AUS-Dauer im Wechsel; beide 0 = aus (A).
- SCHEDULE: Ein-/Ausschaltzeit, "--:--" liegt zwischen 11:59 und 12:00; Fenster ueber Mitternacht (A). Verhalten mit nur einer Zeit: B.
- Port 0 ("alle") steuert die Ports 1-4 gemeinsam, solange er gewaehlt ist (B).

## Einstellseiten (SET, 42024bdc; 5 s ohne Taste = zurueck)

| Seite | Inhalt | Symbol {bit,adr} | Sicher |
|---|---|---|---|
| 1 | Licht 1, 2, 3, A2, A3 (10/40/100 %, A = dimmt nach 15 s) | 8,28 | A; "gedimmt = aus" C |
| 2 | F / C | 8,29 | A |
| 3 | Uhrzeit | 8,31 | A |
| 6 / 7 | Kalibrierung Temperatur (+-20 F) / Feuchte (+-10) | 8,30 + 6,30 / 5,30 | A |
| 8 | Blatt-Offset fuer VPD | 2,30 + 1,30 | B |
| 9 / 10 / 11 | Uebergang T / H / VPD (je Port) | 7,30 + 6,30 / 5,30 / 4,30 | A |
| 12 / 13 / 14 | Puffer T / H / VPD (je Port) | 3,30 + 6,30 / 5,30 / 4,30 | A |

Seiten 4 und 5 gibt es nicht. Das Original ueberspringt 3 bei verbundener App und 9-11 bei reinen Ein/Aus-Geraeten (A).

## Anzeige (Zifferngruppen = Funktionsadressen in `lcd_segmente.json`)
Segmentreihenfolge a..g (A: Schrift und Minuszeichen passen dazu). **Wo** etwas auf dem Glas liegt, ist unbekannt.

| Bereich | Gruppen | Zusatzsegmente {bit,adr} | Sicher |
|---|---|---|---|
| Uhr 12 h | caa0, cabc, cad8, "1" = 1,14 | AM 5,9; PM 1,9; Doppelpunkt 1,12 | A |
| Temperatur | c9bc, c9d8, "1" = 1,31 | F 1,33; C 1,35; Minus 3,31; "LO"/"HI" | A |
| Feuchte | ca04, ca20, "1" = 8,38 | % 1,42 | A |
| VPD | ca3c, ca58, ca74 | Punkt 8,33; kPa 5,37 | A; Einheit B |
| Trendpfeile (gegen vor 1 h) | - | T 2,35 3,35 4,35; H 2,42 2,43 3,43; VPD 6,37 7,37 8,37 | Zuordnung A, Richtung B |
| Grosses Feld (Einstellwert) | cbb8, cbd4, cbf0, cc0c | Doppelpunkt 8,4; Grad 4,8; % 5,8; Punkt 8,6; kPa 8,3; AM 6,8; PM 7,8 | Ziffern A, Zusaetze B/C |
| Countdown | cb48, cb64, cb80, cb9c | Doppelpunkt 1,4; laeuft 1,8; "bis AN" 2,8; "bis AUS" 3,8 | Ziffern A, Symbole B |
| Stufe (aktueller Port) | caf4, cb10, cb2c | 1,36 Rahmen; 1,38 1,40 1,43 Tendenz | B |
| Port-Kacheln 0..4 | ab cc28, cc7c, ccd0, cd24, cd78 (je 3) | Markierung 4,24; 5,24; 4,18; 4,15; 8,12 | B |
| Modus-Symbole | - | 4,2 und Adressen 27-29, Tabelle in `ui_draw.c` | Bits A, Beschriftung B |
| Status | - | Sperre 6,42 (A); Alarm 8,42 (B); Funk 4,43 4,42 3,42 (B) | |
| feste Rahmen | - | 4,26 5,26 4,20 5,20 8,14 | B |

## Unsere Erweiterungen (nicht im Original)
- **Ports 5-8**: PORT blaettert weiter auf die Funkplaetze (gekoppelte und der erste freie). Kacheln 1-4 zeigen dann 5-8, die Markierung blinkt, die Countdown-Zeile zeigt die Portnummer (ausser bei Timer/Cycle/Schedule).
- **Koppeln**: Funkport waehlen, PORT lang; SET = suchen (Sanduhr blinkt, "Err" = nichts gefunden), UP+DOWN 2 s = entfernen, MODE/PORT = zurueck.
- **Lokales MQTT**: Port 0-4 waehlen, PORT lang. Die Feuchte-Zeile zeigt den Punkt, das grosse Feld den Wert, unten 0/1 = verbunden.
  1 Ein/Aus, 2-5 IP-Bloecke, 6 Port-Tausender, 7 Port-Rest (1883 = "1" und "883"), 8 Home-Assistant-Discovery.
  MODE = naechster Punkt, UP/DOWN = aendern, UP+DOWN = 0, **SET = speichern**, PORT = verwerfen (auch nach 30 s).
- **PORT lang** = Taste PORT 5 s; ohne diese Taste: MODE+SET 1-5 s halten und loslassen.
- **Einrichtungs-WLAN**: MODE+SET 5 s (`web_setup_start`). Waehrenddessen blinkt das Funksymbol; "Err" = WLAN nicht bereit.
- **Weboberflaeche**: Modi und 8 Regeln je Messwert ueber die `web_hook_*`. Schwelle am Bereichsrand (T 60 / -20 C, rH 100 / 0 %, VPD 9,99 / 0) = OFF.
  Eine erfuellte Regel hat Vorrang vor dem Modus (bei mehreren die hoechste Stufe), Hysterese 0,5 C / 2 % / 0,05 kPa.
- **Schutz**: Ein Port wird erst beschrieben, wenn er eingestellt wurde (Geraet, Web oder `ui_remote_set`); bis dahin wird sein Zustand nur angezeigt.
  Web-Einstellungen fuer ein nie eingestelltes und nicht erreichbares Geraet werden abgelehnt. Koppeln/Entfernen loescht Einstellung und Regeln des Funkplatzes.

## Nicht nachgebaut
Alarme und Summer, Automationsprogramme ("Advance") und Verlauf aus der App, Ziel-Modi, Anzeige fuer reine Ein/Aus-Geraete, Lastfehler, Datum.

## Am Geraet zu pruefen
1. Lage aller Segmente, vor allem die mit B/C.
2. GPIO44 als PORT-Taste und die Zuordnung UP/DOWN/SET.
3. VPD-Formel (hier Tetens, Blatt = Luft + Offset) gegen das Original.
