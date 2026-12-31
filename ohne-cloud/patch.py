#!/usr/bin/env python3
"""Cloud-Patch fuer 69pro-stock-1.bin (AC Infinity 69 Pro, 3.2.56). Aufruf: patch.py ORIGINAL ZIELORDNER"""
import hashlib, struct, sys
ORIG = '8edc8684fd7dd7a0a66380d7b29592944534fc02e7b156456ba3657d67e4206e'
d = bytearray(open(sys.argv[1], 'rb').read())
assert hashlib.sha256(d).hexdigest() == ORIG, 'falsche Ausgangsdatei'
APP = 0x10000

def walk():
    p, segs = APP + 24, []
    for _ in range(d[APP + 1]):
        v, l = struct.unpack_from('<II', d, p); segs.append((v, p + 8, l)); p += 8 + l
    ck = APP + ((p - APP) | 15)                      # Pruefsummen-Byte
    x = 0xEF
    for v, o, l in segs:
        for b in d[o:o + l]: x ^= b
    return segs, ck, x

def off(addr):
    return next(o + addr - v for v, o, l in walk()[0] if v <= addr < v + l)

def patch(addr, old, new):
    o = off(addr)
    assert d[o:o + len(new)][:len(old)] == old, hex(addr)
    d[o:o + len(new)] = new

segs, ck, x = walk()
assert d[ck] == x and d[ck+1:ck+33] == hashlib.sha256(d[APP:ck+1]).digest(), 'Image-Format unerwartet'

def l32r(reg, pc, lit):
    return bytes([reg << 4 | 1]) + struct.pack('<H', ((lit - ((pc + 3) & ~3)) >> 2) & 0xFFFF)
def j(pc, target):
    return ((target - (pc + 4)) << 6 | 6).to_bytes(3, 'little')

# 1) TCP-Aufgabe (Verbindung zum Server) beendet sich sofort: vTaskDelete(NULL)
assert struct.unpack_from('<I', d, off(0x42000780))[0] == 0x403824B4
patch(0x420344CF, bytes.fromhex('0c02'),
      l32r(8, 0x420344CF, 0x42000780) + bytes.fromhex('0c0a') + bytes.fromhex('e00800'))
# 2) Befehl 4 (Firmware-Update aus dem Netz) wird nicht mehr ausgefuehrt
assert d[off(0x42015DE7):off(0x42015DE7)+3] == j(0x42015DE7, 0x42015F3B)
patch(0x42015DE4, b'', j(0x42015DE4, 0x42015F3B))

segs, ck, x = walk()
d[ck] = x
d[ck+1:ck+33] = hashlib.sha256(d[APP:ck+1]).digest()
end = ck + 33
open(sys.argv[2] + '/ota_0-ohne-cloud.bin', 'wb').write(d[APP:end])
open(sys.argv[2] + '/komplett-ohne-cloud.bin', 'wb').write(d)
print('ok, App', end - APP, 'Bytes')
