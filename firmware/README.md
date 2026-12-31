# Eigene Firmware fuer den 69 Pro (ohne Cloud)
Ziel: Anzeige und Bedienung wie das Original, Ports 1-4 per Kabel, Ports 5-8 Funkgeraete (Cloudbuster in C), lokales MQTT.
ESP-IDF 5.x, ESP32-S3, 16 MB. Partitionen wie im Original (nvs 0x9000/0x4000, otadata 0xd000, phy 0xf000, ota_0 0x10000/0x480000, ota_1 0x490000/0x480000).
Regeln: nur lokal, keine Cloud, keine Schluessel oder Passwoerter im Quelltext. Schnittstellen: components/*/include/*.h (nur ergaenzen, nicht brechen).
Jede Komponente hat einen Besitzer-Ordner; fremde Ordner nicht aendern.
