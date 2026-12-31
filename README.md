# ac-cloudbuster-69pro

Eigene Firmware ohne Cloud für den AC Infinity Controller 69 Pro (ESP32-S3), mit Cloudbuster in C, lokalem MQTT und Einrichtung per QR-Code. Inoffizielles Interoperabilitätsprojekt für das eigene Gerät, nicht mit AC Infinity verbunden. Benutzung auf eigene Gefahr.

**Stand: baut, Tests am PC bestehen, noch nie auf dem Gerät gelaufen.**

- `firmware/` die Firmware (ESP-IDF 5.4), siehe `firmware/README.md` und `firmware/MQTT.md`
- `hardware/` aus der Originalfirmware gelesene Belegung und Protokolle
- `tools/` QR-Aufkleber (`make_qr.py`)
- `ohne-cloud/patch.py` Alternative: Cloud-Verbindung in der Originalfirmware abschalten

Die Originalfirmware und daraus erzeugter Code sind nicht im Repo.

## Was gegenüber der Originalfirmware anders ist

Verglichen mit Version 3.2.56. Die neue Firmware ist neu geschrieben, kein umgebautes Original. Alles hier ist aus dem Code und aus Tests am PC, nichts davon ist am Gerät bestätigt.

### Neu
- **Funkgeräte als Ports 5 bis 8** (Cloudbuster in C, Bluetooth): Spider Farmer GGS, Mars Hydro Dimbox, Vivosun THB-1S (nur Messwerte). Koppeln am Gerät oder auf der Webseite. Beschrieben wird ein Gerät erst, wenn du es selbst einstellst.
- **Lokales MQTT:** Klima und Ports lesen, Stufen setzen, optional Home-Assistant-Erkennung. Nur private Adressen.
- **Webseite auf dem Controller:** WLAN, MQTT, Ports, Betriebsarten, Automationen, Funkgeräte, Spider-Farmer-Schlüssel, Uhr, PIN.
- **Einrichtung per QR-Code:** eigenes WLAN `cloudbuster-69pro`, Aufkleber mit zufälligem Passwort und PIN.
- **MQTT am Display:** Ein/Aus, IP und Port.
- **Serielle Konsole:** einzelne Display-Segmente einschalten, WLAN, Schlüssel, Uhr, Summer, Licht.

### Entfernt
- Verbindung zu einem Server des Herstellers (TCP) und damit jede Cloud-Funktion.
- **Die AC-Infinity-App kann sich nicht mehr verbinden** (kein Bluetooth-Dienst für das Handy).
- Firmware-Updates, weder aus dem Netz noch per App. Neue Stände kommen per USB oder Seriell.

### Noch nicht nachgebaut
- Alarme und Alarmtöne
- Automationsprogramme („Advance“) und Verlauf aus der App
- Ziel-Modi (im Original nur per App einschaltbar)
- Anzeige für reine Ein/Aus-Geräte, Lastfehler, Datum
- Auswertung der langen Datenrahmen smarter Geräte an den Ports

### Gleich oder nachempfunden
- Tasten und Betriebsarten (OFF, ON, AUTO, VPD, Timer, Cycle, Zeitplan) sind aus dem Original abgeleitet.
- Ports 1 bis 4 mit denselben Leistungsstufen und PWM-Frequenzen.
- Partitionsaufteilung wie im Original.
- Die Lage vieler Symbole auf dem Display ist geraten und muss am Gerät zugeordnet werden.
- Der VPD wird mit Blatt-Offset gerechnet (Formel angenommen).

### Vor dem ersten Flashen
- Original-Flash sichern (16 MB komplett).
- Erst ohne angeschlossene Lüfter und Lampen testen und die **Polarität an GPIO 10 bis 13 messen**. Ist sie falsch, läuft ein Lüfter bei „aus“ mit voller Leistung.

### `ohne-cloud/patch.py`
Unabhängig davon: ändert die Originalfirmware an zwei Stellen, sodass sie sich nicht mehr mit einem Server verbindet und keine Updates aus dem Netz holt. Sonst bleibt alles wie vorher. Die Prüfsumme im Skript passt zu einem bestimmten Dump und muss für einen anderen angepasst werden.

## Bauen
    python3 tools/make_qr.py      # Passwort, PIN und Aufkleber (einmalig)
    . ~/esp/esp-idf/export.sh && cd firmware && idf.py build

## WLAN einrichten
Ohne gespeichertes WLAN startet der Controller ein eigenes WLAN (sonst MODE + SETTING 5 s halten). QR-Code vom Aufkleber scannen, verbinden, WLAN auf der Seite eintragen.

Einrichtungs-WLAN: `cloudbuster-69pro` (Passwort und PIN stehen auf dem Aufkleber).
