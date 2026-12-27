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

Data: KNMI Data Platform, EDR API, daily validated observations (TG), CC BY 4.0. A
day runs from 0 to 24 h UTC, and KNMI labels it with its END: "26 Dec 00:00" is
the 25th.

Key: one line in /etc/freetoon/knmi.key (root only), or the file named in
KNMI_KEY_FILE. Stdlib only (the VM's python3, no venv).

  daytemp.py [output directory]
"""

import datetime
import json
import os
import sys
import tempfile
import time
import urllib.parse
import urllib.request

API = ("https://api.dataplatform.knmi.nl/edr/v1/collections/"
       "daily-in-situ-meteorological-observations-validated")
KEY_FILE = "/etc/freetoon/knmi.key"
BBOX = "3.0,50.6,7.4,53.7"  # the Netherlands: west, south, east, north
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


def fetch(path, **query):
    """GET a part of the collection as JSON."""
    with open(os.environ.get("KNMI_KEY_FILE", KEY_FILE), encoding="utf-8") as f:
        key = f.read().strip()
    url = API + path + ("?" + urllib.parse.urlencode(query) if query else "")
    req = urllib.request.Request(url, headers={"User-Agent": UA, "Authorization": key})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read().decode("utf-8"))


def period(start, end):
    """The query for the days start up to and including end, as KNMI labels them."""
    return {"parameter-name": "TG",
            "datetime": "{}T00:00:00Z/{}T00:00:00Z".format(start + DAY, end + DAY)}


def parse_places(answer):
    """KNMI's locations -> {number: (id, lat, lon, name)}, on land in the Netherlands."""
    places = {}
    for f in answer.get("features") or []:
        p = f["properties"]
        wmo = str(p.get("wmoId") or "")                   # "06260"; the id has no fixed form
        if len(wmo) != 5 or not wmo.isdigit() or not wmo.startswith("06") or "Platform" in p.get("type", ""):
            continue                                      # the Caribbean, the sea
        lon, lat = f["geometry"]["coordinates"][:2]
        places[int(wmo[2:])] = (f["id"], float(lat), float(lon), " ".join(p["name"].split()))
    if not places:
        raise ValueError("no stations in KNMI's answer")
    return places


def parse_temps(answer, places):
    """KNMI's CoverageJSON -> {number: {date: tenths of a degree}}."""
    number = {p[0]: s for s, p in places.items()}
    temps = {}
    for c in answer.get("coverages") or []:
        s = number.get(c["eumetnet:locationId"])
        if s is None:
            continue
        labels, values = c["domain"]["axes"]["t"]["values"], c["ranges"]["TG"]["values"]
        if len(labels) != len(values):
            raise ValueError(f"station {s}: {len(labels)} days, {len(values)} values")
        for label, v in zip(labels, values):
            if v is None or not -30 <= v <= 40:
                continue
            if label[10:] != "T00:00:00Z":                # another kind of day than we count with
                raise ValueError(f"station {s}: a day ends at {label}")
            day = datetime.datetime.strptime(label[:10], "%Y-%m-%d").date() - DAY
            temps.setdefault(s, {})[day] = round(v * 10)
    return temps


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
    rows = ["{} {:.3f} {:.3f} {}\n".format(s, *places[s][1:]) for s in sorted(stations)]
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
    places = parse_places(get("/locations"))
    recent = parse_temps(get("/cube", bbox=BBOX, **period(min(newest, today) - REFETCH_DAYS * DAY, today)), places)
    if not recent:
        raise ValueError("no temperatures in KNMI's answer")

    new = sorted(s for s in recent if s not in known)
    for i, s in enumerate(new):
        if i:
            time.sleep(pause)
        path = "/locations/" + urllib.parse.quote(places[s][0])
        known[s] = parse_temps(get(path, **period(oldest, today)), places).get(s, {})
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
