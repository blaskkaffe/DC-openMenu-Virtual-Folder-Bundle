// The page: list, editor, dialogs. What is done with the card is in card.js.
import { artSerial, decodePvr, encodePvr, resizeSquare } from "./dat.js";
import { canMoveFiles, filesBelow, hasWarning, isEdited, loadCard, loadFiles, makeItem, newFilesCard, planSave, revertItem, saveToCard, saveToZip } from "./card.js";
import { cleanDisc, cleanFolder, cleanName, cleanRegion, cleanSerial, findGames } from "./disc.js";
import { openSite } from "./site.js";
import { folderName, formatSize, partsSize } from "./util.js";

const $ = (id) => document.getElementById(id);
const el = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};
const plural = (n, one, many = `${one}s`) => `${n} ${n === 1 ? one : many}`;

let card = null, site = null, siteError = "";
let shown = [], picking = false, busy = false;
const picked = new Set();
const canOpenCard = "showDirectoryPicker" in window;

// ---- Dialogs ------------------------------------------------------------------------------------------------------------

/** Asks; resolves true for the main button. */
function ask(title, body, yes = "OK", no = "Cancel", danger = false) {
  $("ask-title").textContent = title;
  $("ask-body").replaceChildren(...(Array.isArray(body) ? body : [body]).map((b) => (typeof b === "string" ? el("p", { textContent: b }) : b)));
  $("ask-yes").textContent = yes;
  $("ask-no").textContent = no ?? "";
  $("ask-no").hidden = no === null;
  $("ask-yes").className = danger ? "danger" : "primary";
  const d = $("ask");
  d.returnValue = "cancel";
  d.showModal();
  return new Promise((done) => d.addEventListener("close", () => done(d.returnValue === "ok"), { once: true }));
}
const tell = (title, body) => ask(title, body, "OK", null);
const list = (items, tag = "ul") => {
  const box = el("div", { className: "scroll" });
  box.append(el(tag, {}, ...items.map((t) => el("li", { textContent: t }))));
  return box;
};

/** Runs something long behind the progress window. work gets progress(text, done, total). */
async function working(title, work, warn = false) {
  busy = true;
  let last = 0;
  $("busy-title").textContent = title;
  $("busy-text").textContent = "";
  $("busy-bar").removeAttribute("value");
  $("busy-warn").hidden = !warn;
  $("busy").showModal();
  let lock = null;
  if (warn) lock = await navigator.wakeLock?.request("screen").catch(() => null); // a phone that goes to sleep stops the copy
  const started = performance.now();
  let first = null;
  try {
    return await work((text, done = 0, total = 0) => {
      const now = performance.now();
      if (now - last < 100 && done < total) return;
      last = now;
      if (total) $("busy-bar").value = done / total;
      else $("busy-bar").removeAttribute("value");
      let line = text;
      if (total > 1e6) {
        if (!first || first.text !== text.split(" ")[0]) first = { text: text.split(" ")[0], at: now, done };
        const rate = (done - first.done) / ((now - first.at) / 1000);
        line += `\n${formatSize(done)} of ${formatSize(total)}`;
        if (now - first.at > 4000 && rate > 0) line += `, about ${timeText((total - done) / rate)} left`;
      } else if (total > 1) {
        line += `\n${Math.min(done + 1, total)} of ${total}`;
      }
      $("busy-text").textContent = line;
    });
  } finally {
    // short work would only flash the window
    if (performance.now() - started < 300) await new Promise((r) => setTimeout(r, 150));
    lock?.release().catch(() => {});
    $("busy").close();
    busy = false;
  }
}
const timeText = (s) => (s < 90 ? plural(Math.max(1, Math.round(s)), "second") : plural(Math.round(s / 60), "minute"));
$("busy").addEventListener("cancel", (e) => e.preventDefault());

function friendly(e) {
  console.error(e);
  switch (e.name) {
    case "NotAllowedError": return "The browser was not allowed to change the card. Open it again and allow editing.";
    case "NoModificationAllowedError": return "The card is write protected, or a file on it is in use.";
    case "QuotaExceededError": return "The card is full. Delete something and save again.";
    case "NotFoundError": case "NotReadableError": return "The card or a file could not be read. Is the card still in?";
    default: return e.message || String(e);
  }
}

// ---- Opening ------------------------------------------------------------------------------------------------------------

$("start-card").hidden = !canOpenCard;
$("start-files").hidden = canOpenCard;

function startError(e) {
  $("start-error").textContent = e ? friendly(e) : "";
  $("start-error").hidden = !e;
}

$("open-card").onclick = async () => {
  startError(null);
  let root;
  try {
    root = await window.showDirectoryPicker({ id: "card", mode: "readwrite" });
  } catch (e) {
    if (e.name !== "AbortError") startError(e);
    return;
  }
  await openRoot(root);
};

async function openRoot(root) {
  try {
    const next = await working("Opening the card", (p) => loadCard(root, p));
    if (!next.items.length && next.menu.kind === "none") {
      let other = 0;
      for await (const h of root.values()) if (!h.name.startsWith(".") && h.name !== "System Volume Information") other++;
      if (!(await ask("New card", [other ? `There are no games in "${root.name}", but ${plural(other, "other item")}. Is this really the SD card?` : "This card is empty.",
        "Saving will put openMenu and the games you add on it."], "Use this card"))) return;
    }
    await show(next);
  } catch (e) {
    startError(e);
  }
}

$("open-files").onchange = async (ev) => {
  const files = [...ev.target.files].map((f) => ({ path: f.name, blob: f }));
  ev.target.value = "";
  startError(null);
  try {
    await show(await working("Reading the menu", () => loadFiles(files)));
  } catch (e) {
    startError(e);
  }
};
$("new-files").onclick = async () => show(await newFilesCard());

async function show(next) {
  card = next;
  picked.clear();
  setPicking(false);
  coverCache.clear();
  $("opt-update").checked = card.menu.kind !== "openMenu";
  $("opt-covers").checked = true;
  $("opt-order").checked = $("opt-clone").checked = false;
  const ini = card.menu.files.get("DEFAULTS.INI");
  $("opt-warning").checked = card.warned = ini ? hasWarning(await ini.text()) : false;
  $("start").hidden = true;
  $("app").hidden = false;
  $("save").textContent = card.mode === "card" ? "Save to card" : "Make the ZIP";
  $("search").value = "";
  tab("games");
  refresh();
  if (!site) {
    openSite().then((s) => ((site = s), (siteError = "")), (e) => (siteError = e.message)).then(() => {
      coverCache.clear();
      refresh();
    });
  }
}

$("close-card").onclick = async () => {
  if (changeCount() && !(await ask("Close without saving?", "Your changes are not on the card yet.", "Close", "Stay", true))) return;
  card = null;
  $("app").hidden = true;
  $("start").hidden = false;
};
window.addEventListener("beforeunload", (e) => {
  if (busy || (card && changeCount())) e.preventDefault();
});

// ---- The list -----------------------------------------------------------------------------------------------------------

const collator = new Intl.Collator("en", { numeric: true, sensitivity: "base" });
const discNo = (i) => Number(/^(\d)/.exec(i.disc)?.[1] ?? 1);
const byName = (a, b) => collator.compare(a.name, b.name) || discNo(a) - discNo(b) || a.number - b.number;
const ORDER = {
  name: byName,
  folder: (a, b) => collator.compare(a.folder, b.folder) || byName(a, b),
  number: (a, b) => (a.number || 1e6) - (b.number || 1e6) || a.id - b.id,
};
const inFolder = (i, f) => [i.folder, ...i.alt].some((p) => p === f || p.startsWith(f + "\\"));

/** Folders and the folders above them. */
function allFolders() {
  const set = new Set();
  for (const i of card.items) {
    if (i.deleted) continue;
    for (const p of [i.folder, ...i.alt]) for (let q = p; q; q = q.slice(0, Math.max(0, q.lastIndexOf("\\")))) set.add(q);
  }
  return [...set].sort(collator.compare);
}

function changeCount() {
  if (!card) return 0;
  return card.items.filter((i) => (i.isNew ? !i.deleted : i.deleted || isEdited(i) || i.cover)).length + menuChanges();
}
/** What is to be done to the menu disc alone. */
const menuChanges = () => ($("opt-update").checked && card.menu.kind === "openMenu") + ($("opt-warning").checked !== card.warned) + $("opt-order").checked +
  (!$("opt-covers").checked && extraCovers() > 0);

function extraCovers() {
  const used = new Set(card.items.filter((i) => !i.deleted).map((i) => artSerial(i.serial)));
  return [...card.menu.box.entries.keys()].filter((s) => !used.has(s)).length;
}

function refresh() {
  if (!card) return;
  const folders = allFolders(), filter = $("folder-filter"), was = filter.value;
  filter.replaceChildren(new Option("All folders", ""), new Option("No folder", "-"), ...folders.map((f) => new Option(f.replaceAll("\\", " / "), "=" + f)));
  filter.value = [...filter.options].some((o) => o.value === was) ? was : "";
  $("folders").replaceChildren(...folders.map((f) => new Option(f)));

  const words = $("search").value.trim().toLowerCase().split(/\s+/).filter(Boolean);
  shown = card.items.filter((i) => {
    const f = filter.value;
    if (f === "-" ? i.folder || i.alt.length : f && !inFolder(i, f.slice(1))) return false;
    const text = `${i.name} ${i.serial} ${i.folder}`.toLowerCase();
    return words.every((w) => text.includes(w));
  }).sort(ORDER[$("sort").value]);
  $("list").replaceChildren(...shown.map((i) => el("li", {}, row(i))));
  $("empty").hidden = shown.length > 0;
  $("empty").textContent = card.items.length ? "Nothing matches." : "No games yet. Add some to put them on the card.";
  $("count").textContent = card.items.filter((i) => !i.deleted).length;
  refreshBar();
  refreshMenuTab();
}

function refreshBar() {
  const n = changeCount(), fresh = card.menu.kind !== "openMenu" && card.items.some((i) => !i.deleted);
  $("save-bar").hidden = !n && !fresh;
  $("changes").textContent = n ? `${plural(n, "change")} not saved` : "The card has no openMenu yet";
  $("undo").hidden = !n;
}

function refreshMenuTab() {
  const kind = card.menu.kind;
  $("menu-state").textContent = {
    openMenu: "The card has openMenu.", GDMENU: "The card has GDMENU. Saving replaces it with openMenu.",
    unknown: "Folder 01 holds a menu this app can't read. Saving replaces it with openMenu.", none: "The card has no menu yet. Saving puts openMenu on it.",
  }[kind];
  if (kind !== "openMenu") $("opt-update").checked = true;
  $("opt-update").disabled = kind !== "openMenu";
  $("update-note").textContent = site ? `This site has ${site.version}.` : siteError || "Looking for the version on this site.";
  const live = card.items.filter((i) => !i.deleted && i.type !== "other");
  const without = live.filter((i) => i.cover === "none" || (!i.cover && !card.menu.box.entries.has(artSerial(i.serial)) && !site?.hasArt(artSerial(i.serial)))).length;
  $("cover-state").textContent = !live.length ? "Covers are added by serial number when you save."
    : (without ? `${live.length - without} of ${plural(live.length, "game")} have a cover.` : "Every game has a cover.") + (site?.artCount ? ` Missing ones come from this site's pack of ${site.artCount}.` : "");
  $("opt-covers").closest("label").hidden = !extraCovers();
  $("order-note").textContent = "Folder numbers don't change the order in the menu, except in its \"SD card order\". This takes long if the browser has to copy the games.";
  $("clone-row").hidden = card.hasIni;
}

function row(i) {
  const b = el("button", { className: "game", type: "button" });
  b.dataset.id = i.id;
  b.classList.toggle("gone", i.deleted);
  b.classList.toggle("picked", picked.has(i.id));
  if (picking) b.setAttribute("aria-pressed", picked.has(i.id));
  const cover = el("canvas", { width: 128, height: 128 });
  cover.setAttribute("aria-hidden", "true");
  watcher.observe(cover);
  cover.item = i;
  const [cls, text] = i.deleted ? ["deleted", "Deleted"] : i.broken ? ["broken", "Problem"] : i.isNew ? ["new", "New"] : isEdited(i) || i.cover ? ["edited", "Edited"] : ["", ""];
  const where = i.folder ? i.folder.replaceAll("\\", " / ") : "";
  const meta = [i.serial, /^1\/1$/.test(i.disc) ? "" : `Disc ${i.disc}`, { psx: "PlayStation", other: "Other" }[i.type]].filter(Boolean).join(" · ");
  const metaLine = el("div", { className: "meta" }, meta);
  if (where) metaLine.append(el("span", { className: "narrow", textContent: (meta ? " · " : "") + where }));
  b.append(cover, el("div", {}, el("div", { className: "name", textContent: i.name || "(no name)" }), metaLine),
    el("div", { className: "meta where", textContent: where }),
    el("div", { className: "side" }, i.number ? folderName(i.number) : "", el("span", { className: `tag ${cls}`, textContent: text })));
  return b;
}

$("list").onclick = (e) => {
  const b = e.target.closest(".game");
  if (!b) return;
  const i = card.items.find((x) => x.id === Number(b.dataset.id));
  if (!picking) return edit(i);
  picked.has(i.id) ? picked.delete(i.id) : picked.add(i.id);
  b.classList.toggle("picked", picked.has(i.id));
  b.setAttribute("aria-pressed", picked.has(i.id));
  showPicked();
};
for (const id of ["search", "folder-filter", "sort"]) $(id).addEventListener("input", refresh);

// ---- Covers -------------------------------------------------------------------------------------------------------------

const coverCache = new Map(); // serial -> Promise of a decoded picture or null

function coverOf(i) {
  if (i.cover === "none") return Promise.resolve(null);
  if (i.cover) return Promise.resolve(i.cover.picture);
  const serial = artSerial(i.serial);
  if (!serial) return Promise.resolve(null);
  if (!coverCache.has(serial)) {
    coverCache.set(serial, (async () => {
      try {
        const data = card.menu.box.entries.get(serial) ?? (await site?.art("box", serial));
        return data ? decodePvr(data instanceof Blob ? new Uint8Array(await data.arrayBuffer()) : data) : null;
      } catch {
        return null;
      }
    })());
  }
  return coverCache.get(serial);
}

const scratch = el("canvas");
async function paint(canvas, item) {
  const p = await coverOf(item);
  const ctx = canvas.getContext("2d");
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  if (!p) return;
  scratch.width = p.width;
  scratch.height = p.height;
  scratch.getContext("2d").putImageData(new ImageData(p.data, p.width, p.height), 0, 0);
  ctx.drawImage(scratch, 0, 0, canvas.width, canvas.height);
}
const watcher = new IntersectionObserver((entries) => {
  for (const e of entries) {
    if (!e.isIntersecting) continue;
    watcher.unobserve(e.target);
    paint(e.target, e.target.item);
  }
}, { rootMargin: "300px" });

async function pictureOf(file) {
  const bitmap = await createImageBitmap(file);
  const c = el("canvas", { width: 256, height: 256 });
  const ctx = c.getContext("2d");
  ctx.imageSmoothingQuality = "high";
  ctx.drawImage(bitmap, 0, 0, 256, 256);
  const { data } = ctx.getImageData(0, 0, 256, 256);
  const picture = { width: 256, height: 256, data };
  return { picture, box: encodePvr(data, 256), icon: encodePvr(resizeSquare(picture, 128), 128) };
}

// ---- The editor ---------------------------------------------------------------------------------------------------------

let editing = null, newCover = null;

function edit(i) {
  editing = i;
  newCover = i.cover;
  $("ed-title").textContent = i.isNew ? "New game" : `Folder ${folderName(i.number)}`;
  $("ed-broken").textContent = i.broken;
  $("ed-broken").hidden = !i.broken;
  $("ed-name").value = i.name;
  $("ed-serial").value = i.serial;
  $("ed-folder").value = i.folder;
  $("ed-disc").value = i.disc;
  $("ed-type").value = i.type;
  $("ed-alts").replaceChildren(...[0, 1, 2, 3, 4].map((n) => {
    const input = el("input", { value: i.alt[n] ?? "", maxLength: 256, autocomplete: "off" });
    input.setAttribute("list", "folders");
    input.setAttribute("aria-label", `More folder ${n + 1}`);
    return input;
  }));
  $("ed-more").open = i.alt.length > 0;
  $("ed-info").textContent = [cleanRegion(i.region) && `Region ${cleanRegion(i.region)}`, i.version, /^\d{8}$/.test(i.date) && `${i.date.slice(0, 4)}-${i.date.slice(4, 6)}-${i.date.slice(6)}`,
    i.type === "game" && (i.vga ? "VGA" : "No VGA"), i.files && formatSize(i.files.reduce((n, f) => n + partsSize(f.parts), 0))].filter(Boolean).join(" · ");
  $("ed-delete").textContent = i.isNew ? "Don't add" : i.deleted ? "Keep it" : "Delete";
  $("ed-revert").hidden = i.isNew || !(isEdited(i) || i.cover);
  $("ed-uncover").hidden = !i.cover;
  paint($("ed-cover"), i);
  $("editor").returnValue = "cancel";
  $("editor").showModal();
}
$("ed-pick").onchange = async (e) => {
  const file = e.target.files[0];
  e.target.value = "";
  if (!file) return;
  try {
    newCover = await pictureOf(file);
    paint($("ed-cover"), { ...editing, cover: newCover });
    $("ed-uncover").hidden = false;
  } catch {
    tell("Change cover", "This picture can't be read. Try a JPEG or PNG file.");
  }
};
$("ed-uncover").onclick = () => {
  newCover = null;
  paint($("ed-cover"), { ...editing, cover: null });
  $("ed-uncover").hidden = true;
};
$("ed-delete").onclick = () => {
  if (editing.isNew) card.items = card.items.filter((x) => x !== editing);
  else editing.deleted = !editing.deleted;
  $("editor").close("done");
};
$("ed-revert").onclick = () => {
  const { deleted } = editing;
  revertItem(editing);
  editing.deleted = deleted;
  $("editor").close("done");
};
$("ed-form").onsubmit = (e) => {
  if (e.submitter?.value !== "ok") return;
  const disc = $("ed-disc").value.trim(), name = cleanName($("ed-name").value);
  const wrong = (id, text) => {
    e.preventDefault();
    $(id).setCustomValidity(text);
    $(id).reportValidity();
    $(id).addEventListener("input", () => $(id).setCustomValidity(""), { once: true });
  };
  if (!name) return wrong("ed-name", "A game needs a name (letters A to Z, digits and signs).");
  if (disc !== editing.disc && !cleanDisc(disc)) return wrong("ed-disc", "Like 1/1, or 2/4 for the second of four discs.");
  const serial = $("ed-serial").value;
  Object.assign(editing, {
    name, folder: cleanFolder($("ed-folder").value), type: $("ed-type").value, disc: cleanDisc(disc) ?? editing.disc, cover: newCover,
    serial: serial === editing.serial ? serial : cleanSerial(serial, "", name),
    alt: [...new Set([...$("ed-alts").children].map((x) => cleanFolder(x.value)).filter(Boolean))],
  });
};
$("editor").addEventListener("close", refresh);

// ---- Several at once ----------------------------------------------------------------------------------------------------

function setPicking(on) {
  picking = on;
  if (!on) picked.clear();
  $("tools").hidden = false;
  $("select-tools").hidden = !on;
  $("select-mode").setAttribute("aria-pressed", on);
  showPicked();
}
function showPicked() {
  $("selected-count").textContent = `${picked.size} selected`;
  $("set-folder").disabled = $("delete-many").disabled = !picked.size;
}
const pickedItems = () => card.items.filter((i) => picked.has(i.id));
$("select-mode").onclick = () => (setPicking(!picking), refresh());
$("select-all").onclick = () => {
  const all = shown.every((i) => picked.has(i.id));
  for (const i of shown) all ? picked.delete(i.id) : picked.add(i.id);
  showPicked();
  refresh();
};
$("set-folder").onclick = async () => {
  const items = pickedItems();
  const input = el("input", { value: items.every((i) => i.folder === items[0].folder) ? items[0].folder : "", placeholder: "Racing\\Arcade", autocomplete: "off" });
  input.setAttribute("list", "folders");
  input.setAttribute("aria-label", "Folder");
  if (!(await ask(`Folder for ${plural(items.length, "game")}`, [input, el("p", { className: "hint", textContent: "A \\ makes a folder in a folder. Empty: the top of the menu." })], "Set folder"))) return;
  for (const i of items) i.folder = cleanFolder(input.value);
  setPicking(false);
  refresh();
};
$("delete-many").onclick = () => {
  for (const i of pickedItems()) {
    if (i.isNew) card.items = card.items.filter((x) => x !== i);
    else i.deleted = true;
  }
  setPicking(false);
  refresh();
};
$("undo").onclick = async () => {
  if (!(await ask("Undo all changes?", "The list goes back to what is on the card. Added games are taken off the list.", "Undo all", "Cancel", true))) return;
  card.items = card.items.filter((i) => !i.isNew);
  card.items.forEach(revertItem);
  $("opt-update").checked = card.menu.kind !== "openMenu";
  $("opt-covers").checked = true;
  $("opt-warning").checked = card.warned;
  $("opt-order").checked = false;
  refresh();
};

// ---- Adding games -------------------------------------------------------------------------------------------------------

$("add").onclick = () => $("add-dialog").showModal();
$("add-close").onclick = () => $("add-dialog").close();
$("add-folder").hidden = !canOpenCard;
$("drop-hint").hidden = matchMedia("(pointer: coarse)").matches;
$("add-folder").onclick = async () => {
  let dir;
  try {
    dir = await window.showDirectoryPicker({ id: "games", mode: "read" });
  } catch (e) {
    if (e.name !== "AbortError") tell("Add games", friendly(e));
    return;
  }
  $("add-dialog").close();
  if (card.root && (await card.root.isSameEntry(dir))) return tell("Add games", "That is the card itself. Its games are in the list already.");
  addFrom(() => filesBelow(dir, `${dir.name}/`));
};
$("add-files").onchange = (e) => {
  const files = [...e.target.files].map((f) => ({ path: f.webkitRelativePath || f.name, blob: f }));
  e.target.value = "";
  $("add-dialog").close();
  addFrom(async () => files);
};

async function addFrom(getFiles) {
  let result;
  try {
    result = await working("Looking for games", async (p) => {
      p("Listing files");
      return findGames(await getFiles(), (name) => p(name));
    });
  } catch (e) {
    return tell("Add games", friendly(e));
  }
  let twice = 0;
  const added = [];
  for (const g of result.games) {
    if (g.serial && card.items.some((i) => !i.deleted && i.serial === g.serial && i.disc === g.disc && i.name === g.name)) twice++;
    const { files, label, ...values } = g;
    const item = makeItem(0, { ...values, files, label, isNew: true });
    card.items.push(item);
    added.push(item);
  }
  const f = $("folder-filter").value;
  if (f.startsWith("=")) for (const i of added) i.folder ||= f.slice(1); // added while a folder is shown: into that folder
  tab("games");
  refresh();
  const notes = [...result.problems];
  if (twice) notes.unshift(`${plural(twice, "game is", "games are")} on the card already, and would be there twice.`);
  if (notes.length) await tell(added.length ? `${plural(added.length, "game")} added` : "Nothing added", list(notes));
  if (added.length) document.querySelector(`[data-id="${added[0].id}"]`)?.scrollIntoView({ block: "center" });
}

let dragDepth = 0;
const hasFiles = (e) => card && !busy && !document.querySelector("dialog[open]") && e.dataTransfer?.types.includes("Files");
addEventListener("dragenter", (e) => hasFiles(e) && (dragDepth++, document.body.classList.add("drag")));
addEventListener("dragleave", (e) => hasFiles(e) && --dragDepth <= 0 && document.body.classList.remove("drag"));
addEventListener("dragover", (e) => e.dataTransfer?.types.includes("Files") && e.preventDefault());
addEventListener("drop", (e) => {
  e.preventDefault();
  const ok = hasFiles(e);
  dragDepth = 0;
  document.body.classList.remove("drag");
  if (!ok) return;
  const entries = [...e.dataTransfer.items].map((x) => x.webkitGetAsEntry?.()).filter(Boolean); // only while the event runs
  addFrom(async () => (await Promise.all(entries.map((x) => entryFiles(x, "")))).flat());
});
async function entryFiles(entry, prefix) {
  if (entry.name.startsWith(".")) return [];
  if (entry.isFile) return [{ path: prefix + entry.name, blob: await new Promise((ok, no) => entry.file(ok, no)) }];
  const reader = entry.createReader(), out = [];
  for (;;) {
    const some = await new Promise((ok, no) => reader.readEntries(ok, no)); // at most a hundred at a time
    if (!some.length) return out;
    for (const e of some) out.push(...(await entryFiles(e, `${prefix}${entry.name}/`)));
  }
}

// ---- Menu disc ----------------------------------------------------------------------------------------------------------

function tab(name) {
  if ($(name).hidden) scrollTo(0, 0);
  for (const t of ["games", "menu"]) {
    $(t).hidden = t !== name;
    $(`tab-${t}`).setAttribute("aria-selected", t === name);
  }
  $("tools").hidden = name !== "games";
  $("select-tools").hidden = name !== "games" || !picking;
}
$("tab-games").onclick = () => tab("games");
$("tab-menu").onclick = () => tab("menu");
for (const id of ["opt-update", "opt-covers", "opt-warning", "opt-order", "opt-clone"]) $(id).addEventListener("change", refreshBar);

function download(name, blob) {
  const a = el("a", { href: URL.createObjectURL(blob), download: name });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 10 * 60 * 1000);
}
$("export").onclick = () => {
  const q = (v) => `"${String(v).replaceAll('"', '""')}"`;
  const rows = [["Number", "Name", "Serial", "Disc", "Region", "Type", "Folder"], ...card.items.filter((i) => !i.deleted).sort(ORDER.number)
    .map((i) => [i.number || "", i.name, i.serial, i.disc, i.region, i.type, i.folder])];
  download("games.csv", new Blob(["\ufeff" + rows.map((r) => r.map(q).join(",")).join("\r\n")], { type: "text/csv" }));
};

// ---- Saving -------------------------------------------------------------------------------------------------------------

$("save").onclick = async () => {
  try {
    if (!site) site = await working("Preparing", () => openSite());
    const order = $("opt-order").checked ? card.items.filter((i) => !i.deleted).sort(ORDER[$("sort").value === "folder" ? "folder" : "name"]).map((i) => i.id) : null;
    const plan = planSave(card, order);
    if (!plan.final.length && !(await ask("Save an empty card?", "There will be no games on it.", "Save", "Cancel", true))) return;

    const lines = [];
    if (plan.deletes.length) lines.push(`Delete ${plural(plan.deletes.length, "game")} from the card: ${names(plan.deletes)}`);
    if (plan.adds.length) lines.push(`Copy ${plural(plan.adds.length, "game")} (${formatSize(plan.addSize)}): ${names(plan.adds)}`);
    if (plan.edits.length) lines.push(`Change ${plural(plan.edits.length, "game")}: ${names(plan.edits)}`);
    if (plan.moves.length) {
      const copies = card.mode === "card" && !(await working("Preparing", () => canMoveFiles(card.root)));
      lines.push(`Renumber ${plural(plan.moves.length, "folder")}, as the menu needs them without gaps` + (copies ? ". This browser has to copy these games, which takes a while and needs free space on the card" : ""));
    }
    lines.push($("opt-update").checked ? `Write the menu disc with ${site.version}` : "Write the menu disc");
    const zip = card.mode === "files";
    const body = [list(lines)];
    if (plan.deletes.length) body.push(el("p", { className: "error", textContent: "Deleted games can't be brought back." }));
    if (!(await ask(zip ? "Make the ZIP" : "Save to the card", body, zip ? "Make the ZIP" : "Save"))) return;

    const options = { update: $("opt-update").checked, allCovers: $("opt-covers").checked, sdWarning: $("opt-warning").checked, clone: $("opt-clone").checked };
    if (zip) return await finishZip(plan, options);

    if ((await card.root.requestPermission?.({ mode: "readwrite" })) === "denied") throw new DOMException("", "NotAllowedError");
    await working("Saving", (p) => saveToCard(card, plan, site, options, p), true);
    await show(await working("Checking the card", (p) => loadCard(card.root, p)));
    await tell("Saved", "Eject the card before you take it out.");
  } catch (e) {
    await tell("Not finished", [friendly(e), card.mode === "card" ? "Open the card again to see what is on it, then save once more." : ""]);
    if (card.mode === "card" && !document.querySelector("dialog[open]")) reload();
  }
};
async function reload() { // after an error: what the card really holds, with nothing kept from before
  const { root } = card;
  $("app").hidden = true;
  $("start").hidden = false;
  card = null;
  await openRoot(root);
}
const names = (items) => items.slice(0, 5).map((i) => i.name).join(", ") + (items.length > 5 ? ` and ${items.length - 5} more` : "");

async function finishZip(plan, options) {
  const { zip, steps } = await working("Making the ZIP", (p) => saveToZip(card, plan, site, options, p), true);
  const get = el("button", { className: "primary", type: "button", textContent: `Download (${formatSize(zip.size)})` });
  get.onclick = () => download("openmenu-card.zip", zip);
  await ask("The ZIP is ready", [get, el("p", { textContent: "Then, on the card:" }), list(steps, "ol")], "Done", null);
}

if ("serviceWorker" in navigator && location.protocol === "https:") navigator.serviceWorker.register("sw.js").catch(() => {});

// for the tests: a folder of the browser's own storage instead of a card
if (location.hash === "#test") window.testing = { openRoot, addFrom, filesBelow, get card() { return card; } };
