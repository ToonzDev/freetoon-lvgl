#!/usr/bin/env python3
"""Broken network answers for the simulator's `nettest` (scripts/net_broken.sh runs it).

One kind of broken answer per run, named by NET_BAD_MODE:
  empty      200 with no body
  garbage    8 KB of random bytes (fixed seed, so a failure repeats)
  html       an HTML error page where JSON is expected
  truncated  JSON cut off in the middle
  wrongtype  JSON with the usual keys, but of the wrong type (a string for a list, null, numbers)
  longstr    JSON with 20 000-character texts
  nul        JSON with NUL bytes inside
  deep       100 000 nested brackets
  huge       3 MB of JSON
  okempty    a well-formed "ok, nothing new", but at once (a long poll that does not wait)
  error      HTTP 500 (server) or curl exit 22 with no output
  slow       no answer within curl's --max-time (curl exit 28); the server waits 30 s

Two roles:
  net_broken.py serve <port>   an HTTP server on 127.0.0.1 for the plain http:// hosts (Home Assistant, Homey,
                               Domoticz, Hue, HomeWizard ...), which toonui reads over a socket without curl
  net_broken.py curl <args>    stands in for /usr/bin/curl: no network, the same answer as the server
"""
import os
import random
import sys
import time

MODES = ["empty", "garbage", "html", "truncated", "wrongtype", "longstr", "nul", "deep", "huge", "okempty", "error",
         "slow"]


def body(mode):
    if mode == "empty":
        return b""
    if mode == "garbage":
        r = random.Random(7)
        return bytes(r.randrange(256) for _ in range(8192))
    if mode == "html":
        return b"<html><head><title>502 Bad Gateway</title></head><body><h1>502 Bad Gateway</h1></body></html>"
    if mode == "truncated":
        return (b'{"result":[{"idx":"1","Name":"Lamp","Data":"On","Type":"Light"},{"idx":"2","Na'
                b'me":"Tem') + b'{"state":"on","attributes":{"friendly_name":"Wo'
    if mode == "wrongtype":
        return (b'{"result":"x","status":1,"state":[],"attributes":"none","data":null,"current":[],'
                b'"list":{},"properties":7,"hourly":"x","daily":{"time":3},"items":true,"lights":[1,2],'
                b'"entity_id":5,"events":"none","ok":"yes","error_code":"e","value":{},"name":[]}')
    if mode == "longstr":
        a = "A" * 20000
        return ('{"name":"%s","state":"%s","result":[{"Name":"%s","Data":"%s"}],"title":"%s"}'
                % (a, a, a, a, a)).encode()
    if mode == "nul":
        return b'{"state":"on\x00off","result":[\x00],"name":"\x00","ok":true}\x00{"x":1}'
    if mode == "deep":
        return b"[" * 100000 + b'{"a":' * 1000
    if mode == "okempty":                              # a well-formed "nothing new", but at once (no long poll)
        return b'{"ok":true,"result":[],"status":"OK","state":"unknown"}'
    if mode == "huge":
        return b'{"result":[' + b",".join(b'{"idx":"%d","Name":"Device %d","Data":"On"}' % (i, i)
                                         for i in range(60000)) + b"]}"
    return b""


def note(kind, what):
    """One line per request in $NET_LOG, so the run can show that toonui really asked (a test that sees no
    request tests nothing)."""
    p = os.environ.get("NET_LOG")
    if p:
        with open(p, "a") as f:
            f.write("%s %s\n" % (kind, what))


def curl(args):
    """Act as curl: honour -o FILE, --max-time N and -w (http_code); ignore everything else."""
    mode = os.environ.get("NET_BAD_MODE", "empty")
    urls = [a for a in args if a.startswith(("http://", "https://"))]
    note("curl", urls[-1].split("?")[0] if urls else "? " + " ".join(args)[:160])
    out, max_time, wfmt = None, 8, None
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("-o", "--output") and i + 1 < len(args):
            out = args[i + 1]; i += 1
        elif a in ("-m", "--max-time") and i + 1 < len(args):
            try:
                max_time = float(args[i + 1])
            except ValueError:
                pass
            i += 1
        elif a in ("-w", "--write-out") and i + 1 < len(args):
            wfmt = args[i + 1]; i += 1
        i += 1
    if mode == "slow":
        time.sleep(min(max_time, 30))
        return 28                                      # curl: operation timed out
    if mode == "error":
        if wfmt and "http_code" in wfmt:
            sys.stdout.write(wfmt.replace("%{http_code}", "500").replace("\\n", "\n"))
        return 22                                      # curl -f: HTTP error
    data = body(mode)
    if out:
        with open(out, "wb") as f:
            f.write(data)
    else:
        sys.stdout.buffer.write(data)
    if wfmt and "http_code" in wfmt:
        sys.stdout.write(wfmt.replace("%{http_code}", "200").replace("\\n", "\n"))
    sys.stdout.flush()
    return 0


def serve(port):
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):                     # quiet: the test reads toonui's log, not this one
            pass

        def answer(self):
            note("server", self.command + " " + self.path.split("?")[0])
            n = int(self.headers.get("Content-Length") or 0)
            if n:
                self.rfile.read(n)
            mode = os.environ.get("NET_BAD_MODE", "empty")
            if mode == "slow":
                time.sleep(30)
            if mode == "error":
                self.send_response(500); self.send_header("Content-Length", "0"); self.end_headers()
                return
            data = body(mode)
            try:
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
            except (BrokenPipeError, ConnectionResetError):
                pass                                   # toonui gave up on it: that is allowed

        do_GET = do_POST = do_PUT = do_DELETE = answer

    ThreadingHTTPServer.daemon_threads = True
    ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "serve":
        serve(int(sys.argv[2]))
    elif len(sys.argv) >= 2 and sys.argv[1] == "curl":
        sys.exit(curl(sys.argv[2:]))
    elif len(sys.argv) >= 2 and sys.argv[1] == "modes":
        print(" ".join(MODES))
    else:
        sys.exit(__doc__)
