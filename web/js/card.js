// The card: reading what is on it, planning a save, and carrying it out. Files and values are those of the desktop app (DISCDB.JSON, the
// text files in each folder, the menu disc in folder 01), so both can be used on the same card.
import { BOX_ENTRY, Dat, ICON_ENTRY, artSerial } from "./dat.js";
import { cleanFolder, cleanName, cleanRegion, cleanSerial, findGames, IMAGE_TYPES, sidecars } from "./disc.js";
import { buildMenuGdi, Disc, GD_START, parseGdi, SECTOR } from "./iso.js";
import { chunksOf, dec, enc, extOf, folderName, folderNumber, leafOf, partsSize } from "./util.js";
import { writeZip } from "./zip.js";

export const DB_FILE = "DISCDB.JSON";
const JOURNAL = "WEBMOVE.JSON"; // a renumbering that was interrupted goes on from here
const STAGE = "WEBMOVE"; //        and this folder holds what is on its way
const UNFINISHED = "webcopy.tmp"; // in a game's folder while it is being copied
const TEXT_FILES = ["name", "serial", "folder", "folder_alt1", "folder_alt2", "folder_alt3", "folder_alt4", "folder_alt5", "type", "disc", "vga",
  "version", "date", "region", "shrunk"].map((n) => `${n}.txt`);
const MENU_IMAGES = ["gdi", "cdi", "iso", "raw", "bin", "mds", "mdf", "ccd", "img", "sub"];

// ---- File system helpers ------------------------------------------------------------------------------------------------

const missing = (e) => e.name === "NotFoundError" || e.name === "TypeMismatchError";
const subdir = (dir, name, create = false) => dir.getDirectoryHandle(name, { create });
async function tryDir(dir, name) {
  try {
    return await subdir(dir, name);
  } catch (e) {
    if (missing(e)) return null;
    throw e;
  }
}
async function readFile(dir, name) {
  try {
    return await (await dir.getFileHandle(name)).getFile();
  } catch (e) {
    if (missing(e)) return null;
    throw e;
  }
}
const readText = async (dir, name) => {
  const f = await readFile(dir, name);
  return f && (await f.text()).replace(/^\ufeff/, "");
};
async function remove(dir, name, recursive = false) {
  try {
    await dir.removeEntry(name, { recursive });
  } catch (e) {
    if (!missing(e)) throw e;
  }
}
/** What the browser leaves behind when it is stopped while it writes a file. */
const isSwap = (name) => /\.crswap$/i.test(name);
async function removeSwaps(dir) {
  const names = [];
  for await (const h of dir.values()) if (h.kind === "file" && isSwap(h.name)) names.push(h.name);
  for (const n of names) await remove(dir, n);
}
export async function writeFile(dir, name, parts, onBytes = () => {}) {
  const out = await (await dir.getFileHandle(name, { create: true })).createWritable();
  try {
    for await (const chunk of chunksOf(parts)) {
      await out.write(chunk);
      onBytes(chunk.length);
    }
  } catch (e) {
    await out.abort().catch(() => {});
    throw e;
  }
  await out.close();
}
/** Every file below a folder: [{ path, blob }]. */
export async function filesBelow(dir, prefix = "", depth = 6) {
  const list = [];
  for await (const h of dir.values()) {
    if (h.name.startsWith(".")) continue;
    if (h.kind === "file") list.push({ path: prefix + h.name, blob: await h.getFile() });
    else if (depth > 0) list.push(...(await filesBelow(h, `${prefix}${h.name}/`, depth - 1)));
  }
  return list;
}

/** Moves the files of a folder into another one and removes it. Browsers cannot rename a folder; most can move a file, the rest copy. */
async function moveFolder(root, from, to, onBytes) {
  const at = async (path, create) => {
    let dir = root;
    for (const n of path.split("/")) dir = create ? await subdir(dir, n, true) : dir && (await tryDir(dir, n));
    return dir;
  };
  const source = await at(from, false);
  if (!source) return; // moved before an interruption
  const target = await at(to, true);
  const files = [];
  for await (const h of source.values()) if (h.kind === "file" && !isSwap(h.name)) files.push(h);
  for (const h of files) {
    const name = h.name, file = await h.getFile(), size = file.size;
    let moved = false;
    if (typeof h.move === "function") {
      try {
        await h.move(target, name);
        moved = true;
      } catch { /* not on this system: copy */ }
    }
    if (!moved) {
      await writeFile(target, name, [file], onBytes);
      if ((await readFile(target, name))?.size !== size) throw new Error(`${name} did not arrive whole in folder ${to}.`);
      await remove(source, name);
    } else {
      onBytes(size);
    }
  }
  await removeSwaps(target);
  const parent = from.includes("/") ? await at(from.slice(0, from.lastIndexOf("/")), false) : root;
  await remove(parent, leafOf(from), true);
}

/** Can this browser move files on the card, or must it copy them? */
export async function canMoveFiles(root) {
  const a = "webtest1.tmp", b = "webtest2.tmp";
  try {
    await writeFile(root, a, [enc.encode("x")]);
    const h = await root.getFileHandle(a);
    if (typeof h.move !== "function") return false;
    await h.move(root, b);
    return Boolean(await readFile(root, b)) && !(await readFile(root, a));
  } catch {
    return false;
  } finally {
    await remove(root, a).catch(() => {});
    await remove(root, b).catch(() => {});
  }
}

// ---- Values -------------------------------------------------------------------------------------------------------------

const FIELDS = ["name", "serial", "type", "disc", "vga", "region", "version", "date", "folder", "alt", "shrunk"];
let nextId = 1;
export function makeItem(number, values) {
  const item = { id: nextId++, number, isNew: false, deleted: false, broken: "", files: null, label: null, cover: null, ...values };
  item.saved = JSON.stringify(FIELDS.map((f) => item[f]));
  return item;
}
export const isEdited = (item) => !item.isNew && item.saved !== JSON.stringify(FIELDS.map((f) => item[f]));
export function revertItem(item) {
  JSON.parse(item.saved).forEach((v, i) => (item[FIELDS[i]] = v));
  item.cover = null;
  item.deleted = false;
}

function fromDb(e) {
  const date = e.date ?? "";
  return {
    name: cleanName(e.name), serial: cleanSerial(e.serial, date, e.name), type: /^(psx|other)$/i.test(e.type ?? "") ? e.type.toLowerCase() : "game",
    disc: e.disc || "1/1", vga: e.vga ?? true, region: e.region ?? "", version: e.version ?? "", date, folder: cleanFolder(e.folder),
    alt: (e.altFolders ?? []).map(cleanFolder).filter(Boolean), shrunk: Boolean(e.shrunk),
  };
}
const toDb = (i) => ({
  name: i.name, serial: i.serial, type: i.type, disc: i.disc, vga: i.vga, region: i.region, version: i.version, date: i.date, folder: i.folder,
  altFolders: i.alt, shrunk: i.shrunk,
});

/** The list the console's menu reads. */
export function menuList(items) {
  const lines = ["[OPENMENU]", `num_items=${items.length + 1}`, "", "[ITEMS]"];
  const add = (n, i) => {
    const k = folderName(n);
    lines.push(`${k}.name=${i.name}`, `${k}.disc=${i.disc || "1/1"}`, `${k}.vga=${i.vga ? 1 : 0}`, `${k}.region=${cleanRegion(i.region) || "JUE"}`,
      `${k}.version=${i.version.slice(0, 6) || "N/A"}`, `${k}.date=${i.date.slice(0, 8) || "N/A"}`, `${k}.product=${i.serial}`, `${k}.folder=${i.folder}`,
      ...i.alt.map((a, x) => `${k}.folder_alt${x + 1}=${a}`), `${k}.type=${i.type}`, "");
  };
  add(1, { name: "openMenu", disc: "1/1", vga: true, region: "JUE", version: "V0.1.0", date: "20210609", serial: "NEODC_1", folder: "", alt: [], type: "game" });
  for (const [n, i] of items) add(n, i);
  return lines.join("\r\n") + "\r\n";
}

function parseMenuList(text) {
  const items = new Map();
  for (const line of text.split(/\r?\n/)) {
    const m = /^(\d+)\.(\w+)=(.*)$/.exec(line);
    if (!m || +m[1] === 1) continue;
    if (!items.has(+m[1])) items.set(+m[1], {});
    items.get(+m[1])[m[2]] = m[3];
  }
  return new Map([...items].filter(([, e]) => e.name).map(([n, e]) => [n, fromDb({
    ...e, serial: e.product, vga: e.vga === "1", version: e.version === "N/A" ? "" : e.version, date: e.date === "N/A" ? "" : e.date,
    altFolders: [1, 2, 3, 4, 5].map((i) => e[`folder_alt${i}`]).filter(Boolean),
  })]));
}

// ---- Loading ------------------------------------------------------------------------------------------------------------

/** The menu disc in folder 01, from its files: { kind, files: Map of path -> Blob, box, icon, disc }. files: [{ path, blob }]. */
export async function readMenu(files) {
  const find = (name) => files.find((f) => leafOf(f.path).toLowerCase() === name.toLowerCase())?.blob;
  const none = { kind: "none", files: new Map(), box: new Dat(BOX_ENTRY), icon: new Dat(ICON_ENTRY), disc: new Dat(ICON_ENTRY), ipBin: null };
  const gdi = files.find((f) => extOf(f.path) === "gdi")?.blob;
  if (!gdi) return files.some((f) => MENU_IMAGES.includes(extOf(f.path))) ? { ...none, kind: "unknown" } : none;
  try {
    const tracks = parseGdi(await gdi.text()).filter((t) => t.lba >= GD_START && t.type !== 0);
    const list = tracks.map((t) => ({ ...t, blob: find(t.name) })).filter((t) => t.blob);
    const disc = new Disc(list);
    const dir = await disc.list(GD_START);
    const kind = dir.has("OPENMENU.INI") ? "openMenu" : dir.has("LIST.INI") ? "GDMENU" : "unknown";
    if (kind !== "openMenu") return { ...none, kind };
    const map = new Map();
    for (const e of dir.values()) if (e.path.toUpperCase() !== "0.0") map.set(e.path.toUpperCase(), e.size ? await disc.read(e.lba, e.size) : new Blob([]));
    const track3 = list.find((t) => t.lba === GD_START);
    return {
      kind, files: map, ipBin: track3.sectorSize === SECTOR ? new Uint8Array(await track3.blob.slice(0, 16 * SECTOR).arrayBuffer()) : null,
      box: await Dat.open(map.get("BOX.DAT"), BOX_ENTRY), icon: await Dat.open(map.get("ICON.DAT"), ICON_ENTRY),
      disc: await Dat.open(map.get("DISC.DAT"), ICON_ENTRY),
    };
  } catch {
    return { ...none, kind: "unknown" };
  }
}

async function gamesOfDb(text) {
  try {
    const db = JSON.parse(text);
    const items = db.items ?? db.Items ?? {};
    return new Map(Object.entries(items).filter(([k, e]) => folderNumber(k) && e?.name && e?.serial !== undefined).map(([k, e]) => [folderNumber(k), fromDb(e)]));
  } catch {
    return null;
  }
}

/** Reads a card. progress(text, done, total). */
export async function loadCard(root, progress = () => {}) {
  for (const [name, text] of [["GDMCM_SAVE", "a save of the desktop app was interrupted"], ["GDMCM_SAVE.JSON", "a save of the desktop app was interrupted"],
    ["GDMCMTMP", "the desktop app was interrupted while it sorted the folders"]]) {
    const dir = name.endsWith("JSON") ? null : await tryDir(root, name);
    const used = name.endsWith("JSON") ? await readFile(root, name) : dir && !(await dir.values().next()).done;
    if (used) throw new Error(`This card needs the desktop app first: ${text}. Open the card there, let it finish, then come back.`);
  }
  await resumeMoves(root, progress);

  const names = [];
  for await (const h of root.values()) if (h.kind === "directory" && folderNumber(h.name)) names.push(h.name);
  names.sort((a, b) => a - b);
  const dbText = await readText(root, DB_FILE);
  const db = dbText && (await gamesOfDb(dbText));
  const menuDir = await tryDir(root, "01");
  progress("Reading the menu", 0, names.length);
  const menu = await readMenu(menuDir ? await filesBelow(menuDir, "", 0) : []);
  const listed = menu.files.get("OPENMENU.INI") ? parseMenuList(await menu.files.get("OPENMENU.INI").text()) : new Map();

  const items = [];
  const games = names.filter((n) => folderNumber(n) > 1);
  for (const [i, name] of games.entries()) {
    const number = folderNumber(name);
    progress("Reading the games", i, games.length);
    const known = db?.get(number);
    if (known) {
      // folders may have been changed by hand since: then the name in the folder is another one
      const dir = await subdir(root, name), text = await readText(dir, "name.txt");
      if (!(await readFile(dir, UNFINISHED)) && (text === null || cleanName(text) === known.name)) {
        items.push(makeItem(number, known));
        continue;
      }
    }
    const item = await readFolder(root, name, listed.get(number));
    if (item) items.push(item);
  }
  return { mode: "card", root, items, menu, hasDb: Boolean(db), hasIni: Boolean(await readFile(root, "GDEMU.INI")), gone: [] };
}

/** A game's folder without an entry in the database: its text files, else the menu's list, else the disc image itself. */
async function readFolder(root, name, listed) {
  const number = folderNumber(name), dir = await subdir(root, name);
  const blank = { name: "", serial: "", type: "game", disc: "1/1", vga: true, region: "JUE", version: "", date: "", folder: "", alt: [], shrunk: false };
  if (await readFile(dir, UNFINISHED)) {
    return makeItem(number, { ...blank, name: `Unfinished copy in folder ${name}`, broken: "The work on this folder was interrupted: the game is not whole. It is taken off the card when you save.", deleted: true });
  }
  const names = new Map();
  let empty = true;
  for await (const h of dir.values()) {
    if (isSwap(h.name)) continue;
    empty = false;
    if (h.kind === "file") names.set(h.name.toLowerCase(), h.name);
  }
  if (empty) return null; // a free number
  if (![...names.keys()].some((n) => IMAGE_TYPES.includes(extOf(n)))) {
    return makeItem(number, { ...blank, name: `Folder ${name}: no disc image`, broken: "There is no disc image in this folder.", type: "other" });
  }
  const read = async (n) => (names.has(n) ? ((await readText(dir, names.get(n))) ?? "").trim() : null);
  const game = { ...blank };
  const text = await sidecars(game, read);
  game.shrunk = names.has("shrunk.txt");
  if (text.name && (text.serial || names.has("type.txt"))) return makeItem(number, game);
  if (listed) return makeItem(number, { ...listed, shrunk: game.shrunk });
  const found = (await findGames(await filesBelow(dir, `${name}/`, 0))).games[0];
  if (!found) return makeItem(number, { ...blank, name: text.name || `Folder ${name}`, type: "other" });
  const { files: _f, label: _l, ...values } = found;
  return makeItem(number, { ...values, shrunk: game.shrunk });
}

/** For browsers that cannot open a card: the menu's files of folder 01 (and DISCDB.JSON), picked by hand. */
export async function loadFiles(files) {
  const menu = await readMenu(files);
  const dbFile = files.find((f) => leafOf(f.path).toUpperCase() === DB_FILE)?.blob;
  const list = menu.files.get("OPENMENU.INI");
  const games = (dbFile && (await gamesOfDb(await dbFile.text()))) ?? (list ? parseMenuList(await list.text()) : null);
  if (!games) throw new Error("Pick disc.gdi and all track files of folder 01 on the card. DISCDB.JSON from the card's top level helps too.");
  return { mode: "files", root: null, items: [...games].map(([n, v]) => makeItem(n, v)), menu, hasDb: Boolean(dbFile), hasIni: true, gone: [] };
}
export const newFilesCard = async () => ({ mode: "files", root: null, items: [], menu: await readMenu([]), hasDb: false, hasIni: false, gone: [] });

// ---- Planning -----------------------------------------------------------------------------------------------------------

/**
 * What a save will do. The menu needs folders without gaps, so games from the end fill the numbers of deleted ones, and new games follow.
 * order: ids in the order wanted, for a full renumbering; else null.
 */
export function planSave(card, order = null) {
  const deletes = card.items.filter((i) => i.deleted && !i.isNew);
  const kept = card.items.filter((i) => !i.deleted && !i.isNew).sort((a, b) => a.number - b.number);
  const adds = card.items.filter((i) => !i.deleted && i.isNew);
  const target = new Map();
  if (order) {
    const place = (i) => (order.includes(i.id) ? order.indexOf(i.id) : order.length); // what the order does not name comes last
    [...kept, ...adds].sort((a, b) => place(a) - place(b)).forEach((i, x) => target.set(i, x + 2));
  } else {
    const end = kept.length + 1, used = new Set(kept.map((i) => i.number));
    const gaps = [];
    for (let n = 2; n <= end; n++) if (!used.has(n)) gaps.push(n);
    for (const i of kept) target.set(i, i.number <= end ? i.number : gaps.shift());
    adds.forEach((i, x) => target.set(i, end + 1 + x));
  }
  if (target.size) folderName(Math.max(...target.values()));
  const moves = kept.filter((i) => target.get(i) !== i.number).map((i) => ({ item: i, from: i.number, to: target.get(i) }));
  // straight into free folders where that works, over the staging folder where games trade places
  const busy = new Set(kept.map((i) => i.number));
  const steps = [], waiting = [];
  let rest = moves;
  for (let again = true; again && rest.length;) {
    again = false;
    rest = rest.filter((m) => {
      if (busy.has(m.to)) return true;
      steps.push([folderName(m.from), folderName(m.to)]);
      busy.delete(m.from);
      busy.add(m.to);
      return !(again = true);
    });
  }
  for (const m of rest) {
    steps.push([folderName(m.from), `${STAGE}/${folderName(m.to)}`]);
    waiting.push([`${STAGE}/${folderName(m.to)}`, folderName(m.to)]);
  }
  steps.push(...waiting);
  return {
    deletes, adds, moves, steps, target, edits: kept.filter(isEdited), final: [...target].map(([i, n]) => [n, i]).sort((a, b) => a[0] - b[0]),
    addSize: adds.reduce((n, i) => n + i.files.reduce((s, f) => s + partsSize(f.parts), 0), 0),
  };
}

// ---- The menu disc ------------------------------------------------------------------------------------------------------

/**
 * The files of folder 01.
 * site: { files: [{ path, blob() }], blob(path), art(kind, serial) } gives this site's menu. options: { update, allCovers, sdWarning }.
 */
export async function makeMenu(card, final, site, options, progress = () => {}) {
  const old = card.menu;
  const fresh = old.kind !== "openMenu" || options.update;
  const files = new Map();
  for (const [path, blob] of old.files) files.set(path, [blob]);
  if (fresh) {
    for (const [i, f] of site.files.entries()) {
      progress("Downloading the menu", i, site.files.length);
      files.set(f.path.toUpperCase(), [await site.blob(`menu_data/${f.path}`)]);
    }
  }
  const items = final.map(([, i]) => i);
  const wanted = new Map();
  for (const i of items) if (artSerial(i.serial)) wanted.set(artSerial(i.serial), i);

  const box = new Dat(BOX_ENTRY), icon = new Dat(ICON_ENTRY), disc = new Dat(ICON_ENTRY);
  for (const [to, from] of [[box, old.box], [icon, old.icon], [disc, old.disc]]) {
    for (const [serial, data] of from.entries) if (options.allCovers || wanted.has(serial)) to.entries.set(serial, data);
  }
  let n = 0;
  for (const [serial, i] of wanted) {
    progress("Adding covers", n++, wanted.size);
    if (i.cover === "none") {
      box.entries.delete(serial);
      icon.entries.delete(serial);
    } else if (i.cover) {
      box.entries.set(serial, i.cover.box);
      icon.entries.set(serial, i.cover.icon);
    } else {
      if (!box.entries.has(serial)) await site.art("box", serial).then((a) => a && box.entries.set(serial, a));
      if (!icon.entries.has(serial)) await site.art("icon", serial).then((a) => a && icon.entries.set(serial, a));
    }
    if (i.label) disc.entries.set(serial, i.label);
  }
  files.set("BOX.DAT", box.parts());
  files.set("ICON.DAT", icon.parts());
  if (disc.entries.size) files.set("DISC.DAT", disc.parts());
  else files.delete("DISC.DAT");

  const oldIni = files.get("DEFAULTS.INI") ? await new Blob(files.get("DEFAULTS.INI")).text() : "";
  const ini = setWarning(oldIni, options.sdWarning);
  if (ini.trim()) files.set("DEFAULTS.INI", [enc.encode(ini)]);
  else files.delete("DEFAULTS.INI");

  const list = enc.encode(menuList(final));
  files.set("OPENMENU.INI", [list]);
  const ipBin = fresh || !old.ipBin ? new Uint8Array(await (await site.blob("IP.BIN")).arrayBuffer()) : old.ipBin;
  return buildMenuGdi({
    files: [...files].map(([path, parts]) => ({ path, parts })), ipBin,
    low: [{ path: "GDEMUNFO.TXT", parts: [enc.encode("Generated using GD MENU Card Manager")] }, { path: "OPENMENU.INI", parts: [list] }],
    track02: await site.blob("menu_gdi/track02.raw"), track04: await site.blob("menu_gdi/track04.raw"),
  });
}

export const hasWarning = (ini) => /^\s*serial_sd_warning\s*=\s*1\s*$/im.test(ini);
function setWarning(ini, on) {
  const lines = ini.split(/\r?\n/).filter((l) => !/^\s*serial_sd_warning\s*=/i.test(l));
  let at = lines.findIndex((l) => /^\s*\[misc\]\s*$/i.test(l));
  if (on) {
    if (at < 0) at = lines.push("[MISC]") - 1;
    lines.splice(at + 1, 0, "serial_sd_warning=1");
  } else if (at >= 0 && !(lines[at + 1] ?? "").includes("=")) {
    lines.splice(at, 1);
  }
  return lines.join("\r\n").trim() ? lines.join("\r\n").trim() + "\r\n" : "";
}

// ---- Saving -------------------------------------------------------------------------------------------------------------

const dbText = (pairs) => JSON.stringify({ version: 1, items: Object.fromEntries(pairs.map(([n, i]) => [folderName(n), toDb(i)])) }, null, 2);
const saveDb = (root, pairs) => writeFile(root, DB_FILE, [enc.encode(dbText(pairs.filter(([, i]) => i.name && i.serial && !i.broken)))]);

function textFiles(i) {
  const t = {
    "name.txt": i.name, "serial.txt": i.serial, "folder.txt": i.folder, "type.txt": i.type, "disc.txt": i.disc || "1/1", "vga.txt": i.vga ? "1" : "0",
    "version.txt": i.version, "date.txt": i.date, "region.txt": i.region,
  };
  i.alt.forEach((a, x) => (t[`folder_alt${x + 1}.txt`] = a));
  if (i.shrunk) t["shrunk.txt"] = "";
  return t;
}
async function writeTexts(dir, item) {
  const want = textFiles(item);
  for (const name of TEXT_FILES) {
    if (want[name] === undefined) await remove(dir, name);
    else if ((await readText(dir, name))?.trim() !== want[name] || !(await readFile(dir, name))) await writeFile(dir, name, [enc.encode(want[name])]);
  }
}

async function runMoves(root, journal, progress, total = 0) {
  let bytes = 0;
  for (; journal.next < journal.steps.length; journal.next++) {
    const [from, to] = journal.steps[journal.next];
    const show = () => progress("Renumbering folders", total ? bytes : journal.next, total || journal.steps.length);
    show();
    await writeFile(root, JOURNAL, [enc.encode(JSON.stringify(journal))]);
    await moveFolder(root, from, to, (n) => ((bytes += n), show()));
  }
  await remove(root, STAGE, true);
  if (journal.db) await writeFile(root, DB_FILE, [enc.encode(journal.db)]);
  await remove(root, JOURNAL);
}
async function resumeMoves(root, progress) {
  const text = await readText(root, JOURNAL);
  if (!text) return;
  let journal;
  try {
    journal = JSON.parse(text);
  } catch {
    // written before anything moved, and cut short
    if (await tryDir(root, STAGE)) throw new Error(`The card was pulled out while folders were renumbered, and the notes in ${JOURNAL} are damaged.`);
    return remove(root, JOURNAL);
  }
  await runMoves(root, journal, progress);
}

/**
 * Saves to the card. Safe to interrupt at any point: a game that was being copied is marked, a renumbering goes on at the next start, and the
 * old menu stays until the new one is complete.
 */
export async function saveToCard(card, plan, site, options, progress = () => {}) {
  const { root } = card;
  const now = () => card.items.filter((i) => !i.isNew && i.number).map((i) => [i.number, i]).sort((a, b) => a[0] - b[0]);

  if (plan.deletes.length) await saveDb(root, now().filter(([, i]) => !plan.deletes.includes(i)));
  for (const [x, i] of plan.deletes.entries()) {
    progress("Deleting games", x, plan.deletes.length);
    const name = folderName(i.number), dir = await tryDir(root, name);
    if (dir) await writeFile(dir, UNFINISHED, [enc.encode("This game is being deleted.")]).catch(() => {}); // for a card pulled out halfway
    await remove(root, name, true);
    card.items = card.items.filter((o) => o !== i);
  }

  if (plan.steps.length) {
    const after = now().map(([, i]) => [plan.target.get(i), i]).sort((a, b) => a[0] - b[0]);
    const db = dbText(after.filter(([, i]) => i.name && i.serial && !i.broken));
    await runMoves(root, { version: 1, steps: plan.steps, next: 0, db }, progress);
    for (const m of plan.moves) m.item.number = m.to;
  }

  let done = 0;
  for (const i of plan.adds) {
    const number = plan.target.get(i), name = folderName(number);
    const show = () => progress(`Copying ${i.name}`, done, plan.addSize);
    show();
    if (await tryDir(root, name)) await remove(root, name, true); // what an interrupted copy left there
    const dir = await subdir(root, name, true);
    await writeFile(dir, UNFINISHED, [enc.encode("This copy is not finished.")]);
    for (const f of i.files) {
      await writeFile(dir, f.name, f.parts, (n) => ((done += n), show()));
      if ((await readFile(dir, f.name))?.size !== partsSize(f.parts)) throw new Error(`${f.name} of ${i.name} did not arrive whole. Is the card full?`);
    }
    await writeTexts(dir, i);
    await remove(dir, UNFINISHED);
    i.number = number;
    i.isNew = false;
    await saveDb(root, now());
  }

  // text files of what was edited, and of games the desktop app has not written any for
  const texts = plan.final.map(([, i]) => i).filter((i) => !plan.adds.includes(i) && !i.broken && (plan.edits.includes(i) || !card.hasDb));
  for (const [x, i] of texts.entries()) {
    progress("Writing names", x, texts.length);
    await writeTexts(await subdir(root, folderName(i.number)), i);
  }
  await saveDb(root, plan.final);

  const menu = await makeMenu(card, plan.final, site, options, progress);
  const dir = await subdir(root, "01", true);
  const total = menu.reduce((n, f) => n + partsSize(f.parts), 0);
  let written = 0;
  const open = [];
  try {
    for (const f of menu) { // all of it is written next to the old files first (they are read for it), then put in place together
      const out = await (await dir.getFileHandle(f.name, { create: true })).createWritable();
      open.push(out);
      for await (const chunk of chunksOf(f.parts)) {
        await out.write(chunk);
        progress("Writing the menu", (written += chunk.length), total);
      }
    }
  } catch (e) {
    for (const o of open) await o.abort().catch(() => {});
    throw e;
  }
  for (const o of open) await o.close();
  const keep = new Set(menu.map((f) => f.name));
  const stale = [];
  for await (const h of dir.values()) if (h.kind === "file" && !keep.has(h.name.toLowerCase()) && MENU_IMAGES.includes(extOf(h.name))) stale.push(h.name);
  for (const n of stale) await remove(dir, n);
  await removeSwaps(dir);

  if (!card.hasIni) await writeFile(root, "GDEMU.INI", [enc.encode(gdemuIni(options.clone))]);
  await writeFile(root, "DISCLIST.TXT", [enc.encode(discList(plan.final))]);
}

export const gdemuIni = (clone) =>
  `open_time = ${clone ? 1000 : 500}\r\ndetect_time = ${clone ? 1000 : 150}\r\nreset_goto = 1\r\nimage_tests = 0\r\n`;

export function discList(final) {
  const rows = [["#", "Folder", "Title", "Disc", "Serial", "Region", "Type"], ["01", "", "openMenu", "1/1", "NEODC_1", "JUE", "Game"],
    ...final.map(([n, i]) => [folderName(n), i.folder, i.name, i.disc, i.serial, i.region, { psx: "PSX", other: "Other" }[i.type] ?? "Game"])];
  const width = rows[0].map((_, c) => Math.max(...rows.map((r) => r[c].length)));
  return rows.map((r) => r.map((v, c) => v.padEnd(width[c])).join("  ").trimEnd()).join("\r\n") + "\r\n";
}

/** The same for browsers without access to the card: a ZIP to unpack onto it, and the steps left to do by hand. */
export async function saveToZip(card, plan, site, options, progress = () => {}) {
  const files = (await makeMenu(card, plan.final, site, options, progress)).map((f) => ({ path: `01/${f.name}`, parts: f.parts }));
  files.push({ path: DB_FILE, parts: [enc.encode(dbText(plan.final))] });
  if (!card.hasIni) files.push({ path: "GDEMU.INI", parts: [enc.encode(gdemuIni(options.clone))] });
  for (const i of plan.adds) {
    const name = folderName(plan.target.get(i));
    for (const f of i.files) files.push({ path: `${name}/${f.name}`, parts: f.parts });
    for (const [n, text] of Object.entries(textFiles(i))) files.push({ path: `${name}/${n}`, parts: [enc.encode(text)] });
  }
  const total = files.reduce((n, f) => n + partsSize(f.parts), 0);
  let done = 0;
  const zip = await writeZip(files, (n) => progress("Packing", (done += n), total));
  const steps = plan.deletes.map((i) => `Delete the folder ${folderName(i.number)} (${i.name}).`);
  steps.push(...plan.steps.map(([a, b]) => `Rename the folder ${a} to ${b}.`));
  steps.push("Unpack the ZIP and copy everything in it to the top level of the card. Replace the files that are there.");
  return { zip, steps };
}
