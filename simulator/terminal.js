// Display-only command transcript. All interaction uses the shared touch targets.
function drawTerminal({
  m,
  activity,
  detail,
  page,
  price,
  low,
  value,
  reset,
  labels,
  status,
  terminalPrompt,
  text,
  right,
  rect,
  ink,
  muted,
  rule,
  accent,
  alt,
}) {
  const { quotas, recent, balance, now } = m;
  const selected = page.session;
  const blue = "#adcaff";
  const flag = (s) =>
    ({ permission: "[?]", error: "[!]", running: "[>]", idle: "[-]" })[s.state];
  const tone = (s) =>
    ["permission", "error"].includes(s.state)
      ? accent
      : s.state === "idle"
        ? muted
        : alt;
  function output(y, line, color = muted) {
    rect(22, y - 16, 2, 17, rule);
    rect(22, y, 14, 2, rule);
    text(line, 46, y, 18, color, 500, "left", 416);
  }
  function field(y, label, data, color = ink) {
    text(label, 16, y, 18, muted);
    right(data, 464, y, 20, color, 500, 280);
  }
  function wallet() {
    rect(16, 220, 448, 1, rule);
    field(
      242,
      "Polza.ai" + (balance?.stale ? " устарело" : low ? " мало" : ""),
      price,
      low ? accent : alt,
    );
  }
  if (detail !== null) {
    const q = quotas[detail];
    terminalPrompt("quota --" + (detail ? "week" : "5h"));
    field(107, "Окно", labels[detail], blue);
    field(148, "Осталось", value(q), q?.remaining <= 10 ? accent : alt);
    text(reset(q), 16, 188, 19, ink);
    if (q)
      output(
        232,
        devices[Number(q.source === "laptop")] +
          " / замер " +
          duration(now - q.observed_at) +
          " назад",
      );
    return;
  }
  if (selected && !activity && selected.tool === "codex") {
    terminalPrompt("codex --limits");
    right("Осталось", 464, 67, 16, muted);
    quotas.forEach((q, i) => {
      const y = 106 + 66 * i;
      const percent = q?.remaining;
      const blocks = Math.round((percent || 0) / 5);
      const color = percent <= 10 ? accent : alt;
      text(labels[i], 16, y, 18, blue);
      text("[", 102, y, 20, muted);
      for (let j = 0; j < 20; j++)
        rect(118 + j * 12, y - 8, 9, 16, j < blocks ? color : rule);
      text("]", 361, y, 20, muted);
      right(value(q), 464, y, 24, color);
      output(y + 26, reset(q), q?.stale ? accent : muted);
    });
    wallet();
    return;
  }
  if (selected) {
    terminalPrompt((activity ? "ps " : "quota ") + selected.tool);
    text(selected.model, 16, 106, 23, blue, 500, "left", 448);
    field(145, "Источник", selected.device);
    text(flag(selected) + " " + status(selected), 16, 184, 19, tone(selected));
    if (activity)
      field(
        237,
        "Токены",
        selected.tokens == null ? "Нет данных" : String(selected.tokens),
        alt,
      );
    else {
      output(205, "Лимит неизвестен");
      wallet();
    }
    return;
  }
  terminalPrompt(activity ? "ps --recent" : "status");
  if (!recent.length)
    output(125, activity ? "Нет данных о сессиях" : "Нет данных о моделях");
  recent.forEach((s, i) => {
    const y = activity ? 97 + i * 89 : 97 + i * 68;
    const long = s.model.length > 15;
    text(flag(s), 16, y, 19, tone(s));
    text(toolName(s), 62, y, 21, ink);
    if (!long) text(s.model, 178, y, 20, blue, 500, "left", 186);
    right(s.device, 464, y, 16, muted);
    if (long) text(s.model, 46, y + 21, 15, blue, 500, "left", 418);
    if (activity) {
      output(y + (long ? 43 : 28), names[s.state], tone(s));
      text(
        s.state === "permission"
          ? status(s)
          : s.tokens == null
            ? "Токены неизвестны"
            : s.tokens + " токенов",
        46,
        y + (long ? 64 : 52),
        16,
        muted,
      );
    } else if (s.tool === "codex") {
      const stale = quotas.some((q) => q?.stale);
      output(
        y + (long ? 43 : 29),
        (stale ? "Устарело" : "Осталось") +
          "  5 ч " +
          value(quotas[0]) +
          "   Неделя " +
          value(quotas[1]),
        stale || quotas.some((q) => q?.remaining <= 10) ? accent : alt,
      );
    } else output(y + (long ? 43 : 29), names[s.state], tone(s));
  });
  if (!activity) wallet();
}
