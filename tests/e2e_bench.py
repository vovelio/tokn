"""Run a real Chromium display against two Rust processes and synthetic providers."""
from contextlib import ExitStack
import json
import unittest

from playwright.sync_api import sync_playwright
from bench import Bench


class BrowserBench(unittest.TestCase):
    def test_live_display(self):
        stack = self.enterContext(ExitStack())
        bench = Bench(stack, 0)
        browser = stack.enter_context(sync_playwright()).chromium.launch()
        stack.callback(browser.close)
        page = browser.new_page()
        errors = []
        page.on("pageerror", lambda exc: errors.append(str(exc)))
        page.goto(bench.url)

        def wait(condition, timeout=14):
            try:
                page.wait_for_function(
                    "() => snapshot && ((m) => " + condition + ")(liveModel())",
                    timeout=timeout * 1000)
            except Exception:
                print(errors, page.evaluate("snapshot"), flush=True)
                raise
            self.assertFalse(errors)

        pair = """m.sessions.length === 2 && m.connected.every(Boolean)
            && m.quotas[0]?.remaining === 62 && m.quotas[1]?.remaining === 79
            && m.balance?.available_kopecks === 84720
            && m.sessions.some(s => s.tool === 'codex' && s.state === 'running' && s.tokens === 1240)
            && m.sessions.some(s => s.tool === 'opencode' && s.state === 'permission')"""
        wait(pair)
        self.assertEqual(page.locator("canvas").count(), 5)
        canvas = page.locator("canvas").first
        initial = canvas.evaluate("c => c.toDataURL()")
        page.locator("#screen button").last.click()
        self.assertIn("Активность", canvas.get_attribute("aria-label"))
        bench.command("opencode error 456")
        bench.command("codex idle 4 9 120 2345")
        wait("""m.quotas[0]?.remaining === 4 && m.quotas[1]?.remaining === 9
            && m.sessions.some(s => s.state === 'error' && s.tokens === 456)
            && m.sessions.some(s => s.state === 'idle' && s.tokens === 2345)""")
        page.locator("#screen button").first.click()
        self.assertNotEqual(initial, canvas.evaluate("c => c.toDataURL()"))
        bench.command("clock 301")
        wait("m.quotas[0]?.remaining === null && m.quotas[1]?.stale && m.balance?.stale")
        bench.command("clock 0")
        bench.command("polza 1290")
        wait("m.balance?.available_kopecks === 1290")
        bench.command("polza 401err")
        wait("!m.balance && m.quotas[0]?.remaining === 4")
        stats = bench.root / "desktop/.local/state/tokn/polza.json"
        self.assertEqual(json.loads(stats.read_text())["status"], "Нужен вход")
        bench.command("polza 429err")
        for _ in range(60):
            if json.loads(stats.read_text())["status"] == "Слишком много запросов":
                break
            page.wait_for_timeout(100)
        else:
            self.fail("Polza retry status missing")
        wait("!m.balance && m.quotas[0]?.remaining === 4")
        bench.command("polza 84720")
        bench.command("codex running 62 79 7200 1240")
        bench.command("opencode permission 500")
        wait(pair)
        print("Providers and timers OK", flush=True)
        bench.command("off desktop")
        wait("!m.connected[0] && m.connected[1] && m.sessions.length === 1", 36)
        bench.command("off laptop")
        wait("!m.connected.some(Boolean) && !m.sessions.length", 36)
        self.assertIn("Ожидание", canvas.get_attribute("aria-label"))
        bench.command("on all")
        wait(pair)
        boot = bench.server.receiver.boot_id
        bench.command("reboot")
        self.assertNotEqual(boot, bench.server.receiver.boot_id)
        # A browser frame cached before reboot must not count as recovery.
        for _ in range(150):
            with bench.server.lock:
                if len(bench.server.receiver.latest) == 2:
                    break
            page.wait_for_timeout(100)
        else:
            self.fail("Both agents must send a new signed snapshot after reboot")
        page.reload()
        wait(pair)
        self.assertFalse(errors)


if __name__ == "__main__":
    unittest.main()
