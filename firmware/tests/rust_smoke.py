"""Run two Rust agents against the firmware's POSIX loopback receiver."""
import argparse
import json
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time


def read_line(stream, deadline):
    line = bytearray()
    while len(line) < 128:
        if not select.select([stream], [], [], max(0, deadline - time.monotonic()))[0]:
            raise TimeoutError("Timed out waiting for receiver output")
        byte = stream.read(1)
        if not byte:
            raise RuntimeError("Receiver exited before both snapshots arrived")
        if byte == b"\n":
            return line.decode("ascii")
        line.extend(byte)
    raise ValueError("Invalid receiver output")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("agent", type=Path)
    parser.add_argument("receiver", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as root:
        receiver = subprocess.Popen([args.receiver.resolve()], stdout=subprocess.PIPE, bufsize=0)
        children = [receiver]
        try:
            deadline = time.monotonic() + 15
            port = int(read_line(receiver.stdout, deadline))
            if not 0 < port <= 65535:
                raise ValueError("Invalid loopback port")
            for source, start in (("desktop", 0), ("laptop", 32)):
                home = Path(root) / source
                config = home / ".config" / "tokn"
                config.mkdir(parents=True)
                settings = {"source": source, "host": "127.0.0.1", "port": port}
                (config / "config.json").write_text(json.dumps(settings), encoding="utf-8")
                with os.fdopen(os.open(config / "pairing.key", os.O_CREAT | os.O_EXCL | os.O_WRONLY,
                                       0o600), "wb") as key:
                    key.write(bytes(range(start, start + 32)))
                children.append(subprocess.Popen([args.agent.resolve()], env={"HOME": str(home)}))
            while True:
                desktop, laptop = map(int, read_line(receiver.stdout, deadline).split())
                if desktop > 0 and laptop > 0:
                    print(f"Accepted Rust snapshots: desktop={desktop}, laptop={laptop}")
                    return
        finally:
            for child in reversed(children):
                if child.poll() is None:
                    child.terminate()
                    try:
                        child.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        child.kill()
                        child.wait()
            receiver.stdout.close()


if __name__ == "__main__":
    main()
