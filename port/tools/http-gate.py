#!/usr/bin/env python3
"""The web server behind `eden_native --http-selftest=URL`, and the gate that runs one against the other.

    http-gate.py [--adb] <command...>

Serves on a free loopback port, runs the command with `{url}` replaced by the server's address, and exits with its
status. --adb also forwards that port from the phone or emulator to this machine for the run (`adb reverse`).
Standard library only. The byte pattern and the routes are the selftest's (port/src/harness/mode_browser.cpp).
"""
import gzip
import http.server
import subprocess
import sys
import threading
import time

SIZE = 3 * 1024 * 1024 + 17
BODY = bytes((i * 31 + (i >> 8) * 7) & 0xFF for i in range(SIZE))


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def head(self, status, **headers):
        self.send_response(status)
        for name, value in headers.items():
            self.send_header(name.replace("_", "-"), str(value))
        self.end_headers()

    def whole(self, status, body, **headers):
        self.head(status, Content_Length=len(body), **headers)
        self.wfile.write(body)

    def do_GET(self):
        try:
            self.get()
        except (BrokenPipeError, ConnectionResetError):   # a cancelled request
            self.close_connection = True

    def get(self):
        if self.path == "/file":
            self.whole(200, BODY)
        elif self.path == "/chunked":
            self.head(200, Transfer_Encoding="chunked")
            for at in range(0, SIZE, 50000):
                piece = BODY[at:at + 50000]
                self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
            self.wfile.write(b"0\r\n\r\n")
        elif self.path == "/negotiate":   # compresses for whoever says it can unpack
            if "gzip" in self.headers.get("Accept-Encoding", ""):
                self.whole(200, gzip.compress(BODY, 1), Content_Encoding="gzip")
            else:
                self.whole(200, BODY)
        elif self.path == "/redirect":
            self.whole(302, b"", Location="/file")
        elif self.path == "/loop":
            self.whole(302, b"", Location="/loop")
        elif self.path == "/short":       # promises everything, sends half and hangs up
            self.head(200, Content_Length=SIZE)
            self.wfile.write(BODY[:SIZE // 2])
            self.close_connection = True
        elif self.path == "/slow":        # minutes long unless the client leaves
            self.head(200, Content_Length=SIZE)
            for at in range(0, SIZE, 4096):
                self.wfile.write(BODY[at:at + 4096])
                self.wfile.flush()
                time.sleep(0.1)
        else:
            self.whole(404, b"no such page")

    def do_POST(self):
        length = self.headers.get("Content-Length")   # a chunked upload has none
        sent = self.rfile.read(int(length)) if length else None
        if self.path != "/upload":
            self.whole(500, b"refused")
        elif sent == BODY and self.headers.get("Content-Type") == "application/x-selftest":
            self.whole(200, b"YES")
        else:
            self.whole(200, b"NO")


def main():
    args = sys.argv[1:]
    adb = args[:1] == ["--adb"]
    if adb:
        args = args[1:]
    if not args:
        sys.exit(__doc__)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = server.server_address[1]
    forward = "tcp:%d" % port
    if adb:
        subprocess.run(["adb", "reverse", forward, forward], check=True, stdout=subprocess.DEVNULL)
    try:
        url = "http://127.0.0.1:%d" % port
        return subprocess.call([a.replace("{url}", url) for a in args])
    finally:
        if adb:
            subprocess.run(["adb", "reverse", "--remove", forward], stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    sys.exit(main())
