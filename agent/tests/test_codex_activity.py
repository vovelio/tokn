import json
from pathlib import Path
from tempfile import TemporaryDirectory
import threading
import unittest
from unittest.mock import patch

from agent.__main__ import Agent
from agent.providers.codex import Codex
from agent.tests.test_codex import NOW, PRIMARY

try:
    from websockets.sync.server import unix_serve
except ImportError:
    unix_serve = None


def record(seconds, name, **fields):
    kind = name if name in ("session_meta", "turn_context") else "event_msg"
    if kind == "event_msg":
        fields["type"] = name
    return json.dumps(dict(timestamp=NOW + seconds, type=kind, payload=fields)) + "\n"


START = (record(-1, "session_meta", id="private-id", cwd="/private/path")
         + record(0, "task_started", turn_id="first", started_at=NOW - 2)
         + record(1, "turn_context", model="gpt-5.3-codex", approval_policy="on-request"))


class ActivityTest(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.log = self.root / "example.jsonl"
        self.log.write_text(START)
        self.reader = Codex(self.root)
        clock = patch("agent.providers.codex.time.time", return_value=NOW + 30)
        clock.start()
        self.addCleanup(clock.stop)

    def append(self, text):
        with self.log.open("a") as out:
            out.write(text)
        self.reader.poll(NOW + 30)

    def test_usage_and_privacy(self):
        usage = dict(total_token_usage=dict(total_tokens=1200), last_token_usage=dict(total_tokens=50))
        self.append(record(2, "token_count", info=usage, rate_limits=dict(primary=PRIMARY))
                    + record(3, "token_count", info=usage)
                    + record(4, "agent_message", message="private")
                    + record(5, "token_count", info=None) + '{"broken":')
        row, = self.reader.sessions(NOW + 10)
        self.assertRegex(row["id"], "^cx-[0-9a-f]{20}$")
        self.assertEqual(row, dict(id=row["id"], tool="codex", model="gpt-5.3-codex",
                                   state="running", tokens=1200))
        local, = self.reader.activity(NOW + 10)
        self.assertEqual(local["started_at"], NOW - 2)
        self.assertEqual(local["last_activity"], NOW + 5)
        self.assertIsNone(local["completed_at"])
        self.assertNotIn("private", json.dumps(local))
        self.assertEqual(self.reader.poll(NOW + 10)[0]["used_pct"], 38.5)

    def test_terminal_and_reuse(self):
        self.append(record(4, "task_complete", completed_at=NOW + 3, last_agent_message="secret"))
        row, = self.reader.activity(NOW + 4)
        self.assertEqual((row["state"], row["completed_at"], row["outcome"]),
                         ("idle", NOW + 3, "completed"))
        self.append(record(5, "turn_started", turn_id="second")
                    + record(6, "turn_complete", turn_id="first")
                    + record(7, "turn_context", model="private-model"))
        row, = self.reader.activity(NOW + 7)
        self.assertEqual((row["state"], row["model"], row["completed_at"]), ("running", "unknown", None))
        self.append(record(8, "turn_aborted", reason="interrupted"))
        self.assertEqual(self.reader.activity(NOW + 8)[0]["outcome"], "aborted")
        self.append(record(9, "task_started") + record(10, "turn_complete", error={"message": "secret"}))
        row, = self.reader.activity(NOW + 10)
        self.assertEqual((row["state"], row["outcome"]), ("error", "failed"))
        self.assertNotIn("secret", json.dumps(row))

    def test_stale_malformed_and_duplicate(self):
        (self.root / "other.jsonl").write_text(START)
        self.append(record(2, "token_count", info={"total_token_usage": {"total_tokens": True}})
                    + record(-2, "turn_aborted") + record(3, "stream_error"))
        row, = self.reader.sessions(NOW + 2)
        self.assertEqual(row["state"], "running")
        self.assertIsNone(row["tokens"])
        self.assertEqual(self.reader.sessions(NOW + 303), [])
        self.log.unlink()
        self.reader.poll(NOW + 4)
        self.assertEqual(len(self.reader.sessions(NOW + 4)), 1)

    @patch("agent.providers.codex.runtime_states")
    def test_live_status_expires(self, runtime):
        self.reader.poll(NOW + 2)
        sid = self.reader.sessions(NOW + 2)[0]["id"]
        runtime.return_value = {sid: "permission"}
        with patch("agent.providers.codex.time.monotonic", return_value=1):
            self.reader.refresh_runtime("fake")
            self.assertEqual(self.reader.sessions(NOW + 2)[0]["state"], "permission")
        with patch("agent.providers.codex.time.monotonic", return_value=12):
            self.assertEqual(self.reader.sessions(NOW + 2)[0]["state"], "running")
        runtime.side_effect = OSError
        with self.assertRaises(OSError):
            self.reader.refresh_runtime("fake")
        self.assertFalse(self.reader.sessions(NOW + 400))

    @patch("agent.providers.codex.runtime_states")
    def test_permission_reply_and_runtime_failure(self, runtime):
        self.reader.poll(NOW + 2)
        sid = self.reader.sessions(NOW + 2)[0]["id"]
        for state in ("permission", "running", "error", "idle"):
            runtime.return_value = {sid: state}
            self.reader.refresh_runtime("fake")
            self.assertEqual(self.reader.sessions(NOW + 3)[0]["state"], state)
        runtime.return_value = {sid: "permission"}
        self.reader.refresh_runtime("fake")
        with self.log.open("a") as out:
            out.write(record(31, "task_complete"))
        self.reader.poll(NOW + 32)
        self.assertEqual(self.reader.sessions(NOW + 32)[0]["state"], "idle")

    @unittest.skipUnless(unix_serve, "optional websockets dependency")
    def test_unix_app_server(self):
        calls = []

        def handler(ws):
            for text in ws:
                req = json.loads(text)
                method = req["method"]
                calls.append(method)
                if method == "initialized":
                    continue
                result = {}
                if method == "thread/loaded/list":
                    result = {"data": ["unrelated", "private-id"]}
                if method == "thread/read":
                    result = {"thread": {"id": req["params"]["threadId"],
                                         "status": {"type": "active", "activeFlags": ["waitingOnApproval"]}}}
                ws.send(json.dumps(dict(id=req["id"], result=result)))

        path = self.root / "ws"
        self.reader.poll(NOW + 2)
        with unix_serve(handler, str(path)) as server:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            try:
                self.reader.refresh_runtime(path)
                self.assertEqual(self.reader.sessions(NOW + 2)[0]["state"], "permission")
                self.assertEqual(calls, ["initialize", "initialized", "thread/loaded/list", "thread/read"])
            finally:
                server.shutdown()
                thread.join()

    @patch("agent.__main__.time")
    def test_shared_slots(self, clock):
        clock.time.return_value = NOW + 10
        key = self.root / "pairing.key"
        key.write_bytes(bytes(range(32)))
        key.chmod(0o600)
        (self.root / "config.json").write_text(json.dumps(dict(source="desktop", codex_dir=str(self.root))))
        for i in range(7):
            (self.root / f"{i}.jsonl").write_text(START.replace("private-id", str(i)))
        agent = Agent(self.root, self.root / "state")
        agent.codex.poll(NOW + 10)
        agent.opencode_sessions = lambda: [dict(id="oc-test", tool="opencode", state="permission",
                                               model="qwen", tokens=None)]
        with patch.object(agent.sender, "_send", return_value=204) as send:
            agent.tick()
            rows = send.call_args.args[0]["sessions"]
            self.assertEqual(len(rows), 6)
            self.assertEqual(rows[0]["tool"], "opencode")
            self.assertEqual(rows[1]["tool"], "codex")
