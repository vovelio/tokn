"""Single-threaded TOKN v1 sender. One service instance per source."""

import fcntl
import hmac
from http.client import HTTPConnection, HTTPException
import json
import logging
import os
from pathlib import Path
import re
import tempfile
import time


_LOG = logging.getLogger(__name__)
_BOOT = re.compile(r"[0-9a-fA-F]{32}")
_FIELDS = {
    "sessions": (6, ("id", "tool", "model", "state", "tokens")),
    "quotas": (8, ("provider", "account", "window_s", "used_pct", "reset_at", "observed_at")),
    "balances": (2, ("provider", "account", "available_kopecks", "observed_at")),
}


def _encode(data):
    return json.dumps(data, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode()


def _field(name, value):
    if name in ("id", "tool", "model", "state", "provider", "account"):
        if (not isinstance(value, str) or not value.isprintable()
                or not 1 <= len(value.encode()) <= 48 or "/" in value or "\\" in value):
            raise ValueError(name)
        if name == "tool" and value not in ("codex", "opencode"):
            raise ValueError(name)
        if name == "state" and value not in ("running", "permission", "idle", "error"):
            raise ValueError(name)
    elif name == "tokens" and value is None:
        return None
    elif name == "used_pct":
        if type(value) not in (int, float) or not 0 <= value <= 100:
            raise ValueError(name)
    elif type(value) is not int or (name != "available_kopecks" and value < 0):
        raise ValueError(name)
    elif name == "window_s" and not value:
        raise ValueError(name)
    return value


def _project(snapshot):
    result = {}
    for group, (limit, fields) in _FIELDS.items():
        rows = snapshot[group]
        if not isinstance(rows, list) or len(rows) > limit:
            raise ValueError(group)
        result[group] = [{k: _field(k, row[k]) for k in fields} for row in rows]
    if len({r["id"] for r in result["sessions"]}) != len(result["sessions"]):
        raise ValueError("duplicate session")
    return result


def _reserve(directory, source, boot):
    # Persist before POST. Even a lost response must never result in seq reuse.
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    path = directory / (source + ".json")
    with path.with_suffix(".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        try:
            previous = json.loads(path.read_bytes())
        except FileNotFoundError:
            seq = 1
        else:
            if (not isinstance(previous, dict) or type(previous.get("seq")) is not int
                    or previous["seq"] < 1 or not _BOOT.fullmatch(previous.get("boot_id", ""))):
                raise ValueError("invalid state")
            seq = previous["seq"] + 1 if previous["boot_id"] == boot else 1

        temp = tempfile.NamedTemporaryFile(dir=directory, delete=False)
        try:
            with temp:
                temp.write(_encode(dict(boot_id=boot, seq=seq)))
                temp.flush()
                os.fsync(temp.fileno())
            os.replace(temp.name, path)
            fd = os.open(directory, os.O_RDONLY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
        finally:
            Path(temp.name).unlink(missing_ok=True)
        return seq


class Sender:
    def __init__(self, source, key: bytes, state_dir: Path, host="tokn.local", port=80):
        if source not in ("desktop", "laptop") or not isinstance(key, bytes) or len(key) != 32:
            raise ValueError("invalid source or pairing key")
        if not isinstance(host, str) or not re.fullmatch(r"[a-zA-Z0-9.:-]+", host):
            raise ValueError("invalid host")
        if type(port) is not int or not 1 <= port <= 65535:
            raise ValueError("invalid port")
        self.source = source
        self._key = key
        self._dir = Path(state_dir)
        self._host = host
        self._port = port
        self._boot = None
        self._last = None
        self._next = self._heartbeat = 0
        self._delay = 1

    def _request(self, method, path, body=None, headers=None):
        # A fresh connection re-resolves tokn.local via system mDNS every time.
        conn = HTTPConnection(self._host, self._port, timeout=2)
        try:
            conn.request(method, path, body, headers or {})
            with conn.getresponse() as response:
                if method == "POST":
                    return response.status
                if response.status != 200:
                    raise ValueError("boot unavailable")
                data = response.read(1025)
                if len(data) > 1024:
                    raise ValueError("boot response too large")
                boot = json.loads(data)["boot_id"]
                if not _BOOT.fullmatch(boot):
                    raise ValueError("invalid boot")
                return boot
        finally:
            conn.close()

    def _send(self, metrics):
        for attempt in range(2):
            if self._boot is None:
                self._boot = self._request("GET", "/v1/boot")
            seq = _reserve(self._dir, self.source, self._boot)
            body = _encode(dict(v=1, source=self.source, boot_id=self._boot,
                                seq=seq, sent_at=int(time.time()), **metrics))
            if len(body) > 4096:
                raise ValueError("snapshot too large")
            status = self._request("POST", "/v1/state", body, {
                "Content-Type": "application/json",
                "X-TOKN-Signature": hmac.digest(self._key, body, "sha256").hex(),
            })
            if status != 409:
                break
            self._boot = None
        return status

    def tick(self, snapshot):
        """Return True on delivery, False on failure, None if not due."""
        now = time.monotonic()
        if now < self._next:
            return None
        try:
            metrics = _project(snapshot)
            if metrics == self._last and now < self._heartbeat:
                return None
            status = self._send(metrics)
            if status == 204:
                self._last = metrics
                self._heartbeat = now + 10
                self._delay = 1
                return True
            _LOG.warning("TOKN POST HTTP %d", status)
        except (OSError, HTTPException, ValueError, KeyError, TypeError, RecursionError) as exc:
            _LOG.warning("TOKN delivery failed (%s)", type(exc).__name__)
        self._boot = None
        self._next = time.monotonic() + self._delay
        self._delay = min(60, self._delay * 2)
        return False
