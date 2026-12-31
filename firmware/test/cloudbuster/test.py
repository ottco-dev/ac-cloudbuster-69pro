"""Vergleicht den C-Code mit den Python-Treibern aus grower-cloudbuster (nur gelesen, nichts geschrieben).
Aufruf: ./run.sh   Kein Bluetooth noetig; alle Schluessel hier sind Testwerte."""
import asyncio
import copy
import json
import os
import random
import subprocess
import sys
import unittest

SRC = os.environ.get("CLOUDBUSTER", os.path.expanduser("~/Projects/grower-cloudbuster"))
sys.path[:0] = [SRC, os.path.join(SRC, "tests")]
from cloudbuster.drivers import ggs, ggs_codec, vivosun          # noqa: E402
from cloudbuster.drivers.dimbox import Dimbox, command            # noqa: E402
import test_drivers as ref                                         # noqa: E402  nachgebaute Geraete

KEY, IV = b"nur-fuer-Tests-1", b"nur-fuer-Tests-2"
HW = ref.HW
MFG = b"\xff\xff" + (1003).to_bytes(2, "little") + b"\x00" + HW
ADDR = "010203040506"
rnd = random.Random(1)


def hx(b):
    return b.hex() if b else "-"


class C:
    def __init__(self):
        self.p = subprocess.Popen([os.environ["HARNESS"]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self("testkey", KEY.hex(), IV.hex())

    def __call__(self, *a):
        self.p.stdin.write(" ".join(map(str, a)) + "\n")
        self.p.stdin.flush()
        out = []
        while (line := self.p.stdout.readline()) != ".\n":
            if not line:
                raise AssertionError(f"Harness abgebrochen bei {a[0]}")
            out.append(line.rstrip("\n"))
        return out

    def close(self):
        self.p.stdin.close()
        self.p.stdout.read()
        self.p.stdout.close()
        assert self.p.wait() == 0, "Sanitizer oder Absturz"


class Base(unittest.TestCase):
    def setUp(self):
        ggs_codec._KEYS[1003] = (KEY, IV)
        self.c = C()
        self.addCleanup(self.c.close)


class Protocol(Base):
    def frames(self, data, version=2):
        return [bytes.fromhex(l.split()[1]) for l in self.c("enc", version, data.hex())]

    def decode(self, chunks):
        self.c("decnew")
        return [bytes.fromhex(l.split()[1]) for ch in chunks for l in self.c("dec", ch.hex())]

    def test_crc(self):
        for n in (0, 1, 7, 500):
            d = rnd.randbytes(n)
            self.assertEqual(int(self.c("crc", hx(d))[0]), ggs_codec.crc16(d))

    def test_frames_equal(self):
        for version in (1, 2):
            for n in (1, 15, 16, 17, 149, 150, 151, 600, 3000):
                d = bytes(rnd.choice(b"abcxyz ") for _ in range(n))
                self.assertEqual(self.frames(d, version), ggs_codec.encode(1003, d, version=version), (version, n))

    def test_decoder_stream(self):
        msgs = [json.dumps({"n": i, "x": "y" * rnd.randrange(900)}).encode() for i in range(20)]
        stream = bytearray()
        for i, m in enumerate(msgs):
            stream += rnd.randbytes(rnd.randrange(5)).replace(b"{", b"}")
            if i % 5 == 4:
                stream += m                                     # alte Firmware ohne Rahmen
            else:
                stream += b"".join(ggs_codec.encode(1003, m, version=1 + i % 2))
        chunks, at = [], 0
        while at < len(stream):
            step = rnd.randrange(1, 200)
            chunks.append(bytes(stream[at:at + step]))
            at += step
        py = ggs_codec.Decoder(1003)
        expect = [m for ch in chunks for m in py.feed(ch)]
        self.assertEqual(self.decode(chunks), expect)
        self.assertGreaterEqual(len(expect), 18)

    def test_decoder_damage_and_garbage(self):
        good = b"".join(ggs_codec.encode(1003, b'{"a":1}'))
        bad = bytearray(good)
        bad[25] ^= 1
        self.assertEqual(self.decode([bytes(bad), good]), [b'{"a":1}'])
        for _ in range(300):                                    # unter ASan/UBSan: darf nur nicht abstuerzen
            junk = bytearray(b"".join(ggs_codec.encode(1003, rnd.randbytes(rnd.randrange(1, 400)))))
            for _ in range(rnd.randrange(1, 6)):
                junk[rnd.randrange(len(junk))] = rnd.randrange(256)
            self.c("dec", bytes(junk).hex())
            self.c("dec", rnd.choice([b"{", b"\xaa\xaa\x00\x03" + rnd.randbytes(30), rnd.randbytes(100), b'{"a":[[[[', b"["]).hex())
        self.assertEqual(self.decode([good]), [b'{"a":1}'])

    def test_requests_and_whitelist(self):
        allowed = [("getDevSta", None), ("getSysSta", None), ("getConfigField", {"keyPath": ["outlet"]}),
                   ("setConfigField", {"keyPath": ["outlet", "O10"], "O10": {"modeType": 0}}),
                   ("setConfigField", {"keyPath": ["device", "light2"], "light2": {}})]
        for method, params in allowed:
            p = json.dumps(params, separators=(",", ":")).encode() if params is not None else b""
            got = bytes.fromhex(self.c("req", method, "AABB", "U1", hx(p), "77")[0])
            self.assertEqual(got, ggs.request(method, "AABB", "U1", params, "77"))
        refused = [("setWifi", {}), ("upgrade", None), ("setConfigField", None), ("setConfigField", {"keyPath": ["system"], "system": {}}),
                   ("setConfigField", {"keyPath": ["outlet", "O11"], "O11": {}}), ("setConfigField", {"keyPath": ["outlet", "O1"], "O1": {}, "wifi": {}}),
                   ("setConfigField", {"keyPath": ["outlet", "O1"], "O1": 5}), ("setConfigField", {"keyPath": ["device", "wifi"], "wifi": {}}),
                   ("setConfigField", {"keyPath": ["outlet", "light"], "light": {}}), ("setConfigField", {"keyPath": ["outlet", "O1"], "wifi": {}})]
        for method, params in refused:
            p = json.dumps(params, separators=(",", ":")).encode() if params is not None else b""
            self.assertEqual(self.c("req", method, "A", "U", hx(p), "1"), ["ERR"], (method, params))
            with self.assertRaises(ValueError):
                ggs.request(method, "A", "", params)

    def test_patch_equals_python(self):
        blocks = [{"modeType": 1, "mOnOff": 0, "timePeriod": [{"enabled": 1, "s": "a b \"c\""}]}, {}, {"on": 1, "level": 3, "x": None},
                  {"mLevel": 20, "z": {"a": [1.5, -2]}}]
        for b in blocks:
            for on, level in ((0, -1), (1, -1), (1, 70)):
                want = copy.deepcopy(b)
                want.update(modeType=0, mOnOff=on)
                if level >= 0:
                    want["mLevel"] = level
                want.pop("on", None), want.pop("level", None)
                got = self.c("patch", json.dumps(b, separators=(",", ":")).encode().hex(), on, level)[0]
                self.assertEqual(got, json.dumps(want, separators=(",", ":")))

    def test_state_equals_python(self):
        def value():
            return rnd.choice([0, 1, 24.5, 61, -1, 200, None, "22", "", True])

        for _ in range(500):
            data = {}
            if rnd.random() < .8:
                data["sensor"] = {k: value() for k in ("temp", "humi") if rnd.random() < .8}
            if rnd.random() < .3:
                data["sensors"] = [{"id": "x", "temp": 1}, {"id": "avg", **{k: value() for k in ("temp", "humi") if rnd.random() < .5}}]
            data["outlet"] = {f"O{i}": {k: rnd.choice([0, 1]) for k in ("on", "mOnOff", "modeType") if rnd.random() < .5} for i in range(1, 11)}
            for name in ("light", "light2"):
                if rnd.random() < .7:
                    data[name] = {k: rnd.choice([0, 1, 40, 130]) for k in ("on", "level", "mOnOff", "mLevel", "modeType") if rnd.random() < .5}
            d = ggs.Ggs(None, {"name": "t", "address": "", "hw": ""}, lambda: None, lambda *_: None)
            d.state = {k: data[k] for k in ("sensor", "sensors", "outlet", "light", "light2") if data.get(k)}
            d.apply()
            f = self.c("state", json.dumps(data).encode().hex())[0].split()
            sensors = {}
            if f[1] == "1":
                sensors["temp"] = float(f[2])
            if f[3] == "1":
                sensors["hum"] = float(f[4])
            self.assertEqual(sensors, {k: v for k, v in d.sensors.items() if k in ("temp", "hum")}, data)
            got = {}
            for ch, item in enumerate(f[5:]):
                present, val, _mode = map(int, item.split(":"))
                if present:
                    got[f"o{ch}" if ch < 10 else f"l{ch - 10}"] = val
            want = {k: max(0, min(100, o["value"])) for k, o in d.outputs.items()}
            self.assertEqual(got, want, data)

    def test_match(self):
        for name, maker in (("SF-GGS-PS10", ref.STRIP_ADV), ("SF-GGS-PS5", {}), ("SF-GGS-CB", {}), ("SF-GGS-X", {0xFFFF: (1002).to_bytes(2, "little") + b"\0" + HW})):
            raw = b"\xff\xff" + maker[0xFFFF] if maker else b""
            f = ggs.Ggs.match(name, maker)
            self.assertEqual(self.c("ggsmatch", name, hx(raw))[0], f"{f.get('product', 0)} {f['hw'] or '-'}")
        self.assertEqual(self.c("ggsmatch", "Kopfhoerer", "-"), ["NO"])

    def test_vivosun_equals_python(self):
        for _ in range(2000):
            vals = [rnd.choice([-1, rnd.randrange(-700, 1400), rnd.randrange(0, 1700)]) for _ in range(4)]
            d = b"\x0d" + b"".join(v.to_bytes(2, "little", signed=True) for v in (vals[0], vals[1], 0))[:4]
            d += b"\0\0" + b"".join(v.to_bytes(2, "little", signed=True) for v in vals[2:]) + b"\0"
            py = vivosun.decode(d)
            got = dict(x.split(":", 1) for x in self.c("vivo", d.hex())[0].split())
            self.assertEqual("temp" in py, "0" in got)
            self.assertEqual("temp2" in py, "1" in got)
            for i, (t, h) in (("0", ("temp", "hum")), ("1", ("temp2", "hum2"))):
                if t in py:
                    self.assertEqual(tuple(map(float, got[i].split(":"))), (py[t], py[h]), vals)
            if "vpd" in py:
                self.assertAlmostEqual(float(got["vpd"]), py["vpd"], delta=0.0101)
        for bad in (b"", b"\x0d\x01", b"\x0e" + bytes(12)):
            self.assertEqual(self.c("vivo", hx(bad)), ["ERR"])

    def test_dimbox(self):
        for value in (0, 1, 50, 100):
            self.assertEqual(self.c("dimcmd", "AA", "U", value, 58, "123")[0].encode(), command("AA", "U", value, 58, "123"))
        for value in (-1, 101):
            self.assertEqual(self.c("dimcmd", "AA", "U", value, 58, "1"), ["ERR"])
        box = ref.Box()
        sent = []
        box.cb = lambda _c, d: sent.append(d)
        box.report()
        out = self.c("dimparse", sent[0].hex())[0]
        self.assertEqual(out, "1 [AA] [U] [] 1 1 58 0 0")
        self.assertNotIn("geheim", out)
        self.assertEqual(self.c("dimparse", b'{"msg":"OK","code":200,"msgId":"5"}'.hex())[0], "0 [] [] [5] 0 0 0 1 1")
        self.assertEqual(self.c("dimparse", b'"OK"'.hex())[0][-3:], "0 0")


class Hub(Base):
    """Die C-Zentrale gegen die nachgebauten Geraete aus den Python-Tests."""

    def setUp(self):
        super().setUp()
        self.loop = asyncio.new_event_loop()
        self.addCleanup(self.loop.close)
        self.log, self.dev = [], {}

    def do(self, *a):
        """Fuehrt einen Befehl aus und bedient danach alles, was der C-Code an den Funk gibt."""
        out = self.c(*a)
        work, plain = list(out), []
        while work:
            line = work.pop(0)
            f = line.split()
            if f[0] == "CONNECT":
                self.log.append(line)
                work += self.c("ready", f[1])
            elif f[0] in ("SUB", "WRITE") and self.dev[int(f[1])] is None:
                self.log.append(line)
            elif f[0] == "SUB":
                dev = self.dev[int(f[1])]
                k, chr_ = f[1], f[2]
                dev.pending = []

                def cb(_c, data, dev=dev):
                    dev.pending.append(bytes(data))
                if isinstance(dev, ref.Box):
                    dev.cb = cb
                else:
                    self.loop.run_until_complete(dev.start_notify(ggs_codec.NOTIFY_UUID, cb))
            elif f[0] == "WRITE":
                self.log.append(line)
                k, dev, data = f[1], self.dev[int(f[1])], bytes.fromhex(f[3])

                async def write(dev=dev, data=data):
                    if isinstance(dev, ref.Box):
                        await dev.write_gatt_char(None, data)
                    else:
                        await dev.write_gatt_char(ggs_codec.WRITE_UUID, data)
                    await asyncio.sleep(0)
                self.loop.run_until_complete(write())
                got, dev.pending = dev.pending, []
                for chunk in got:
                    work += self.c("notify", k, "ff01", chunk.hex())
            elif f[0] in ("SCAN", "DISCONNECT"):
                self.log.append(line)
            else:
                plain.append(line)
        return plain

    def run_ms(self, ms, step=100, each=None):
        for _ in range(ms // step):
            if each:
                each()
            self.do("tick", step)

    def get(self, port):
        f = self.do("get", port)[0].split(" ", 6)
        return {"ok": f[0] == "1", "online": f[1] == "1", "level": int(f[2]), "climate": f[3] == "1", "temp": float(f[4]), "rh": float(f[5]), "kind": f[6]}

    def pair(self, port, name, mfg, addr=ADDR):
        self.do("pair", port)
        self.do("tick", 100)
        self.run_ms(6000, each=lambda: self.do("adv", addr, name, hx(mfg), -50))

    def strip(self, **kw):
        self.strip_ = ref.Strip(**kw)
        self.dev[0] = self.strip_
        self.assertEqual(self.do("console", "ggskey", "1003", KEY.decode(), IV.decode()), ["1"])
        self.pair(5, "SF-GGS-PS10", MFG)
        self.run_ms(3000)
        return self.strip_

    def test_ggs_read_switch_schedule(self):
        s = self.strip()
        g = self.get(5)
        self.assertEqual((g["online"], g["level"], g["climate"], g["temp"], g["rh"], g["kind"]), (True, 4, True, 24.5, 61.0, "GGS AC10"))
        self.assertEqual(s.sets, [], "Lesen darf nichts schreiben")
        self.assertEqual(self.do("set", 5, 7), ["1"])
        self.run_ms(5000)
        self.assertEqual(s.sets, [{"keyPath": ["device", "light"], "light": {"modeType": 0, "mOnOff": 1, "mLevel": 70}}])
        self.assertEqual((self.get(5)["level"], self.do("err", 5)), (7, ["[]"]))
        self.assertEqual(self.do("channel", 5, 3), ["1"])
        self.run_ms(5000)
        self.do("set", 5, 10)
        self.run_ms(5000)
        count = len(s.sets)
        self.do("set", 5, 5)                                     # Dose ist schon an: kein weiteres Schreiben
        self.run_ms(5000)
        self.assertEqual(len(s.sets), count)
        self.assertEqual(s.sets[-1], {"keyPath": ["outlet", "O4"], "O4": {"modeType": 0, "mOnOff": 1, "timePeriod": [{"enabled": 1}]}})
        self.assertEqual(self.get(5)["level"], 10)
        self.do("channel", 5, 0)                                 # O1 laeuft nach Zeitplan
        self.run_ms(5000)
        before = len(s.sets)
        self.do("set", 5, 10)
        self.run_ms(5000)
        self.assertEqual(len(s.sets), before)
        self.assertIn("Zeitplan", self.do("err", 5)[0])

    def test_ggs_schedule_found_only_at_write_time(self):
        s = self.strip()
        s.light["light"]["modeType"] = 1                         # nach dem letzten Lesen umgestellt
        self.assertEqual(self.do("set", 5, 7), ["1"])
        self.run_ms(5000)
        self.assertEqual(s.sets, [])
        self.assertIn("Zeitplan", self.do("err", 5)[0])

    def test_ggs_bare_outlet_unconfirmed_bind(self):
        s = self.strip(bare={"O5"})
        self.assertEqual(self.do("bind", 6, 5, 4), ["1"])
        self.run_ms(3000)
        self.do("set", 6, 10)
        self.run_ms(5000)
        self.assertEqual(s.sets, [{"keyPath": ["outlet", "O5"], "O5": {"modeType": 0, "mOnOff": 1}}])
        self.assertEqual(sum(l.startswith("CONNECT") for l in self.log), 1, "eine Verbindung je Leiste")
        s.deaf = True
        self.do("set", 6, 0)
        self.run_ms(20000)
        self.assertIn("nicht bestaetigt", self.do("err", 6)[0])
        for bad in ((5, 11), (5, -1), (4, 1), (9, 1), (7, 1)):
            self.assertEqual(self.do("set", *bad), ["0"], bad)

    def test_ggs_needs_key_and_user_pairing(self):
        self.dev[0] = ref.Strip()
        self.run_ms(2000, each=lambda: self.do("adv", ADDR, "SF-GGS-PS10", MFG.hex(), -40))
        self.assertEqual(self.log, [], "ohne Kopplung keine Suche, keine Verbindung")
        self.pair(5, "SF-GGS-PS10", MFG)
        self.run_ms(30000, step=500)
        self.assertFalse(self.get(5)["ok"])
        self.assertIn("ggskey", self.do("err", 5)[0])
        self.assertFalse(any(l.startswith(("CONNECT", "WRITE")) for l in self.log))
        for line in ("ggskey 1003 kurz auchkurz", "ggskey 9 " + "a" * 16 + " " + "b" * 16, "ggskey 1003 " + "a" * 40 + " " + "b" * 16, "wifi x"):
            self.assertEqual(self.do("console", line), ["0"], line)

    def test_readonly_reboot_forget(self):
        self.strip()
        self.assertEqual(self.do("ro", 5, 1), ["1"])
        self.assertEqual(self.do("set", 5, 2), ["0"])
        self.log.clear()
        self.c("reboot")                                          # Kopplung, Schluessel und Sperre bleiben
        self.dev[0] = ref.Strip()
        self.run_ms(5000, each=lambda: self.do("adv", ADDR, "SF-GGS-PS10", MFG.hex(), -40))
        self.assertTrue(self.get(5)["online"])
        self.assertEqual(self.do("set", 5, 2), ["0"])
        self.do("forget", 5)
        self.assertFalse(self.get(5)["ok"])
        self.assertIn("DISCONNECT 0", self.log)

    def test_ggs_silence_disconnects_and_goes_offline(self):
        s = self.strip()

        async def nothing(*_a, **_k):
            pass
        s.write_gatt_char = nothing
        self.run_ms(70000, step=1000)
        self.assertIn("DISCONNECT 0", self.log)
        self.assertFalse(self.get(5)["online"])
        self.assertEqual(self.do("set", 5, 1), ["0"])

    def test_dimbox(self):
        box = ref.Box()
        self.dev[0] = box
        self.pair(5, "MH-DIMBOX", b"")

        def report():
            box.report()
            got, box.pending = box.pending, []
            for d in got:
                self.do("notify", 0, "ff01", d.hex())
        self.run_ms(1000)
        report()
        self.assertEqual((self.get(5)["online"], self.get(5)["level"], self.get(5)["kind"]), (True, 6, "Dimmer"))
        self.assertEqual(self.do("set", 5, 0), ["1"])
        self.run_ms(500)
        self.assertEqual((box.on, box.pwm, self.get(5)["level"]), (0, 58, 0))
        self.do("set", 5, 8)
        self.run_ms(500)
        self.assertEqual((box.on, box.pwm, self.get(5)["level"], self.do("err", 5)), (1, 80, 8, ["[]"]))

    def test_vivosun(self):
        answer = b"\x0d" + b"".join(v.to_bytes(2, "little", signed=True) for v in (400, 960, 0, -1, -1)) + b"\0"
        self.dev[0] = None                                       # nur mitschreiben
        self.pair(7, "ThermoBeacon2", b"")
        self.assertEqual([l for l in self.log if l.startswith(("SUB", "WRITE"))][:2], ["SUB 0 fff3", "WRITE 0 fff5 0d"])
        self.assertEqual(self.c("notify", 0, "fff3", answer.hex()), ["DISCONNECT 0"])
        g = self.get(7)
        self.assertEqual((g["online"], g["climate"], g["temp"], g["rh"], g["kind"]), (True, True, 25.0, 60.0, "THB-1S"))
        self.assertEqual(self.do("set", 7, 1), ["0"])
        self.assertEqual(self.do("ro", 7, 0), ["0"])
        self.run_ms(200000, step=1000)
        self.assertFalse(self.get(7)["online"])


if __name__ == "__main__":
    unittest.main()
