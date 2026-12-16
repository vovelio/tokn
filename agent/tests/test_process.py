"""Start the real entry point with an isolated home and a loopback display."""

from http.server import HTTPServer
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

from agent.tests.test_codex import event
from agent.tests.test_transport import Display, KEY


class ProcessTest(unittest.TestCase):
    def test_service_restart(self):
        with tempfile.TemporaryDirectory() as home, HTTPServer(("127.0.0.1", 0), Display) as server:
            server.boot = "a" * 32
            server.boot_reads = 0
            server.posts = []
            server.status = 204
            server.timeout = 0.25
            config = Path(home) / ".config/tokn"
            config.mkdir(parents=True)
            key = config / "pairing.key"
            key.write_bytes(KEY)
            key.chmod(0o600)
            log = Path(home) / "synthetic.jsonl"
            log.write_text(event(int(time.time()) - 10))
            (config / "config.json").write_text(json.dumps(dict(
                source="desktop", host="127.0.0.1", port=server.server_port, codex_dir=str(log)
            )))
            last = 0
            for _ in range(2):
                server.posts.clear()
                with subprocess.Popen([sys.executable, "-B", "-m", "agent"],
                                      env={"HOME": home, "PYTHONNOUSERSITE": "1"},
                                      cwd=Path(__file__).resolve().parents[2]) as process:
                    try:
                        deadline = time.monotonic() + 5
                        while time.monotonic() < deadline and process.poll() is None:
                            server.handle_request()
                            if server.posts and server.posts[-1]["quotas"]:
                                break
                        self.assertTrue(server.posts)
                        self.assertEqual(server.posts[-1]["quotas"][0]["used_pct"], 38.5)
                        self.assertGreater(server.posts[0]["seq"], last)
                        last = server.posts[-1]["seq"]
                    finally:
                        process.terminate()
