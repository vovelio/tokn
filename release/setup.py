"""Per-user Linux setup and optional Polza.ai configuration. No external Python dependencies."""
import argparse
from decimal import Decimal, ROUND_HALF_UP
import getpass
import http.client
import tempfile
import warnings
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


class PolzaError(Exception):
    pass


def check_polza(key):
    # A fixed HTTPS endpoint. Never forward the credential through redirects.
    conn = http.client.HTTPSConnection("polza.ai", timeout=8)
    try:
        conn.request("GET", "/api/v2/balance", headers={"Authorization": "Bearer " + key})
        response = conn.getresponse()
        if response.status in (401, 403):
            raise PolzaError("Polza.ai отклонила ключ. Проверь ключ и права доступа.")
        if response.status == 429:
            raise PolzaError("Лимит запросов Polza.ai. Повтори позже.")
        if response.status != 200:
            raise PolzaError("Не удалось проверить баланс Polza.ai. Повтори позже.")
        raw = response.read(16385)
        if len(raw) > 16384:
            raise ValueError()
        data = json.loads(raw, parse_float=str)
        value = str(data.get("available")) if isinstance(data, dict) else ""
        if not re.fullmatch(r"-?[0-9]{1,16}(?:\.[0-9]{1,8})?", value):
            raise ValueError()
        return str(Decimal(value).quantize(Decimal("0.01"), rounding=ROUND_HALF_UP))
    except (ValueError, RecursionError):
        raise PolzaError("Polza.ai не вернула корректный доступный баланс.") from None
    except (OSError, http.client.HTTPException):
        raise PolzaError("Нет связи с Polza.ai. Проверь интернет и повтори позже.") from None
    finally:
        conn.close()


def polza_key():
    # Refuse getpass's fallback to an echoed prompt on a non-interactive terminal.
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        try:
            key = getpass.getpass("API-ключ Polza.ai без Bearer (ввод скрыт) > ").strip()
        except getpass.GetPassWarning:
            raise PolzaError("Для скрытого ввода открой интерактивный терминал.") from None
    if not re.fullmatch(r"[!-~]{1,4096}", key):
        raise PolzaError("Нужен непустой ключ без пробелов и префикса Bearer.")
    balance = check_polza(key)
    print(f"Ключ проверен. Доступно {balance} руб.")
    return key.encode("ascii")


def optional_polza():
    while True:
        choice = input("Подключить Polza.ai? 1 — да, Enter — позже > ").strip()
        if choice in ("", "2"):
            return None
        if choice == "1":
            try:
                return polza_key()
            except PolzaError as error:
                print(error)
                print("Можно продолжить без Polza.ai и подключить её позже.")


def replace_private(path, content):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        tmp = Path(f.name)
        try:
            f.write(content)
            f.close()
            os.replace(tmp, path)
        finally:
            tmp.unlink(missing_ok=True)


def owned_bytes(path, private=False):
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), "rb") as f:
        meta = os.fstat(f.fileno())
        check(stat.S_ISREG(meta.st_mode) and meta.st_uid == os.getuid()
              and (not private or not meta.st_mode & 0o077),
              f"Проверь владельца и права файла {path.name}.")
        return f.read()


def configure_polza(home):
    directory = home / ".config/tokn"
    config, key = directory / "config.json", directory / "polza.key"
    binary = home / ".local/bin/tokn"
    check(not directory.is_symlink() and config.is_file() and binary.is_file(),
          "Сначала установи TOKN через python3 release/setup.py.")
    original = owned_bytes(config)
    try:
        data = json.loads(original)
    except ValueError:
        raise SystemExit("Проверь config.json. Файл не изменён.") from None
    check(isinstance(data, dict) and data.get("source") in ("desktop", "laptop"),
          "Некорректный профиль TOKN.")
    old = owned_bytes(key, private=True) if os.path.lexists(key) else None
    if old is not None:
        check(input("Заменить существующий ключ Polza.ai? 1 — да, Enter — отмена > ").strip() == "1",
              "Изменения отменены.")
    secret = polza_key()
    data["polza"] = True
    data.setdefault("polza_account", "main")
    restart = ["systemctl", "--user", "restart", "tokn.service"]
    check(config.read_bytes() == original and
          (owned_bytes(key, private=True) if os.path.lexists(key) else None) == old,
          "Профиль изменился во время настройки. Повтори запуск.")
    replace_private(key, secret)
    restarting = False
    try:
        replace_private(config, json.dumps(data, ensure_ascii=False, indent=2).encode())
        subprocess.run([binary, "doctor"], check=True)
        restarting = True
        subprocess.run(restart, check=True)
    except (OSError, subprocess.CalledProcessError, KeyboardInterrupt):
        if old is None:
            key.unlink(missing_ok=True)
        else:
            replace_private(key, old)
        replace_private(config, original)
        if restarting:
            subprocess.run(restart, check=False)
        raise
    print("Polza.ai подключена. Проверка расходов — ~/.local/bin/tokn stats")


def setup(home):
    directory = home / ".config/tokn"
    binary = home / ".local/bin/tokn"
    config, key = directory / "config.json", directory / "pairing.key"
    check(not directory.is_symlink(), "Каталог TOKN не должен быть ссылкой.")
    for path in (config, key, binary, home / ".config/systemd/user/tokn.service",
                 home / ".local/state/tokn/install.sha256"):
        check(not os.path.lexists(path), f"Уже существует {path}. См. agent/INSTALL.md.")
    data, secret = profile(home)
    polza = optional_polza()
    if polza:
        check(not os.path.lexists(directory / "polza.key"), "Уже существует polza.key. Проверь профиль.")
        data.update(polza=True, polza_account="main")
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
    if polza:
        with (directory / "polza.key").open("xb") as f:
            f.write(polza)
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
    parser = argparse.ArgumentParser()
    parser.add_argument("--polza", action="store_true", help="Подключить Polza.ai или заменить ключ")
    args = parser.parse_args()
    check(sys.platform == "linux" and os.getuid() != 0, "Запусти в Linux без sudo.")
    os.umask(0o077)
    try:
        (configure_polza if args.polza else setup)(Path.home())
    except PolzaError as error:
        sys.exit(str(error))
    except (EOFError, KeyboardInterrupt):
        sys.exit("Установка прервана. Проверь состояние по agent/INSTALL.md.")
    except (OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"{error}\nПроверь состояние по agent/INSTALL.md.")
