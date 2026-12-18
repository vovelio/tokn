"""Codex rollout lifecycle and optional read-only app-server status."""

import hashlib
import json
import re
import time
from dataclasses import dataclass

MAX_AGE = 300
PRIORITY = ("permission", "running", "error", "idle")
_START = ("task_started", "turn_started")
_END = ("task_complete", "turn_complete", "turn_aborted")
_ACTIVITY = ("user_message", "agent_message", "agent_reasoning", "item_completed",
             "patch_apply_end", "mcp_tool_call_end", "web_search_end", "token_count")


def alias(value):
    if isinstance(value, str) and 0 < len(value) <= 256:
        return "cx-" + hashlib.sha256(value.encode()).hexdigest()[:20]


def model_label(value):
    # Avoid exposing private provider aliases, paths and custom model names.
    if isinstance(value, str) and re.fullmatch(
        r"(?:gpt-\d+(?:\.\d+)?|o\d+|codex)(?:-(?:codex|mini|nano|max|spark|pro))*", value
    ) and len(value) <= 48:
        return value
    return "unknown"


def _seconds(value, fallback):
    return value if type(value) is int and 0 < value <= fallback else fallback


@dataclass
class Activity:
    sid: str | None = None
    turn: str | None = None
    model: str = "unknown"
    state: str | None = None
    tokens: int | None = None
    started: int | None = None
    last: float = 0
    ended: int | None = None
    outcome: str | None = None

    def feed(self, event, stamp):
        kind = event.get("type")
        data = event.get("payload")
        if not isinstance(data, dict):
            return
        if kind == "session_meta":
            if self.sid is None:
                self.sid = alias(data.get("id"))
            return
        if kind not in ("turn_context", "event_msg") or stamp < self.last:
            return
        name = data.get("type") if kind == "event_msg" else "context"
        turn = alias(data.get("turn_id"))
        when = int(stamp)
        if name in _START:
            self.turn = turn
            self.model = "unknown"
            self.state = "running"
            self.started = _seconds(data.get("started_at"), when)
            self.ended = self.outcome = None
        elif turn and self.turn and turn != self.turn:
            return
        elif name == "context":
            self.model = model_label(data.get("model"))
        elif name in _END:
            self.ended = _seconds(data.get("completed_at"), when)
            start = data.get("started_at")
            if type(start) is int and 0 < start <= self.ended:
                self.started = start
            failed = isinstance(data.get("error"), dict)
            self.state = "error" if failed else "idle"
            self.outcome = "failed" if failed else ("aborted" if name == "turn_aborted" else "completed")
        elif name in _ACTIVITY:
            if name == "token_count":
                info = data.get("info")
                usage = info.get("total_token_usage") if isinstance(info, dict) else None
                total = usage.get("total_tokens") if isinstance(usage, dict) else None
                if type(total) is int and 0 <= total < 2**53:
                    self.tokens = total
        else:
            return
        self.last = stamp

    def local(self):
        return dict(id=self.sid, tool="codex", model=self.model, state=self.state,
                    tokens=self.tokens, started_at=self.started, last_activity=int(self.last),
                    completed_at=self.ended, outcome=self.outcome)


def _rpc(ws, number, method, params, deadline):
    ws.send(json.dumps(dict(id=number, method=method, params=params)))
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError
        reply = json.loads(ws.recv(timeout=remaining))
        if reply.get("id") == number and "method" not in reply:
            return reply.get("result") or {}


def runtime_states(path, known):
    """Only inspect loaded threads matching configured rollouts. No resume or approval."""
    if not known:
        return {}
    from websockets.sync.client import unix_connect

    states = {}
    with unix_connect(str(path), open_timeout=2, close_timeout=1) as ws:
        deadline = time.monotonic() + 3
        _rpc(ws, 1, "initialize", {"clientInfo": {"name": "tokn", "version": "1"}}, deadline)
        ws.send(json.dumps({"method": "initialized", "params": {}}))
        result = _rpc(ws, 2, "thread/loaded/list", {"limit": 100}, deadline)
        for number, raw in enumerate(result.get("data", []), 3):
            sid = alias(raw)
            if sid not in known:
                continue
            thread = _rpc(ws, number, "thread/read", {"threadId": raw}, deadline).get("thread", {})
            if thread.get("id") != raw:
                continue
            status = thread.get("status", {})
            kind = status.get("type")
            if kind == "active":
                flags = status.get("activeFlags")
                waiting = isinstance(flags, list) and "waitingOnApproval" in flags
                states[sid] = "permission" if waiting else "running"
            elif kind in ("idle", "systemError"):
                states[sid] = "idle" if kind == "idle" else "error"
    return states
