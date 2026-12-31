#!/usr/bin/env python3
"""Prueft den QR-Erzeuger gegen den QR-Leser von macOS (Testdaten, keine echten Zugangsdaten)."""
import subprocess, sys, tempfile
from pathlib import Path
import make_qr

here = Path(__file__).resolve().parent
texts = ["a", make_qr.URL, "WIFI:T:WPA;S:Cloudbuster-test;P:abcdefgh234567;;"] + ["x7" * n for n in (10, 25, 40, 53, 60, 70, 89, 106)]
with tempfile.TemporaryDirectory() as tmp:
    files = []
    for i, t in enumerate(texts):
        files.append(Path(tmp, f"{i}.png"))
        files[-1].write_bytes(make_qr.png(make_qr.qr(t), scale=8))
    got = subprocess.run(["swift", str(here / "qr_lesen.swift"), *map(str, files)], capture_output=True, text=True, check=True).stdout.splitlines()
bad = [len(t) for t, g in zip(texts, got) if t != g]
if bad or len(got) != len(texts):
    sys.exit(f"Nicht lesbar, Textlaengen: {bad}")
print(f"qr: {len(texts)} Codes korrekt gelesen")
