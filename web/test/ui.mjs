// Runs the page in Chromium with a card in the browser's own storage: node web/test/ui.mjs <built site> [folder for screenshots]
// Needs the package playwright (PLAYWRIGHT= path to it, CHROMIUM= path to a browser, when they are not found by themselves).
import assert from "node:assert/strict";
import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import zlib from "node:zlib";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { encodePvr } from "../js/dat.js";

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT ?? "playwright");
const here = path.dirname(fileURLToPath(import.meta.url));
const site = path.resolve(process.argv[2]), shots = process.argv[3];
if (shots) fs.mkdirSync(shots, { recursive: true });

// cover art made up for the test: a gradient with a stripe
const NAMES = ["Aero Racer", "Blue Harbor", "Crystal Drift", "Dust & Diesel", "Echo Garden", "Frozen Line", "Granite Kings", "Hollow Bay", "Iron Petals", "Jungle Post",
  "Kite Season", "Lantern Road", "Moon Ferry", "Night Orchard", "Ocean Signal: The Long Way Home from Port Meridian", "Paper Comet"];
const serialOf = (i) => `T${1000 + i}N`;
const art = {};
NAMES.forEach((_, i) => {
  if (i % 5 === 3) return;
  for (const [kind, size] of [["box", 256], ["icon", 128]]) {
    const px = new Uint8Array(size * size * 4);
    for (let y = 0; y < size; y++) {
      for (let x = 0; x < size; x++) {
        const h = i * 0.7, s = Math.abs(x + y - size) < size / 8;
        px.set([0, 2, 4].map((k) => (s ? 240 : 60 + (y / size) * 120 + 60 * Math.sin(h + k))).concat(255), (y * size + x) * 4);
      }
    }
    art[`${kind}/${serialOf(i)}`] = zlib.gzipSync(encodePvr(px, size));
  }
});
const index = JSON.parse(fs.readFileSync(path.join(site, "menu/files.json")));
index.art = Object.fromEntries(["box", "icon"].map((k) => [k, Object.keys(art).filter((a) => a.startsWith(k)).map((a) => a.split("/")[1])]));
const types = { ".html": "text/html", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css", ".svg": "image/svg+xml", ".json": "application/json", ".webmanifest": "application/manifest+json" };
const server = http.createServer((q, r) => {
  const p = decodeURIComponent(new URL(q.url, "http://x").pathname);
  const a = /^\/sub\/menu\/art\/(.*)\.gz$/.exec(p);
  if (a) return art[a[1]] ? r.end(art[a[1]]) : r.writeHead(404).end();
  if (p === "/sub/menu/files.json") return r.end(JSON.stringify(index));
  const file = p.startsWith("/sub/test/") ? path.join(here, p.slice(10)) : path.join(site, p === "/sub/" ? "index.html" : p.slice(5));
  if (!fs.existsSync(file)) return r.writeHead(404).end();
  r.writeHead(200, { "content-type": types[path.extname(file)] ?? "application/octet-stream" }).end(fs.readFileSync(file));
}).listen(0);
const base = `http://localhost:${server.address().port}/sub/`;

const browser = await chromium.launch({ executablePath: process.env.CHROMIUM });
const errors = [];
async function open(options, init) {
  const context = await browser.newContext({ acceptDownloads: true, ...options });
  if (init) await context.addInitScript(init);
  const page = await context.newPage();
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => m.type() === "error" && !/favicon/.test(m.text()) && errors.push(m.text()));
  await page.goto(base + "#test");
  return page;
}
const okAsk = async (page, title) => {
  await page.waitForSelector("#ask[open]", { timeout: 60000 });
  assert.match(await page.textContent("#ask-title"), title);
  await page.click("#ask-yes");
  await page.waitForSelector("#ask:not([open])", { state: "attached" });
};
const add = (page, from, to) => page.evaluate(async ([names, from]) => {
  const { gdi } = await import("./test/fixtures.mjs");
  const files = [];
  for (const [i, name] of names.entries()) files.push(...(await gdi({ name: name.toUpperCase().slice(0, 100), serial: `T${1000 + from + i}N`, disc: from + i === 5 ? "1/2" : "1/1" }, `${name.replaceAll(":", "")}/`)));
  await window.testing.addFrom(async () => files);
}, [NAMES.slice(from, to), from]);
const shot = async (page, name) => shots && (await page.waitForTimeout(400), page.screenshot({ path: path.join(shots, `${name}.png`) }));
const wide = (page) => page.evaluate(() => document.documentElement.scrollWidth - innerWidth);

for (const [size, options] of [["phone", { viewport: { width: 390, height: 780 }, deviceScaleFactor: 2, hasTouch: true, isMobile: true }],
  ["desktop", { viewport: { width: 1280, height: 800 }, colorScheme: "dark" }]]) {
  const page = await open(options);
  await shot(page, `${size}-1-start`);
  page.evaluate(async () => window.testing.openRoot(await (await navigator.storage.getDirectory()).getDirectoryHandle("card", { create: true })));
  await okAsk(page, /New card/);
  await page.waitForSelector("#app:not([hidden])");
  assert.ok(await page.isVisible("#empty"));
  await add(page, 0, 14);
  assert.equal(await page.locator(".game").count(), 14);
  await page.locator(".game", { hasText: "OCEAN" }).count();
  // several at once: a folder
  await page.click("#select-mode");
  await page.locator(".game").nth(0).click();
  await page.locator(".game").nth(5).click();
  await page.click("#set-folder");
  await page.fill("#ask input", "Racing/Arcade");
  await shot(page, `${size}-2-folder`);
  await okAsk(page, /Folder for 2 games/);
  await page.locator(".game").nth(1).click();
  await page.waitForSelector("#editor[open]");
  await page.fill("#ed-name", "Blue Harbour");
  await page.fill("#ed-disc", "x");
  await page.click("#editor button[value=ok]");
  assert.ok(await page.isVisible("#editor"), "a wrong disc number is refused");
  await page.fill("#ed-disc", "1/1");
  await page.setInputFiles("#ed-pick", path.join(site, "icon-192.png"));
  await page.waitForSelector("#ed-uncover:not([hidden])");
  await shot(page, `${size}-3-editor`);
  await page.click("#editor button[value=ok]");
  await page.waitForSelector("#editor:not([open])", { state: "attached" });
  await shot(page, `${size}-4-list`);
  await page.click("#save");
  await page.waitForSelector("#ask[open]", { timeout: 60000 });
  await shot(page, `${size}-5-save`);
  await okAsk(page, /Save to the card/);
  await okAsk(page, /Saved/);
  assert.ok(!(await page.isVisible("#save-bar")));
  assert.equal(await page.locator(".game .side", { hasText: "02" }).count(), 1);

  // second round: scroll, delete two, add two
  await page.evaluate(() => scrollTo(0, 1e6));
  await page.locator(".game").nth(13).click();
  await page.click("#ed-delete");
  await page.fill("#search", "racer");
  assert.equal(await page.locator(".game").count(), 1);
  await page.locator(".game").nth(0).click();
  await page.click("#ed-delete");
  await page.fill("#search", "");
  await add(page, 14, 16);
  await page.evaluate(() => scrollTo(0, 300));
  await shot(page, `${size}-6-changes`);
  await page.click("#save");
  await okAsk(page, /Save to the card/);
  await okAsk(page, /Saved/);
  await page.click("#tab-menu");
  await shot(page, `${size}-7-menu`);
  assert.equal(await wide(page), 0);
  const state = await page.evaluate(async () => {
    const { filesBelow } = window.testing, root = await (await navigator.storage.getDirectory()).getDirectoryHandle("card");
    const files = await filesBelow(root), text = (p) => files.find((f) => f.path === p).blob.text();
    const out = [];
    for (let n = 2; n <= 15; n++) {
      const d = String(n).padStart(2, "0");
      out.push([await text(`${d}/name.txt`), (await text(`${d}/track03.bin`)).match(/program of ([ -~]+)/)[1]]);
    }
    const db = JSON.parse(await text("DISCDB.JSON"));
    db.items = Object.fromEntries(Object.entries(db.items).map(([k, v]) => [`n${k}`, v]).sort((a, b) => (a[0] < b[0] ? -1 : 1))); // a number as key goes first
    return { out, dirs: new Set(files.map((f) => f.path.split("/")[0])).size, db: Object.values(db.items).map((i) => i.name), folder: Object.values(db.items).map((i) => i.folder).filter(Boolean) };
  });
  assert.equal(state.out.length, 14);
  for (const [name, inside] of state.out) assert.equal(name === "Blue Harbour" ? "BLUE HARBOR" : name, inside.trim());
  assert.deepEqual(state.db, state.out.map((x) => x[0]));
  assert.deepEqual(state.folder, ["Racing\\Arcade"]);
  if (size === "phone") { // the menu that was written goes through the ZIP way next
    const got = await page.evaluate(async () => {
      const root = await (await navigator.storage.getDirectory()).getDirectoryHandle("card");
      const list = [...(await window.testing.filesBelow(await root.getDirectoryHandle("01"))), ...(await window.testing.filesBelow(root, "", 0))];
      return Promise.all(list.map(async (f) => [f.path, btoa(Array.from(new Uint8Array(await f.blob.arrayBuffer()), (c) => String.fromCharCode(c)).join(""))]));
    });
    fs.rmSync("/tmp/card-manager-ui", { recursive: true, force: true });
    fs.mkdirSync("/tmp/card-manager-ui", { recursive: true });
    for (const [n, b] of got) fs.writeFileSync(`/tmp/card-manager-ui/${n}`, Buffer.from(b, "base64"));
  }
}

// a browser that cannot open a card, as on an iPhone
{
  const page = await open({ viewport: { width: 375, height: 667 }, hasTouch: true, isMobile: true, deviceScaleFactor: 2 }, () => { delete Window.prototype.showDirectoryPicker; delete window.showDirectoryPicker; });
  await shot(page, "files-1-start");
  const dir = "/tmp/card-manager-ui";
  await page.setInputFiles("#open-files", fs.readdirSync(dir).map((f) => path.join(dir, f)));
  await page.waitForSelector("#app:not([hidden])");
  assert.equal(await page.locator(".game").count(), 14);
  await page.locator(".game").nth(2).click();
  await page.click("#ed-delete");
  await page.click("#save");
  await okAsk(page, /Make the ZIP/);
  await page.waitForSelector("#ask[open]");
  await shot(page, "files-2-zip");
  const [download] = await Promise.all([page.waitForEvent("download"), page.click("#ask-body button")]);
  assert.equal(download.suggestedFilename(), "openmenu-card.zip");
  assert.ok(fs.statSync(await download.path()).size > 1e6);
  assert.equal(await wide(page), 0);
}
await browser.close();
server.close();
assert.deepEqual(errors, []);
console.log("ok");
