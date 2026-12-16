const titles = [
  "Industrial Minimalism",
  "Technical Instrument",
  "Monochrome Digital",
  "Original TOKN",
];
const letters = [..."ABCD"];
const tabTop = 264,
  tabWidth = 160,
  rowHeight = 54;
const tabsOnDevice = ["Обзор", "Активность", "Стиль"];
function pageName(offline, choosing, activity, detail) {
  return offline
    ? "Ожидание"
    : choosing
      ? "Стиль"
      : detail !== null
        ? "Лимит"
        : tabsOnDevice[Number(activity)];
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
    case 3:
      if (y >= 48 && y < 219)
        return x < 222
          ? Number(Math.hypot(x - 117, y - 146) < 76)
          : Number(y >= 132);
  }
  return null;
}
