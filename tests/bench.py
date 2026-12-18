"""Loopback-only T10 bench. See tests/BENCH.md."""
import argparse
from contextlib import ExitStack
from http.server import ThreadingHTTPServer
import json
import mimetypes
from pathlib import Path
import subprocess
import tempfile
import threading
import time
import zipfile

from receiver import Handler, KEYS, Receiver

HERE = Path(__file__).resolve().parent
RUST = UI = subprocess.check_output(
    ["git", "rev-parse", "HEAD"], cwd=HERE.parent, text=True).strip()


def archive(root, revision, *paths):
    dest = root / "files.zip"
    subprocess.run(["git", "archive", "--format=zip", "-o", dest, revision, *paths],
                   cwd=HERE.parent, check=True)
    with zipfile.ZipFile(dest) as files:
        files.extractall(root)


def build(root, port):
    archive(root, RUST, "agent/Cargo.toml", "agent/Cargo.lock", "agent/src")
    agent = root / "agent"
    path = agent / "src/polza.rs"
    source = path.read_text()
    if source.count("https://polza.ai") != 1:
        raise RuntimeError("Unexpected Polza endpoint, refusing to start")
    path.write_text(source.replace("https://polza.ai", f"http://127.0.0.1:{port}"))
    target = root / "target"
    subprocess.run(["cargo", "build", "--locked", "--offline", "--quiet",
                    "--target-dir", target], cwd=agent, check=True)
    return target / "debug/tokn"


def assets(root):
    archive(root, UI, "simulator")
    ui = root / "simulator"
    files = {"/" + p.relative_to(ui).as_posix(): p.read_bytes()
             for p in ui.rglob("*") if p.suffix in (".html", ".js", ".css", ".woff2")}
    app = files["/app.js"].decode()
    # Keep T03 navigation and draw calls. Replace only the demo model and startup.
    start = app.index("  const m = simulate(")
    end = app.index("  const models = track(", start)
    app = app[:start] + "  const m = liveModel();\n" + app[end:app.index("async function init()")]
    files["/app.js"] = (app + (HERE / "bench.js").read_text()).encode()
    return files


def events(state, tokens):
    yield "session.step.started", {"model": {"id": "Qwen3"}}
    yield "permission.replied", {"requestID": "test"}
    yield "session.usage.updated", {"tokens": {"total": tokens}}
    if state == "permission":
        yield "permission.asked", {"id": "test"}
    if state == "idle":
        yield "session.idle", {}
    if state == "error":
        yield "session.execution.failed", {}


class BenchHandler(Handler):
    def do_POST(self):
        with self.server.lock:
            super().do_POST()

    def do_GET(self):
        server = self.server
        path = self.path.partition("?")[0]
        if path in ("/debug", "/v1/boot"):
            with server.lock:
                return super().do_GET()
        if path in ("/api/event", "/global/event"):
            return self.stream()
        if path == "/api/v2/balance":
            status, amount = server.balance
            return self.reply(status, {"available": amount, "amount": "9999.99"})
        if path == "/api/v1/key":
            return self.reply(200, dict(usage_daily=1, usage_weekly=2, usage_monthly=3, usage=4))
        if path == "/":
            path = "/index.html"
        if path not in server.files:
            return self.reply(404)
        body = server.files[path]
        self.send_response(200)
        self.send_header("Content-Type", mimetypes.guess_type(path)[0] or "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def stream(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        previous = None
        try:
            while True:
                current = self.server.oc
                if current != previous:
                    for kind, data in events(*current):
                        data["sessionID"] = "synthetic"
                        payload = json.dumps(dict(type=kind, data=data))
                        self.wfile.write(f"data: {payload}\n\n".encode())
                    previous = current
                else:
                    self.wfile.write(b": keepalive\n\n")
                if self.server.done.wait(0.5):
                    break
        except (ConnectionError, TimeoutError):
            pass


HELP = """codex running|idle|error REMAIN_5H REMAIN_WEEK RESET_SECONDS TOKENS
opencode running|permission|idle|error TOKENS
polza KOPECKS|401err|429err
off desktop|laptop|all   /   on desktop|laptop|all
clock OFFSET_SECONDS   /   reboot   /   status   /   quit"""


def number(value, maximum=10**12):
    n = int(value)
    if not 0 <= n <= maximum:
        raise ValueError
    return n


class Bench:
    def __init__(self, stack, port):
        self.root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        s = self.server = stack.enter_context(ThreadingHTTPServer(("127.0.0.1", port), BenchHandler))
        self.url = f"http://127.0.0.1:{s.server_port}"
        self.offset = 0
        self.processes = {}
        s.done = threading.Event()
        s.lock = threading.Lock()
        s.receiver = Receiver(wall=lambda: int(time.time()) + self.offset)
        s.oc = ("permission", 320)
        s.balance = (200, "847.20")
        s.files = assets(self.root)
        self.binary = build(self.root, s.server_port)
        thread = threading.Thread(target=s.serve_forever)
        thread.start()
        stack.callback(thread.join)
        stack.callback(s.shutdown)
        stack.callback(s.done.set)
        for source, key in KEYS.items():
            config = self.root / source / ".config/tokn"
            config.mkdir(parents=True)
            settings = dict(source=source, host="127.0.0.1", port=s.server_port)
            if source == "desktop":
                settings.update(codex_dir=str(self.root / "test.jsonl"), polza=True)
                (config / "polza.key").write_bytes(b"synthetic-only")
                (config / "polza.key").chmod(0o600)
            else:
                settings.update(opencode_port=s.server_port)
            (config / "config.json").write_text(json.dumps(settings))
            (config / "pairing.key").write_bytes(key)
            (config / "pairing.key").chmod(0o600)
            stack.callback(self.stop, source)
        self.command("codex running 62 79 7200 1240")
        self.command("on all")

    def start(self, source):
        if source in self.processes and self.processes[source].poll() is None:
            return
        home = self.root / source
        self.processes[source] = subprocess.Popen([self.binary], cwd=home, env={"HOME": str(home)},
                                                   stdin=subprocess.DEVNULL)

    def stop(self, source):
        process = self.processes.pop(source, None)
        if process and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()

    def codex(self, state, short, week, reset, tokens):
        if state not in ("running", "idle", "error") or reset == 0:
            raise ValueError
        now = int(time.time())
        limits = dict(primary=dict(window_minutes=300, used_percent=100-short, resets_at=now+reset),
                      secondary=dict(window_minutes=10080, used_percent=100-week, resets_at=now+86400))
        rows = [("session_meta", dict(id="synthetic")),
                ("event_msg", dict(type="task_started")),
                ("turn_context", dict(model="gpt-5.3-codex")),
                ("event_msg", dict(type="token_count", rate_limits=limits,
                                   info=dict(total_token_usage=dict(total_tokens=tokens))))]
        if state != "running":
            rows.append(("event_msg", dict(type="task_complete", error={} if state == "error" else None)))
        with (self.root / "test.jsonl").open("a") as log:
            for kind, payload in rows:
                print(json.dumps(dict(type=kind, timestamp=now, payload=payload)), file=log)

    def command(self, line):
        s = self.server
        match line.split():
            case ["codex", state, short, week, reset, tokens]:
                self.codex(state, number(short, 100), number(week, 100), number(reset), number(tokens))
            case ["opencode", state, tokens] if state in ("running", "permission", "idle", "error"):
                s.oc = state, number(tokens)
            case ["polza", amount]:
                if amount in ("401err", "429err"):
                    s.balance = int(amount[:3]), None
                else:
                    value = number(amount)
                    s.balance = 200, f"{value // 100}.{value % 100:02d}"
                # Refresh without waiting for the production 60-second polling interval.
                if "desktop" in self.processes:
                    self.stop("desktop")
                    self.start("desktop")
            case [action, name] if action in ("on", "off") and name in (*KEYS, "all"):
                for source in KEYS if name == "all" else [name]:
                    (self.start if action == "on" else self.stop)(source)
            case ["clock", seconds]:
                self.offset = number(seconds, 604800)
            case ["reboot"]:
                with s.lock:
                    s.receiver.reboot()
            case ["status"]:
                with s.lock:
                    print(json.dumps(s.receiver.view(), indent=2))
                stats = self.root / "desktop/.local/state/tokn/polza.json"
                if stats.exists():
                    print(stats.read_text())
                print("Processes:", {k: p.poll() for k, p in self.processes.items()})
            case _:
                raise ValueError


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8766)
    args = parser.parse_args()
    with ExitStack() as stack:
        try:
            bench = Bench(stack, args.port)
            print(bench.url, HELP, sep="\n", flush=True)
            while (line := input("T10> ").strip()) != "quit":
                try:
                    bench.command(line)
                except ValueError:
                    print(HELP)
        except (KeyboardInterrupt, EOFError):
            pass
