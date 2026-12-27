#!/usr/bin/env python3
"""Test of daytemp.py with a made-up KNMI (no network): make test-daytemp in lvgl_ui_recovered/src."""

import contextlib
import copy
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
    """Stations with a first and a last day. 209 never measures the temperature, 252 is at sea, 990 in the
    Caribbean; 392 has another form of id. KNMI labels a day with its end."""

    PLACES = {209: ("0-20000-0-06209", "06209", "Wind station"), 252: ("0-20000-0-06252", "06252", "Platform/AWS"),
              260: ("0-20000-0-06260", "06260", "Meteo site"), 375: ("0-20000-0-06375", "06375", "Aerodrome"),
              391: ("0-20000-0-06391", "06391", "Meteo site"), 392: ("0-528-0-06392", "06392", "Meteo site"),
              990: ("0-20000-0-78990", "78990", "Aerodrome")}

    def __init__(self):
        end = D(2026, 12, 25)
        self.span = {252: (D(1980, 1, 1), end), 260: (D(1901, 1, 1), end), 375: (D(1951, 1, 1), end),
                     391: (D(1990, 1, 1), D(2025, 9, 29)), 392: (D(2025, 10, 1), end)}
        self.fix = {}
        self.calls = []

    def temp(self, s, d):
        return self.fix.get((s, d), (d.toordinal() * 7 + s) % 200 - 50)

    def get(self, path, **q):
        if path == "/locations":
            return {"features": [{"id": i, "geometry": {"coordinates": [5 + s / 1000, 52 + s / 1000]},
                                  "properties": {"name": f"Station  {s} ", "type": t, "wmoId": w}}
                                 for s, (i, w, t) in self.PLACES.items()]}
        assert q["parameter-name"] == "TG"
        start, end = (D.fromisoformat(x[:10]) for x in q["datetime"].split("/"))
        only = path[len("/locations/"):] if path.startswith("/locations/") else None
        self.calls.append((path if only is None else int(only[-3:]), start - DAY, end - DAY))
        cov = []
        for s, (a, b) in self.span.items():
            if only not in (None, self.PLACES[s][0]):
                continue
            days = [d for i in range((end - start).days + 1) if a <= (d := start + i * DAY) - DAY <= b]
            if days:
                val = [self.temp(s, d - DAY) for d in days]
                cov.append({"domain": {"axes": {"t": {"values": [f"{d}T00:00:00Z" for d in days]}}},
                            "ranges": {"TG": {"values": [None if v is None else v / 10 for v in val]}},
                            "eumetnet:locationId": self.PLACES[s][0]})
        return {"type": "CoverageCollection", "coverages": cov}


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
        self.assertEqual([c[0] for c in self.knmi.calls], ["/cube", 260, 375, 392])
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
        self.assertEqual(self.knmi.calls, [("/cube", D(2026, 12, 11), D(2026, 12, 28))])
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
        self.knmi.fix[(260, D(2026, 12, 24))] = None
        self.run_day()
        self.assertTrue(self.read("260.txt").endswith(f"- {self.knmi.temp(260, D(2026, 12, 25))}\nend\n"))

    def test_strange_answers_change_nothing(self):
        self.run_day()
        before = {n: self.read(n) for n in os.listdir(self.dir)}
        real = self.knmi.get
        cube = real("/cube", **daytemp.period(D(2026, 12, 20), D(2026, 12, 26)))

        def changed(f):
            c = copy.deepcopy(cube)
            f(c["coverages"][1])
            return c
        bad = [{}, {"message": "quota exceeded"}, {"coverages": []}, {"coverages": [{}]},
               changed(lambda c: c["ranges"]["TG"]["values"].pop()),
               changed(lambda c: c["ranges"].clear()),
               changed(lambda c: c["domain"]["axes"]["t"].update(values=["2026-12-26T12:00:00Z"] * 7)),
               {"coverages": [dict(cube["coverages"][1], ranges={"TG": {"values": [999.0] * 7}})]}]
        for where in ("/locations", "/cube"):
            for b in bad[:3] if where == "/locations" else bad:
                self.knmi.get = lambda p, b=b, **q: b if p == where else real(p, **q)
                with self.assertRaises((ValueError, KeyError)):
                    self.run_day()
                self.assertEqual({n: self.read(n) for n in os.listdir(self.dir)}, before, b)

    def test_a_damaged_file_is_fetched_again(self):
        self.run_day()
        good = self.read("260.txt")
        with open(os.path.join(self.dir, "260.txt"), "w", encoding="utf-8") as f:
            f.write(good[:5000])
        self.run_day()
        self.assertEqual([c[0] for c in self.knmi.calls], ["/cube", 260])
        self.assertEqual(self.read("260.txt"), good)


if __name__ == "__main__":
    unittest.main()
