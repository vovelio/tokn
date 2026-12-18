const start = 1800000001,
  devices = ["ПК", "Ноутбук"];
function merge(packets, now, last) {
  const connected = last.map((t) => now - t < 30);
  const sessions = packets.flatMap((p, i) =>
    connected[i]
      ? p.sessions.map((s) => ({
          ...s,
          device: devices[i],
          observed: p.sent_at,
        }))
      : [],
  );
  const priority = ["permission", "error", "running", "idle"];
  sessions.sort(
    (a, b) => priority.indexOf(a.state) - priority.indexOf(b.state),
  );
  function latest(field, provider, window_s) {
    const matches = packets.flatMap((p) =>
      p[field]
        .filter(
          (m) =>
            m.provider === provider &&
            m.account === "main" &&
            m.window_s === window_s,
        )
        .map((m) => ({ ...m, source: p.source })),
    );
    const m = matches.sort(
      (a, b) =>
        b.observed_at - a.observed_at || a.source.localeCompare(b.source),
    )[0];
    if (!m) return null;
    return {
      ...m,
      stale: now - m.observed_at > 300,
      remaining: m.reset_at > now ? 100 - m.used_pct : null,
    };
  }
  return {
    now,
    connected,
    sessions,
    age: now - Math.max(...last),
    quotas: [18000, 604800].map((w) => latest("quotas", "codex", w)),
    balance: latest("balances", "polza"),
  };
}
function simulate(packets, scenario, states, elapsed, stopped) {
  const copy = structuredClone(packets);
  copy.forEach((p, i) => {
    if (scenario === "empty") {
      p.sessions = [];
      p.quotas = [];
      p.balances = [];
      return;
    }
    for (const s of p.sessions) {
      s.state = states[i];
      if (scenario === "long")
        s.model = "qwen-3-coder-480b-a35b-instruct-extended-context";
    }
    if (scenario === "many") {
      p.sessions.push({
        ...p.sessions[0],
        id: "s2",
        model: i ? "deepseek-v3" : "gpt-mini",
        state: "idle",
        tokens: 320,
      });
    }
    if (["low", "zero", "long"].includes(scenario)) {
      for (const q of p.quotas)
        q.used_pct =
          scenario === "low"
            ? q.window_s === 18000
              ? 96
              : 91
            : scenario === "zero"
              ? 100
              : 0;
      for (const b of p.balances)
        b.available_kopecks = scenario === "long" ? 123456789012 : 1290;
    }
  });
  const now = start + elapsed;
  return merge(
    copy,
    now,
    stopped.map((t) => (t === null ? now : start + t)),
  );
}

// A heartbeat alone does not count as model activity.
function recentModels() {
  const observations = new Map();
  let revision = 0;
  return (sessions) => {
    revision++;
    const latest = new Map();
    for (const s of sessions) {
      const id = JSON.stringify([s.device, s.id]);
      const key = JSON.stringify([s.tool, s.model]);
      const signature = JSON.stringify([key, s.state, s.tokens]);
      const previous = observations.get(id);
      if (previous?.signature !== signature)
        observations.set(id, { signature, revision, at: s.observed });
      const { at, revision: order } = observations.get(id);
      if (
        !latest.has(key) ||
        latest.get(key).order < order ||
        (latest.get(key).order === order && latest.get(key).at < at)
      )
        latest.set(key, { key, order, at, session: s });
    }
    return [...latest.values()].sort(
      (a, b) => b.order - a.order || b.at - a.at,
    );
  };
}
