#!/usr/bin/env python3
"""Vorschaubild der Weboberflaeche mit Beispieldaten nach entwurf/web-vorschau.png."""
import json, subprocess, tempfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
page = (root / "firmware/components/web/page/index.html").read_text()
port = lambda present, level, kind="": {"present": present, "level": level, "kind": kind}
mode = [2, 8, 0, 280, 200, 700, 400, 160, 80, 60, 15, 45, 360, 0]
demo = {"csrf": "x", "wifi": {"up": True, "ssid": "Zuhause"}, "climate": {"t": 24.6, "rh": 58.0},
        "clock": "31.12.2026 14:05",
        "mqtt": {"up": True, "enabled": True, "ha": True, "ip": "192.168.1.10", "port": 1883, "haspass": True, "user": "growzelt", "id": "a1b2c3d4e5f6"},
        "ports": [dict(port(True, 7), mode=mode), port(True, 4), port(False, 0), port(False, 0),
                  port(True, 6, "Dimmer"), port(True, 3, "Lüfter"), port(False, 0), port(False, 0)],
        "rules": [{"enabled": 1, "port": 2, "source": 1, "above": 1, "value": 650, "level": 8, "from": 0, "to": 0}] + [None] * 7,
        "sfkeys": 1}
inject = "<script>window.DEMO=" + json.dumps(demo) + ";</script><script>"
# Zum Zeigen: MQTT zusaetzlich aufklappen
page = page.replace("<script>", inject, 1).replace('<details id="d-mqtt">', '<details id="d-mqtt" open>')
with tempfile.TemporaryDirectory() as tmp:
    f = Path(tmp, "v.html")
    f.write_text(page)
    subprocess.run(["swift", str(root / "tools/bild.swift"), str(f), str(root / "entwurf/web-vorschau.png"), "390"], check=True)
print(root / "entwurf/web-vorschau.png")
