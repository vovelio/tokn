"""TOKN Linux user service. Providers are enabled explicitly in config.json."""

import argparse
import json
import logging
import os
from pathlib import Path
import stat
import tempfile
import threading
import time

from .providers.codex import Codex
from .providers.codex_activity import PRIORITY
from .providers.opencode import OpenCode
from .providers.polza import Polza
from .transport import Sender


def secret(path):
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), "rb") as f:
        info = os.fstat(f.fileno())
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid()
                or info.st_mode & 0o077 or not 1 <= info.st_size <= 4096):
            raise ValueError("Check secret file permissions and size")
        return f.read(4097)


def write_stats(directory, provider):
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    data = dict(status=provider.status, observed_at=provider.observed_at,
                organization_spent_kopecks=provider.spent_kopecks,
                key_usage_kopecks=provider.usage_kopecks)
    path = directory / "polza.json"
    encoded = json.dumps(data, ensure_ascii=False)
    if path.exists() and path.read_text(encoding="utf-8") == encoded:
        return
    with tempfile.NamedTemporaryFile(dir=directory, delete=False) as tmp:
        tmp.write(encoded.encode())
    os.replace(tmp.name, path)


def worker(name, callback, interval):
    def run():
        failed = False
        while True:
            try:
                callback()
                failed = False
            except Exception as exc:
                # A provider exception may contain a private path or response.
                if not failed:
                    logging.warning("%s unavailable (%s)", name, type(exc).__name__)
                failed = True
            time.sleep(interval)

    threading.Thread(target=run, daemon=True, name=name).start()


class Agent:
    def __init__(self, config_dir, state_dir):
        config = json.loads((config_dir / "config.json").read_bytes())
        self.sender = Sender(config["source"], secret(config_dir / "pairing.key"), state_dir,
                             config.get("host", "tokn.local"), config.get("port", 80))
        self.quotas = []
        self.balances = []
        self.codex = None
        self.opencode_sessions = list
        self.jobs = []

        if config.get("codex_dir"):
            codex = Codex(Path(config["codex_dir"]).expanduser(), config.get("codex_account", "main"))

            self.codex = codex

            def quotas():
                self.quotas = codex.poll()

            self.jobs.append(("codex", quotas, 5))
            if config.get("codex_socket"):
                socket_path = Path(config["codex_socket"]).expanduser()
                self.jobs.append(("codex-runtime", lambda: codex.refresh_runtime(socket_path), 3))

        if config.get("opencode_port") is not None:
            opencode = OpenCode(port=config["opencode_port"])
            self.jobs.append(("opencode", opencode.run, 5))
            self.opencode_sessions = opencode.sessions

        if config.get("polza") is True:
            def balances():
                if self.polza is None:
                    key = secret(config_dir / "polza.key").decode("ascii").strip()
                    self.polza = Polza(key, account=config.get("polza_account", "main"))
                self.balances = self.polza.poll()
                write_stats(state_dir, self.polza)

            self.polza = None
            self.jobs.append(("polza", balances, 5))

    def tick(self):
        now = time.time()
        sessions = self.opencode_sessions()
        if self.codex:
            sessions.extend(self.codex.sessions(now))
        sessions.sort(key=lambda row: PRIORITY.index(row["state"]))
        return self.sender.tick({
            "quotas": [q for q in self.quotas if q["observed_at"] <= now < q["reset_at"]],
            "balances": [b for b in self.balances if b["observed_at"] <= now],
            "sessions": sessions[:6],
        })

    def run(self):
        for job in self.jobs:
            worker(*job)
        while True:
            self.tick()
            time.sleep(1)


def main():
    parser = argparse.ArgumentParser(description="TOKN Desktop Agent")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--activity", action="store_true", help="Inspect configured Codex rollouts locally")
    mode.add_argument("--stats", action="store_true", help="Show last local Polza statistics")
    args = parser.parse_args()
    state = Path.home() / ".local/state/tokn"
    try:
        if args.stats:
            print((state / "polza.json").read_text(encoding="utf-8"))
            return
        directory = Path.home() / ".config/tokn"
        if args.activity:
            config = json.loads((directory / "config.json").read_bytes())
            if not config.get("codex_dir"):
                parser.exit(1, "Set codex_dir first\n")
            codex = Codex(Path(config["codex_dir"]).expanduser())
            codex.poll()
            if config.get("codex_socket"):
                try:
                    codex.refresh_runtime(Path(config["codex_socket"]).expanduser())
                except Exception:
                    logging.warning("Codex runtime unavailable, using rollout events")
            print(json.dumps(codex.activity(time.time()), indent=2))
            return
        agent = Agent(directory, state)
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        parser.exit(1, f"TOKN configuration or local data unavailable ({type(exc).__name__})\n")
    agent.run()


if __name__ == "__main__":
    main()
