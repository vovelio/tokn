import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class Documentation(unittest.TestCase):
    def test_links(self):
        for folder in (ROOT, ROOT / "docs"):
            for path in folder.glob("*.md"):
                for url in re.findall(r"\]\(([^)]+)\)", path.read_text()):
                    if not url.startswith(("https://", "#")):
                        self.assertTrue((path.parent / url.split("#")[0]).exists(), (path, url))

    def test_example_pair(self):
        sessions, readings = set(), {}
        for source in ("desktop", "laptop"):
            data = (ROOT / "examples" / (source + ".json")).read_bytes()
            self.assertLessEqual(len(data), 4096)
            packet = json.loads(data)
            self.assertEqual(packet["source"], source)
            self.assertEqual(packet["v"], 1)
            self.assertRegex(packet["boot_id"], "^[0-9a-f]{32}$")
            self.assertGreater(packet["seq"], 0)
            for s in packet["sessions"]:
                sessions.add((source, s["id"]))
            for row in packet["quotas"] + packet["balances"]:
                self.assertLessEqual(row["observed_at"], packet["sent_at"])
                key = (row["provider"], row["account"], row.get("window_s"))
                if key not in readings or readings[key]["observed_at"] < row["observed_at"]:
                    readings[key] = row
        self.assertEqual(len(sessions), 2)
        self.assertEqual(len(readings), 3)
        self.assertEqual(100 - readings["codex", "main", 18000]["used_pct"], 62)
        self.assertEqual(100 - readings["codex", "main", 604800]["used_pct"], 79)
        self.assertEqual(readings["polza", "main", None]["available_kopecks"], 84720)
