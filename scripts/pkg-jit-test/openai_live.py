"""Run the five OpenAI tests on a disposable copy of a prepared package image."""

import argparse
from collections import Counter
import http.client
import http.server
import json
import os
from pathlib import Path
import pwd
import re
import resource
import secrets
import ssl
import subprocess
import sys
import tempfile
import threading


HERE = Path(__file__).resolve().parent
TESTS = {
    "AIALlmAvailabilityTest": ["testLastOpenAIModelReturnsUsableResponse"],
    "AIAOpenAIResponsesLiveTest": [
        "testOpenAIResponsesReturnsText", "testQ0UsesOpenAIResponses",
        "testQ0UsesPharoToolThroughResponses", "testReturnsOrdinaryText",
    ],
}
ARITHMETIC = "Use executePharoExpression to evaluate 2 + 3 * 4. Return only the result."
PROMPTS = {"Who is Kilroy": 1, "Who is Kasper Osterbye.": 1,
           "Answer with exactly: seven": 2, ARITHMETIC: 1}
TOOL = "executePharoExpression"
MODEL = "gpt-6-astra"  # The upstream tests name this model explicitly.


class Refused(Exception):
    """A diagnostic that contains no data from the network."""


def require(condition, reason):
    if not condition:
        raise Refused(reason)


def post(key, request):
    # Use a fixed TLS endpoint. Never follow a redirect or forward VM headers.
    connection = http.client.HTTPSConnection("api.openai.com", timeout=60,
                                            context=ssl.create_default_context())
    try:
        connection.request("POST", "/v1/responses", json.dumps(request),
                           {"Content-Type": "application/json", "Authorization": b"Bearer " + key})
        response = connection.getresponse()
        require(response.status == 200, f"HTTP {response.status}")
        raw = response.read(1_000_000)
        require(key not in raw, "Unexpected credential in reply")
        data = json.loads(raw)
        require(data.get("status") == "completed", "Incomplete API response")
        return data["output"]
    finally:
        connection.close()


class Session:
    def __init__(self, send):
        self.send = send
        self.remaining = Counter(PROMPTS)
        self.pending = None
        self.tool_completed = False

    def respond(self, body):
        require(body["model"] == MODEL and body["stream"] is False, "Unexpected model or stream")
        items = body["input"]
        prompt = items[0]["content"]
        require(items[0] == {"role": "user", "content": prompt} and prompt in PROMPTS,
                "Unexpected prompt")
        # Limit the cost and keep the tool exchange in memory for this run.
        request = {"model": MODEL, "store": False, "stream": False,
                   "reasoning": {"effort": "low"}, "max_output_tokens": 1024, "input": items}
        first = len(items) == 1
        if first:
            require(self.remaining[prompt] > 0, "Unexpected repeat")
            self.remaining[prompt] -= 1
        else:
            require(prompt == ARITHMETIC and self.pending is not None, "Unexpected follow-up")
            output, call_id = self.pending
            require(items[1:-1] == output and items[-1] == {
                "type": "function_call_output", "call_id": call_id, "output": "20"
            }, "Incorrect Pharo tool result")
            self.pending = None
        if first and prompt == ARITHMETIC:
            tool, = body["tools"]
            require(tool["name"] == TOOL and tool["type"] == "function", "Unexpected tool")
            request.update(tools=[tool], tool_choice={"type": "function", "name": TOOL},
                           parallel_tool_calls=False, include=["reasoning.encrypted_content"])
        output = self.send(request)
        calls = [item for item in output if item["type"] == "function_call"]
        if first and prompt == ARITHMETIC:
            require(len(calls) == 1 and calls[0]["name"] == TOOL, "Missing arithmetic call")
            args = json.loads(calls[0]["arguments"])
            require(set(args) <= {"expression", "rationale"} and
                    args["expression"].replace(" ", "") in ("2+3*4", "(2+3)*4"),
                    "Unexpected expression")
            self.pending = output, calls[0]["call_id"]
        else:
            require(not calls, "Unexpected tool call")
            if not first:
                self.tool_completed = True
        return {"output": output, "error": None}


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_POST(self):
        if self.path != self.server.route:
            self.send_error(404)
            return
        try:
            size = int(self.headers["Content-Length"])
            require(0 < size < 256_000, "Invalid request size")
            data = self.server.session.respond(json.loads(self.rfile.read(size)))
        except Exception as exc:
            if self.server.failure is None:
                self.server.failure = str(exc) if isinstance(exc, Refused) else type(exc).__name__
            data = {"error": {"type": "TestService", "message": "Request failed"}}
        raw = json.dumps(data).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)


class Server(http.server.HTTPServer):
    def handle_error(self, *_):
        self.failure = "Local connection failed"


def run(args, key):
    out = args.output.resolve()
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    prefix = out / "live"
    (out / "live_class_names.txt").write_text("\n".join(TESTS) + "\n")
    (out / "live_method_names.txt").write_text("\n".join(sum(TESTS.values(), [])) + "\n")
    with tempfile.TemporaryDirectory(dir=out) as home, Server(("127.0.0.1", 0), Handler) as server:
        server.failure = None
        server.route = "/" + secrets.token_hex(32)
        server.session = Session(lambda request: post(key, request))
        port = server.server_port
        ssh = Path(pwd.getpwuid(os.getuid()).pw_dir) / ".ssh"
        policy = ('(version 1)(allow default)(deny network*)'
                  f'(deny file-read* file-write* (subpath {json.dumps(str(ssh))}))'
                  f'(allow network-outbound (remote ip "localhost:{port}"))')
        env = {"HOME": home, "TMPDIR": home, "PHARO_WORK": home,
               "PATH": "/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin",
               "SUNIT_PREFIX": str(prefix), "SUNIT_TIMEOUT_MULT": "12",
               "PHARO_EVAL_NO_SUNIT_MARKER": "1", "VMRUN_TIMEOUT": "480",
               "PKG_RESPONSES_URL": f"http://127.0.0.1:{port}{server.route}"}
        expression = " ".join(f"'{str(p).replace(chr(39), chr(39)*2)}' asFileReference fileIn."
                              for p in (HERE / "fixtures/openai-live.st",
                                        HERE.parent / "pharo-headless-test/run_sunit.st"))
        command = ["/usr/bin/sandbox-exec", "-p", policy, str(HERE.parent / "vmrun.sh"),
                   "run", args.vm, str(args.image.resolve()), "eval", expression]
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL, env=env)
        finally:
            server.shutdown()
            thread.join()
        require(result.returncode == 0, f"VM exit {result.returncode}")
        require(server.failure is None, server.failure)
        require(server.session.tool_completed and not any(server.session.remaining.values()),
                "The five live tests did not complete their requests")
        require((out / "live_run_completed.txt").exists() and
                "=== BATCH COMPLETE ===" in (out / "live_test_results.txt").read_text(),
                "Incomplete SUnit run")
        expected = Counter((cls, test, "PASS") for cls, methods in TESTS.items() for test in methods)
        actual = Counter(tuple(row.split("\t")[1:4])
                         for row in (out / "live_test_detail.txt").read_text().splitlines())
        require(expected == actual, "Check the SUnit results")
        print("All five live tests passed. Pharo returned the arithmetic result.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vm")
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    if sys.stdin.isatty():
        parser.error("Supply a key file on standard input")
    secret = sys.stdin.buffer.read(4096).strip().removeprefix(b"Bearer ")
    if not re.fullmatch(rb"sk-[A-Za-z0-9_-]{24,}", secret):
        parser.error("Invalid credential format")
    try:
        run(args, secret)
    except Exception as error:
        print(str(error) if isinstance(error, Refused) else type(error).__name__, file=sys.stderr)
        sys.exit(1)
