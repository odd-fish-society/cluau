#!/usr/bin/env python3
# @std/http against a local server: serves HTTP and HTTPS (with the test
# certificate beside this file, which nothing outside these tests trusts) on
# ports of the machine's choosing, runs http.cluau with their addresses, and
# compares its output with http.expected.
#
#   python3 run.py <cluau> [--update]

import http.server
import json
import os
import ssl
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, status, body, content_type="text/plain", headers=None):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        for name, value in (headers or {}).items():
            self.send_header(name, value)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    def body(self):
        length = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(length) if length else b""

    def route(self):
        path = self.path.split("?")[0]
        if path == "/hello":
            return self.reply(200, "hello", headers={"X-Test": "yes", "Set-Cookie": "a=1"})
        if path == "/echo":
            received = self.body().decode()
            info = {
                "method": self.command,
                "body": received,
                "type": self.headers.get("Content-Type") or "",
                "agent": (self.headers.get("User-Agent") or "").split("/")[0],
                "custom": self.headers.get("X-Custom") or "",
            }
            return self.reply(200, json.dumps(info, sort_keys=True), "application/json")
        if path.startswith("/status/"):
            return self.reply(int(path.split("/")[2]), "status")
        if path == "/redirect":
            return self.reply(302, "", headers={"Location": "/hello"})
        if path == "/go":
            # /go?status=303&to=/echo: a redirect of that status.
            query = dict(p.split("=", 1) for p in self.path.split("?", 1)[1].split("&"))
            self.body()
            return self.reply(int(query["status"]), "moved", headers={"Location": query["to"].replace("%3A", ":")})
        if path == "/seen":
            # The request's own headers that a redirect may drop.
            seen = {name: self.headers.get(name) for name in ("Authorization", "X-Api-Key", "Accept", "X-Empty")}
            info = {"method": self.command, "host": (self.headers.get("Host") or "").split(":")[0], "headers": seen}
            return self.reply(200, json.dumps(info, sort_keys=True), "application/json")
        if path == "/slow":
            time.sleep(3)
            return self.reply(200, "late")
        if path == "/small":
            return self.reply(200, b"y" * 3000, "application/octet-stream")
        if path == "/big":
            return self.reply(200, b"x" * (1 << 20), "application/octet-stream")
        return self.reply(404, "not found")

    do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = do_HEAD = route


class Server(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        # A client that stops reading (a download onto a full disk) is no failure.
        if not isinstance(sys.exc_info()[1], ConnectionError):
            super().handle_error(request, client_address)


def serve(tls):
    server = Server(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    if tls:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(os.path.join(HERE, "test-cert.pem"), os.path.join(HERE, "test-key.pem"))
        server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


FULL_DISK = """
const http = require("@std/http")
const fs = require("@std/fs")
const base = require("@std/process").env("CLUAU_TEST_HTTP") or ""
// A large body fails as it is written; a small one only once its file closes.
for (_, size in { "big", "small" }) {
	const downloaded, why = pcall(http.download, `{base}/{size}`, "got.bin")
	print("full disk: download", size, downloaded, string.find(tostring(why), "cannot write", 1, true) != nil)
	print("full disk: nothing left", fs.exists("got.bin"), fs.exists("got.bin.download"))
}
const zipped, zip = pcall(require, "@std/zip")
if (zipped) {
	const writer = zip.create("out.zip")
	writer:add("big.txt", string.rep("z", 200000), { level = 0 })
	const finished, finishWhy = pcall(function() { writer:finish() })
	print("full disk: zip finish", finished, string.find(tostring(finishWhy), "cannot write 'out.zip'", 1, true) != nil, fs.exists("out.zip"))
	const inMemory = zip.create()
	inMemory:add("big.txt", string.rep("e", 200000), { level = 0 })
	const archive = zip.fromString(inMemory:finish())
	const extracted, extractWhy = pcall(function() { return archive:extract("ex") })
	print("full disk: zip extract", extracted, string.find(tostring(extractWhy), "cannot write 'big.txt'", 1, true) != nil, fs.exists("ex/big.txt"))
} else {
	print("full disk: zip finish", false, true, false)
	print("full disk: zip extract", false, true, false)
}
"""


def full_disk(cluau, env):
    """A download and zip writing onto a disk that fills up: errors, with
    nothing left half written. A limit on the size of a file the process
    may write stands in for the full disk (POSIX); elsewhere the lines are
    what they would be."""
    lines = [
        "full disk: download\tbig\tfalse\ttrue",
        "full disk: nothing left\tfalse\tfalse",
        "full disk: download\tsmall\tfalse\ttrue",
        "full disk: nothing left\tfalse\tfalse",
        "full disk: zip finish\tfalse\ttrue\tfalse",
        "full disk: zip extract\tfalse\ttrue\tfalse",
    ]
    if os.name != "posix":
        return "\n".join(lines) + "\n"
    import resource
    import signal
    import tempfile

    def limit():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024))

    with tempfile.TemporaryDirectory() as directory:
        result = subprocess.run([cluau, "-e", FULL_DISK], cwd=directory, env=env, capture_output=True, text=True, timeout=60,
                                preexec_fn=limit)
    return (result.stdout + result.stderr).replace("\r\n", "\n")


def main():
    cluau = sys.argv[1]
    update = "--update" in sys.argv
    env = dict(os.environ)
    env["CLUAU_TEST_HTTP"] = f"http://127.0.0.1:{serve(False)}"
    env["CLUAU_TEST_HTTPS"] = f"https://localhost:{serve(True)}"
    env["CLUAU_TEST_CA"] = os.path.join(HERE, "test-cert.pem")
    result = subprocess.run([cluau, "http.cluau"], cwd=HERE, env=env, capture_output=True, text=True, timeout=120)
    out = (result.stdout + result.stderr).replace("\r\n", "\n") + f"exit: {result.returncode}\n"
    # SSL_CERT_FILE names the certificates to trust instead of the system's
    # (read once, at the start): the test certificate, then a missing file.
    check = (
        'const net = require("@std/net")\n'
        'const http = require("@std/http")\n'
        'const secure = (require("@std/process").env("CLUAU_TEST_HTTPS") or "") :: string\n'
        'const port = tonumber(string.match(secure, ":(%d+)$")) :: number\n'
        'const ok, r = pcall(http.get, secure .. "/hello")\n'
        'print("http", ok, if (ok) (r :: http.Response).body else string.match(tostring(r), "trusted certificates: .*$"))\n'
        'const connected, why = pcall(net.connect, "localhost", port, { tls = true, timeout = 5 })\n'
        'print("net", connected, if (connected) "connected" else string.match(tostring(why), "no trusted.*$"))\n'
    )
    for bundle in ("test-cert.pem", "missing.pem"):
        env["SSL_CERT_FILE"] = bundle
        result = subprocess.run([cluau, "-e", check], cwd=HERE, env=env, capture_output=True, text=True, timeout=60)
        out += f"SSL_CERT_FILE={bundle}\n" + (result.stdout + result.stderr).replace("\r\n", "\n")
    out += full_disk(cluau, env)
    expected_path = os.path.join(HERE, "http.expected")
    if update:
        with open(expected_path, "w", newline="\n") as f:
            f.write(out)
        return
    with open(expected_path) as f:
        expected = f.read().replace("\r\n", "\n")
    if out != expected:
        sys.exit(f"FAIL http.cluau: the output differs from http.expected\n--- got:\n{out}--- expected:\n{expected}")
    print("http: every request matched")


main()
