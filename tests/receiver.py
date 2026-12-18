"""Loopback-only TOKN v1 reference display. Public test keys, synthetic data only."""
import argparse
import hmac
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import re
import secrets
import time

KEYS = {"desktop": bytes(range(32)), "laptop": bytes(range(32, 64))}


def require(condition):
    if not condition:
        raise ValueError("invalid snapshot")


def unique_object(pairs):
    result = dict(pairs)
    require(len(result) == len(pairs))
    return result


def label(value):
    require(isinstance(value, str) and value.isprintable() and 0 < len(value.encode()) <= 48
            and "/" not in value and "\\" not in value)


def integer(value, minimum=0):
    require(type(value) is int and value >= minimum)


def validate(packet):
    require(set(packet) == {"v", "boot_id", "source", "seq", "sent_at",
                            "sessions", "quotas", "balances"})
    integer(packet["v"])
    require(packet["v"] == 1 and re.fullmatch("[0-9a-fA-F]{32}", packet["boot_id"]))
    integer(packet["seq"], 1)
    integer(packet["sent_at"])
    for group, limit in (("sessions", 6), ("quotas", 8), ("balances", 2)):
        rows = packet[group]
        require(isinstance(rows, list) and len(rows) <= limit and
                all(isinstance(row, dict) for row in rows))

    ids = set()
    for row in packet["sessions"]:
        require(set(row) == {"id", "tool", "model", "state", "tokens"})
        label(row["id"])
        label(row["model"])
        require(row["id"] not in ids)
        ids.add(row["id"])
        require(row["tool"] in ("codex", "opencode"))
        require(row["state"] in ("running", "permission", "idle", "error"))
        if row["tokens"] is not None:
            integer(row["tokens"])

    common = {"provider", "account", "observed_at"}
    for row in packet["quotas"] + packet["balances"]:
        label(row["provider"])
        label(row["account"])
        integer(row["observed_at"])
        require(row["observed_at"] <= packet["sent_at"])
    for row in packet["quotas"]:
        require(set(row) == common | {"window_s", "used_pct", "reset_at"})
        integer(row["window_s"], 1)
        integer(row["reset_at"])
        require(type(row["used_pct"]) in (int, float) and 0 <= row["used_pct"] <= 100)
    for row in packet["balances"]:
        require(set(row) == common | {"available_kopecks"})
        require(type(row["available_kopecks"]) is int)


class Receiver:
    validate = staticmethod(validate)

    def __init__(self, wall=time.time, monotonic=time.monotonic):
        self.wall = wall
        self.monotonic = monotonic
        self.reboot()

    def reboot(self):
        self.boot_id = secrets.token_hex(16)
        self.latest = {}

    def accept(self, body, signature):
        if len(body) > 4096:
            return 413
        try:
            packet = json.loads(body.decode("utf-8"), object_pairs_hook=unique_object)
            require(isinstance(packet, dict))
            source = packet["source"]
            require(isinstance(source, str))
            if source not in KEYS or not signature or not signature.isascii():
                return 401
            expected = hmac.digest(KEYS[source], body, "sha256").hex()
            if not hmac.compare_digest(expected, signature):
                return 401
            self.validate(packet)
        except (ValueError, KeyError, TypeError, RecursionError):
            return 400
        previous = self.latest.get(source)
        if packet["boot_id"] != self.boot_id or (previous and packet["seq"] <= previous[0]["seq"]):
            return 409
        self.latest[source] = packet, self.monotonic(), self.wall()
        return 204

    def view(self):
        now, tick = self.wall(), self.monotonic()
        result = dict(now=now, waiting=True, sources={}, sessions=[], quotas=[], balances=[])
        winners = {"quotas": {}, "balances": {}}
        # Sorted traversal keeps the smaller source on equal observation times.
        for source in sorted(KEYS):
            packet, received, updated = self.latest.get(source, (None, None, None))
            age = None if packet is None else tick - received
            online = age is not None and age < 30
            result["sources"][source] = dict(online=online, age_s=age, last_update=updated,
                                             seq=packet["seq"] if packet else None)
            if packet is None:
                continue
            if online:
                result["waiting"] = False
                result["sessions"].extend(dict(row, source=source) for row in packet["sessions"])
            for group, readings in winners.items():
                for row in packet[group]:
                    key = row["provider"], row["account"], row.get("window_s")
                    if key not in readings or row["observed_at"] > readings[key]["observed_at"]:
                        readings[key] = dict(row, source=source)
        if result["waiting"]:
            return result
        for group, readings in winners.items():
            for row in readings.values():
                row["stale"] = None if now is None else now - row["observed_at"] > 300
                if group == "quotas":
                    used = row.pop("used_pct")
                    remaining = None if now is None else max(0, row["reset_at"] - now)
                    row["reset_in_s"] = remaining
                    row["remaining_pct"] = 100 - used if remaining else None
                result[group].append(row)
        return result


class Handler(BaseHTTPRequestHandler):
    timeout = 2

    def log_message(self, *args):
        pass

    def reply(self, status, data=None):
        body = b"" if data is None else json.dumps(data).encode()
        self.send_response(status)
        if status != 204:
            self.send_header("Content-Length", str(len(body)))
        if data is not None:
            self.send_header("Content-Type", "application/json")
            self.send_header("Cache-Control", "no-store")
        self.end_headers()
        if body:
            self.wfile.write(body)

    def do_GET(self):
        receiver = self.server.receiver
        if self.path == "/v1/boot":
            self.reply(200, {"boot_id": receiver.boot_id})
        elif self.path == "/debug":
            self.reply(200, receiver.view())
        else:
            self.reply(404)

    def do_POST(self):
        if self.path != "/v1/state":
            return self.reply(404)
        lengths = self.headers.get_all("Content-Length", [])
        if ("Transfer-Encoding" in self.headers or len(lengths) != 1
                or not re.fullmatch("[0-9]+", lengths[0])):
            return self.reply(400)
        digits = lengths[0].lstrip("0") or "0"
        if len(digits) > 4 or int(digits) > 4096:
            return self.reply(413)
        if (self.headers.get_content_type() != "application/json"
                or self.headers.get_content_charset("utf-8") != "utf-8"):
            return self.reply(400)
        body = self.rfile.read(int(digits))
        if len(body) != int(digits):
            return self.reply(400)
        signatures = self.headers.get_all("X-TOKN-Signature", [])
        self.reply(self.server.receiver.accept(body, signatures[0] if len(signatures) == 1 else None))


def serve(receiver, port=0):
    server = HTTPServer(("127.0.0.1", port), Handler)
    server.receiver = receiver
    return server


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    with serve(Receiver(), args.port) as httpd:
        print(f"http://127.0.0.1:{httpd.server_port}/debug", flush=True)
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            pass
