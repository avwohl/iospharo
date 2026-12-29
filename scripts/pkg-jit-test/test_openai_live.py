"""Check the live test service without a network connection or an API key."""

import json
import unittest
from unittest.mock import Mock, patch

from openai_live import ARITHMETIC, MODEL, TOOL, Refused, Session, post


def request(prompt):
    return dict(model=MODEL, stream=False, input=[dict(role="user", content=prompt)],
                tools=[dict(type="function", name=TOOL)])


def call(expression):
    return dict(type="function_call", name=TOOL, call_id="one",
                arguments=json.dumps(dict(expression=expression)))


class SessionTest(unittest.TestCase):
    def test_limit_requests_and_remove_unrelated_fields(self):
        send = Mock(return_value=[])
        session = Session(send)
        body = request("Who is Kilroy")
        body.update(store=True, instructions="extra", max_output_tokens=100_000)
        session.respond(body)
        sent = send.call_args.args[0]
        self.assertFalse(sent["store"])
        self.assertNotIn("instructions", sent)
        self.assertNotIn("tools", sent)
        self.assertEqual(sent["max_output_tokens"], 1024)
        for invalid in (body, request("other"), dict(body, model="other"), dict(body, stream=True)):
            with self.assertRaises(Refused):
                session.respond(invalid)
        send.assert_called_once()

    def test_reject_unexpected_code_before_it_reaches_pharo(self):
        send = Mock(return_value=[call("2 + 3 * 4. Smalltalk quit")])
        with self.assertRaisesRegex(Refused, "Unexpected expression"):
            Session(send).respond(request(ARITHMETIC))

    def test_check_pharo_result_and_call_id_before_follow_up(self):
        output = [call("2 + 3 * 4")]
        send = Mock(side_effect=[output, []])
        session = Session(send)
        body = request(ARITHMETIC)
        session.respond(body)
        self.assertFalse(session.tool_completed)
        for identity, value in (("wrong", "20"), ("one", "14"), ("one", "20")):
            answer = dict(type="function_call_output", call_id=identity, output=value)
            follow_up = dict(body, input=body["input"] + output + [answer])
            if identity == "one" and value == "20":
                session.respond(follow_up)
            else:
                with self.assertRaisesRegex(Refused, "Incorrect Pharo"):
                    session.respond(follow_up)
        self.assertTrue(session.tool_completed)
        with self.assertRaises(Refused):
            session.respond(follow_up)
        self.assertEqual(send.call_count, 2)

    @patch("openai_live.http.client.HTTPSConnection")
    def test_reject_redirects_and_credential_echoes(self, connect):
        connection = connect.return_value
        reply = connection.getresponse.return_value
        reply.status = 302
        with self.assertRaisesRegex(Refused, "^HTTP 302$"):
            post(b"test-value", {})
        reply.read.assert_not_called()
        self.assertEqual(connect.call_args.args, ("api.openai.com",))
        self.assertEqual(connection.request.call_args.args[:2], ("POST", "/v1/responses"))
        reply.status = 200
        reply.read.return_value = b"test-value"
        with self.assertRaisesRegex(Refused, "^Unexpected credential in reply$"):
            post(b"test-value", {})
        self.assertEqual(connection.close.call_count, 2)
