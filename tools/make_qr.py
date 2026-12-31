#!/usr/bin/env python3
"""Zufaellige Zugangsdaten fuer das Einrichtungs-WLAN erzeugen, Geheimnis-Header und Aufkleber schreiben.

Nur Standardbibliothek. Vorhandene Zugangsdaten bleiben erhalten, --neu erzeugt andere
(dann neu flashen und neu drucken). Passwort und PIN werden nie ausgegeben.
"""
import argparse, os, re, secrets, struct, zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "firmware/components/web/secrets/web_secret.h"
OUT = ROOT / "tools/out"
ALPHABET = "abcdefghjkmnpqrstuvwxyz23456789"   # ohne verwechselbare Zeichen
URL = "http://192.168.4.1/"

# Fehlerkorrektur M: Version -> (EC-Bytes je Block, [(Bloecke, Datenbytes)])
TABLE = {1: (10, [(1, 16)]), 2: (16, [(1, 28)]), 3: (26, [(1, 44)]), 4: (18, [(2, 32)]), 5: (24, [(2, 43)]),
         6: (16, [(4, 27)]), 7: (18, [(4, 31)]), 8: (22, [(2, 38), (2, 39)]), 9: (22, [(3, 36), (2, 37)]),
         10: (26, [(4, 43), (1, 44)])}
ALIGN = {1: [], 2: [6, 18], 3: [6, 22], 4: [6, 26], 5: [6, 30], 6: [6, 34], 7: [6, 22, 38], 8: [6, 24, 42],
         9: [6, 26, 46], 10: [6, 28, 50]}
MASKS = [lambda r, c: (r + c) % 2, lambda r, c: r % 2, lambda r, c: c % 3, lambda r, c: (r + c) % 3,
         lambda r, c: (r // 2 + c // 3) % 2, lambda r, c: r * c % 2 + r * c % 3,
         lambda r, c: (r * c % 2 + r * c % 3) % 2, lambda r, c: ((r + c) % 2 + r * c % 3) % 2]


AP_SSID = "cloudbuster-69pro"


def gf_mul(a, b):
    r = 0
    while b:
        if b & 1:
            r ^= a
        a = (a << 1) ^ (0x11D if a & 0x80 else 0)
        b >>= 1
    return r


def rs_ec(data, n):
    gen, root = [1], 1
    for _ in range(n):
        gen = [a ^ gf_mul(b, root) for a, b in zip(gen + [0], [0] + gen)]
        root = gf_mul(root, 2)
    rem = [0] * n
    for byte in data:
        f = byte ^ rem[0]
        rem = [r ^ gf_mul(g, f) for r, g in zip(rem[1:] + [0], gen[1:])]
    return rem


def codewords(payload: bytes):
    for version, (ec, groups) in TABLE.items():
        capacity = sum(n * k for n, k in groups)
        count_bits = 8 if version < 10 else 16
        if 4 + count_bits + 8 * len(payload) <= capacity * 8:
            break
    else:
        raise ValueError("Text zu lang fuer Version 10")
    bits = "0100" + format(len(payload), f"0{count_bits}b") + "".join(format(b, "08b") for b in payload)
    bits += "0" * min(4, capacity * 8 - len(bits))
    bits += "0" * (-len(bits) % 8)
    data = [int(bits[i:i + 8], 2) for i in range(0, len(bits), 8)]
    data += [(0xEC, 0x11)[i % 2] for i in range(capacity - len(data))]
    blocks, pos = [], 0
    for n, k in groups:
        for _ in range(n):
            blocks.append(data[pos:pos + k])
            pos += k
    out = [b[i] for i in range(max(map(len, blocks))) for b in blocks if i < len(b)]
    parity = [rs_ec(b, ec) for b in blocks]
    return version, out + [p[i] for i in range(ec) for p in parity]


def bch(value, poly, length):
    r = value << length
    while r.bit_length() >= poly.bit_length():
        r ^= poly << (r.bit_length() - poly.bit_length())
    return value << length | r


def qr(text: str):
    """QR-Matrix (Liste von Zeilen mit 0/1), Byte-Modus, Fehlerkorrektur M."""
    version, words = codewords(text.encode())
    size = 17 + 4 * version
    m = [[None] * size for _ in range(size)]

    def put(r, c, v):
        if 0 <= r < size and 0 <= c < size:
            m[r][c] = int(v)

    for top, left in ((0, 0), (0, size - 7), (size - 7, 0)):
        for r in range(-1, 8):
            for c in range(-1, 8):
                d = max(abs(r - 3), abs(c - 3))
                put(top + r, left + c, d != 2 and d != 4)
    for r in ALIGN[version]:
        for c in ALIGN[version]:
            if m[r][c] is None:
                for dr in range(-2, 3):
                    for dc in range(-2, 3):
                        put(r + dr, c + dc, max(abs(dr), abs(dc)) != 1)
    for i in range(8, size - 8):
        put(6, i, i % 2 == 0)
        put(i, 6, i % 2 == 0)
    put(size - 8, 8, 1)
    fmt_a = [(8, c) for c in (0, 1, 2, 3, 4, 5, 7, 8)] + [(r, 8) for r in (7, 5, 4, 3, 2, 1, 0)]
    fmt_b = [(size - 1 - i, 8) for i in range(7)] + [(8, size - 8 + i) for i in range(8)]
    for r, c in fmt_a + fmt_b:
        m[r][c] = 0
    if version >= 7:
        v = bch(version, 0x1F25, 12)
        for i in range(18):
            put(i // 3, size - 11 + i % 3, v >> i & 1)
            put(size - 11 + i % 3, i // 3, v >> i & 1)

    free = []
    col, up = size - 1, True
    while col > 0:
        if col == 6:
            col -= 1
        for r in (range(size - 1, -1, -1) if up else range(size)):
            free += [(r, c) for c in (col, col - 1) if m[r][c] is None]
        up = not up
        col -= 2
    bits = [w >> (7 - i) & 1 for w in words for i in range(8)]
    bits += [0] * (len(free) - len(bits))

    def build(mask):
        g = [row[:] for row in m]
        for (r, c), b in zip(free, bits):
            g[r][c] = b ^ (MASKS[mask](r, c) == 0)
        f = bch(0b00 << 3 | mask, 0x537, 10) ^ 0x5412        # 00 = Stufe M
        for places in (fmt_a, fmt_b):
            for i, (r, c) in enumerate(places):
                g[r][c] = f >> (14 - i) & 1
        return g

    def penalty(g):
        lines = ["".join(map(str, row)) for row in g] + ["".join(map(str, col)) for col in zip(*g)]
        p = 0
        for s in lines:
            p += sum(len(x.group()) - 2 for x in re.finditer(r"0{5,}|1{5,}", s))
            p += 40 * len(re.findall(r"(?=10111010000|00001011101)", s))
        p += 3 * sum(g[r][c] == g[r][c + 1] == g[r + 1][c] == g[r + 1][c + 1]
                     for r in range(size - 1) for c in range(size - 1))
        dark = sum(map(sum, g)) * 100 / size ** 2
        return p + 10 * int(abs(dark - 50) // 5)

    return min((build(k) for k in range(8)), key=penalty)


def png(matrix, scale=12, quiet=4) -> bytes:
    n = (len(matrix) + 2 * quiet) * scale
    rows = bytearray()
    for y in range(n):
        r = y // scale - quiet
        rows.append(0)
        for x in range(n):
            c = x // scale - quiet
            rows.append(0 if 0 <= r < len(matrix) and 0 <= c < len(matrix) and matrix[r][c] else 255)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def svg_qr(matrix, x, y, width) -> str:
    """QR mit 4 Modulen Ruhezone in einem Quadrat der Kantenlaenge width."""
    n = len(matrix) + 8
    path = "".join(f"M{c + 4} {r + 4}h1v1h-1z" for r, row in enumerate(matrix) for c, v in enumerate(row) if v)
    return (f'<svg x="{x}" y="{y}" width="{width}" height="{width}" viewBox="0 0 {n} {n}" shape-rendering="crispEdges">'
            f'<rect width="{n}" height="{n}" fill="#fff"/><path d="{path}" fill="#000"/></svg>')


def sticker(ssid, password, pin) -> str:
    """90 x 55 mm. Zeichen ; , : \\ kommen im Alphabet nicht vor, daher kein Escaping."""
    text = lambda x, y, t, s=3.2, extra="": f'<text x="{x}" y="{y}" font-size="{s}" {extra}>{t}</text>'
    mid, mono = 'text-anchor="middle"', 'font-family="Menlo,Consolas,monospace"'
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="90mm" height="55mm" viewBox="0 0 90 55" '
            'font-family="Helvetica,Arial,sans-serif" fill="#000"><rect width="90" height="55" fill="#fff"/>'
            + text(45, 6, "Controller 69 Pro einrichten", 4.2, mid + ' font-weight="bold"')
            + svg_qr(qr(f"WIFI:T:WPA;S:{ssid};P:{password};;"), 4, 8, 29)
            + svg_qr(qr(URL), 57, 8, 29)
            + text(18.5, 39.5, "1. WLAN verbinden", 3, mid) + text(71.5, 39.5, "2. Seite öffnen", 3, mid)
            + text(45, 20, "Vorher: am Gerät", 2.6, mid) + text(45, 23.5, "beide äußeren", 2.6, mid)
            + text(45, 27, "Tasten 5 s halten", 2.6, mid)
            + text(4, 45, f"WLAN: {ssid}", 3, mono) + text(4, 49, f"Passwort: {password}", 3, mono)
            + text(4, 53, f"PIN: {pin}", 3, mono) + text(86, 53, "192.168.4.1", 3, 'text-anchor="end" ' + mono)
            + "</svg>\n")


def private_write(path: Path, data: bytes):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--neu", action="store_true", help="neue Zugangsdaten erzeugen")
    args = ap.parse_args()
    old = dict(re.findall(r'#define (WEB_\w+) "([^"]*)"', HEADER.read_text())) if HEADER.exists() else {}
    values = dict(old) if not args.neu else {}
    if set(values) != {"WEB_AP_SSID", "WEB_AP_PASS", "WEB_PIN"}:
        values = {"WEB_AP_PASS": "".join(secrets.choice(ALPHABET) for _ in range(14)),
                  "WEB_PIN": f"{secrets.randbelow(10 ** 8):08d}"}
    values["WEB_AP_SSID"] = AP_SSID
    if values != old:
        private_write(HEADER, ("/* Von tools/make_qr.py erzeugt. Nicht einchecken, nicht weitergeben. */\n#pragma once\n"
                               + "".join(f'#define {k} "{v}"\n' for k, v in values.items())).encode())
    ssid, password, pin = values["WEB_AP_SSID"], values["WEB_AP_PASS"], values["WEB_PIN"]
    private_write(OUT / "aufkleber.svg", sticker(ssid, password, pin).encode())
    private_write(OUT / "wlan-qr.png", png(qr(f"WIFI:T:WPA;S:{ssid};P:{password};;")))
    print(f"Header: {HEADER}\nAufkleber: {OUT / 'aufkleber.svg'}\nWLAN-QR: {OUT / 'wlan-qr.png'}")


if __name__ == "__main__":
    main()
