"""Read-only loopback OpenCode SSE client. No message history or project names."""

import hashlib
import http.client
import json
import logging
import re
import threading
import time
from contextlib import closing
from dataclasses import dataclass, field
from urllib.parse import urlencode

_STATES = {
    "session.execution.started": "running",
    "session.step.started": "running",
    "session.execution.succeeded": "idle",
    "session.execution.interrupted": "idle",
    "session.execution.failed": "error",
    "session.idle": "idle",
}
_TYPES = (*_STATES, "session.status", "permission.asked", "permission.replied",
          "session.deleted", "session.model.selected", "session.usage.updated")
_ROUTE = "/api/event?" + urlencode({"types": _TYPES}, doseq=True)
_PRIORITY = ("permission", "running", "error", "idle")
_MAX_EVENT = 256 * 1024


def _object(value):
    return value if isinstance(value, dict) else {}


def _id(value):
    return isinstance(value, str) and 0 < len(value) <= 256


def _model(value):
    # Only export a known model family. Custom model IDs can be private aliases.
    if isinstance(value, str):
        match = re.match(r"(qwen|gpt|claude|gemini|deepseek|llama|mistral)(?:\d|[-.:]|$)",
                         value.split("/")[-1], re.ASCII | re.I)
        if match:
            return match[1].lower()
    return "unknown"


def _total(tokens):
    if not isinstance(tokens, dict):
        return None
    if "total" in tokens:
        parts = [tokens["total"]]
    else:
        cache = _object(tokens.get("cache"))
        parts = [tokens.get("input"), tokens.get("output"), tokens.get("reasoning"),
                 cache.get("read"), cache.get("write")]
    if all(type(n) is int and n >= 0 for n in parts) and sum(parts) < 2**53:
        return sum(parts)
    return None


@dataclass
class _Session:
    state: str = "idle"
    pending: set[str] = field(default_factory=set)
    model: str = "unknown"
    tokens: int | None = None

    @property
    def priority(self):
        return _PRIORITY.index("permission" if self.pending else self.state)


def _events(stream):
    data = bytearray()
    while line := stream.readline(_MAX_EVENT + 1):
        if len(line) > _MAX_EVENT or len(data) + len(line) > _MAX_EVENT:
            raise ValueError("Oversized SSE event")
        if line.startswith(b"data:"):
            data.extend(line[5:])
        elif line in (b"\n", b"\r\n") and data:
            try:
                yield json.loads(data)
            except (ValueError, RecursionError):
                pass
            data.clear()


class OpenCode:
    def __init__(self, port=4096):
        self.port = port
        self._lock = threading.Lock()
        self._sessions: dict[str, _Session] = {}

    def sessions(self):
        with self._lock:
            rows = sorted(reversed(self._sessions.items()), key=lambda pair: pair[1].priority)
            return [{"id": sid, "tool": "opencode", "model": s.model,
                     "state": _PRIORITY[s.priority], "tokens": s.tokens}
                    for sid, s in rows[:6]]

    def feed(self, event):
        event = _object(_object(event).get("payload", event))
        kind = event.get("type")
        if kind not in (*_TYPES, "session.updated", "session.error", "message.updated"):
            return
        data = _object(event.get("data", event.get("properties")))
        info = _object(data.get("info"))
        raw = data.get("sessionID") or (info.get("sessionID") if kind == "message.updated"
                                        else info.get("id"))
        if not _id(raw):
            return
        sid = "oc-" + hashlib.sha256(raw.encode("utf8", "replace")).hexdigest()[:20]
        state = _STATES.get(kind)
        if kind == "session.status":
            status = _object(data.get("status")).get("type")
            if status not in ("busy", "retry", "idle"):
                return
            state = "idle" if status == "idle" else "running"
        elif kind == "session.error":
            state = "error"
        elif kind in ("permission.asked", "permission.replied"):
            request = data.get("id" if kind == "permission.asked" else "requestID")
            if not _id(request):
                return
        elif kind == "message.updated" and info.get("role") != "assistant":
            return

        with self._lock:
            if kind == "session.deleted":
                self._sessions.pop(sid, None)
                return
            if kind == "permission.replied" and sid not in self._sessions:
                return
            session = self._sessions.pop(sid, _Session())
            if state:
                session.state = state
                if state != "running":
                    session.pending.clear()
            if kind == "permission.asked":
                session.pending.add(request)
                session.state = "running"
            elif kind == "permission.replied":
                session.pending.discard(request)
            elif kind in ("session.step.started", "session.model.selected"):
                session.model = _model(_object(data.get("model")).get("id"))
            elif kind == "message.updated":
                session.model = _model(info.get("modelID"))
            # A single assistant message does not establish a session total.
            elif kind == "session.usage.updated":
                session.tokens = _total(data.get("tokens"))
            elif kind == "session.updated" and "tokens" in info:
                session.tokens = _total(info["tokens"])
            self._sessions[sid] = session
            if len(self._sessions) > 32:
                oldest = max(self._sessions, key=lambda key: self._sessions[key].priority)
                del self._sessions[oldest]

    def _listen(self):
        for route in (_ROUTE, "/global/event"):
            with closing(http.client.HTTPConnection("127.0.0.1", self.port, timeout=45)) as conn:
                conn.request("GET", route, headers={"Accept": "text/event-stream"})
                with conn.getresponse() as response:
                    if response.status == 401:
                        logging.warning("OpenCode: нужен вход")
                        return 60
                    if response.status == 429:
                        retry = response.getheader("Retry-After", "")
                        return int(retry) if re.fullmatch(r"[0-9]{1,9}", retry) else 60
                    if response.status == 404 or (
                        response.status == 200 and
                        response.headers.get_content_type() != "text/event-stream"
                    ):
                        continue
                    if response.status == 200:
                        for event in _events(response):
                            self.feed(event)
                    break
        return 0

    def run(self):
        delay = 1
        while True:
            started = time.monotonic()
            retry = 0
            try:
                retry = self._listen()
            except (OSError, http.client.HTTPException, ValueError):
                pass
            # The stream has no replay guarantee. Never keep stale permissions.
            with self._lock:
                self._sessions.clear()
            if time.monotonic() - started > 30:
                delay = 1
            time.sleep(max(delay, retry))
            delay = min(60, delay * 2)
