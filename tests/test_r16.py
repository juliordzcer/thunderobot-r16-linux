"""Hardware-free tests: python3 tests/test_r16.py"""
import importlib.machinery
import importlib.util
import os
import pathlib
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
TMP = tempfile.TemporaryDirectory()
os.environ.update(XDG_CONFIG_HOME=TMP.name, XDG_STATE_HOME=TMP.name)
loader = importlib.machinery.SourceFileLoader("r16", str(ROOT / "r16"))
r16 = importlib.util.module_from_spec(importlib.util.spec_from_loader("r16", loader))
loader.exec_module(r16)


def event(values):
    d = bytearray(32)
    for offset, value in values.items():
        d[offset] = value
    return bytes(d)


class Tests(unittest.TestCase):
    def setUp(self):
        self.calls = []
        r16.notify = lambda text, icon="": self.calls.append(text)
        r16.try_write = lambda name, value: self.calls.append((name, value))
        r16.write_node = lambda name, text: self.calls.append(text)
        r16.microphone = lambda: self.calls.append("mic")
        r16.camera = lambda: self.calls.append("camera")
        r16.airplane = lambda: self.calls.append("airplane")
        r16.save_conf(r16.copy.deepcopy(r16.BASE))

    def test_osd_keys(self):
        for code, call in ((0x34, "mic"), (0x39, "camera"), (0xF0, "airplane"), (0x30, "Fans back to normal")):
            r16.handle_osd(event({0: code}))
            self.assertEqual(self.calls[-1], call)

    def test_mode_key_keeps_brightness(self):
        r16.handle_cc(event({0: 0, 7: 1}))
        c = r16.load_conf()
        self.assertEqual(c["usage"], "saver")
        self.assertNotEqual(c["lights"]["brightness"], 0)
        self.assertIn(("event_clear", 2), self.calls)

    def test_each_mode_remembers_its_lights(self):
        c = r16.load_conf()
        r16.use_mode(c, "gaming")
        c["lights"]["left"] = "123456"
        r16.use_mode(c, "high")
        r16.use_mode(c, "gaming")
        self.assertEqual(c["lights"]["left"], "123456")

    def test_charger(self):
        c = r16.load_conf()
        r16.use_mode(c, "gaming")
        self.assertTrue(r16.check_charger(c, False))
        self.assertEqual(c["usage"], "saver")
        self.assertTrue(r16.check_charger(c, True))
        self.assertEqual(c["usage"], "gaming")

    def test_config_round_trip(self):
        c = r16.load_conf()
        c.update(win_lock=True, breath=3.7)
        c["fans"]["profile"] = "strong"
        c["lights"].update(mode="wallpaper", logo_mode="theme", brightness=1)
        r16.save_conf(c)
        self.assertEqual(r16.load_conf(), c)

    def test_fan_curve(self):
        curve = r16.FAN_PROFILES["balanced"]
        self.assertEqual([r16.interpolate(curve, t) for t in (20, 65, 120)], [30, 52, 100])

    def test_dominant_color(self):
        self.assertEqual(r16.dominant([(120, 120, 120)] * 50), "ffffff")
        self.assertTrue(r16.dominant([(200, 20, 20)] * 50).startswith("ff"))


if __name__ == "__main__":
    unittest.main()
