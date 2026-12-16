const el = (id) => document.getElementById(id);
let choosing = false;
function showTab(index) {
  if (index === 2) choosing = !choosing;
  else {
    choosing = false;
    detail = null;
    activity = index === 1;
  }
  render();
}
function chooseStyle(index) {
  focusIndex = index;
  choosing = false;
  render();
  cards[index].canvas.focus({ preventScroll: true });
  cards[index].node.scrollIntoView({ block: "nearest" });
}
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
    choosing = false;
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
        : choosing
          ? "style"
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
      showTab(Math.floor(x / tabWidth));
      return;
    }
    if (choosing) {
      if (y >= 48) chooseStyle(Math.floor((y - 48) / rowHeight));
      return;
    }
    if (detail !== null) detail = null;
    else if (!activity) detail = quotaAt(k, x, y);
    render();
  };
  canvas.onkeydown = (e) => {
    if (stopped.every((t) => t !== null && elapsed - t >= 30)) return;
    if (e.key === "Escape") {
      choosing = false;
      detail = null;
      render();
      return;
    }
    if (e.key.toLowerCase() === "s") {
      showTab(2);
      return;
    }
    if (choosing) {
      if (["1", "2", "3", "4"].includes(e.key)) chooseStyle(Number(e.key) - 1);
      return;
    }
    if (!activity && ["1", "2"].includes(e.key)) {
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
  choosing = false;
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
  choosing = false;
  focusIndex = i - 1;
});
tabs("zoom", (i) => (zoom = i + 1));
tabs("screen", showTab);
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
  if (offline) {
    detail = null;
    choosing = false;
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
        pageName(offline, choosing, activity, detail) +
        (choosing
          ? " · Выберите стиль клавишами 1–4"
          : offline
            ? ""
            : " · S для смены стиля"),
    );
    draw(canvas, k, m, activity, detail, choosing);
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
