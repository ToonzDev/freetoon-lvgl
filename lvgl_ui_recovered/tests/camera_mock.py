#!/usr/bin/env python3
"""Fake go2rtc and Home Assistant for the camera test of the sim (scripts/camera_tile_test.sh, BACKLOG 154).

  python3 camera_mock.py <port> <log file>      port 0 = any free one; the port is the first line of the log

  GET  /api/frame.jpeg?src=deur     as go2rtc with a camera that streams on request (a Eufy doorbell): 200 without a
                                    body until its automation ran, then a picture
  GET  /api/frame.jpeg?src=tuin     always a picture
  GET  /api/frame.jpeg?src=weg      404
  GET  /tuin/stream.mjpeg           an MJPEG stream of 3 pictures
  GET  /stop                        "deur" stops streaming
  GET  /api/camera_proxy/camera.*   Home Assistant's picture (only with a token)
  POST /api/services/...            runs something: the automation of "deur" starts its stream for 60 s
                                    ("traag" answers after 8 s, "fout" with 400)

Every request is a line in the log. The pictures are drawn (tests/fixtures).
"""
import http.server
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PIC = {n: open(os.path.join(HERE, "fixtures", "cam_%s.jpg" % n), "rb").read() for n in ("garden", "door")}
LOG = open(sys.argv[2], "a", buffering=1)
started = 0.0


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body=b"", kind="image/jpeg"):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        global started
        p = self.path
        LOG.write("GET %s\n" % p)
        if p == "/stop":
            started = 0.0
            self.send(200, b"ok", "text/plain")
        elif p.startswith("/api/frame.jpeg?src=deur"):
            self.send(200, PIC["door"] if time.time() - started < 60 else b"")
        elif p.startswith("/api/frame.jpeg?src=tuin"):
            self.send(200, PIC["garden"])
        elif p.startswith("/tuin/stream.mjpeg"):
            self.send_response(200)
            self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=b")
            self.end_headers()
            for _ in range(3):
                self.wfile.write(b"--b\r\nContent-Type: image/jpeg\r\n\r\n" + PIC["garden"] + b"\r\n")
                time.sleep(0.2)
        elif p.startswith("/api/camera_proxy/camera.") and self.headers.get("Authorization") == "Bearer testtoken":
            self.send(200, PIC["garden"])
        else:
            self.send(404, b"{}", "application/json")

    def do_POST(self):
        global started
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        LOG.write("POST %s %s\n" % (self.path, body))
        if "automation.start_deur" in body:
            started = time.time()
        if "automation.traag" in body:       # as HA: the answer comes when the automation is done
            time.sleep(8)
        self.send(400 if "automation.fout" in body else 200, b"[]", "application/json")


class S(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, *a):          # the Toon hangs up in the middle of a stream
        pass


srv = S(("127.0.0.1", int(sys.argv[1])), H)
LOG.write("%d\n" % srv.server_address[1])
srv.serve_forever()
