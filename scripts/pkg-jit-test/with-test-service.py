"""Give one package a temporary database, server certificate, web server or MIDI connection."""

import argparse
from http.server import BaseHTTPRequestHandler
import json
import re
from socketserver import ThreadingTCPServer
from threading import Thread
import os
from pathlib import Path
import secrets
import signal
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def binary(name):
    path = shutil.which(name)
    if path is None:
        raise FileNotFoundError(f"Cannot find {name} on PATH")
    return path


def server_command(database, root, port, env):
    if database == "redis":
        env["PKG_REDIS_TEST_URL"] = f"sync://127.0.0.1:{port}"
        return [
            binary("redis-server"), "--bind", "127.0.0.1", "--protected-mode", "yes",
            "--port", str(port), "--dir", str(root), "--save", "", "--appendonly", "no",
        ]
    password = secrets.token_hex(20)
    cluster = root / "data"
    subprocess.run([
        binary("initdb"), "-D", cluster, "--username=postgres", "--auth-host=scram-sha-256",
        "--auth-local=trust", "--pwfile=/dev/stdin", "--no-locale", "-E", "UTF8",
    ], input=password + "\n", text=True, stdout=subprocess.DEVNULL, check=True)
    env["PKG_P3_TEST_URL"] = f"psql://postgres:{password}@127.0.0.1:{port}/postgres"
    return [
        binary("postgres"), "-p", str(port), "-h", "127.0.0.1", "-k", str(root), "-D", cluster,
    ]


def run_database(args):
    env = os.environ.copy()
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]

    log_path = args.log
    with tempfile.TemporaryDirectory() as tmp, log_path.open("w") as log:
        server = server_command(args.service, Path(tmp), port, env)
        process = subprocess.Popen(server, stdout=log, stderr=subprocess.STDOUT)
        try:
            for _ in range(300):
                if process.poll() is not None:
                    raise RuntimeError(f"Server stopped. See {log_path}")
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=0.25):
                        break
                except OSError:
                    time.sleep(0.1)
            else:
                raise TimeoutError(f"Server did not start. See {log_path}")
            return subprocess.run(args.command, env=env).returncode
        finally:
            process.terminate()
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


class ExamplePage(BaseHTTPRequestHandler):
    """Serve the web reader pages and the Gemini permission error."""

    def do_POST(self):
        if not re.fullmatch(r"/gemini/[\w.-]+:generateContent", self.path):
            self.send_error(404)
            return
        if "x-goog-api-key" in self.headers or "Authorization" in self.headers:
            self.send_error(400)
            return
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 16384 or self.headers.get_content_type() != "application/json":
                raise ValueError
            request = json.loads(self.rfile.read(size))
            parts = request["contents"][0]["parts"]
            url = parts[0]["file_data"]["file_uri"]
            if url != "https://www.youtube.com/watch?v=5-7HnvLM9S4" or not parts[1]["text"]:
                raise ValueError
        except (KeyError, IndexError, TypeError, ValueError):
            self.send_error(400)
            return
        body = b'{"error":{"code":403,"status":"PERMISSION_DENIED"}}'
        self.send_response(403)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        pages = {"/example": "Example domain", "/reference": "Reference"}
        if self.path not in pages:
            self.send_error(404)
            return
        title = pages[self.path]
        body = f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{title}</title>
  <style>
    body {{ color: #24292f; background: #f5f7fa; font: 1rem/1.6 system-ui, sans-serif; }}
    main {{ max-width: 42rem; margin: 5vh auto; background: white; padding: 2rem; }}
    h1 {{ font-size: 1.5rem; line-height: 1.2; }}
  </style>
</head>
<body>
  <main>
    <h1>{title}</h1>
    <p>This page provides documentation examples for the web reader.</p>
  </main>
</body>
</html>""".encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def run_web(args):
    # Bind to the loopback address without a reverse DNS lookup.
    with ThreadingTCPServer(("127.0.0.1", 0), ExamplePage) as server:
        env = dict(os.environ, PKG_READER_PORT=str(server.server_address[1]))
        thread = Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            return subprocess.run(args.command, env=env).returncode
        finally:
            server.shutdown()
            thread.join()


def run_gitlab(args):
    # Use the same public data for all three VMs in one run.
    with tempfile.TemporaryDirectory() as temp:
        env = dict(os.environ, PKG_GITLAB_FIXTURES=temp)
        result = subprocess.run(args.command, env=env)
        count = len(list(Path(temp).glob("*.json")))
        args.log.write_text(f"Saved {count} public GitLab responses during this run.\n")
        return result.returncode


def run_https(args):
    env = os.environ.copy()
    with tempfile.TemporaryDirectory() as tmp:
        key = Path(tmp) / "key.pem"
        cert = Path(tmp) / "server.pem"
        with args.log.open("w") as log:
            subprocess.run([
                binary("openssl"), "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                "-keyout", key, "-out", cert, "-days", "1", "-subj", "/CN=localhost",
                "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
            ], stdout=log, stderr=subprocess.STDOUT, check=True)
        cert.chmod(0o600)
        with cert.open("ab") as stream:
            stream.write(key.read_bytes())
        env["PKG_TEAPOT_PEM"] = str(cert)
        return subprocess.run(args.command, env=env).returncode


def run_midi(args):
    env = os.environ.copy()
    port = "SUnit-" + secrets.token_hex(6)
    env["PKG_MIDI_LOOPBACK"] = port
    with tempfile.TemporaryDirectory() as tmp:
        loop = Path(tmp) / "midi-loop"
        subprocess.run([
            binary("clang"), "-Wno-deprecated-declarations", "-framework", "CoreMIDI",
            "-framework", "CoreFoundation", "-o", loop, Path(__file__).with_name("midi-loop.c"),
        ], check=True)
        with subprocess.Popen([loop, port], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as process:
            try:
                if process.stdout.readline() != b"ready\n":
                    raise RuntimeError("Cannot create a CoreMIDI connection")
                return subprocess.run(args.command, env=env).returncode
            finally:
                process.stdin.close()


def stop(signum, _frame):
    raise SystemExit(128 + signum)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("service", choices=("postgres", "redis", "midi", "https", "web", "gitlab"))
    parser.add_argument("log", type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, stop)
    try:
        args = parser.parse_args()
        run = {"midi": run_midi, "https": run_https, "web": run_web, "gitlab": run_gitlab}.get(args.service, run_database)
        raise SystemExit(run(args))
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(88)
