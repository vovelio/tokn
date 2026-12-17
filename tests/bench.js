// Appended to the pinned T03 application in memory, in place of its demo startup.
const sources = ["desktop", "laptop"];
const priority = ["permission", "error", "running", "idle"];
let snapshot = null;

function liveModel() {
  const d = snapshot;
  const hosts = sources.map((name) => d.sources[name]);
  const ages = hosts.map((h) => h.age_s).filter((age) => age !== null);
  const sessions = d.sessions.map((s) => ({
    ...s,
    device: devices[sources.indexOf(s.source)],
    observed: d.sources[s.source].last_update,
  }));
  sessions.sort((a, b) => priority.indexOf(a.state) - priority.indexOf(b.state));
  const quotas = [18000, 604800].map((window) => {
    const row = d.quotas.find((q) =>
      q.provider === "codex" && q.account === "main" && q.window_s === window);
    return row ? { ...row, remaining: row.remaining_pct } : null;
  });
  return {
    now: d.now,
    age: ages.length ? Math.floor(Math.min(...ages)) : 0,
    connected: hosts.map((h) => h.online),
    sessions,
    quotas,
    balance: d.balances.find((b) => b.provider === "polza" && b.account === "main") ?? null,
  };
}

// Keep the display, navigation and export intact. Only the terminal drives inputs.
scene.options[0].text = "Rust Agent";
scene.disabled = true;
el("reset").disabled = true;
document.querySelectorAll("[data-add]").forEach((button) => button.disabled = true);
controls.forEach(({ check, state }) => {
  check.disabled = state.disabled = true;
});
const drawLive = render;
render = function () {
  if (!snapshot) return;
  drawLive();
  controls.forEach(({ state }, i) => {
    state.disabled = true;
    state.value = snapshot.sessions.find((s) => s.source === sources[i])?.state ?? "";
  });
};

async function poll() {
  try {
    const response = await fetch("/debug", {cache: "no-store", signal: AbortSignal.timeout(2500)});
    if (!response.ok) throw new Error("HTTP " + response.status);
    snapshot = await response.json();
  } catch {
    el("hint").textContent = "Нет связи с приёмником";
    setTimeout(poll, 1000);
    return;
  }
  stopped = sources.map((name) => snapshot.sources[name].online ? null : -30);
  render();
  setTimeout(poll, 500);
}
document.fonts.ready.then(poll);
