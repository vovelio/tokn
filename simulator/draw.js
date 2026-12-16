const timeAt = (now, options = { hour: "2-digit", minute: "2-digit" }) =>
  new Date(now * 1000).toLocaleString("ru-RU", {
    timeZone: "Europe/Moscow",
    ...options,
  });
const duration = (seconds) =>
  seconds < 60
    ? seconds + " с"
    : seconds < 3600
      ? Math.floor(seconds / 60) + " мин"
      : Math.floor(seconds / 3600) +
        " ч " +
        Math.floor((seconds % 3600) / 60) +
        " мин";
const names = {
  running: "В работе",
  permission: "Нужно разрешение",
  error: "Ошибка",
  idle: "Простой",
};
const dotFont = [
  "6999996",
  "2622227",
  "691248f",
  "e16119e",
  "1359f11",
  "f8e1196",
  "688e996",
  "f112244",
  "6996996",
  "6997116",
];
const palettes = [
  ["#f3f2ed", "#181918", "#575c58", "#c7cac4", "#b63400", "#20231e", "Golos"],
  ["#11191f", "#f4f6ed", "#b2bfc8", "#35424b", "#ff8945", "#74dfeb", "Plex"],
  ["#050505", "#fafafa", "#c1c1c1", "#414141", "#ffffff", "#ffffff", "Golos"],
  ["#0b2929", "#f2fff8", "#b3d2c8", "#30504e", "#ff995e", "#91ecc0", "Man"],
  ["#19191c", "#faf1e6", "#bcb8b5", "#403e43", "#ff996e", "#a9dfb9", "Plex"],
];
function draw(canvas, k, m, activity, detail, page, pageCount) {
  const c = canvas.getContext("2d");
  const [bg, ink, muted, rule, accent, alt, font] = palettes[k];
  const rect = (x, y, w, h, color) => {
    c.fillStyle = color;
    c.fillRect(x, y, w, h);
  };
  const circle = (x, y, r, color) => {
    c.fillStyle = color;
    c.beginPath();
    c.arc(x, y, r, 0, Math.PI * 2);
    c.fill();
  };
  function text(
    str,
    x,
    y,
    size,
    color = ink,
    weight = 500,
    align = "left",
    max = 480 - x,
    face = font,
  ) {
    c.fillStyle = color;
    c.textAlign = align;
    c.textBaseline = "middle";
    c.font = weight + " " + size + "px " + face;
    while (c.measureText(str).width > max && size > 15)
      c.font = weight + " " + --size + "px " + face;
    c.fillText(str, x, y, max);
  }
  const right = (s, x, y, size, color, w, width = x) =>
    text(s, x, y, size, color, w, "right", width);
  const mid = (s, x, y, size, color, w, width = 440) =>
    text(s, x, y, size, color, w, "center", width);
  const { sessions, quotas, balance, now, connected } = m;
  const clock = timeAt(now),
    offline = !connected.some(Boolean);
  rect(0, 0, 480, 320, bg);
  connected.forEach((on, i) => {
    const x = i ? 85 : 14;
    if (k === 4) text(on ? "+" : "-", x, 24, 19, on ? alt : muted);
    else if (on) circle(x + 5, 23, 5, k === 3 ? alt : ink);
    else {
      rect(x, 22, 11, 3, muted);
    }
    text(devices[i] + (on ? "" : " ×"), x + 16, 24, 16, on ? ink : muted, 600);
  });
  rect(201, 11, 59, 24, k === 0 ? ink : rule);
  mid("DEMO", 230, 24, 15, k === 0 ? bg : ink, 700);
  if (!offline) right(clock, 333, 24, 19, ink, 650);
  right(pageName(offline, activity, detail), 466, 24, 18, ink, 700, 124);
  rect(18, 46, 444, 1, rule);
  if (offline && k === 4) {
    terminalPrompt("wait");
    mid(clock, 240, 143, 92, ink);
    mid(
      timeAt(now, { weekday: "long", day: "numeric", month: "long" }),
      240,
      208,
      20,
      muted,
    );
    text("[offline]", 16, 273, 18, accent);
    right("Данные " + duration(m.age) + " назад", 462, 273, 17, muted);
    return;
  }
  if (offline) {
    mid(clock, 240, 133, 106, ink, 600);
    mid(
      timeAt(now, { weekday: "long", day: "numeric", month: "long" }),
      240,
      208,
      23,
      muted,
    );
    mid(
      "Нет связи · Данные " + duration(m.age) + " назад",
      240,
      274,
      20,
      accent,
      600,
    );
    return;
  }
  const active = sessions.filter((s) =>
    ["running", "permission"].includes(s.state),
  ).length;
  const alert = sessions[0]?.state;
  const notice =
    alert === "permission" ? "Запрос" : alert === "error" ? "Ошибка" : null;
  function navigation() {
    const fill = k === 4 ? accent : k === 0 || k === 2 ? ink : alt;
    rect(0, tabTop, 480, 1, rule);
    tabsOnDevice.forEach((title, i) => {
      const x = i * tabWidth,
        center = x + tabWidth / 2;
      if (i === Number(activity)) {
        rect(x, tabTop, tabWidth, 56, fill);
        mid(k === 4 ? "[" + title + "]" : title, center, 282, 18, bg, 700, 136);
        mid(page.title, center, 304, 16, bg, 550, 136);
        if (pageCount > 1) {
          for (const dir of [-1, 1]) {
            const cx = center + (dir * (tabWidth - arrowWidth)) / 2;
            c.beginPath();
            c.moveTo(cx - dir * 4, 284);
            c.lineTo(cx + dir * 4, 292);
            c.lineTo(cx - dir * 4, 300);
            c.lineWidth = 3;
            c.strokeStyle = bg;
            c.stroke();
          }
        }
      } else {
        mid(
          i ? title + " · " + active : title,
          center,
          i && notice ? 282 : 292,
          19,
          ink,
          650,
        );
        if (i && notice)
          mid(
            notice + " · " + sessions[0].device,
            center,
            304,
            16,
            accent,
            650,
          );
      }
    });
  }
  navigation();
  const price = balance
    ? (balance.available_kopecks / 100).toLocaleString("ru-RU", {
        minimumFractionDigits: 2,
        maximumFractionDigits: 2,
      }) + " ₽"
    : "Нет данных";
  const low = balance?.available_kopecks < 5000;
  const value = (q) => (q?.remaining == null ? "—" : q.remaining + "%");
  const reset = (q) =>
    !q
      ? "Нет данных"
      : q.remaining === null
        ? "Ждём замер"
        : (q.stale ? "Устарело · сброс " : "Сброс ") +
          duration(q.reset_at - now);
  const color = (q) =>
    q?.remaining != null && q.remaining <= 10 ? accent : ink;
  const labels = ["5 часов", "Неделя"];
  function money(y, x = 18, end = 462) {
    text(
      "Polza.ai" + (balance?.stale ? " · устарело" : low ? " · мало" : ""),
      x,
      y,
      18,
      muted,
      550,
    );
    right(price, end, y, 24, low ? accent : ink, 650, end - x - 173);
  }
  function status(s) {
    return s.state === "permission"
      ? "Ответьте на " + (s.device === "ПК" ? "ПК" : "ноутбуке")
      : names[s.state];
  }
  function terminalPrompt(command) {
    text("tokn", 16, 67, 20, accent);
    text(":~$", 64, 67, 20, muted);
    text(command, 112, 67, 20, ink);
    rect(116 + command.length * 12, 57, 10, 20, accent);
  }
  if (k === 4) {
    drawTerminal({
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
    });
    return;
  }
  if (detail !== null) {
    const q = quotas[detail];
    mid("Codex  /  " + labels[detail], 240, 80, 22, muted);
    mid("Осталось  " + value(q), 240, 134, 42, ink, 650);
    mid(reset(q), 240, 187, 21, ink);
    if (q)
      mid(
        "Замер · " +
          devices[Number(q.source === "laptop")] +
          " · " +
          duration(now - q.observed_at) +
          " назад",
        240,
        228,
        17,
        muted,
      );

    return;
  }
  const selected = page.session;
  if (selected && (activity || selected.tool !== "codex")) {
    const s = selected;
    text(toolName(s), 18, 78, 25, ink, 700);
    right(s.device, 462, 78, 20, muted);
    text(s.model, 18, 125, 36, alt, 700, "left", 444);
    text(activity ? status(s) : "Лимит · Нет данных", 18, 180, 22, accent, 650);
    rect(18, 212, 444, 1, rule);
    if (activity) {
      text("Токены сессии", 18, 239, 18, muted);
      right(s.tokens == null ? "Нет данных" : String(s.tokens), 462, 239, 22);
    } else money(239);
    return;
  }
  if (!activity && !selected) {
    if (!m.recent.length) mid("Нет данных о моделях", 240, 132, 22, muted);
    m.recent.forEach((s, i) => {
      const y = 48 + i * 86;
      const codex = s.tool === "codex";
      const tone = codex ? alt : accent;
      if (k === 1 || k === 3) rect(18, y + 12, 5, 60, tone);
      const left = k === 1 || k === 3 ? 35 : 18;
      text(toolName(s), left, y + 24, 22, ink, 700);
      right(
        codex
          ? quotas.some((q) => q?.stale)
            ? "Остаток устарел"
            : "Осталось"
          : names[s.state],
        462,
        y + 24,
        17,
        muted,
        550,
      );
      if (s.model.length > 16) {
        text(s.model, left, y + 48, 16, ink, 550, "left", 425);
      } else text(s.model, left, y + 58, 26, tone, 700, "left", 170);
      const line = codex
        ? "5 ч " + value(quotas[0]) + "   Неделя " + value(quotas[1])
        : s.device;
      right(
        line,
        462,
        y + (s.model.length > 16 ? 71 : 58),
        s.model.length > 16 ? 16 : 21,
        tone,
        650,
        245,
      );
      rect(18, y + 85, 444, 1, rule);
    });
    money(242);
    return;
  }
  if (activity) {
    if (!m.recent.length) mid("Нет данных о сессиях", 240, 152, 24);
    m.recent.forEach((s, i) => {
      const title = s.tool === "codex" ? "Codex" : "OpenCode",
        y = 48 + i * 106,
        urgent = ["permission", "error"].includes(s.state),
        tone = urgent ? accent : alt;
      if (k === 1) {
        rect(18, y + 13, 5, 80, tone);
        text(s.device.toUpperCase() + " / " + title, 36, y + 27, 19);
        right(
          urgent ? "! " + names[s.state] : names[s.state],
          462,
          y + 27,
          18,
          tone,
        );
        text(s.model, 36, y + 57, 19, muted, 500, "left", 426);
        text(
          s.state === "permission"
            ? status(s)
            : s.tokens == null
              ? "Токены неизвестны"
              : s.tokens + " токенов",
          36,
          y + 84,
          16,
          tone,
        );
      } else if (k === 3 && m.recent.some((item) => item.model.length > 20)) {
        rect(18, y + 7, 444, 92, urgent ? accent : alt);
        text(s.device + " / " + title, 28, y + 32, 20, bg, 750);
        right(names[s.state], 452, y + 32, 18, bg, 700);
        text(s.model, 28, y + 69, 17, bg, 550, "left", 424);
      } else if (k === 3) {
        const x = 18 + 230 * i;
        rect(x, 62, 214, 184, urgent ? accent : alt);
        text(s.device, x + 12, 87, 18, bg, 700);
        text(title, x + 12, 127, 30, bg, 800);
        text(s.model, x + 12, 158, 17, bg, 600, "left", 190);
        rect(x + 12, 182, 190, 1, bg);
        text(names[s.state], x + 12, 212, 18, bg, 800, "left", 190);
      } else {
        if (k === 2 && urgent) rect(0, y, 480, 104, ink);
        const fg = k === 2 && urgent ? bg : ink;
        text(title, 18, y + 30, 28, fg, 650);
        right(s.device, 462, y + 30, 20, fg, 600);
        text(
          s.model,
          18,
          y + 58,
          18,
          fg,
          500,
          "left",
          444,
          k === 2 ? "Plex" : font,
        );
        text(
          (urgent ? "!  " : "") + names[s.state],
          18,
          y + 86,
          19,
          k === 2 ? fg : tone,
          600,
        );
        if (s.tokens != null) right(s.tokens + " токенов", 462, y + 86, 16, fg);
        rect(18, y + 104, 444, 1, rule);
      }
    });
    return;
  }
  if (k === 0) {
    text("Codex / " + selected.model, 18, 72, 23, ink, 650, "left", 310);
    right("Осталось", 462, 72, 18, muted);
    rect(240, 98, 1, 107, rule);
    quotas.forEach((q, i) => {
      const x = i ? 260 : 18;
      text(labels[i], x, 108, 18, muted, 550);
      text(value(q), x - 2, 155, 72, color(q), 600, "left", 205);
      text(reset(q), x, 202, 17, q?.stale ? accent : muted, 500, "left", 202);
    });
    rect(18, 220, 444, 1, rule);
    money(242);
  } else if (k === 1) {
    text("ОСТАТОК", 18, 67, 16, ink);
    for (let j = 0; j <= 4; j++)
      mid(String(j * 25), 125 + 82 * j, 67, 15, muted);
    quotas.forEach((q, i) => {
      const y = 96 + i * 64;
      text("Codex / " + labels[i], 18, y, 18, ink);
      right(reset(q), 462, y, 16, muted);
      right(value(q), 110, y + 30, 32, i ? alt : accent);
      for (let j = 0; j < 50; j++)
        rect(
          (125 + j * 6.6) | 0,
          y + 18,
          5,
          22,
          j * 2 + 1 <= q?.remaining ? (i ? alt : accent) : rule,
        );
    });
    rect(18, 216, 444, 1, rule);
    money(240);
  } else if (k === 2) {
    text("CODEX   /   ОСТАЛОСЬ", 18, 68, 16, muted, 500, "left", 300, "Plex");
    quotas.forEach((q, i) => {
      const y = 88 + i * 76;
      if (q?.remaining == null) text("—", 22, y + 31, 54);
      else {
        const digits = String(q.remaining);
        for (let n = 0; n < digits.length; n++) {
          const pattern = dotFont[digits[n]];
          for (let r = 0; r < 7; r++)
            for (let col = 0; col < 4; col++)
              circle(
                23 + n * 44 + col * 9,
                y + r * 9,
                3.8,
                parseInt(pattern[r], 16) & (8 >> col) ? ink : "#292929",
              );
        }
        text("%", 20 + 44 * digits.length, y + 31, 36);
      }
      text(labels[i], 223, y + 14, 24, ink, 600);
      text(reset(q), 223, y + 44, 18, muted);
    });
    money(246);
  } else {
    quotas.forEach((q, i) => {
      const radius = i ? 65 : 86;
      function arc(frac, stroke) {
        if (!frac) return;
        c.beginPath();
        c.lineWidth = 14;
        c.lineCap = "round";
        c.arc(117, 146, radius, Math.PI * 0.75, Math.PI * (0.75 + 1.5 * frac));
        c.strokeStyle = stroke;
        c.stroke();
      }
      arc(1, rule);
      arc(q?.remaining / 100, i ? alt : accent);
      const y = 88 + 74 * i;
      circle(239, y - 7, 6, i ? alt : accent);
      text(labels[i], 254, y - 6, 19, ink, 600);
      right(value(q), 462, y - 6, 34, i ? alt : accent, 800);
      text(reset(q), 235, y + 24, 18, muted);
    });
    mid(
      selected.model.length > 12 ? "Codex" : selected.model,
      117,
      138,
      24,
      ink,
      800,
      102,
    );
    mid("Осталось", 117, 164, 16, muted, 600);
    rect(18, 219, 444, 1, rule);
    money(240);
  }
}
