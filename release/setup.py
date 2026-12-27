"""First-time, per-user Linux setup. No external Python dependencies."""
import http.client
import ipaddress
import json
import os
import platform
import re
import signal
import stat
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
INSTALL = HERE.parent / "agent/install.sh"


def check(ok, message):
    if not ok:
        raise SystemExit(message)


def timeout(*_):
    raise TimeoutError()


def reachable(host):
    # Bound name resolution too, as tokn.local may be slow on some networks.
    previous = signal.signal(signal.SIGALRM, timeout)
    conn = http.client.HTTPConnection(host, timeout=2)
    try:
        signal.alarm(2)
        conn.request("GET", "/v1/boot")
        response = conn.getresponse()
        if response.status != 200:
            return False
        raw = response.read(1025)
        if len(raw) > 1024:
            return False
        data = json.loads(raw)
        boot = data.get("boot_id") if isinstance(data, dict) else None
        return isinstance(boot, str) and bool(re.fullmatch("[0-9a-fA-F]{32}", boot))
    except (OSError, ValueError, http.client.HTTPException):
        return False
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, previous)
        conn.close()


def find_device():
    if reachable("tokn.local"):
        return "tokn.local"
    print("По имени TOKN недоступен. Проверь общую сеть.")
    while True:
        raw = input("IPv4 с экрана Wi-Fi (Enter для отмены) > ").strip()
        check(raw, "Установка отменена.")
        try:
            host = str(ipaddress.IPv4Address(raw))
        except ValueError:
            print("Введи четыре числа через точки, без http://.")
            continue
        if reachable(host):
            return host
        print("Устройство не отвечает. Проверь адрес и Wi-Fi.")


def profile(home):
    client = input("1 — OpenCode CLI, 2 — OpenCode и Codex, 3 — Codex [1] > ").strip() or "1"
    check(client in ("1", "2", "3"), "Выбери 1, 2 или 3.")
    role = input("1 — ПК, 2 — ноутбук [1] > ").strip() or "1"
    check(role in ("1", "2"), "Допустимы только 1 и 2.")
    source = "desktop" if role == "1" else "laptop"
    name = source + ".key"
    path = input(f"Путь к {name} [~/Downloads/{name}] > ").strip()
    key = Path(path).expanduser() if path else home / "Downloads" / name
    check(key.name == name, f"Для этой роли нужен именно {name}.")
    check(key.is_file() and not key.is_symlink(), "Нужен обычный файл ключа без ссылки.")
    with os.fdopen(os.open(key, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), "rb") as f:
        meta = os.fstat(f.fileno())
        check(stat.S_ISREG(meta.st_mode) and meta.st_uid == os.getuid(),
              "Ключ должен принадлежать текущему пользователю.")
        secret = f.read(33)
    check(len(secret) == 32, "Ключ должен содержать 32 байта. Скачай его заново.")
    data = {"source": source}
    if client in ("1", "2"):
        port = input("Порт OpenCode на 127.0.0.1 [4096] > ").strip() or "4096"
        check(re.fullmatch(r"[0-9]{1,5}", port) and 1 <= int(port) <= 65535,
              "Порт должен быть числом от 1 до 65535.")
        data["opencode_port"] = int(port)
    if client in ("2", "3"):
        account = input("Псевдоним аккаунта Codex, одинаковый на обоих ПК для одного аккаунта [main] > ").strip() or "main"
        check(re.fullmatch(r"[a-zA-Z0-9_.-]{1,48}", account), "Используй 1–48 латинских букв, цифр или ._-")
        sessions = Path(os.environ.get("CODEX_HOME") or home / ".codex") / "sessions"
        check(sessions.is_absolute() and sessions.is_dir() and not sessions.is_symlink(),
              "Не найден каталог сессий Codex. Запусти запрос в Codex и повтори установку.")
        data.update(codex_account=account, codex_dir=str(sessions))
    data["host"] = find_device()
    return data, secret


def setup(home):
    directory = home / ".config/tokn"
    binary = home / ".local/bin/tokn"
    config, key = directory / "config.json", directory / "pairing.key"
    check(not directory.is_symlink(), "Каталог TOKN не должен быть ссылкой.")
    for path in (config, key, binary, home / ".config/systemd/user/tokn.service",
                 home / ".local/state/tokn/install.sha256"):
        check(not os.path.lexists(path), f"Уже существует {path}. См. agent/INSTALL.md.")
    data, secret = profile(home)
    bundled = HERE / "tokn-linux-x86_64"
    args = [INSTALL, "install"]
    if platform.machine() == "x86_64" and bundled.is_file():
        args.extend(["--binary", bundled])
    else:
        print("Собираю агент из исходников. Нужны Cargo и компилятор C.")
    subprocess.run(args, check=True)
    # Exclusive creation preserves any profile added while Cargo was running.
    with key.open("xb") as f:
        f.write(secret)
    with config.open("x", encoding="utf-8") as f:
        json.dump(data, f)
    subprocess.run([binary, "doctor"], check=True)
    subprocess.run([INSTALL, "enable"], check=True)
    subprocess.run([INSTALL, "doctor"], check=True)
    for _ in range(15):
        status = subprocess.check_output([binary, "status"], encoding="utf-8")
        if "Последняя отправка — принята" in status.splitlines():
            print("Экран принял данные. Проверь вкладку «Модели».")
            return
        time.sleep(1)
    raise SystemExit("Служба включена, доставка пока не подтверждена. См. раздел 4 в START.md.")


if __name__ == "__main__":
    check(sys.platform == "linux" and os.getuid() != 0, "Запусти в Linux без sudo.")
    os.umask(0o077)
    try:
        setup(Path.home())
    except (EOFError, KeyboardInterrupt):
        sys.exit("Установка прервана. Проверь состояние по agent/INSTALL.md.")
    except (OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"{error}\nПроверь состояние по agent/INSTALL.md.")
