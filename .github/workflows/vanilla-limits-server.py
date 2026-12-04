#!/usr/bin/env python3
"""A stand-in for Mojang's download servers that sends too much, for app-tests.sh:

    python3 vanilla-limits-server.py PORT_FILE LOG_FILE

It listens on 127.0.0.1 (a free port, written to PORT_FILE) and answers the
game data download of Seed Atlas (SEED_ATLAS_TEST_VANILLA_MANIFEST =
http://127.0.0.1:PORT/manifest-CASE.json) for these cases:

    overflow          the game file has more bytes than the version data says
    huge-size         the version data names a game file of 600 MB
    endless-manifest  the version list does not end
    endless-version   the version data does not end

Everything it sends is made up here (no data of Mojang). Endless answers are
chunked without a length and stop after MAX_BYTES, so that a build without the
limits cannot fill the disk. LOG_FILE gets a line per request and per answer:
"GET <path>" and "SENT <path> <bytes>".
"""

import http.server
import json
import os
import sys
import threading

MAX_BYTES = 256 * 1024 * 1024
CHUNK = b"x" * 65536
# the game versions of the app (kVersionData in src/vanilladata.cpp), so that
# the version of the test world is listed whatever it is
VERSIONS = ["1.19.2", "1.19.4", "1.20.6", "1.21.1", "1.21.2", "1.21.3", "1.21.4",
            "1.21.5", "1.21.6", "1.21.7", "1.21.8", "1.21.9", "1.21.10", "1.21.11",
            "26.1", "26.1.1", "26.1.2", "26.2", "26.3", "26.4-rc-1"]

port_file, log_file = sys.argv[1], sys.argv[2]
lock = threading.Lock()


def log(line):
    with lock, open(log_file, "a") as f:
        f.write(line + "\n")


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def base(self):
        return "http://127.0.0.1:%d" % self.server.server_address[1]

    def send_json(self, value):
        body = json.dumps(value).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        log("SENT %s %d" % (self.path, len(body)))

    def send_endless(self, head):
        self.send_response(200)
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        sent = 0
        try:
            data = head
            while sent < MAX_BYTES:
                self.wfile.write(b"%x\r\n%s\r\n" % (len(data), data))
                sent += len(data)
                data = CHUNK
        except (BrokenPipeError, ConnectionResetError):
            pass
        log("SENT %s %d" % (self.path, sent))
        self.close_connection = True

    def do_GET(self):
        log("GET " + self.path)
        name = self.path.lstrip("/")
        case = name.split("-", 1)[1].rsplit(".", 1)[0] if "-" in name else ""
        if name.startswith("manifest-"):
            if case == "endless-manifest":
                return self.send_endless(b'{"versions": [')
            return self.send_json({"versions": [
                {"id": v, "url": "%s/version-%s.json" % (self.base(), case)} for v in VERSIONS]})
        if name.startswith("version-"):
            if case == "endless-version":
                return self.send_endless(b'{"downloads": {"client": {"url": "')
            size = 600 * 1024 * 1024 if case == "huge-size" else 100000
            return self.send_json({"downloads": {"client": {
                "url": "%s/client-%s.jar" % (self.base(), case),
                "sha1": "0123456789abcdef0123456789abcdef01234567", "size": size}}})
        if name.startswith("client-"):
            return self.send_endless(b"PK")
        self.send_error(404)


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
server.daemon_threads = True
with open(port_file + ".tmp", "w") as f:
    f.write(str(server.server_address[1]))
# (renamed, so that a reader never sees a half written number)
os.replace(port_file + ".tmp", port_file)
server.serve_forever()
