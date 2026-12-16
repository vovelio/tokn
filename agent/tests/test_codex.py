import json
import tempfile
import unittest
from pathlib import Path

from agent.providers.codex import Codex

NOW = 1800000000
PRIMARY = dict(window_minutes=300, used_percent=38.5, resets_in_seconds=7200)
WEEK = dict(window_minutes=10080, used_percent=21, resets_at=NOW + 86400)


def event(stamp=NOW, primary=PRIMARY, secondary=None, **extra):
    return json.dumps(dict(type="event_msg", timestamp=stamp, payload=dict(
        type="token_count", rate_limits=dict(primary=primary, secondary=secondary, **extra)
    ))) + "\n"


class CodexTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.path = self.root / "a.jsonl"
        self.reader = Codex(self.root)

    def test_windows_and_age(self):
        self.path.write_text(event("2027-01-15T08:00:00.123Z", secondary=WEEK))
        self.assertEqual(self.reader.poll(NOW + 301), [
            dict(provider="codex", account="main", window_s=18000, used_pct=38.5,
                 observed_at=NOW, reset_at=NOW + 7200),
            dict(provider="codex", account="main", window_s=604800, used_pct=21,
                 observed_at=NOW, reset_at=NOW + 86400)])
        self.assertEqual(len(self.reader.poll(NOW + 7200)), 1)
        self.assertEqual(self.reader.poll(NOW + 86400), [])

    def test_missing_empty_broken_and_unrelated(self):
        self.assertEqual(self.reader.poll(NOW), [])
        self.path.touch()
        self.assertEqual(self.reader.poll(NOW), [])
        self.path.write_bytes(b'\xfftoken_count\nnull\n{"type":"event_msg","payload":{"type":"token_count"}}\n'
                              + (event("bad") + event(NOW + 10) + event(limit_id="other")).encode())
        self.assertEqual(self.reader.poll(NOW), [])

    def test_tail_and_rotation(self):
        data = event(NOW, dict(PRIMARY, used_percent=0))
        self.path.write_text(event(NOW - 1) + data[:80])
        self.assertEqual(self.reader.poll(NOW)[0]["used_pct"], 38.5)
        with self.path.open("a") as out:
            out.write(data[80:].rstrip())
        self.assertEqual(self.reader.poll(NOW)[0]["used_pct"], 0)
        self.path.write_text("")
        self.assertFalse(self.reader.poll(NOW))

    def test_order_per_window(self):
        self.path.write_text(event(NOW - 1, dict(PRIMARY, used_percent=100)) + event(NOW - 3))
        (self.root / "b.jsonl").write_text(event(NOW - 2, secondary=WEEK))
        self.assertEqual([x["used_pct"] for x in self.reader.poll(NOW)], [100, 21])
        with self.path.open("a") as out:
            out.write(event(NOW, dict(PRIMARY, resets_at=NOW + 1)))
        self.assertEqual([x["window_s"] for x in self.reader.poll(NOW + 1)], [604800])

    def test_invalid_fields(self):
        self.path.write_text("".join(event(primary=dict(PRIMARY, **change)) for change in [
            *[dict(used_percent=x) for x in (-1, 101, True, None, "20", float("nan"))],
            dict(window_minutes=None), dict(window_minutes=0), dict(resets_in_seconds=-1),
            dict(resets_at="invalid")]))
        self.assertFalse(self.reader.poll(NOW))
        with self.assertRaises(ValueError):
            Codex(self.root, "/private/path")
