// Games: finding disc images among files, reading what they are, and the files they become on the card.
import { Disc, GD_START, parseGdi, SECTOR } from "./iso.js";
import { ascii, baseOf, blobBytes, dec, enc, extOf, leafOf, pad, partSize, plainText } from "./util.js";
import { readZip } from "./zip.js";
import { decodePvr, encodePvr, resizeSquare } from "./dat.js";

export const IMAGE_TYPES = ["gdi", "cdi", "mds", "ccd"];
const RAW = 2352;

// ---- Values as the menu wants them --------------------------------------------------------------------------------------

/** Wrong or doubled serials, by release date (SerialTranslator, table 1). */
const FIXED_SERIALS = {
  "T15117N 20010423": "T15112D05", "MK51035 20000120": "MK5103550", "T17714D50 20001116": "T17719N", "MK51114 20010920": "MK5111450",
  "T36802N 19991220": "T36803D05", "MK51178 20011129": "MK5117850", "T9706D50 19991201": "T9705D50", "T9504M 20000407": "T9504N",
  "T7005D 20000711": "T7003D", "MK51052 20010306": "MK5105250", "T13008N 20010402": "T13011D50", "T0000M 19990813": "T13701N",
  "T0006M 20030609": "T0010M",
};
export function cleanSerial(serial, date = "", name = "") {
  const s = plainText(serial).trim().replace(/-/g, "").split(" ")[0].replace(/[^0-9A-Za-z]/g, "").toUpperCase().slice(0, 10);
  if (s === "T0009M" && /orth/i.test(name)) return "T0026M";
  return FIXED_SERIALS[`${s} ${date}`] ?? s;
}
export const cleanName = (name) => plainText(plainText((name ?? "").slice(0, 200)).replace(/_/g, " ")).trim().slice(0, 127);
export const cleanFolder = (path) =>
  plainText((path ?? "").replace(/\//g, "\\")).split("\\").map((s) => s.trim()).filter(Boolean).join("\\").slice(0, 256).replace(/[\\ ]+$/, "");
export const cleanRegion = (r) => ["J", "U", "E"].filter((c) => (r ?? "").toUpperCase().includes(c)).join("");
export const cleanDisc = (d) => /^\s*([1-9])\s*\/\s*([1-9])\s*$/.exec(d ?? "")?.slice(1).join("/") ?? null;

// ---- The boot sector ----------------------------------------------------------------------------------------------------

const KATANA = "SEGA SEGAKATANA SEGA ENTERPRISES";

/** What the 256 bytes at the start of a Dreamcast disc say. */
export function parseIp(b) {
  const text = (from, len) => ascii(b.subarray(from, from + len)).replace(/\0.*$/s, "").replace(/[^\x20-\x7e]/g, "").trim();
  if (ascii(b.subarray(0, 32)) !== KATANA) return null;
  const [no, of] = [text(0x2b, 1), text(0x2d, 1)];
  const date = text(0x50, 8);
  const name = text(0x80, 128);
  return {
    name, serial: cleanSerial(text(0x40, 10), date, name), disc: no && of ? `${no}/${of}` : "1/1", region: text(0x30, 8).replace(/ /g, ""),
    vga: b[0x3d] === 0x31, version: text(0x4a, 6), date,
  };
}

const latin = new TextDecoder("latin1");

/** Looks through a file for a Dreamcast boot sector or a PlayStation file system. */
async function scan(part, limit = Infinity) {
  let rest = "", seen = 0, ps = null;
  const reader = (await part.stream()).getReader();
  try {
    for (let r = await reader.read(); !r.done && seen < limit; r = await reader.read()) {
      const text = rest + latin.decode(r.value);
      seen += r.value.length;
      const at = text.indexOf(KATANA);
      if (at >= 0 && text.length >= at + 256) return { ip: parseIp(Uint8Array.from(text.slice(at, at + 256), (c) => c.charCodeAt(0) & 255))};
      if (!ps && /CD001..PLAYSTATION/s.test(text)) ps = { serial: "" };
      if (ps && !ps.serial) {
        const m = /BOOT2?\s*=\s*cdrom:\\*(?:[^\\;\s]*\\)*([A-Z]{4})[_-](\d{3})\.?(\d{2})/i.exec(text);
        if (m) ps.serial = `${m[1]}${m[2]}${m[3]}`.toUpperCase();
      }
      if (ps?.serial) return { ps };
      rest = text.slice(-4096);
    }
  } finally {
    reader.cancel().catch(() => {});
  }
  return { ps };
}

// ---- Games --------------------------------------------------------------------------------------------------------------

/** GDI tracks get plain names (the GDEMU stumbles over long ones); the list file is written to match. */
function gdiOutput(tracks) {
  const lines = [String(tracks.length)];
  const files = [];
  for (const t of tracks) {
    const name = `track${pad(t.number)}.${t.type === 0 ? "raw" : t.sectorSize === SECTOR ? "iso" : "bin"}`;
    lines.push(`${t.number} ${t.lba} ${t.type} ${t.sectorSize} ${name} ${t.offset ?? 0}`);
    files.push({ name, parts: [t.part] });
  }
  return [{ name: "disc.gdi", parts: [enc.encode(lines.join("\r\n") + "\r\n")] }, ...files];
}

const textOf = async (src) => {
  const chunks = [];
  const reader = (await src.stream()).getReader();
  for (let r = await reader.read(), n = 0; !r.done && n < 65536; n += r.value.length, r = await reader.read()) chunks.push(r.value);
  return dec.decode(await blobBytes(new Blob(chunks))).replace(/^\ufeff/, "");
};

async function headOf(part, size) {
  const reader = (await part.stream()).getReader();
  const chunks = [];
  let n = 0;
  for (let r = await reader.read(); !r.done; r = await reader.read()) {
    chunks.push(r.value);
    if ((n += r.value.length) >= size) break;
  }
  reader.cancel().catch(() => {});
  return (await blobBytes(new Blob(chunks))).subarray(0, size);
}

async function openGdi(src, sibling) {
  const tracks = parseGdi(await textOf(src));
  if (tracks.length < 3) throw new Error("the GDI file does not list the tracks of a GD-ROM");
  for (const t of tracks) {
    const f = sibling(t.name);
    if (!f) throw new Error(`the track ${t.name} is missing`);
    t.part = f.blob ?? f;
  }
  const [t1, t2] = tracks;
  if (!tracks.some((t) => extOf(t.name) === "raw") && t2.lba === Math.floor(partSize(t1.part) / t1.sectorSize)) {
    throw new Error("Redump's old GDI format is not supported (use the CUE/BIN version)");
  }
  return { output: gdiOutput(tracks), tracks };
}

/** Redump CUE/BIN of a GD-ROM: the same tracks as a GDI. Tracks lose their pregap (GdiConverter's way without the TOSEC list). */
async function openCue(src, sibling) {
  const cue = [];
  let file = "", track = null;
  for (const line of (await textOf(src)).split(/\r?\n/)) {
    const w = [...line.trim().matchAll(/"([^"]*)"|(\S+)/g)].map((m) => m[1] ?? m[2]);
    switch ((w[0] ?? "").toUpperCase()) {
      case "FILE": file = w[1]; break;
      case "TRACK": cue.push((track = { number: +w[1], audio: /^audio$/i.test(w[2]), file, index: [], notes: [] })); break;
      case "INDEX": {
        const [m, s, f] = w[2].split(":").map(Number);
        track?.index.push([+w[1], (m * 60 + s) * 75 + f]);
        break;
      }
      case "REM": (track ?? { notes: [] }).notes.push(w.slice(1).join(" ").toUpperCase()); break;
    }
  }
  if (!cue.some((t) => t.notes.includes("HIGH-DENSITY AREA"))) {
    throw new Error("CUE/BIN works for GD-ROMs only here. Convert other discs with the desktop app, or use a CDI");
  }
  let lba = 0;
  const tracks = [];
  for (const t of cue) {
    const f = sibling(t.file);
    if (!f) throw new Error(`the track ${leafOf(t.file)} is missing`);
    const skip = t.index.length === 1 ? 0 : (t.index.find(([n]) => n === 1)?.[1] ?? 0);
    lba += skip;
    const part = f.blob ? f.blob.slice(skip * RAW) : { size: f.size, stream: () => f.stream(), skip: skip * RAW };
    tracks.push({ number: t.number, lba, type: t.audio ? 0 : 4, sectorSize: RAW, offset: 0, part });
    lba += Math.floor(partSize(part) / RAW);
    if (t.notes.includes("HIGH-DENSITY AREA") && lba < GD_START) lba = GD_START;
  }
  return { output: gdiOutput(tracks), tracks };
}

/** The disc's own label (0GDTEX.PVR) as a 128 pixel PVR, for the menu's 3D discs. null when there is none that can be read. */
async function discLabel(tracks) {
  try {
    const data = tracks.filter((t) => t.lba >= GD_START && t.part instanceof Blob);
    const disc = new Disc(data.map((t) => ({ lba: t.lba, sectorSize: t.sectorSize, blob: t.part })));
    const entry = (await disc.list(GD_START, { depth: 1 })).get("0GDTEX.PVR");
    if (!entry || entry.size > 2 ** 21) return null;
    return encodePvr(resizeSquare(decodePvr(await blobBytes(await disc.read(entry.lba, entry.size))), 128), 128);
  } catch {
    return null;
  }
}

/**
 * The games among some files. files: [{ path, blob }] or entries of readZip(). Archives are looked into.
 * Returns { games: [{ title, serial, ..., files: [{ name, parts }], size }], problems: [text] }.
 */
export async function findGames(files, onProgress = () => {}) {
  const games = [], problems = [];
  const take = async (list, archive) => {
    const images = list.filter((f) => [...IMAGE_TYPES, "cue"].includes(extOf(f.path)) && !leafOf(f.path).startsWith("."));
    const dirOf = (p) => p.slice(0, p.length - leafOf(p).length).toLowerCase();
    for (const src of images) {
      const type = extOf(src.path), dir = dirOf(src.path);
      const near = list.filter((f) => dirOf(f.path) === dir);
      if (type === "cue" && near.some((f) => extOf(f.path) === "gdi")) continue;
      onProgress(leafOf(archive ?? src.path));
      try {
        games.push(await openGame(src, type, near, archive));
      } catch (e) {
        problems.push(`${leafOf(archive ?? src.path)}: ${e.message}.`);
      }
    }
    if (archive && !images.length) problems.push(`${leafOf(archive)}: no disc image in this archive.`);
    return images.length;
  };
  files = files.map((f) => ({ size: f.blob.size, stream: () => f.blob.stream(), ...f }));
  let found = await take(files, null);
  for (const f of files) {
    const type = extOf(f.path);
    if (type === "zip") {
      try {
        found += await take(await readZip(f.blob), f.path);
      } catch (e) {
        problems.push(e.message);
      }
    } else if (["7z", "rar", "chd"].includes(type)) {
      problems.push(`${leafOf(f.path)}: ${type.toUpperCase()} files can't be read here. Unpack it first, or add it with the desktop app.`);
      found++;
    }
  }
  if (!found) problems.push("No disc image found. Pick the GDI, CDI, CUE, CCD or MDS file together with its tracks, or the game's folder.");
  return { games, problems };
}

async function openGame(src, type, near, archive) {
  const sibling = (name) => near.find((f) => leafOf(f.path).toLowerCase() === leafOf(name.replace(/\\/g, "/")).toLowerCase());
  let output, tracks = null, found = {};
  if (type === "gdi" || type === "cue") {
    ({ output, tracks } = type === "gdi" ? await openGdi(src, sibling) : await openCue(src, sibling));
    const main = tracks.find((t) => t.lba >= GD_START && t.type !== 0) ?? tracks.findLast((t) => t.type !== 0);
    if (!main) throw new Error("the disc has no data track");
    const text = latin.decode(await headOf(main.part, 100 * RAW)), at = text.indexOf(KATANA);
    if (at >= 0) found.ip = parseIp(Uint8Array.from(text.slice(at, at + 256), (c) => c.charCodeAt(0) & 255));
    if (!found.ip) throw new Error("this is not a Dreamcast disc, or its first data track is damaged");
  } else {
    const names = { cdi: ["cdi"], mds: ["mds", "mdf"], ccd: ["ccd", "img", "sub"] }[type];
    const base = baseOf(src.path).toLowerCase();
    const set = names.map((x) => near.find((f) => extOf(f.path) === x && baseOf(f.path).toLowerCase() === base)).filter(Boolean);
    const main = type === "cdi" ? src : set.find((f) => ["mdf", "img"].includes(extOf(f.path)));
    if (!main) throw new Error(type === "mds" ? "the MDF file is missing" : "the IMG file is missing");
    output = set.map((f) => ({ name: `disc.${extOf(f.path)}`, parts: [f.blob ?? f] }));
    found = await scan(main.blob ?? main);
  }
  const fallback = baseOf(archive && !/disc|track|game/i.test(archive) ? archive : src.path === "disc.gdi" || /^(disc|disk|track|game)\d*$/i.test(baseOf(src.path))
    ? (archive ?? src.path.split("/").at(-2) ?? src.path) : src.path).replace(/ V\d\.\d{3} \(\d{4}\).*$/i, "");
  const { ip, ps } = found;
  const game = {
    name: cleanName(ip?.name || fallback), serial: ip?.serial ?? cleanSerial(ps?.serial ?? ""), disc: ip?.disc ?? (ps ? "PS1" : "1/1"),
    region: ip?.region ?? "JUE", vga: ip?.vga ?? true, version: ip?.version ?? "", date: ip?.date ?? (ps ? "19990909" : ""),
    type: ip ? "game" : ps ? "psx" : "other", folder: "", alt: [], shrunk: false,
    files: output, label: tracks ? await discLabel(tracks) : null,
  };
  await sidecars(game, async (name) => {
    const f = near.find((x) => leafOf(x.path).toLowerCase() === name);
    return f && f.size !== 0 ? (await textOf(f)).trim() : null;
  });
  return game;
}

/** The text files the card managers leave next to an image win over what the disc says. */
export async function sidecars(game, read) {
  const name = await read("name.txt"), serial = await read("serial.txt");
  if (name) game.name = cleanName(name);
  if (serial) game.serial = cleanSerial(serial, game.date, name ?? "");
  const folder = await read("folder.txt");
  if (folder) game.folder = cleanFolder(folder);
  const alt = [];
  for (let i = 1; i <= 5; i++) alt.push(await read(`folder_alt${i}.txt`));
  if (alt.some(Boolean)) game.alt = alt.filter(Boolean).map(cleanFolder);
  const type = await read("type.txt");
  if (/^(game|psx|other)$/i.test(type ?? "")) game.type = type.toLowerCase();
  const values = { disc: "disc.txt", version: "version.txt", date: "date.txt", region: "region.txt" };
  for (const [key, file] of Object.entries(values)) {
    const v = await read(file);
    if (v) game[key] = v;
  }
  const vga = await read("vga.txt");
  if (vga) game.vga = vga === "1" || vga.toLowerCase() === "true";
  return { name, serial };
}
