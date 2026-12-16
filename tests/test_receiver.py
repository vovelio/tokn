import hmac
from http.client import HTTPConnection
import json
from pathlib import Path
import threading
import unittest

from receiver import KEYS, Receiver, serve

ROOT = Path(__file__).resolve().parents[1]
NOW = 1800000001


class Loopback(unittest.TestCase):
    def start(self, receiver):
        self.receiver = receiver
        self.server = server = serve(receiver)
        self.port = server.server_port
        self.addCleanup(server.server_close)
        thread = threading.Thread(target=server.serve_forever, args=(0.02,))
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(server.shutdown)

    def request(self, method, path, body=None, headers=None):
        conn = HTTPConnection("127.0.0.1", self.port, timeout=3)
        try:
            conn.request(method, path, body, headers or {})
            with conn.getresponse() as response:
                return response.status, response.read()
        finally:
            conn.close()

    def get(self, path="/debug"):
        status, data = self.request("GET", path)
        self.assertEqual(status, 200)
        return json.loads(data)


class Protocol(Loopback):
    def setUp(self):
        self.now, self.tick = NOW, 0
        self.start(Receiver(lambda: self.now, lambda: self.tick))
        self.boot = self.get("/v1/boot")["boot_id"]
        self.assertRegex(self.boot, "^[a-f0-9]{32}$")
        self.desktop, self.laptop = [
            dict(json.loads((ROOT / "examples" / (name + ".json")).read_bytes()), boot_id=self.boot)
            for name in KEYS
        ]

    def post(self, packet, expected=204, *, key=None, suffix=b"", signature=None):
        body = json.dumps(packet, ensure_ascii=False).encode() if isinstance(packet, dict) else packet
        if key is None:
            key = KEYS[packet["source"]]
        headers = {"Content-Type": "application/json",
                   "X-TOKN-Signature": signature or hmac.digest(key, body, "sha256").hex()}
        self.assertEqual(self.request("POST", "/v1/state", body + suffix, headers), (expected, b""))

    def test_vectors(self):
        for name, size, digest in [
            ("desktop", 633, "ea77e79eb689e135e408d05e62d7a5358dbab18ed9d075bef890de7e65e5f338"),
            ("laptop", 506, "5a94a6b33c46a30c33024f053d63e8d45f9a7cdd8aa3f512eaa6fc50d737e8b1"),
        ]:
            body = (ROOT / "examples" / (name + ".json")).read_bytes()
            self.assertEqual(len(body), size)
            self.assertEqual(hmac.digest(bytes(range(32)), body, "sha256").hex(), digest)

    def test_p1_pair(self):
        self.post(self.laptop)
        self.post(self.desktop)
        view = self.get()
        self.assertEqual([(s["source"], s["id"]) for s in view["sessions"]],
                         [("desktop", "s1"), ("laptop", "s1")])
        self.assertEqual([(q["window_s"], q["remaining_pct"]) for q in view["quotas"]],
                         [(18000, 62), (604800, 79)])
        self.assertEqual([b["available_kopecks"] for b in view["balances"]], [84720])

    def test_p2_rejections_and_reboot(self):
        self.post(self.desktop)
        before = self.get()
        new = dict(self.desktop, seq=8, sessions=[])
        self.post(dict(new, seq=7), 409)
        self.post(dict(new, seq=6), 409)
        self.post(new, 401, suffix=b"\n")
        self.post(new, 401, key=KEYS["laptop"])
        self.post(new, 401, signature="0" * 64)
        self.post(dict(new, source="other"), 401, key=KEYS["desktop"])
        self.post(dict(new, boot_id="f" * 32), 409)
        padded = json.dumps(new).encode().ljust(4096)
        self.post(padded + b" ", 413, key=KEYS["desktop"])
        self.assertEqual(self.get(), before)
        self.post(padded, key=KEYS["desktop"])
        self.assertEqual(self.get()["sessions"], [])
        self.receiver.reboot()
        boot = self.get("/v1/boot")["boot_id"]
        self.assertNotEqual(boot, self.boot)
        self.post(dict(new, seq=9), 409)
        self.assertTrue(self.get()["waiting"])
        self.post(dict(new, boot_id=boot, seq=1))

    def test_p3_disconnect_and_resume(self):
        self.post(self.desktop)
        self.post(self.laptop)
        self.tick = 20
        self.post(dict(self.laptop, seq=4))
        self.tick = 29
        self.post(self.desktop, 409)
        self.assertEqual(len(self.get()["sessions"]), 2)
        for self.tick in (30, 31):
            view = self.get()
            self.assertFalse(view["sources"]["desktop"]["online"])
            self.assertEqual([s["source"] for s in view["sessions"]], ["laptop"])
        self.tick = 51
        view = self.get()
        self.assertTrue(view["waiting"])
        self.assertTrue(all(not s["online"] for s in view["sources"].values()))
        self.assertEqual(view["sources"]["laptop"]["age_s"], 31)
        self.assertEqual(view["sources"]["desktop"]["last_update"], NOW)
        for key in ("sessions", "quotas", "balances"):
            self.assertEqual(view[key], [])
        self.post(dict(self.desktop, seq=8))
        self.assertFalse(self.get()["waiting"])
        self.post(dict(self.laptop, seq=5))
        self.assertEqual(len(self.get()["sessions"]), 2)

    def test_p4_freshness_and_reset(self):
        self.post(self.laptop)
        self.post(dict(self.desktop, seq=8, sent_at=NOW))
        self.now = NOW + 299
        view = self.get()
        self.assertEqual(view["quotas"][0]["remaining_pct"], 62)
        self.assertFalse(view["quotas"][0]["stale"])
        self.assertTrue(view["quotas"][1]["stale"])
        self.assertEqual(view["balances"][0]["available_kopecks"], 84720)
        self.now += 1
        self.assertTrue(self.get()["balances"][0]["stale"])
        q = dict(self.desktop["quotas"][0], observed_at=NOW, reset_at=self.now, used_pct=0)
        self.post(dict(self.desktop, seq=9, sent_at=self.now, quotas=[q]))
        expired, = self.get()["quotas"]
        self.assertIsNone(expired["remaining_pct"])
        self.assertNotIn("used_pct", expired)
        self.now = None
        self.assertIsNone(self.get()["quotas"][0]["reset_in_s"])

    def test_tie_break_and_empty_snapshot(self):
        for row in self.desktop["quotas"] + self.desktop["balances"]:
            row["observed_at"] = NOW - 1
        self.post(self.desktop)
        self.post(self.laptop)
        for group in ("balances", "quotas"):
            self.assertEqual(self.get()[group][0]["source"], "desktop")
        self.post(dict(self.desktop, seq=8, quotas=[], balances=[]))
        self.assertEqual(self.get()["quotas"][0]["source"], "laptop")

    def test_invalid_schema(self):
        session = self.desktop["sessions"][0]
        quota = self.desktop["quotas"][0]
        for fields in [dict(v=True), dict(seq=0), dict(sessions=[session] * 2),
                       dict(sessions=[dict(session, model="я" * 25)]),
                       dict(sessions=[dict(session, tokens=True)]),
                       dict(quotas=[dict(quota, used_pct=101)]), dict(quotas=[quota] * 9),
                       dict(balances=self.desktop["balances"] * 3), dict(extra=True)]:
            with self.subTest(fields=fields):
                self.post(dict(self.desktop, **fields), 400)
        for data in (b"{", b"\xff", b'{"source":"desktop","source":"laptop"}'):
            self.post(data, 400, key=KEYS["desktop"])
        self.assertTrue(self.get()["waiting"])
