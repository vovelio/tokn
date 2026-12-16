"""Read explicitly selected Codex rollouts. Cache offsets and v1 metrics only."""

import json
import re
import time
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path


def _timestamp(value):
    if isinstance(value, str):
        if value.endswith("Z"):
            value = value[:-1] + "+00:00"
        stamp = datetime.fromisoformat(value)
        if stamp.tzinfo is None:
            return None
        return stamp.timestamp()
    if type(value) in (float, int):
        return value


def _measurements(event, account, now):
    if not isinstance(event, dict) or event.get("type") != "event_msg":
        return
    payload = event.get("payload")
    if not isinstance(payload, dict) or payload.get("type") != "token_count":
        return
    limits = payload.get("rate_limits")
    if not isinstance(limits, dict) or limits.get("limit_id") not in (None, "codex"):
        return
    stamp = _timestamp(event.get("timestamp"))
    if stamp is None or not 0 < stamp <= now:
        return
    observed = int(stamp)
    for slot in ("primary", "secondary"):
        window = limits.get(slot)
        if not isinstance(window, dict):
            continue
        minutes = window.get("window_minutes")
        used = window.get("used_percent")
        if type(minutes) is not int or not 0 < minutes <= 2**31 // 60:
            continue
        if type(used) not in (int, float) or not 0 <= used <= 100:
            continue
        reset = window.get("resets_at")
        if reset is None:
            delta = window.get("resets_in_seconds")
            if type(delta) is not int or delta <= 0:
                continue
            reset = observed + delta
        if type(reset) is not int or not observed < reset < 2**63:
            continue
        yield stamp, dict(provider="codex", account=account, window_s=minutes * 60,
                          used_pct=used, observed_at=observed, reset_at=reset)


@dataclass
class _Rollout:
    identity: tuple
    offset: int = 0
    modified: int = 0
    latest: dict = field(default_factory=dict)

    def update(self, path, stat, account, now):
        if stat.st_size == self.offset and stat.st_mtime_ns == self.modified:
            return
        with path.open("rb") as stream:
            stream.seek(self.offset)
            while line := stream.readline(1024 * 1024):
                if len(line) == 1024 * 1024 and not line.endswith(b"\n"):
                    # Skip oversized records without treating a suffix as another event.
                    while len(line) == 1024 * 1024 and not line.endswith(b"\n"):
                        line = stream.readline(1024 * 1024)
                    if not line.endswith(b"\n"):
                        break  # retry an unfinished line when the writer appends
                    self.offset = stream.tell()
                    continue
                if line.endswith(b"\n"):
                    self.offset = stream.tell()
                if b"token_count" not in line:
                    continue
                try:
                    for stamp, row in _measurements(json.loads(line), account, now):
                        key = row["window_s"]
                        if key not in self.latest or stamp >= self.latest[key][0]:
                            self.latest[key] = stamp, row
                except (ValueError, OverflowError, RecursionError):
                    continue
        self.modified = stat.st_mtime_ns


class Codex:
    def __init__(self, root: Path, account="main"):
        if not re.fullmatch(r"[a-zA-Z0-9_-]{1,48}", account):
            raise ValueError("Invalid account alias")
        self.root = Path(root)
        self.account = account
        self._files = {}

    def poll(self, now=None):
        now = time.time() if now is None else now
        files = {}
        latest = {}
        paths = [self.root] if self.root.is_file() else sorted(self.root.rglob("*.jsonl"))
        for path in paths:
            try:
                if path.is_symlink() or not path.is_file():
                    continue
                stat = path.stat()
                identity = stat.st_dev, stat.st_ino
                log = self._files.get(path)
                if (not log or log.identity != identity or stat.st_size < log.offset
                        or (stat.st_size == log.offset and stat.st_mtime_ns != log.modified)):
                    log = _Rollout(identity)
                log.update(path, stat, self.account, now)
            except OSError:
                continue
            files[path] = log
            for key, (stamp, row) in log.latest.items():
                if key not in latest or stamp > latest[key][0]:
                    latest[key] = stamp, row
        self._files = files
        # Resolve conflicts before expiry so an older reading cannot revive a reset window.
        valid = [(stamp, row) for stamp, row in latest.values() if stamp <= now < row["reset_at"]]
        valid.sort(key=lambda pair: (-pair[0], pair[1]["window_s"]))
        return [row.copy() for _, row in valid[:8]]
