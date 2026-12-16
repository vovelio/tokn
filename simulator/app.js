const el = (id) => document.getElementById(id);
const titles = [
  "Industrial Minimalism",
  "Technical Instrument",
  "Monochrome Digital",
  "Original TOKN",
];
const letters = [..."ABCD"];
let detail = null;
let packets = samples,
  elapsed = 0,
  stopped = [null, null],
  activity = false,
  focusIndex = -1,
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
    if (detail !== null) detail = null;
    else if (!activity && e.detail && k === 0 && y >= 88 && y < 220)
      detail = Number(x >= 240);
    else if (!activity && e.detail && k === 1 && y >= 135 && y < 260)
      detail = Number(y >= 198);
    else if (!activity && e.detail && k === 3 && y >= 48 && y < 219)
      detail =
        x < 222 ? Number(Math.hypot(x - 117, y - 146) < 76) : Number(y >= 132);
    else activity = !activity;
    render();
  };
  canvas.onkeydown = (e) => {
    if (k !== 2 && !activity && ["1", "2"].includes(e.key)) {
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
      activity = false;
      detail = null;
    }
    render();
  };
  state.onchange = render;
  return { check, state };
});
function restart() {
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
        detail = null;
        select(i);
        render();
      }),
  );
}
el("view").innerHTML = ["Все", ...letters]
  .map((t) => "<button>" + t + "</button>")
  .join("");
tabs("view", (i) => (focusIndex = i - 1));
tabs("zoom", (i) => (zoom = i + 1));
tabs("screen", (i) => (activity = !!i));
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
  const offline = !m.connected.some(Boolean);
  if (offline) detail = null;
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
        (offline
          ? " · Нет связи"
          : activity || detail !== null
            ? " · К обзору"
            : " · К активности"),
    );
    draw(canvas, k, m, activity, detail);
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
