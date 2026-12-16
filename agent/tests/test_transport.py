"""A2 / P3 with synthetic data, a virtual clock and loopback HTTP."""

import hmac
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import socket
import tempfile
from threading import Thread
import unittest
from unittest.mock import patch

from agent.transport import Sender


KEY = bytes(range(32))


class Display(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.boot_reads += 1
        self.send_response(200 if self.path == "/v1/boot" else 404)
        self.end_headers()
        self.wfile.write(json.dumps({"boot_id": self.server.boot}).encode())

    def do_POST(self):
        data = self.rfile.read(int(self.headers["Content-Length"]))
        packet = json.loads(data)
        self.server.posts.append(packet)
        if self.path != "/v1/state" or self.headers["Content-Type"] != "application/json":
            code = 400
        elif self.headers["X-TOKN-Signature"] != hmac.digest(KEY, data, "sha256").hex():
            code = 401
        elif self.server.boot != packet["boot_id"]:
            code = 409
        else:
            code = self.server.status
        self.send_response(code)
        self.end_headers()


class Transport(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.directory = Path(tmp.name)
        self.metrics = dict(sessions=[], quotas=[], balances=[])
        clock = patch("agent.transport.time")
        self.clock = clock.start()
        self.addCleanup(clock.stop)
        self.clock.time.return_value = 1800000001
        self.clock.monotonic.return_value = 0
        self.start_display()
        self.sender = self.make()

    def start_display(self):
        self.server = HTTPServer(("127.0.0.1", 0), Display)
        self.server.boot = "a" * 32
        self.server.boot_reads = 0
        self.server.posts = []
        self.server.status = 204
        thread = Thread(target=self.server.serve_forever, args=(0.01,), daemon=True)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)

    def make(self, source="desktop", host="127.0.0.1"):
        return Sender(source, KEY, self.directory, host, self.server.server_port)

    def test_restart_and_reboot(self):
        self.assertTrue(self.sender.tick(self.metrics))
        self.assertTrue(self.make().tick(self.metrics))
        self.assertTrue(self.make("laptop").tick(self.metrics))
        self.server.boot = "b" * 32
        self.clock.monotonic.return_value = 10
        self.assertTrue(self.sender.tick(self.metrics))
        self.assertEqual([p["seq"] for p in self.server.posts], [1, 2, 1, 3, 1])
        self.assertEqual(self.server.posts[-1]["boot_id"], self.server.boot)

    def test_change_and_heartbeat(self):
        self.assertTrue(self.sender.tick(self.metrics))
        self.clock.monotonic.return_value = 9
        self.assertIsNone(self.sender.tick(self.metrics))
        self.metrics["sessions"].append(dict(id="s", model="тест", tool="codex",
                                             state="idle", tokens=None, command="omit"))
        self.assertTrue(self.sender.tick(self.metrics))
        self.assertNotIn("command", self.server.posts[-1]["sessions"][0])
        self.metrics["sessions"][0]["tokens"] = 0
        self.assertTrue(self.sender.tick(self.metrics))
        self.clock.monotonic.return_value = 19
        self.assertTrue(self.sender.tick(self.metrics))
        self.assertEqual(self.server.posts[-1]["sent_at"], 1800000001)

    def test_bounded_conflict(self):
        self.server.status = 409
        with self.assertLogs("agent.transport"):
            self.assertFalse(self.sender.tick(self.metrics))
        self.assertIsNone(self.sender.tick(self.metrics))
        self.assertEqual(self.server.boot_reads, 2)
        self.assertEqual(len(self.server.posts), 2)

    def test_outage_and_rediscovery(self):
        # Simulate system mDNS changing the endpoint without any real DNS calls.
        old_port = self.server.server_port
        agent = self.make(host="tokn.local")
        old = socket.getaddrinfo("127.0.0.1", old_port, type=socket.SOCK_STREAM)
        self.start_display()
        new = socket.getaddrinfo(*self.server.server_address, type=socket.SOCK_STREAM)
        addresses = [old, old, socket.gaierror(), new, new]
        with patch("socket.getaddrinfo", side_effect=addresses) as resolver:
            self.assertTrue(agent.tick(self.metrics))
            self.clock.monotonic.return_value = 31
            with self.assertLogs("agent.transport"):
                self.assertFalse(agent.tick(self.metrics))
            self.metrics["balances"] = [dict(provider="polza", account="main",
                                            available_kopecks=100, observed_at=1800000000)]
            self.clock.monotonic.return_value = 32
            self.assertTrue(agent.tick(self.metrics))
            self.assertEqual(resolver.call_count, 5)
            self.assertEqual(self.server.posts[-1]["balances"], self.metrics["balances"])

    def test_backoff(self):
        self.server.status = 401
        with self.assertLogs("agent.transport"):
            for t in (0, 1, 3, 7, 15, 31, 63, 123):
                self.clock.monotonic.return_value = t
                self.assertFalse(self.sender.tick(self.metrics))
                self.assertIsNone(self.sender.tick(self.metrics))

    def test_private_and_oversize_fields(self):
        self.metrics["sessions"] = [dict(id="s", model="/path", tool="opencode",
                                         tokens=None, state="running")]
        with self.assertLogs("agent.transport"):
            self.assertFalse(self.sender.tick(self.metrics))
            self.metrics["sessions"][0]["model"] = "x" * 48
            self.metrics["sessions"][0]["tokens"] = 10 ** 4000
            self.clock.monotonic.return_value = 1
            self.assertFalse(self.sender.tick(self.metrics))
        self.assertFalse(self.server.posts)
