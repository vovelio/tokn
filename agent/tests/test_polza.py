"""A4. No files, credentials, network or real clocks required."""
import unittest
from unittest.mock import patch

from agent.providers.polza import Polza


class PolzaTest(unittest.TestCase):
    def setUp(self):
        def mock(name):
            patcher = patch("agent.providers.polza." + name)
            self.addCleanup(patcher.stop)
            return patcher.start()

        self.clock = mock("time")
        self.clock.monotonic.return_value = 10
        self.clock.time.return_value = 1800000001
        self.https = mock("HTTPSConnection")
        self.conn = self.https.return_value
        self.response = self.conn.getresponse.return_value.__enter__.return_value
        self.response.status = 200
        self.client = Polza("synthetic")

    def test_wire_and_local_spending(self):
        self.response.read.side_effect = [
            b'{"amount":"900","available":"847.20000000","spentAmount":"1.005",'
            b'"updatedAt":"2026-01-01T03:00:00+03:00"}',
            b'{"usage":15.5,"usage_daily":0.1,"usage_weekly":1,"usage_monthly":3.4,'
            b'"creator_user_id":"private","label":"synthetic"}',
        ]
        expected = [{"provider": "polza", "account": "main",
                     "available_kopecks": 84720, "observed_at": 1767225600}]
        self.assertEqual(self.client.poll(), expected)
        self.assertEqual(self.client.spent_kopecks, 101)
        self.assertEqual(self.client.usage_kopecks,
                         dict(daily=10, weekly=100, monthly=340, total=1550))
        self.https.assert_called_with("polza.ai", timeout=5)
        self.assertEqual([x.args for x in self.conn.request.call_args_list],
                         [("GET", "/api/v2/balance"), ("GET", "/api/v1/key")])
        self.assertEqual(self.client.poll(), expected)
        self.clock.monotonic.return_value += 60
        self.response.read.side_effect = TimeoutError("synthetic")
        self.assertEqual(self.client.poll(), expected)
        self.assertEqual(self.client.status, "Нет данных")
        self.assertEqual(self.conn.request.call_count, 3)

    def test_unauthorized(self):
        self.response.status = 401
        self.assertEqual(self.client.poll(), [])
        self.clock.monotonic.return_value += 86400
        self.assertEqual(self.client.poll(), [])
        self.assertEqual(self.client.status, "Нужен вход")
        self.conn.request.assert_called_once()
        self.response.read.assert_not_called()

    def test_backoff(self):
        self.response.status = 429
        for header, seconds in [("300", 300), ("Fri, 15 Jan 2027 08:05:01 GMT", 300),
                                ("bad", 120), ("0", 60)]:
            with self.subTest(header=header):
                self.conn.request.reset_mock()
                self.response.getheader.return_value = header
                client = Polza("synthetic")
                self.assertEqual(client.poll(), [])
                self.assertEqual(client.status, "Слишком много запросов")
                self.clock.monotonic.return_value += seconds - 1
                client.poll()
                self.conn.request.assert_called_once()
                self.clock.monotonic.return_value += 1
                client.poll()
                self.assertEqual(self.conn.request.call_count, 2)

    def test_zero_and_failed_stats(self):
        self.response.read.side_effect = [b'{"available":"0"}', OSError("synthetic")]
        self.assertEqual(self.client.poll()[0]["available_kopecks"], 0)
        self.assertEqual(self.client.status, "ok")
        self.assertIsNone(self.client.spent_kopecks)
        self.assertEqual(self.client.usage_kopecks, {})

    def test_malformed(self):
        for body in [b'{"amount":3}', b'{"available":true}', b'{"available":"NaN"}',
                     b'{"available":1,"updatedAt":"bad"}', b'[', b'x' * 16385]:
            self.response.read.return_value = body
            self.assertEqual(Polza("synthetic").poll(), [])

    def test_no_redirect(self):
        self.response.status = 302
        self.assertEqual(self.client.poll(), [])
        self.conn.request.assert_called_once()
