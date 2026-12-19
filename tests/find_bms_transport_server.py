import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
import time
from urllib.parse import parse_qs, urlsplit


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    retry_requests = {}
    retry_lock = threading.Lock()
    identity_lock = threading.Lock()
    identity_requests = 0
    identity_failures = set()

    def log_message(self, *_args):
        pass

    def parse_request(self):
        if not super().parse_request():
            return False
        with self.identity_lock:
            Handler.identity_requests += 1
            if self.headers.get("User-Agent") != "AsoBMaShow":
                Handler.identity_failures.add((self.command, urlsplit(self.path).path))
        return True

    def do_HEAD(self):
        route = urlsplit(self.path).path
        if route == "/probe/redirect":
            self.send_response(302)
            self.send_header("Location", "/probe/available")
        else:
            self.send_response(404 if route == "/probe/missing" else 200)
        self.send_header("Content-Length", str(8 * 1024 * 1024 * 1024))
        self.end_headers()

    def do_GET(self):
        route = urlsplit(self.path).path
        if route.startswith("/file-error/"):
            code = int(route.rsplit("/", 1)[-1])
            body = b'{"success":false,"value":"file_rate_limited_captcha_required","message":"Verification required"}'
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if route.startswith("/retry/"):
            self.retry_download(route.removeprefix("/retry/"))
            return
        if route == "/retry-stats":
            scenario = parse_qs(urlsplit(self.path).query)["scenario"][0]
            with self.retry_lock:
                offsets = self.retry_requests.get(scenario, [])
                payload = ",".join(str(offset) for offset in offsets).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return
        if route.startswith("/ios-metadata/"):
            self.ios_metadata(route.removeprefix("/ios-metadata"))
            return
        if route.startswith("/metadata/"):
            scenario = route.rsplit("/", 1)[-1]
            payload = b"12345678abcdefgh!"
            if scenario == "normal":
                payload = self.command.encode()
            elif scenario == "exact":
                payload = b"12345678abcdefgh"
            self.send_response(500 if scenario == "error" else 200)
            if scenario == "chunked":
                self.send_header("Transfer-Encoding", "chunked")
            elif scenario != "no-length":
                self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                if scenario == "chunked":
                    self.wfile.write(f"{len(payload):x}\r\n".encode())
                self.wfile.write(payload)
                if scenario == "chunked":
                    self.wfile.write(b"\r\n0\r\n\r\n")
            except (BrokenPipeError, ConnectionResetError):
                pass
            self.close_connection = True
            return
        if route == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/normal")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if route == "/invalid-redirect":
            self.send_response(302)
            self.send_header("Location", "file:///fixture-must-not-open")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        size = 16 * 1024 if route in ("/normal", "/replace") else 128 * 1024
        if route == "/exact":
            size = 64 * 1024
        self.send_response(503 if route == "/error" else 200)
        chunked = route in ("/chunked", "/cancel", "/error")
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
        elif route != "/no-length":
            declared = size + 4096 if route == "/truncated" else size
            self.send_header("Content-Length", str(declared))
        self.send_header("Connection", "close")
        self.end_headers()
        if route == "/stall":
            time.sleep(2)
        try:
            for offset in range(0, size, 4096):
                payload = b"a" * min(4096, size - offset)
                if chunked:
                    self.wfile.write(f"{len(payload):x}\r\n".encode())
                self.wfile.write(payload)
                if chunked:
                    self.wfile.write(b"\r\n")
                self.wfile.flush()
                if route == "/cancel":
                    time.sleep(0.01)
            if chunked:
                self.wfile.write(b"0\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True

    def do_POST(self):
        if urlsplit(self.path).path.startswith("/metadata/"):
            # Grant requests have no body, even when the caller has piped stdin.
            body = b""
            if self.headers.get("Transfer-Encoding") == "chunked":
                while True:
                    size = int(self.rfile.readline().strip(), 16)
                    if size == 0:
                        self.rfile.readline()
                        break
                    body += self.rfile.read(size)
                    self.rfile.read(2)
            else:
                body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
            if body:
                self.send_response(400)
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
        self.do_GET()

    def retry_download(self, scenario):
        requested_range = self.headers.get("Range", "bytes=0-")
        offset = int(requested_range.removeprefix("bytes=").split("-")[0])
        with self.retry_lock:
            offsets = self.retry_requests.setdefault(scenario, [])
            offsets.append(offset)
            attempt = len(offsets)
        if scenario == "permanent":
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if scenario == "ignore-range":
            offset = 0
        partial_size = 16384
        payload = b"a" * 16384 + b"b" * 16384 + b"c" * 32768
        if scenario == "prompt-resume":
            # A 16 KiB response can still be buffered when the connection
            # drops. Send enough to checkpoint on each of the four failed
            # requests, leaving a fifth part for the approved resume.
            partial_size = 256 * 1024
            payload = b"".join(part * partial_size
                               for part in (b"a", b"b", b"c", b"d", b"e"))
        elif scenario == "exhausted" or scenario.startswith("prompt-"):
            payload += b"d" * 65536
        self.send_response(206 if offset else 200)
        self.send_header("Content-Length", str(len(payload) - offset))
        if scenario != "restart":
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("ETag", '"retry-fixture-v1"')
            self.send_header("Last-Modified", "Wed, 21 Oct 2015 07:28:00 GMT")
        if offset:
            self.send_header("Content-Range", f"bytes {offset}-{len(payload) - 1}/{len(payload)}")
        self.send_header("Connection", "close")
        self.end_headers()
        drop = (scenario in ("exhausted", "cancel") or
                attempt <= (4 if scenario.startswith("prompt-") else
                            2 if scenario == "resume" else 1))
        try:
            self.wfile.write(payload[offset:offset + partial_size] if drop else payload[offset:])
            self.wfile.flush()
            if drop:
                time.sleep(0.1)  # Deliver the partial body before disconnecting.
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True

    def ios_metadata(self, route):
        if route in ("/redirect", "/redirect-over", "/invalid-redirect"):
            self.send_response(307)
            self.send_header("Location", {
                "/redirect": "/ios-metadata/normal",
                "/redirect-over": "/ios-metadata/oversized",
                "/invalid-redirect": "file:///fixture-must-not-open",
            }[route])
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        payload = b"12345678abcdefgh!"
        if route == "/normal":
            payload = self.command.encode()
        elif route == "/exact":
            payload = b"12345678abcdefgh"
        elif route == "/empty":
            payload = b""
        elif route == "/utf8":
            payload = "가나다".encode()
        elif route == "/invalid-utf8":
            payload = b"\xc0\xaf"
        elif route == "/legacy-table":
            payload = ('<html><head><title>発狂PMS難易度</title>'
                       '<meta http-equiv="Content-Type" '
                       'content="text/html; charset=Shift_JIS">'
                       '<meta name="bmstable" content="header.json">'
                       '</head></html>').encode("shift_jis")
        elif route == "/nul":
            payload = b"a\0b"
        elif route == "/error":
            payload = b"error"
        chunked = route in ("/chunked", "/stream-stall", "/cancel")
        self.send_response(503 if route == "/error" else 200)
        self.send_header("Content-Type", "application/json")
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
        elif route != "/no-length":
            self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        if route in ("/header-stall", "/cancel"):
            if route == "/header-stall":
                self.wfile.write(payload[:1])
                self.wfile.flush()
                payload = payload[1:]
            time.sleep(2)
        try:
            for offset in range(0, len(payload), 8):
                chunk = payload[offset:offset + 8]
                if chunked:
                    self.wfile.write(f"{len(chunk):x}\r\n".encode())
                self.wfile.write(chunk)
                if chunked:
                    self.wfile.write(b"\r\n")
                self.wfile.flush()
            if route == "/stream-stall":
                time.sleep(2)
            if chunked:
                self.wfile.write(b"0\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable")
    args = parser.parse_args()
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        result = subprocess.run(
            [args.executable, f"http://127.0.0.1:{server.server_port}"],
            input=b"synthetic stdin must not become an HTTP request body\n",
            timeout=45, check=False)
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
    if Handler.identity_failures:
        print("FAIL: requests missing AsoBMaShow User-Agent:",
              sorted(Handler.identity_failures), file=sys.stderr)
        raise SystemExit(1)
    if not Handler.identity_requests:
        print("FAIL: no HTTP requests exercised User-Agent identity", file=sys.stderr)
        raise SystemExit(1)
    print(f"Verified AsoBMaShow User-Agent on {Handler.identity_requests} HTTP requests")
    raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
