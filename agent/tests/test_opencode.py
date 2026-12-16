"""A3. Synthetic OpenCode events and HTTP responses only."""

import io
import json
import unittest
from unittest.mock import patch

from agent.providers.opencode import OpenCode, _events


class OpenCodeTests(unittest.TestCase):
    def setUp(self):
        self.client = OpenCode()

    def send(self, kind, sid="session-private", **data):
        self.client.feed({"type": kind, "data": {"sessionID": sid, **data}})

    def state(self):
        return self.client.sessions()[0]["state"]

    def test_activity(self):
        self.send("session.status", status={"type": "busy"})
        self.assertEqual(self.state(), "running")
        self.send("permission.asked", id="a", message="private")
        self.send("permission.asked", id="b")
        self.send("session.status", status={"type": "retry"})
        self.send("permission.replied", requestID="a")
        self.assertEqual(self.state(), "permission")
        self.send("permission.replied", requestID="b")
        self.assertEqual(self.state(), "running")
        self.send("session.idle")
        self.assertEqual(self.state(), "idle")
        self.send("permission.asked", id="c")
        self.send("session.status", status={"type": "idle"})
        self.send("permission.replied", requestID="c")
        self.assertEqual(self.state(), "idle")
        self.send("session.execution.failed")
        self.assertEqual(self.state(), "error")
        self.send("session.deleted")
        self.assertEqual(self.client.sessions(), [])

    def test_usage_snapshots_and_privacy(self):
        self.send("session.step.started", model={"id": "vendor/Qwen3-Coder",
                                                "providerID": "private"})
        self.assertIsNone(self.client.sessions()[0]["tokens"])
        for n in (1, 5, 5):
            self.send("session.usage.updated", cost=999,
                      tokens=dict(input=2, output=n, reasoning=1, cache=dict(read=3, write=4)))
        row, = self.client.sessions()
        self.assertNotIn("private", json.dumps(row))
        self.assertEqual(row, {"tool": "opencode", "model": "qwen", "tokens": 15,
                               "id": row["id"], "state": "running"})
        row["tokens"] = -1
        self.assertEqual(self.client.sessions()[0]["tokens"], 15)
        for malformed in (None, {}, {"total": True}, {"total": -1}):
            self.send("session.usage.updated", tokens=malformed)
            self.assertIsNone(self.client.sessions()[0]["tokens"])

    def test_legacy(self):
        def event(name, **info):
            self.client.feed({"directory": "/private", "payload": {
                "type": name, "properties": {"info": info}}})
        event("message.updated", role="assistant", sessionID="s", modelID="/private",
              tokens={"total": 5})
        self.assertIsNone(self.client.sessions()[0]["tokens"])
        self.assertEqual(self.client.sessions()[0]["model"], "unknown")
        event("session.updated", id="s", tokens={"total": 42})
        self.assertEqual(self.client.sessions()[0]["tokens"], 42)
        event("session.deleted", id="s")
        self.assertEqual(self.client.sessions(), [])

    def test_priority_and_bounds(self):
        self.send("permission.asked", id="p")
        for i in range(50):
            self.send("session.step.started", sid=str(i))
        self.assertEqual(self.state(), "permission")
        self.assertEqual(len({s["id"] for s in self.client.sessions()}), 6)

    def test_invalid_events(self):
        for event in (None, [], {"type": []}, {"type": "session.status", "data": 3}):
            self.client.feed(event)
        self.send("session.status", status={"type": []})
        self.send("permission.asked", id={})
        self.assertEqual(self.client.sessions(), [])
        with self.assertRaises(ValueError):
            list(_events(io.BytesIO(b"x" * 300000)))

    @patch("agent.providers.opencode.http.client.HTTPConnection")
    def test_stream(self, connection):
        conn = connection.return_value
        response = conn.getresponse.return_value.__enter__.return_value
        response.status = 200
        response.headers.get_content_type.return_value = "text/event-stream"
        response.readline.side_effect = io.BytesIO(
            b": comment\n\ndata: broken\n\nevent: session.status\r\n"
            b'data: {"type":"session.status",\r\n'
            b'data: "data":{"sessionID":"s","status":{"type":"busy"}}}\r\n\r\n'
        ).readline
        self.client._listen()
        connection.assert_called_once_with("127.0.0.1", 4096, timeout=45)
        self.assertTrue(conn.request.call_args.args[1].startswith("/api/event?types="))
        self.assertEqual(self.state(), "running")
        response.status = 429
        response.getheader.return_value = "120"
        self.assertEqual(self.client._listen(), 120)

    @patch("agent.providers.opencode.time.sleep", side_effect=[None, StopIteration])
    def test_reconnect_clears_stale_state(self, sleep):
        self.send("permission.asked", id="p")
        with patch.object(self.client, "_listen", side_effect=OSError), \
                self.assertRaises(StopIteration):
            self.client.run()
        self.assertEqual(self.client.sessions(), [])
        self.assertEqual([call.args[0] for call in sleep.call_args_list], [1, 2])
