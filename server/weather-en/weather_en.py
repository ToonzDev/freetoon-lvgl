#!/usr/bin/env python3
"""
FreeToon: the Buienradar weather report in English.

Runs on the FreeToon VM every 15 minutes (systemd timer). Buienradar publishes
its weather report (weerbericht) in Dutch only; a Toon in English mode shows this
translation instead. The report changes a few times a day: Google Cloud
Translation is only called when its "published" time changed, so the cost stays
far inside the free tier however many Toons read the result.

Output (served by nginx as a plain file):
  /srv/website/freetoon/weatherreport_en.json
  {"published": "<as in the Buienradar feed>", "title": "...", "text": "...",
   "translated_at": <unix time>, "source": "buienradar.nl", "translator": "Google"}
A Toon uses it only when "published" equals the report it fetched itself, so a
stale translation is never shown next to a newer Dutch report.

Data: Buienradar (non-commercial use, source named: the Toon shows
"Source: www.buienradar.nl" and "Translated by Google").

Key: one line in /etc/freetoon/google_translate.key (root only). Without it the
script logs and leaves the output as it is.

Monthly limit: about 4 reports a day of ~2,200 characters is ~300,000 a month,
inside Google's free 500,000. The characters sent are counted per calendar month
(UTC) in /var/lib/freetoon-weather-en/usage.json; past MONTHLY_LIMIT the script
stops translating until the next month, and the Toons keep the Dutch text.
Stdlib only (the VM's python3, no venv).
"""

import json
import os
import sys
import tempfile
import time
import urllib.parse
import urllib.request

FEED_URL = "https://data.buienradar.nl/2.0/feed/json"
TRANSLATE_URL = "https://translation.googleapis.com/language/translate/v2"
KEY_FILE = "/etc/freetoon/google_translate.key"
OUT_DIR = "/srv/website/freetoon"
OUT_FILE = os.path.join(OUT_DIR, "weatherreport_en.json")
UA = "FreeToon-weather-en/1.0"
USAGE_FILE = "/var/lib/freetoon-weather-en/usage.json"
MONTHLY_LIMIT = 450_000                           # characters; Google's free tier is 500,000


def log(msg):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), msg, flush=True)


def fetch_json(url, data=None, timeout=30):
    req = urllib.request.Request(url, data=data, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8"))


def current_output():
    try:
        with open(OUT_FILE, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def translate(key, texts):
    body = urllib.parse.urlencode(
        [("q", t) for t in texts] + [("source", "nl"), ("target", "en"), ("format", "text")]
    ).encode("utf-8")
    url = TRANSLATE_URL + "?" + urllib.parse.urlencode({"key": key})
    res = fetch_json(url, data=body)
    out = [t["translatedText"] for t in res["data"]["translations"]]
    if len(out) != len(texts):
        raise ValueError("translation count mismatch")
    return out


def write_atomic(path, obj, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path), prefix=".wr-")
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        # compact, like the Buienradar feed: the Toon's small JSON reader wants "key":"value"
        json.dump(obj, f, ensure_ascii=False, separators=(",", ":"))
    os.chmod(tmp, mode)
    os.replace(tmp, path)


def load_usage():
    """This month's count: {"month": "YYYY-MM", "chars": n, "limit_logged": "<published>"}.
    A new month (or a missing/broken file) starts again at 0."""
    month = time.strftime("%Y-%m", time.gmtime())
    try:
        with open(USAGE_FILE, encoding="utf-8") as f:
            u = json.load(f)
        if u.get("month") == month and isinstance(u.get("chars"), int):
            return u
    except (OSError, ValueError):
        pass
    return {"month": month, "chars": 0}


def main():
    feed = fetch_json(FEED_URL)
    wr = (feed.get("forecast") or {}).get("weatherreport") or {}
    published = wr.get("published") or ""
    title = wr.get("title") or ""
    text = wr.get("text") or ""
    if not published or not text:
        log("no weather report in the feed: nothing to do")
        return 0
    if current_output().get("published") == published:
        return 0                                  # already translated: no API call
    try:
        with open(KEY_FILE, encoding="utf-8") as f:
            key = f.read().strip()
    except OSError:
        log(f"no key in {KEY_FILE}: report of {published} not translated")
        return 0
    n = len(title) + len(text)
    usage = load_usage()
    if usage["chars"] + n > MONTHLY_LIMIT:
        if usage.get("limit_logged") != published:   # once per report, not every 15 minutes
            log(f"monthly limit: {usage['chars']} + {n} > {MONTHLY_LIMIT} characters in "
                f"{usage['month']}: report of {published} not translated")
            usage["limit_logged"] = published
            write_atomic(USAGE_FILE, usage, 0o600)
        return 0
    title_en, text_en = translate(key, [title, text])
    usage["chars"] += n                           # counted once Google has answered (and billed)
    write_atomic(USAGE_FILE, usage, 0o600)
    write_atomic(OUT_FILE, {
        "published": published,
        "title": title_en,
        "text": text_en,
        "translated_at": int(time.time()),
        "source": "buienradar.nl",
        "translator": "Google",
    })
    log(f"translated the report of {published} ({n} characters, "
        f"{usage['chars']}/{MONTHLY_LIMIT} in {usage['month']})")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:                        # a failed round: the timer tries again
        log(f"error: {e}")
        sys.exit(1)
