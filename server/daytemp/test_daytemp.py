#!/usr/bin/env python3
"""Test of daytemp.py with a made-up KNMI (no network): make test-daytemp in lvgl_ui_recovered/src."""

import contextlib
import datetime
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import daytemp  # noqa: E402

D = datetime.date
DAY = daytemp.DAY
TODAY = D(2026, 12, 27)


class Knmi:
    """Stations with a first and a last day; 209 is listed but never measures the temperature."""

    def __init__(self):
        self.span = {260: (D(1901, 1, 1), D(2026, 12, 25)), 375: (D(1951, 1, 1), D(2026, 12, 25)),
                     391: (D(1990, 1, 1), D(2025, 9, 29)), 392: (D(2025, 10, 1), D(2026, 12, 25))}
        self.fix = {}
        self.calls = []

    def temp(self, s, d):
        return self.fix.get((s, d), (d.toordinal() * 7 + s) % 200 - 50)

    def get(self, stns, start, end):
        self.calls.append((stns, start, end))
        out = ["# STN  LON(east)  LAT(north)  ALT(m)  NAME", "# 209   4.518  52.465  0.00  IJmond"]
        rows = []
        for s, (a, b) in self.span.items():
            if stns not in ("ALL", s):
                continue
            out.append(f"# {s}   5.{s}  52.{s}  1.90  Station {s}     ")
            d = max(start, a)
            while d <= min(end, b):
                rows.append(f"  {s},{d:%Y%m%d},{self.temp(s, d):5}")
                d += DAY
        if stns == "ALL":
            rows += [f"  209,{start:%Y%m%d},     "]
        return "\n".join(out + ["# STN,YYYYMMDD,   TG"] + rows) + "\n"


class DaytempTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        self.knmi = Knmi()

    def tearDown(self):
        self.tmp.cleanup()

    def run_day(self, today=TODAY):
        self.knmi.calls = []
        with contextlib.redirect_stdout(io.StringIO()) as out:
            r = daytemp.update(self.dir, today, self.knmi.get, 0)
        self.said = out.getvalue()
        return r

    def read(self, name):
        with open(os.path.join(self.dir, name), encoding="utf-8") as f:
            return f.read()

    def test_first_run_fetches_history_once(self):
        self.assertEqual(sorted(self.run_day()), [260, 375])
        self.assertEqual([c[0] for c in self.knmi.calls], ["ALL", 260, 375, 392])
        t = daytemp.parse_station(self.read("260.txt"))
        self.assertEqual((min(t), max(t), len(t)), (D(2016, 1, 1), D(2026, 12, 25), 4012))
        self.assertTrue(all(v == self.knmi.temp(260, d) for d, v in t.items()))
        self.assertEqual(self.read("stations.txt"), "daytemp-stations 1 2\n260 52.260 5.260 Station 260\n"
                                                    "375 52.375 5.375 Station 375\nend\n")

    def test_next_day_asks_only_the_last_days(self):
        self.run_day()
        self.knmi.span[260] = (D(1901, 1, 1), D(2026, 12, 26))
        self.knmi.fix[(260, D(2026, 12, 20))] = 123                   # KNMI corrects a day
        self.run_day(TODAY + DAY)
        self.assertEqual(self.knmi.calls, [("ALL", D(2026, 12, 11), D(2026, 12, 28))])
        t = daytemp.parse_station(self.read("260.txt"))
        self.assertEqual((max(t), len(t), t[D(2026, 12, 20)]), (D(2026, 12, 26), 4013, 123))

    def test_catches_up_after_a_month_off(self):
        self.run_day()
        for s in (260, 375, 392):
            self.knmi.span[s] = (self.knmi.span[s][0], D(2027, 2, 3))
        self.run_day(D(2027, 2, 5))
        t = daytemp.parse_station(self.read("260.txt"))
        self.assertEqual((min(t), max(t)), (D(2017, 1, 1), D(2027, 2, 3)))    # and 2016 is let go
        self.assertEqual(len(t), (max(t) - min(t)).days + 1)

    def test_a_moved_station(self):
        self.knmi.span[391] = (D(1990, 1, 1), D(2026, 12, 25))
        self.assertIn(391, self.run_day())
        for s in (260, 375, 392):
            self.knmi.span[s] = (self.knmi.span[s][0], D(2027, 10, 15))
        r = self.run_day(D(2027, 10, 17))
        self.assertNotIn(391, r)                                      # stopped: not offered, the file stays
        self.assertTrue(os.path.exists(os.path.join(self.dir, "391.txt")))
        self.assertIn(392, r)                                         # its successor has two years by now

    def test_missing_days(self):
        real = self.knmi.get
        self.knmi.get = lambda *a: "\n".join(x for x in real(*a).split("\n") if "260,20261224" not in x)
        self.run_day()
        self.assertTrue(self.read("260.txt").endswith(f"- {self.knmi.temp(260, D(2026, 12, 25))}\nend\n"))

    def test_strange_answers_change_nothing(self):
        self.run_day()
        before = {n: self.read(n) for n in os.listdir(self.dir)}
        for bad in ("", "<html>502 Bad Gateway</html>", "# only a header\n", "  260,20261226,9999\n",
                    "  260,2026122x,  50\n", "260,20261226\n"):
            self.knmi.get = lambda *a, b=bad: b
            with self.assertRaises(ValueError):
                self.run_day()
            self.assertEqual({n: self.read(n) for n in os.listdir(self.dir)}, before, bad)

    def test_a_damaged_file_is_fetched_again(self):
        self.run_day()
        good = self.read("260.txt")
        with open(os.path.join(self.dir, "260.txt"), "w", encoding="utf-8") as f:
            f.write(good[:5000])
        self.run_day()
        self.assertEqual([c[0] for c in self.knmi.calls], ["ALL", 260])
        self.assertEqual(self.read("260.txt"), good)


if __name__ == "__main__":
    unittest.main()
