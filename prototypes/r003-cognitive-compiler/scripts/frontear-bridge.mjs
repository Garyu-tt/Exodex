// Read-only adapter to the operator's separate Frontear checkout.
// Exodex does not implement or copy the neural presentation engine.
import { readFileSync, statSync } from "node:fs";
import { resolve } from "node:path";
import { pathToFileURL } from "node:url";
const [root, file, ...extra] = process.argv.slice(2);
if (!root || !file || extra.length) throw Error("usage: node frontear-bridge.mjs FRONTEAR_CHECKOUT STATUS_JSON");
if (statSync(file).size > 131072) throw Error("status too large");
const raw = readFileSync(file);
if (raw.length > 131072) throw Error("status too large");
const status = JSON.parse(raw.toString("utf8"));
if (status.schema !== "EXODEX-FRONTEAR-1" || !Array.isArray(status.items) || status.items.length > 129 || !status.items.length) throw Error("invalid status contract");
const ids = new Set();
for (const item of status.items) {
  if (typeof item.id !== "string" || !/^(registry-count|ability-[0-9a-f]{16})$/.test(item.id) || ids.has(item.id) ||
      !["metrics", "abilities"].includes(item.tag) || !Number.isFinite(item.priority) ||
      item.priority < 0 || item.priority > 1 || item.uses !== 0 ||
      !(typeof item.value === "string" || Number.isSafeInteger(item.value))) throw Error("invalid typed item");
  ids.add(item.id);
}
const { createFrontier } = await import(pathToFileURL(resolve(root,"src/engine.js")).href);
const { verifyLayout } = await import(pathToFileURL(resolve(root,"src/verify.js")).href);
const engine = createFrontier(42);
const layout = engine.layout(status.items,"abilities",2);
const verified = verifyLayout(status.items,layout,2);
if (verified.fixes !== 0 || verified.out.length !== ids.size ||
    new Set(verified.out.map(x=>x.id)).size !== ids.size ||
    verified.out.some(x=>!ids.has(x.id)||!Number.isFinite(x.score)||![1,2].includes(x.span))) throw Error("neural layout did not pass independent verification");
console.log(JSON.stringify({schema:"EXODEX-FRONTEAR-LAYOUT-1",items:status.items,layout:verified.out,fixes:verified.fixes}));
