const titles = [
  "Industrial Minimalism",
  "Technical Instrument",
  "Monochrome Digital",
  "Original TOKN",
  "Terminal",
];
const letters = [..."ABCDE"];
const tabTop = 264,
  tabWidth = 240,
  arrowWidth = 52;
const tabsOnDevice = ["Обзор", "Активность"];
function pageName(offline, activity, detail) {
  return offline
    ? "Ожидание"
    : detail !== null
      ? "Лимит"
      : tabsOnDevice[Number(activity)];
}
const toolName = (s) => (s.tool === "codex" ? "Codex" : "OpenCode");
function pagesFor(models) {
  return [
    { key: "all", title: "Все" },
    ...models.map(({ key, session }, index) => ({
      key,
      title:
        toolName(session) +
        (models.filter((m) => m.session.tool === session.tool).length > 1
          ? " " + (index + 1) + "/" + models.length
          : ""),
      session,
    })),
  ];
}
function quotaAt(k, x, y) {
  switch (k) {
    case 0:
      if (y >= 88 && y < 220) return Number(x >= 240);
      break;
    case 1:
      if (y >= 84 && y < 214) return Number(y >= 147);
      break;
    case 2:
      if (y >= 82 && y < 230) return Number(y >= 156);
      break;
    case 4:
      if (y >= 88 && y < 220) return Number(y >= 154);
      break;
    case 3:
      if (y >= 48 && y < 219)
        return x < 222
          ? Number(Math.hypot(x - 117, y - 146) < 76)
          : Number(y >= 132);
  }
  return null;
}
