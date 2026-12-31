# ac-cloudbuster-69pro

Eigene Firmware ohne Cloud für den AC Infinity Controller 69 Pro (ESP32-S3), mit Cloudbuster in C, lokalem MQTT und Einrichtung per QR-Code. Privates Interoperabilitätsprojekt, nicht mit AC Infinity verbunden.

**Stand: baut, Tests am PC bestehen, noch nie auf dem Gerät gelaufen.**

- `firmware/` die Firmware (ESP-IDF 5.4), siehe `firmware/README.md` und `firmware/MQTT.md`
- `hardware/` aus der Originalfirmware gelesene Belegung und Protokolle
- `tools/` QR-Aufkleber (`make_qr.py`)
- `ohne-cloud/patch.py` Alternative: Cloud-Verbindung in der Originalfirmware abschalten

Die Originalfirmware und daraus erzeugter Code sind nicht im Repo.

## Bauen
    python3 tools/make_qr.py      # Passwort, PIN und Aufkleber (einmalig)
    . ~/esp/esp-idf/export.sh && cd firmware && idf.py build

## WLAN einrichten
Ohne gespeichertes WLAN startet der Controller ein eigenes WLAN (sonst MODE + SETTING 5 s halten). QR-Code vom Aufkleber scannen, verbinden, WLAN auf der Seite eintragen.

Einrichtungs-WLAN: `cloudbuster-69pro` (Passwort und PIN stehen auf dem Aufkleber).
