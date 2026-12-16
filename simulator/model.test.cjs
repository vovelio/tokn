const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const { samples, simulate, merge, start, recentModels } = vm.runInNewContext(
  ["samples.js", "model.js"]
    .map((f) => fs.readFileSync(__dirname + "/" + f, "utf8"))
    .join("\n") + "\n;({samples,simulate,merge,start,recentModels})",
  { structuredClone },
);
const packets = ["desktop", "laptop"].map((n) =>
  require("../examples/" + n + ".json"),
);
assert.equal(JSON.stringify(packets), JSON.stringify(samples));
function run(t, stopped = [null, null], scene = "base") {
  return simulate(packets, scene, ["running", "permission"], t, stopped);
}
assert.equal(run(0).sessions.length, 2);
assert.equal(run(0).sessions[0].state, "permission");
assert.equal(run(0).quotas[0].remaining, 62);
assert.equal(run(0).quotas[1].remaining, 79);
assert.equal(run(0).balance.available_kopecks, 84720);
assert.equal(run(299).balance.stale, false);
assert.equal(run(300).balance.stale, true);
assert.equal(run(7199).quotas[0].remaining, null);
assert.equal(run(29, [0, null]).sessions.length, 2);
assert.equal(run(30, [0, null]).sessions.length, 1);
assert.equal(run(61, [0, 31]).connected.some(Boolean), false);
assert.equal(run(62, [null, 31]).sessions.length, 1);
assert.equal(run(0, undefined, "empty").balance, null);
assert.equal(run(0, undefined, "zero").quotas[0].remaining, 0);
const tie = structuredClone(packets);
tie[1].balances[0].observed_at = tie[0].balances[0].observed_at;
assert.equal(
  merge(tie.reverse(), start, [start, start]).balance.source,
  "desktop",
);

const track = recentModels();
const sessions = run(0).sessions;
assert.equal(track(sessions)[0].session.tool, "opencode");
assert.equal(
  track(sessions.map((s) => ({ ...s, observed: start + 5 })))[0].session.tool,
  "opencode",
);
const updated = sessions.map((s) =>
  s.tool === "codex" ? { ...s, tokens: 2000 } : s,
);
assert.equal(track(updated)[0].session.tool, "codex");
assert.equal(track(updated.slice().reverse())[0].session.tool, "codex");
assert.equal(track([]).length, 0);
assert.equal(recentModels()(run(0, undefined, "many").sessions).length, 4);
