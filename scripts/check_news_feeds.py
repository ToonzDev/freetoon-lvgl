#!/usr/bin/env python3
"""Check the known news feeds of the Nieuwslezer (the table in lvgl_ui_recovered/src/settings_news.c, between
KNOWN-FEEDS-BEGIN and KNOWN-FEEDS-END).

A feed passes when
  - it answers within the time limit,
  - it holds at least one <item> or <entry>,
  - its newest article is not older than --max-age-days (default 30): a feed that still answers but stopped
    publishing (the old CNN feed, the old Tweakers feed on feedburner) fails too,
  - it is not bigger than --max-kb (default 800 KB): the Toon fetches every feed every 15 minutes.

One request per feed, one after the other, so a run of ~35 feeds is a few dozen requests.
Exit code 0 when all pass, 1 when one fails (the failing ones are listed). Usage: scripts/check_news_feeds.py [--max-age-days N]
"""
import argparse, datetime, email.utils, re, subprocess, sys, time
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "lvgl_ui_recovered" / "src" / "settings_news.c"


def known_feeds():
    text = SRC.read_text()
    block = text.split("KNOWN-FEEDS-BEGIN", 1)[1].split("KNOWN-FEEDS-END", 1)[0]
    return re.findall(r'\{\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]+)"\s*\}', block)


def fetch(url):
    r = subprocess.run(["curl", "-s", "-L", "-m", "20", "--max-filesize", "5000000", "-A", "Mozilla/5.0 (freetoon-news-check)", url],
                       capture_output=True)
    return r.stdout


def newest(xml):
    best = None
    for m in re.findall(r"<(?:pubDate|dc:date|published|updated)>([^<]+)<", xml):
        d = None
        try:
            d = email.utils.parsedate_to_datetime(m.strip())
        except Exception:
            try:
                d = datetime.datetime.fromisoformat(m.strip().replace("Z", "+00:00"))
            except Exception:
                continue
        if d is None:
            continue
        if d.tzinfo is None:
            d = d.replace(tzinfo=datetime.timezone.utc)
        if best is None or d > best:
            best = d
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-age-days", type=int, default=30)
    ap.add_argument("--max-kb", type=int, default=800)
    a = ap.parse_args()
    feeds = known_feeds()
    if not feeds:
        print("no feeds found in", SRC)
        return 1
    now = datetime.datetime.now(datetime.timezone.utc)
    bad = []
    for name, cat, url in feeds:
        raw = fetch(url)
        xml = raw.decode("utf-8", "ignore")
        items = len(re.findall(r"<item[ >]|<entry[ >]", xml))
        d = newest(xml)
        age = (now - d).days if d else None
        why = []
        if not raw:
            why.append("no answer")
        elif items == 0:
            why.append("no articles")
        if d is None and items:
            why.append("no dates")
        elif age is not None and age > a.max_age_days:
            why.append("newest article is %d days old" % age)
        if len(raw) > a.max_kb * 1024:
            why.append("%d KB is too big" % (len(raw) // 1024))
        print("%-4s %-18s %-10s items=%-4d age=%-5s %s" % ("FAIL" if why else "ok", name, cat, items, age, "; ".join(why)))
        if why:
            bad.append((name, url, why))
        time.sleep(0.5)
    if bad:
        print("\n%d of %d feeds failed:" % (len(bad), len(feeds)))
        for name, url, why in bad:
            print("  %s  %s  (%s)" % (name, url, "; ".join(why)))
        return 1
    print("\nall %d feeds ok" % len(feeds))
    return 0


if __name__ == "__main__":
    sys.exit(main())
