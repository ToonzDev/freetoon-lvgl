#!/usr/bin/env python3
"""
FreeToon: the average outdoor temperature of every day, per KNMI station.

Runs on the FreeToon VM once a day (systemd timer). The Toons use it to correct
gas use for the weather (docs/DEGREE-DAYS-PLAN.md). They read these files and
never KNMI itself: one small request a day for all Toons together.

Output (served by nginx as plain files), format in README.md:
  /srv/website/freetoon/daytemp/stations.txt      the stations a Toon can choose from
  /srv/website/freetoon/daytemp/<station>.txt     ten years of daily averages

The files are also this script's memory. A station without a file gets its
history once; after that only the last days are asked, for all stations at once,
which also picks up KNMI's corrections. A failed or strange answer changes nothing.

Data: KNMI, daily observations (TG), CC BY 4.0. A day runs from 0 to 24 h UTC.
Stdlib only (the VM's python3, no venv).

  daytemp.py [output directory]
"""

import datetime
import os
import sys
import tempfile
import time
import urllib.request

URL = "https://www.daggegevens.knmi.nl/klimatologie/daggegevens?stns={stns}&vars=TG&start={start}&end={end}"
OUT_DIR = "/srv/website/freetoon/daytemp"
UA = "daytemp/1.0"
YEARS = 10                  # from 1 January, ten years back: at most 4018 days (the Toon takes 4096)
REFETCH_DAYS = 14           # asked again every day, for corrections
LIST_WITHIN_DAYS = 10       # offered while its newest day is at most this much older than the newest of all
LIST_YEARS = 2              # ... and when this many years are nearly complete
LIST_COMPLETE = 0.95
PAUSE_S = 1.0               # between the history requests of a first run
DAY = datetime.timedelta(days=1)


def log(msg):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), msg, flush=True)


def fetch(stns, start, end):
    url = URL.format(stns=stns, start=start.strftime("%Y%m%d"), end=end.strftime("%Y%m%d"))
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=60) as r:
        return r.read().decode("utf-8", "replace")


def parse_knmi(text):
    """KNMI's CSV -> ({station: (lat, lon, name)}, {station: {date: tenths of a degree}})."""
    places, temps = {}, {}
    for line in text.splitlines():
        if line.startswith("#"):                          # "# 260  5.180  52.100  1.90  De Bilt"
            p = line[1:].split()
            if len(p) >= 5 and len(p[0]) == 3 and p[0].isdigit():
                try:
                    places[int(p[0])] = (float(p[2]), float(p[1]), " ".join(p[4:]))
                except ValueError:
                    pass
            continue
        p = [x.strip() for x in line.split(",")]
        if len(p) != 3 or not p[2]:                       # no value: this station does not measure it
            continue
        try:
            day = datetime.datetime.strptime(p[1], "%Y%m%d").date()
            station, t = int(p[0]), int(p[2])
        except ValueError:
            continue
        if -300 <= t <= 400:
            temps.setdefault(station, {})[day] = t
    return places, temps


def format_station(station, temps):
    first, last = min(temps), max(temps)
    n = (last - first).days + 1
    vals = [str(temps.get(first + i * DAY, "-")) for i in range(n)]
    rows = [" ".join(vals[i:i + 30]) for i in range(0, n, 30)]
    return "daytemp 1 {} {} {}\n{}\nend\n".format(station, first.strftime("%Y%m%d"), n, "\n".join(rows))


def parse_station(text):
    w = text.split()
    if w[:2] != ["daytemp", "1"] or w[-1] != "end" or len(w) != 6 + int(w[4]):
        raise ValueError("not a whole station file")
    first = datetime.datetime.strptime(w[3], "%Y%m%d").date()
    return {first + i * DAY: int(v) for i, v in enumerate(w[5:-1]) if v != "-"}


def format_stations(places, stations):
    rows = ["{} {:.3f} {:.3f} {}\n".format(s, *places[s]) for s in sorted(stations)]
    return "daytemp-stations 1 {}\n{}end\n".format(len(rows), "".join(rows))


def usable(temps, newest):
    """May a Toon choose this station? A station that moved or stopped drops out."""
    if (newest - max(temps)).days > LIST_WITHIN_DAYS:
        return False
    want = 365 * LIST_YEARS
    return sum(1 for d in temps if (newest - d).days < want) >= want * LIST_COMPLETE


def write_if_changed(path, text):
    try:
        with open(path, encoding="utf-8") as f:
            if f.read() == text:
                return False
    except (OSError, ValueError):
        pass
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path), prefix=".dt-")
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        os.chmod(tmp, 0o644)
        os.replace(tmp, path)
    except BaseException:
        os.unlink(tmp)
        raise
    return True


def load(out_dir):
    known = {}
    for name in os.listdir(out_dir):
        if name[:-4].isdigit() and name.endswith(".txt"):
            try:
                with open(os.path.join(out_dir, name), encoding="utf-8") as f:
                    known[int(name[:-4])] = parse_station(f.read())
            except (OSError, ValueError, IndexError) as e:
                log(f"{name}: {e}: fetching its history again")
    return known


def update(out_dir, today, get=fetch, pause=PAUSE_S):
    os.makedirs(out_dir, exist_ok=True)
    known = load(out_dir)
    oldest = datetime.date(today.year - YEARS, 1, 1)
    # From the newest day we have, so a server that was off for a month catches up.
    newest = max((max(t) for t in known.values()), default=today)
    places, recent = parse_knmi(get("ALL", min(newest, today) - REFETCH_DAYS * DAY, today))
    if not recent:
        raise ValueError("no temperatures in KNMI's answer")

    new = sorted(s for s in recent if s not in known)
    for i, s in enumerate(new):
        if i:
            time.sleep(pause)
        known[s] = parse_knmi(get(s, oldest, today))[1].get(s, {})
    for s, t in recent.items():
        known[s].update(t)

    changed = 0
    for s in list(known):
        known[s] = {d: v for d, v in known[s].items() if oldest <= d <= today}
        if not known[s]:
            del known[s]
        elif s in recent or s in new:
            changed += write_if_changed(os.path.join(out_dir, f"{s}.txt"), format_station(s, known[s]))
    newest = max(max(t) for t in known.values())
    offered = [s for s in known if s in places and usable(known[s], newest)]
    if not offered:
        raise ValueError("no usable station: the list stays as it was")
    write_if_changed(os.path.join(out_dir, "stations.txt"), format_stations(places, offered))
    log(f"up to {newest}: {len(offered)} stations offered, {changed} files changed"
        + (f", history fetched for {len(new)}" if new else ""))
    return offered


if __name__ == "__main__":
    try:
        update(sys.argv[1] if len(sys.argv) > 1 else OUT_DIR,
               datetime.datetime.now(datetime.timezone.utc).date())
    except Exception as e:                                # the timer tries again tomorrow; the files stay
        log(f"error: {e}")
        sys.exit(1)
