# Lokales MQTT

Nur ein Broker im eigenen Netz, eingetragen als IPv4 + Port (kein Name, kein TLS).
Angenommen werden 10/8, 172.16/12, 192.168/16 und 169.254/16; alles andere wird abgelehnt.
WLAN-Zugang: der bereits in NVS gespeicherte. Ohne gespeichertes WLAN bleibt das Netz aus.

`<id>` = WLAN-MAC des Geraets als 12 Hex-Zeichen (klein), Client-ID `ac69-<id>`.

| Topic | Richtung | Inhalt | retained |
|---|---|---|---|
| `ac69/<id>/status` | Geraet sendet | `online` / `offline` (auch Last Will) | ja |
| `ac69/<id>/climate` | Geraet sendet | `{"temperature":23.4,"humidity":55.1,"vpd":1.23}` (Grad C, %, kPa) | ja |
| `ac69/<id>/port/<1-8>/state` | Geraet sendet | `{"present":true,"level":5}` (nicht vorhanden: `level` 0) | ja |
| `ac69/<id>/port/<1-8>/set` | Geraet empfaengt | `0` bis `10` | **nein** |

Ports 1-4 sind die Kabelanschluesse, 5-8 die Funkgeraete. Gesendet wird bei Aenderung und nach jedem Verbinden, QoS 1.

## Regeln fuer `set`
- Nur die nackte Zahl: keine Leerzeichen, kein Zeilenumbruch, kein `+`/`-`, keine fuehrende Null, kein `5.0`, kein JSON.
- Retained-Nachrichten werden ignoriert, damit ein alter Befehl nicht bei jedem Verbinden erneut schaltet.
- Ungueltiges wird verworfen, ohne Antwort. Die Bestaetigung ist die neue `state`-Nachricht.

Beispiel:

    mosquitto_sub -h 192.168.1.10 -t 'ac69/#' -v
    mosquitto_pub -h 192.168.1.10 -t 'ac69/<id>/port/1/set' -m 5

## Home Assistant (optional, Standard aus)
`net_ha_set(true)` sendet Discovery-Eintraege (retained) an den lokalen Broker: 3 Sensoren unter
`homeassistant/sensor/ac69_<id>/.../config` und 8 Zahlenregler unter
`homeassistant/number/ac69_<id>/portN/config`. Ein Regler ist nur verfuegbar, wenn das Geraet online
und am Port etwas vorhanden ist. Beim Ausschalten werden die Eintraege mit leerer Nachricht geloescht
(sobald der Broker erreichbar ist).

## Sicherheit
Die Verbindung ist unverschluesselt; Benutzer/Passwort liegen im Klartext in NVS. Wer am Broker
schreiben darf, kann die Ports schalten, deshalb dort Zugangsdaten und ACLs setzen.

## Einbau (main)
- `net_init(on_set)` einmal aufrufen. `on_set` laeuft im MQTT-Task.
- Nach `net_publish_*` muss nichts gepollt werden; Aufrufe in jedem Durchlauf sind erlaubt.
- `main` darf bei NVS-Fehlern nicht `nvs_flash_erase()` aufrufen, sonst ist das WLAN weg.

Tests der Logik am PC: `firmware/test/net/run.sh`
