import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from agent.__main__ import Agent, secret
from agent.tests.test_codex import NOW, event


class Integration(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.state = self.root / "state"
        self.key = self.root / "pairing.key"
        self.key.write_bytes(bytes(range(32)))
        self.key.chmod(0o600)
        self.config = self.root / "config.json"
        self.config.write_text('{"source": "laptop"}')

    def test_explicit_opt_in(self):
        agent = Agent(self.root, self.state)
        self.assertEqual(agent.jobs, [])
        self.key.chmod(0o644)
        with self.assertRaises(ValueError):
            Agent(self.root, self.state)
        link = self.root / "link"
        link.symlink_to(self.key)
        with self.assertRaises(OSError):
            secret(link)

    @patch("agent.__main__.time")
    @patch("agent.providers.polza._get")
    def test_combined_snapshot(self, get, clock):
        clock.time.return_value = NOW + 1
        self.config.write_text(json.dumps(dict(source="desktop", codex_dir=str(self.root),
                                               opencode_port=4096, polza=True)))
        (self.root / "sample.jsonl").write_text(event())
        key = self.root / "polza.key"
        key.write_text("synthetic-secret")
        key.chmod(0o600)
        get.side_effect = [(200, None, dict(available="847.20", amount="1000",
                                           updatedAt="2027-01-15T08:00:00Z", spentAmount="25")),
                           (200, None, dict(usage_daily=1, usage_weekly=2, usage_monthly=3, usage=4))]
        agent = Agent(self.root, self.state)
        jobs = {name: callback for name, callback, _ in agent.jobs}
        with patch("agent.providers.codex.time.time", return_value=NOW + 1):
            jobs["codex"]()
        jobs["polza"]()
        jobs["opencode"].__self__.feed(dict(type="permission.asked",
                                           properties=dict(sessionID="private", id="request")))
        with patch.object(agent.sender, "_send", return_value=204) as send:
            agent.tick()
            packet = send.call_args.args[0]
            self.assertEqual(packet["sessions"][0]["state"], "permission")
            self.assertEqual(packet["balances"][0]["available_kopecks"], 84720)
            self.assertEqual(packet["quotas"][0]["used_pct"], 38.5)
            self.assertNotRegex(json.dumps(packet), "private|secret|spent|usage")
            clock.time.return_value = NOW + 7200
            agent.tick()
            self.assertEqual(send.call_args.args[0]["quotas"], [])
        stats = json.loads((self.state / "polza.json").read_text())
        self.assertEqual(stats["key_usage_kopecks"]["daily"], 100)
        self.assertEqual(stats["organization_spent_kopecks"], 2500)
