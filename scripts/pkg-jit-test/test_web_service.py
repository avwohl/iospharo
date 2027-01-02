"""Check that only the expected episode receives a Gemini permission error."""

from http.client import HTTPConnection
import json
from pathlib import Path
import runpy
from socketserver import ThreadingTCPServer
from threading import Thread
import unittest


ExamplePage = runpy.run_path(str(Path(__file__).with_name("with-test-service.py")))["ExamplePage"]


class EpisodeTest(unittest.TestCase):
    endpoint = "/gemini/test-model:generateContent"
    episode = "https://www.youtube.com/watch?v=5-7HnvLM9S4"

    @classmethod
    def setUpClass(cls):
        server = ThreadingTCPServer(("127.0.0.1", 0), ExamplePage)
        cls.address = server.server_address
        thread = Thread(target=server.serve_forever, daemon=True)
        thread.start()
        cls.addClassCleanup(server.server_close)
        cls.addClassCleanup(thread.join)
        cls.addClassCleanup(server.shutdown)

    def post(self, url=episode, path=endpoint, body=None, **headers):
        if body is None:
            parts = [{"file_data": {"file_uri": url}}, {"text": "Transcribe this video."}]
            body = json.dumps({"contents": [{"parts": parts}]})
        conn = HTTPConnection(*self.address, timeout=5)
        self.addCleanup(conn.close)
        conn.request("POST", path, body, {"Content-Type": "application/json", **headers})
        return conn.getresponse()

    def test_members_only(self):
        response = self.post()
        self.assertEqual(response.status, 403)
        self.assertEqual(json.load(response)["error"]["code"], 403)

    def test_other_episode(self):
        self.assertEqual(self.post(url=self.episode + "X").status, 400)

    def test_wrong_endpoint(self):
        self.assertEqual(self.post(path="/example").status, 404)

    def test_invalid_body(self):
        for body in ("", "{", "{}", '{"contents":[]}'):
            with self.subTest(body=body):
                self.assertEqual(self.post(body=body).status, 400)

    def test_no_credentials(self):
        for header in ("X-Goog-Api-Key", "Authorization"):
            with self.subTest(header=header):
                self.assertEqual(self.post(**{header: "unused"}).status, 400)
