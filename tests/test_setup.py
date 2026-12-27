"""Exercise first setup with a temporary HOME, mock network, binary and user bus."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import patch, Mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("wizard", ROOT / "release/setup.py")
wizard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wizard)


class Setup(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        home = self.home = Path(temp.name) / "user home"
        (home / ".codex/sessions").mkdir(parents=True)
        (home / "Downloads").mkdir()
        self.key = home / "Downloads/laptop.key"
        self.key.write_bytes(bytes(range(32)))
        self.profile = home / ".config/tokn"
        self.bin = home / ".local/bin/tokn"
        mock = home / "mock"
        mock.mkdir()
        for name, body in {
            "uname": "echo Linux",
            "id": "echo 1000",
            "systemctl": 'echo "$*" >> "$HOME/bus"',
            "tokn-linux-x86_64": 'echo "Последняя отправка — принята"',
        }.items():
            path = mock / name
            path.write_text("#!/bin/sh\n" + body + "\n")
            path.chmod(0o755)
        package = home / "agent"
        package.mkdir()
        shutil.copy(ROOT / "agent/install.sh", package)
        shutil.copytree(ROOT / "agent/systemd", package / "systemd")
        for p in (patch.dict(os.environ, HOME=str(home), CODEX_HOME="",
                             PATH=str(mock) + os.pathsep + os.environ["PATH"]),
                  patch.object(wizard, "HERE", mock),
                  patch.object(wizard, "INSTALL", package / "install.sh"),
                  patch.object(wizard.platform, "machine", return_value="x86_64")):
            p.start()
            self.addCleanup(p.stop)
        self.addCleanup(os.umask, os.umask(0o077))

    def test_setup_fallback_and_reinstall(self):
        with patch("builtins.input", side_effect=["3", "2", "", "", "invalid", "192.0.2.5"]), \
                patch.object(wizard, "reachable", side_effect=[False, True]) as probe:
            wizard.setup(self.home)
        probe.assert_called_with("192.0.2.5")
        config = json.loads((self.profile / "config.json").read_text())
        self.assertEqual(config, dict(source="laptop", host="192.0.2.5",
                                     codex_account="main", codex_dir=str(self.home / ".codex/sessions")))
        key = self.profile / "pairing.key"
        self.assertEqual(key.read_bytes(), self.key.read_bytes())
        self.assertEqual(stat.S_IMODE(key.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(self.profile.stat().st_mode), 0o700)
        self.assertIn("--user enable --now tokn.service", (self.home / "bus").read_text())
        with self.assertRaises(SystemExit):
            wizard.setup(self.home)
        subprocess.run([wizard.INSTALL, "uninstall"], check=True)
        self.assertFalse(self.bin.exists())
        with self.assertRaises(SystemExit):
            wizard.setup(self.home)
        self.assertEqual(key.read_bytes(), self.key.read_bytes())

    def test_default_opencode_without_codex(self):
        (self.home / ".codex/sessions").rmdir()
        (self.home / ".codex").rmdir()
        self.key.rename(self.home / "Downloads/desktop.key")
        with patch("builtins.input", side_effect=["", "", "", ""]), \
                patch.object(wizard, "reachable", return_value=True):
            wizard.setup(self.home)
        config = json.loads((self.profile / "config.json").read_text())
        self.assertEqual(config, dict(source="desktop", host="tokn.local", opencode_port=4096))
        self.assertFalse((self.home / ".codex").exists())

    def test_both_clients(self):
        with patch("builtins.input", side_effect=["2", "2", "", "5001", "other"]), \
                patch.object(wizard, "reachable", return_value=True):
            config, _ = wizard.profile(self.home)
        self.assertEqual(config, dict(source="laptop", host="tokn.local", opencode_port=5001,
                                     codex_account="other", codex_dir=str(self.home / ".codex/sessions")))

    def test_invalid_opencode_port(self):
        for port in ("0", "65536", "-1", "1.5", "localhost:4096"):
            with self.subTest(port=port), patch("builtins.input", side_effect=["1", "2", "", port]), \
                    self.assertRaisesRegex(SystemExit, "Порт"):
                wizard.setup(self.home)
        self.assertFalse(self.bin.exists())

    def test_invalid_key_or_role(self):
        for inputs in [["4"], ["1", "3"], ["1", "1", str(self.key)], ["3", "2", "", "a@b"]]:
            with patch("builtins.input", side_effect=inputs), self.assertRaises(SystemExit):
                wizard.setup(self.home)
        for size in (31, 33):
            self.key.write_bytes(bytes(size))
            with patch("builtins.input", side_effect=["1", "2", ""]), self.assertRaises(SystemExit):
                wizard.setup(self.home)
        self.assertFalse(self.bin.exists())

    def test_probe(self):
        with patch.object(wizard.http.client, "HTTPConnection") as conn:
            response = Mock(status=200)
            conn.return_value.getresponse.return_value = response
            response.read.return_value = json.dumps({"boot_id": "a" * 32}).encode()
            self.assertTrue(wizard.reachable("tokn.local"))
            conn.return_value.request.assert_called_with("GET", "/v1/boot")
            response.read.return_value = b'{"boot_id":"short"}'
            self.assertFalse(wizard.reachable("tokn.local"))
            response.read.side_effect = TimeoutError()
            self.assertFalse(wizard.reachable("tokn.local"))
