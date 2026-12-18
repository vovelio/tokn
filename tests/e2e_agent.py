"""Run Rust processes or the archived Python reference against the v1 receiver."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile

from receiver import KEYS, Receiver
from test_receiver import Loopback, ROOT


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


BINARY = os.environ.get("TOKN_AGENT_BIN")


class AgentTest(Loopback):
    def launch(self, home):
        process = subprocess.Popen(
            [str(Path(BINARY).resolve())] if BINARY else [sys.executable, "-B", "-m", "agent"], cwd=self.root,
            env={"HOME": str(home), "PYTHONNOUSERSITE": "1"},
        )
        self.addCleanup(stop, process)
        self.processes[home.name] = process

    def wait_for_pair(self):
        deadline = time.monotonic() + 16
        while time.monotonic() < deadline:
            for source, process in self.processes.items():
                self.assertIsNone(process.poll(), source)
            view = self.get()
            if (all(s["online"] for s in view["sources"].values())
                    and len(view["quotas"]) == 2
                    and {q["source"] for q in view["quotas"]} == set(KEYS)):
                return view
            time.sleep(0.1)
        self.fail(f"Missing agent data: {view}")

    def setUp(self):
        self.start(Receiver())
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.processes = {}
        if BINARY:
            return
        ref = os.environ.get("TOKN_AGENT_REF", "HEAD")
        commit = subprocess.check_output(
            ["git", "rev-parse", "--verify", "--end-of-options", ref + "^{commit}"],
            cwd=ROOT, text=True).strip()
        print("T07", commit, flush=True)
        archive = self.root / "agent.zip"
        subprocess.run(["git", "archive", "--format=zip", "-o", archive, commit, "agent"],
                       cwd=ROOT, check=True)
        with zipfile.ZipFile(archive) as files:
            files.extractall(self.root)

    def configure(self, source, **options):
        home = self.root / source
        config = home / ".config/tokn"
        config.mkdir(parents=True)
        pairing = config / "pairing.key"
        pairing.write_bytes(KEYS[source])
        pairing.chmod(0o600)
        (config / "config.json").write_text(json.dumps(dict(
            source=source, host="127.0.0.1", port=self.port, **options)))
        return home

    @unittest.skipIf(BINARY, "Python in-process fixture only")
    def test_full_snapshots(self):
        sys.path.insert(0, str(self.root))
        self.addCleanup(sys.path.remove, str(self.root))
        from agent.__main__ import Agent

        now = int(time.time())
        for source in KEYS:
            home = self.configure(source)
            agent = Agent(home / ".config/tokn", home / "state")
            sample = json.loads((ROOT / "examples" / (source + ".json")).read_bytes())
            for row in sample["quotas"] + sample["balances"]:
                for field in ("observed_at", "reset_at"):
                    if field in row:
                        row[field] += now - 1800000001
            from unittest.mock import Mock
            agent.codex = Mock()
            agent.codex.sessions.return_value = [s for s in sample["sessions"] if s["tool"] == "codex"]
            agent.opencode_sessions = [s for s in sample["sessions"] if s["tool"] == "opencode"].copy
            agent.quotas = sample["quotas"]
            agent.balances = sample["balances"]
            self.assertTrue(agent.tick())
        view = self.get()
        self.assertEqual([(s["source"], s["state"]) for s in view["sessions"]],
                         [("desktop", "running"), ("laptop", "permission")])
        self.assertEqual([q["remaining_pct"] for q in view["quotas"]], [62, 79])
        self.assertEqual([b["available_kopecks"] for b in view["balances"]], [84720])

    def test_two_processes(self):
        now = int(time.time())
        for source in KEYS:
            log = self.root / source / "synthetic.jsonl"
            home = self.configure(source, codex_dir=str(log))
            sample = json.loads((ROOT / "examples" / (source + ".json")).read_bytes())
            limits = {}
            for slot, row in zip(("primary", "secondary"), sample["quotas"]):
                limits[slot] = dict(window_minutes=row["window_s"] // 60,
                                    used_percent=row["used_pct"], resets_in_seconds=7200)
            event = dict(type="event_msg", timestamp=now - (60 if source == "desktop" else 1),
                         payload=dict(type="token_count", rate_limits=limits))
            log.write_text(json.dumps(event) + "\n")
            self.launch(home)

        first = self.wait_for_pair()
        self.assertEqual({q["window_s"]: q["remaining_pct"] for q in first["quotas"]},
                         {18000: 62, 604800: 79})
        stop(self.processes["desktop"])
        self.launch(self.root / "desktop")
        seq = first["sources"]["desktop"]["seq"]
        deadline = time.monotonic() + 8
        while self.get()["sources"]["desktop"]["seq"] <= seq and time.monotonic() < deadline:
            time.sleep(0.1)
        again = self.wait_for_pair()
        self.assertGreater(again["sources"]["desktop"]["seq"], seq)
        self.server.receiver = Receiver()
        recovered = self.wait_for_pair()
        self.assertEqual([s["seq"] for s in recovered["sources"].values()], [1, 1])
        self.assertEqual(recovered["quotas"], [
            dict(q, reset_in_s=q["reset_at"] - recovered["now"]) for q in first["quotas"]
        ])


if __name__ == "__main__":
    unittest.main()
