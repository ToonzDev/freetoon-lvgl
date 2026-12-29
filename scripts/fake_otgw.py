#!/usr/bin/env python3
"""A fake OTGW-firmware for the simulator and the tests: the REST API of the three firmware generations.

  python3 scripts/fake_otgw.py [--port 8099] [--api 2|1|0] [--limit] [--fields N]

  --api 2   firmware 1.2.0 and later: /api/v2 answers, /api/v0 and /api/v1 give 410 "API version removed; use /api/v2"
  --api 1   older firmware: /api/v1 and /api/v0 answer, /api/v2 gives 404
  --api 0   the oldest: only /api/v0 answers
  --limit   one otmonitor per 1.5 s, otherwise 429 (as the real gateway)
  --fields  how many extra "unknown" fields to add after the standard ones (to test "Overig" and scrolling)

In the simulator: SIM_OTGW_HOST=127.0.0.1:8099 toonui-sim heater out.ppm
"""
import argparse, json, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# name, value, unit  (the standard set of OTGW-firmware; the values of a boiler that heats)
FIELDS = [
    ("flamestatus", "ON", ""), ("chmodus", "ON", ""), ("chenable", "ON", ""), ("ch2modus", "OFF", ""), ("ch2enable", "OFF", ""),
    ("dhwmode", "OFF", ""), ("dhwenable", "ON", ""), ("diagnosticindicator", "OFF", ""), ("faultindicator", "OFF", ""),
    ("coolingmodus", "OFF", ""), ("coolingactive", "OFF", ""), ("otcactive", "OFF", ""), ("servicerequest", "OFF", ""),
    ("lockoutreset", "OFF", ""), ("lowwaterpressure", "OFF", ""), ("gasflamefault", "OFF", ""), ("airtemp", "OFF", ""),
    ("waterovertemperature", "OFF", ""),
    ("outsidetemperature", 6.5, "°C"), ("roomtemperature", 20.1, "°C"), ("roomsetpoint", 21.0, "°C"), ("remoteroomsetpoint", 0.0, "°C"),
    ("controlsetpoint", 55.0, "°C"), ("relmodlvl", 38.0, "%"), ("maxrelmodlvl", 100.0, "%"),
    ("boilertemperature", 48.5, "°C"), ("returnwatertemperature", 39.0, "°C"), ("dhwtemperature", 52.0, "°C"),
    ("dhwsetpoint", 60.0, "°C"), ("maxchwatersetpoint", 80.0, "°C"), ("chwaterpressure", 1.6, "bar"),
    ("oemdiagnosticcode", 0, ""), ("oemfaultcode", 0, ""), ("numberofsensors", 0, ""),
]
STAMP = 1234567

def fields(extra, gen):
    f = list(FIELDS)
    if gen < 2:
        f = [(("relmodlevel" if n == "relmodlvl" else n), v if not isinstance(v, str) else v.title(), u) for n, v, u in f]   # "On", "Off"
    for i in range(extra):
        f.append((f"unknown{i:02d}", i, ""))
    return f

class H(BaseHTTPRequestHandler):
    api = 2; limit = False; extra = 0; last = 0.0
    def log_message(self, *a): pass
    def send(self, code, body, ctype="application/json"):
        b = body.encode() if isinstance(body, str) else body
        self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        p = self.path.split("?")[0]
        gen = None
        for g in (0, 1, 2):
            if p.startswith(f"/api/v{g}/"): gen = g
        if gen is None: return self.send(404, '{"error":"not found"}')
        if self.api == 2 and gen < 2: return self.send(410, '{"error":"API version removed; use /api/v2"}')
        if self.api < 2 and gen == 2: return self.send(404, '{"error":"not found"}')
        if self.api == 1 and gen == 0 and False: return self.send(404, "")
        if self.api == 0 and gen != 0: return self.send(404, '{"error":"not found"}')
        if p.endswith("/otgw/otmonitor"):
            now = time.time()
            if self.limit and now - H.last < 1.5:
                self.send_response(429); self.send_header("Retry-After", "2"); self.send_header("Content-Length", "0"); self.end_headers(); return
            H.last = now
            f = fields(self.extra, gen)
            if gen == 2:
                body = {"otmonitor": {n: {"value": v, "unit": u, "lastupdated": STAMP} for n, v, u in f}}
            else:
                body = {"otmonitor": [{"name": n, "value": v, "unit": u, "epoch": 1700000000} for n, v, u in f]}
            return self.send(200, json.dumps(body))
        if p.endswith("/health") or p.endswith("/settings"): return self.send(200, '{"status":"ok"}')
        self.send(404, '{"error":"not found"}')
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0); self.rfile.read(n)
        p = self.path
        if p == "/api/v2/otgw/commands" and self.api == 2: return self.send(202, '{"status":"queued"}')
        if p.startswith("/api/v0/") and self.api < 2: return self.send(200, "Status:0")
        if p.startswith("/api/v1/") and self.api == 1: return self.send(200, "Status:0")
        self.send(410 if self.api == 2 else 404, '{"error":"API version removed; use /api/v2"}')

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8099); ap.add_argument("--api", type=int, default=2, choices=(0, 1, 2))
    ap.add_argument("--limit", action="store_true"); ap.add_argument("--fields", type=int, default=0)
    a = ap.parse_args()
    H.api, H.limit, H.extra = a.api, a.limit, a.fields
    ThreadingHTTPServer(("127.0.0.1", a.port), H).serve_forever()
