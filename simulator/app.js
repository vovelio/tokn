const el = (id) => document.getElementById(id);
let track = recentModels(),
  pages = [],
  selected = "all";
function showTab(index) {
  activity = index === 1;
  detail = null;
  selected = "all";
  render();
}
function move(step) {
  const i = pages.findIndex((p) => p.key === selected);
  selected = pages[(i + step + pages.length) % pages.length].key;
  detail = null;
  render();
}
let detail = null;
let packets = samples,
  elapsed = 0,
  stopped = [null, null],
  activity = false,
  focusIndex = letters.indexOf(location.hash.slice(1).toUpperCase()),
  zoom = 1;
const scene = el("scene");
const cards = titles.map((title, k) => {
  const node = document.createElement("article");
  node.innerHTML =
    '<div><button class="open"><span>' +
    letters[k] +
    "</span>" +
    title +
    '</button><button class="png">↓ PNG</button></div><div class="scroll"><div class="device"><canvas width="480" height="320" role="button" tabindex="0"></canvas></div></div>';
  const canvas = node.querySelector("canvas");
  node.querySelector(".open").onclick = () => {
    focusIndex = focusIndex === k ? -1 : k;
    render();
  };
  node.querySelector(".png").onclick = () => {
    const link = document.createElement("a");
    link.href = canvas.toDataURL();
    link.download =
      "TOKN-" +
      letters[k] +
      "-" +
      (stopped.every((t) => t !== null && elapsed - t >= 30)
        ? "standby"
        : detail !== null
          ? "quota"
          : activity
            ? "activity"
            : "overview") +
      ".png";
    link.click();
  };
  canvas.onclick = (e) => {
    if (stopped.every((t) => t !== null && elapsed - t >= 30)) return;
    const x = e.offsetX / zoom,
      y = e.offsetY / zoom;
    if (!e.detail) {
      showTab(activity || detail !== null ? 0 : 1);
      return;
    }
    if (x < 0 || x >= 480 || y < 0 || y >= 320) return;
    if (y >= tabTop) {
      const tab = Math.floor(x / tabWidth),
        offset = x % tabWidth;
      if (
        tab === Number(activity) &&
        pages.length > 1 &&
        (offset < arrowWidth || offset >= tabWidth - arrowWidth)
      ) {
        move(offset < arrowWidth ? -1 : 1);
      } else showTab(tab);
      return;
    }
    if (detail !== null) detail = null;
    else if (
      selected === "all" &&
      y >= (k === 4 ? 82 : 48) &&
      y < (activity ? 260 : 220)
    ) {
      const i =
        activity &&
        k === 3 &&
        !pages.slice(1, 3).some((p) => p.session.model.length > 20)
          ? Number(x >= 240)
          : Number(
              y >= (k === 4 ? (activity ? 172 : 153) : activity ? 154 : 134),
            );
      if (pages[i + 1]) selected = pages[i + 1].key;
    } else if (
      !activity &&
      pages.find((p) => p.key === selected)?.session?.tool === "codex"
    )
      detail = quotaAt(k, x, y);
    render();
  };
  canvas.onkeydown = (e) => {
    if (stopped.every((t) => t !== null && elapsed - t >= 30)) return;
    if (e.key === "Escape") {
      showTab(+activity);
      return;
    }
    if (["ArrowLeft", "ArrowRight"].includes(e.key)) {
      e.preventDefault();
      move(e.key === "ArrowLeft" ? -1 : 1);
      return;
    }
    if (
      !activity &&
      pages.find((p) => p.key === selected)?.session?.tool === "codex" &&
      ["1", "2"].includes(e.key)
    ) {
      detail = Number(e.key) - 1;
      render();
      return;
    }
    if (["Enter", " "].includes(e.key)) {
      e.preventDefault();
      canvas.click();
    }
  };
  el("grid").append(node);
  return { node, canvas };
});
const controls = devices.map((name, i) => {
  const div = document.createElement("div");
  div.innerHTML =
    '<label><span><input type="checkbox" checked> ' +
    name +
    '</span></label><select aria-label="Агент · ' +
    name +
    '">' +
    Object.entries(names)
      .map(([v, s]) => '<option value="' + v + '">' + s + "</option>")
      .join("") +
    "</select>";
  el("agents").append(div);
  const check = div.querySelector("input"),
    state = div.querySelector("select");
  check.onchange = () => {
    if (scene.value === "lost") scene.value = "base";
    stopped[i] = check.checked ? null : elapsed;
    if (check.checked) {
      selected = "all";
      activity = false;
      detail = null;
    }
    render();
  };
  state.onchange = render;
  return { check, state };
});
function restart() {
  selected = "all";
  track = recentModels();
  detail = null;
  elapsed = scene.value === "lost" ? 31 : 0;
  stopped = scene.value === "lost" ? [0, 0] : [null, null];
  controls.forEach(
    ({ state }, i) => (state.value = packets[i].sessions[0].state),
  );
  if (scene.value === "lost") activity = false;
  render();
}
function tabs(id, select) {
  Array.from(el(id).children).forEach(
    (b, i) =>
      (b.onclick = () => {
        select(i);
        render();
      }),
  );
}
el("view").innerHTML = ["Все", ...letters]
  .map((t) => "<button>" + t + "</button>")
  .join("");
tabs("view", (i) => {
  focusIndex = i - 1;
});
tabs("zoom", (i) => (zoom = i + 1));
Array.from(el("screen").children).forEach(
  (button, i) => (button.onclick = () => showTab(i)),
);
scene.onchange = restart;
el("reset").onclick = () => {
  scene.value = "base";
  activity = false;
  restart();
};
document.querySelectorAll("[data-add]").forEach(
  (b) =>
    (b.onclick = () => {
      elapsed += Number(b.dataset.add);
      render();
    }),
);
function render() {
  const m = simulate(
    packets,
    scene.value,
    controls.map((o) => o.state.value),
    elapsed,
    stopped,
  );
  for (const s of m.sessions) if (elapsed) s.observed = m.now;
  const models = track(m.sessions);
  pages = pagesFor(models);
  if (!pages.some((p) => p.key === selected)) {
    selected = "all";
    detail = null;
  }
  m.recent = models.slice(0, 2).map((item) => item.session);
  const page = pages.find((p) => p.key === selected);
  const offline = !m.connected.some(Boolean);
  if (offline) {
    detail = null;

    activity = false;
  }
  for (const [id, index] of Object.entries({
    view: focusIndex + 1,
    zoom: zoom - 1,
    screen: offline ? -1 : +activity,
  })) {
    Array.from(el(id).children).forEach((b, i) => {
      b.setAttribute("aria-pressed", i === index);
      b.disabled = id === "screen" && offline;
    });
  }
  controls.forEach(({ check, state }, i) => {
    check.checked = stopped[i] === null;
    state.disabled = !check.checked || scene.value === "empty";
  });
  el("clock").textContent = timeAt(m.now, { timeStyle: "medium" }) + " МСК";
  const pending = stopped
    .map((t, i) =>
      t !== null && m.connected[i]
        ? devices[i] + " отключится через " + (30 - elapsed + t) + " с"
        : "",
    )
    .filter(Boolean);
  el("hint").textContent =
    pending.join(", ") ||
    (offline
      ? "Ожидание подключения"
      : m.sessions.some((s) => s.state === "permission")
        ? "Подтверждение на компьютере"
        : "Тестовые данные");
  el("grid").style.setProperty("--z", zoom);
  cards.forEach(({ node, canvas }, k) => {
    node.hidden = focusIndex !== -1 && focusIndex !== k;
    canvas.setAttribute(
      "aria-label",
      titles[k] +
        " · " +
        pageName(offline, activity, detail) +
        " · " +
        page.title +
        " · Стрелки для выбора модели",
    );
    draw(canvas, k, m, activity, detail, page, pages.length);
  });
}
async function init() {
  if (location.protocol !== "file:") {
    try {
      packets = await Promise.all(
        ["desktop", "laptop"].map(async (name) =>
          (await fetch("../examples/" + name + ".json")).json(),
        ),
      );
    } catch {
      packets = samples;
    }
  }
  await Promise.all(
    ["Man", "Golos", "Plex"].map((name) =>
      document.fonts.load("500 20px " + name, "Аa₽"),
    ),
  );
  restart();
}
init();
