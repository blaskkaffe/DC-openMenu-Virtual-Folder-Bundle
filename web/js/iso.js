// ISO 9660 reading and writing, and the menu's GD-ROM image. The layout is the desktop app's (DiscUtils CDBuilder and GDromBuilder in
// GDMENUCardManager.Core): path tables, directories, files, the boot file last. web/test/iso.test.mjs compares the two byte for byte.
import { ascii, enc, partsSize, zeros } from "./util.js";

export const SECTOR = 2048;
const RAW = 2352;
export const GD_START = 45000;
const GD_END = 549150;
const HEAD = 16 * SECTOR; // the system area before the volume descriptors

const up = (n, unit) => Math.ceil(n / unit) * unit;

// ---- Writing ------------------------------------------------------------------------------------------------------------

const cleanChars = (s) => s.toUpperCase().replace(/[^0-9A-Z_.;]/g, "_");
const dirShort = (name) => (/^[0-9A-Z_]+$/.test(name) ? name : cleanChars(name));

function splitName(name) {
  const dot = name.indexOf(".");
  return dot < 0 ? [name, ""] : [name.slice(0, dot), name.slice(dot + 1)];
}
function fileShort(name) {
  let [a, b] = splitName(cleanChars(name));
  if (a.length + b.length > 30) b = b.slice(0, 3);
  if (a.length + b.length > 30) a = a.slice(0, 30 - b.length);
  return `${a}.${b};1`;
}

/** Compares as if the shorter name were filled up with spaces. */
function cmpPart(x, y) {
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const d = (i < x.length ? x.charCodeAt(i) : 32) - (i < y.length ? y.charCodeAt(i) : 32);
    if (d) return d;
  }
  return 0;
}
const cmpMember = (x, y) => {
  const a = x.long.split(/[.;]/), b = y.long.split(/[.;]/);
  return cmpPart(a[0] ?? "", b[0] ?? "") || cmpPart(a[1] ?? "", b[1] ?? "");
};
function cmpDir(x, y) {
  if (x.depth !== y.depth) return x.depth - y.depth;
  if (x.parent !== y.parent) return cmpDir(x.parent, y.parent);
  return cmpPart(x.long, y.long);
}

const recordLen = (nameLen) => 33 + nameLen + (nameLen % 2 === 0 ? 1 : 0);

function dirSize(dir) {
  let total = 68;
  for (const m of dir.sorted) {
    const len = recordLen(m.short.length);
    if ((total % SECTOR) + len > SECTOR) total = up(total, SECTOR);
    total += len;
  }
  return up(total, SECTOR);
}

function putRecord(view, at, name, sector, size, date, isDir) {
  const len = recordLen(name.length);
  view.setUint8(at, len);
  view.setUint32(at + 2, sector, true);
  view.setUint32(at + 6, sector, false);
  view.setUint32(at + 10, size, true);
  view.setUint32(at + 14, size, false);
  [date.getUTCFullYear() - 1900, date.getUTCMonth() + 1, date.getUTCDate(), date.getUTCHours(), date.getUTCMinutes(), date.getUTCSeconds(), 0]
    .forEach((v, i) => view.setUint8(at + 18 + i, v));
  view.setUint8(at + 25, isDir ? 2 : 0);
  view.setUint8(at + 32, name.length);
  for (let i = 0; i < name.length; i++) view.setUint8(at + 33 + i, name.charCodeAt(i));
  return len;
}

/**
 * Lays out an ISO file system.
 * files: [{ path: "DIR/NAME.EXT", parts, date }], in the order they are placed on the disc.
 * lba: the sector number the image starts at. lastFileAt: absolute sector for the last file (the others keep their distance to it).
 * endAt: absolute sector the volume ends at.
 * Returns { meta: Uint8Array from sector 16 to the end of the directories, files: [{ sector, size, parts }], sectors }.
 */
export function layoutIso(files, { volume, lba = 0, lastFileAt = 0, endAt = 0, now = new Date() }) {
  const root = { long: "", short: "\0", depth: 0, members: new Map(), date: now };
  root.parent = root;
  const dirs = [root];
  const placed = [];
  for (const f of files) {
    const names = f.path.split("/");
    let dir = root;
    for (const n of names.slice(0, -1)) {
      let next = dir.members.get(n);
      if (!next) {
        next = { long: n, short: dirShort(n), depth: dir.depth + 1, parent: dir, members: new Map(), date: f.date ?? now };
        dir.members.set(n, next);
        dirs.push(next);
      }
      dir = next;
    }
    const leaf = names[names.length - 1];
    const [a, b] = splitName(leaf);
    const m = { long: `${a}.${b};1`, short: fileShort(leaf), size: partsSize(f.parts), parts: f.parts, date: f.date ?? now };
    if ([...dir.members.values()].some((o) => o.short === m.short)) throw new Error(`Two files with the name ${f.path} on the menu disc.`);
    dir.members.set(m.long, m);
    placed.push(m);
  }

  for (const d of dirs) d.sorted = [...d.members.values()].sort(cmpMember);
  const tableOrder = [...dirs].sort(cmpDir);
  const tableLen = dirs.reduce((n, d) => n + 8 + d.short.length + (d.short.length % 2), 0);

  let sector = 18; // after the primary descriptor and the terminator
  const tableL = sector;
  sector += up(tableLen, SECTOR) / SECTOR;
  const tableM = sector;
  sector += up(tableLen, SECTOR) / SECTOR;
  for (const d of dirs) {
    d.sector = sector;
    d.size = dirSize(d);
    sector += d.size / SECTOR;
  }
  const metaEnd = sector;
  let last = sector;
  for (const f of placed) {
    f.sector = last = sector;
    sector += up(f.size, SECTOR) / SECTOR;
  }
  if (lastFileAt) {
    const push = lastFileAt - lba - last;
    if (push < 0) throw new Error("The menu disc is too big for a GD-ROM.");
    for (const f of placed) f.sector += push;
  }
  let sectors = sector;
  if (endAt) {
    if (sector >= endAt - lba) throw new Error("The menu disc is too big for a GD-ROM.");
    sectors = endAt - lba;
  }

  const meta = new Uint8Array(metaEnd * SECTOR - HEAD);
  const view = new DataView(meta.buffer);
  const at = (s) => s * SECTOR - HEAD;

  // primary volume descriptor
  const text = (o, len, s) => {
    for (let i = 0; i < len; i++) meta[o + i] = i < s.length ? s.charCodeAt(i) : 32;
  };
  const both32 = (o, v) => (view.setUint32(o, v, true), view.setUint32(o + 4, v, false));
  const both16 = (o, v) => (view.setUint16(o, v, true), view.setUint16(o + 2, v, false));
  meta[0] = 1;
  text(1, 5, "CD001");
  meta[6] = 1;
  text(8, 32, "");
  text(40, 32, volume);
  both32(80, sectors);
  both16(120, 1);
  both16(124, 1);
  both16(128, SECTOR);
  both32(132, tableLen);
  view.setUint32(140, tableL + lba, true);
  view.setUint32(148, tableM + lba, false);
  putRecord(view, 156, "\0", root.sector + lba, root.size, now, true);
  both16(156 + 28, 1);
  text(190, 813 - 190, "");
  const iso = now.toISOString().replace(/[-T:.Z]/g, "").slice(0, 16);
  text(813, 16, iso);
  text(830, 16, iso);
  text(847, 16, "0".repeat(16));
  text(864, 16, iso);
  meta[881] = 1;
  // terminator
  meta[SECTOR] = 255;
  text(SECTOR + 1, 5, "CD001");
  meta[SECTOR + 6] = 1;

  // path tables, little and big endian
  tableOrder.forEach((d, i) => (d.number = i + 1));
  for (const [start, little] of [[tableL, true], [tableM, false]]) {
    let o = at(start);
    for (const d of tableOrder) {
      meta[o] = d.short.length;
      view.setUint32(o + 2, d.sector + lba, little);
      view.setUint16(o + 6, d.parent.number, little);
      for (let i = 0; i < d.short.length; i++) meta[o + 8 + i] = d.short.charCodeAt(i);
      o += 8 + d.short.length + (d.short.length % 2);
    }
  }

  // directories
  for (const d of dirs) {
    let pos = 0;
    pos += putRecord(view, at(d.sector) + pos, "\0", d.sector + lba, d.size, d.date, true);
    pos += putRecord(view, at(d.sector) + pos, "\x01", d.parent.sector + lba, d.parent.size, d.parent.date, true);
    for (const m of d.sorted) {
      if ((pos % SECTOR) + recordLen(m.short.length) > SECTOR) pos = up(pos, SECTOR);
      pos += putRecord(view, at(d.sector) + pos, m.short, m.sector + lba, m.size, m.date, Boolean(m.members));
    }
  }
  return { meta, metaEnd, files: placed, sectors };
}

/** The bytes of the files from the first one to the end of the volume. */
function fileArea(iso) {
  const parts = [];
  const real = iso.files.filter((f) => f.size > 0);
  let at = real[0].sector * SECTOR;
  for (const f of real) {
    const start = f.sector * SECTOR;
    if (start > at) parts.push(zeros(start - at));
    parts.push(...f.parts);
    at = start + f.size;
  }
  if (iso.sectors * SECTOR > at) parts.push(zeros(iso.sectors * SECTOR - at));
  return parts;
}

/** A plain ISO image (the menu's low density track). */
export function buildIso(files, options) {
  const iso = layoutIso(files, options);
  return [zeros(HEAD), iso.meta, ...fileArea(iso)];
}

/**
 * The menu disc, as the files of folder 01.
 * files: what goes on the disc. boot: the boot file's name in ipBin. low: files of the low density track.
 * track02, track04: the two audio tracks (Blobs). Returns [{ name, parts }].
 */
export function buildMenuGdi({ files, low, ipBin, track02, track04, now = new Date() }) {
  const boot = ascii(ipBin.subarray(0x60, 0x70)).trim();
  const isBoot = (f) => f.path.toUpperCase() === boot.toUpperCase();
  const bootFile = files.find(isBoot);
  if (!bootFile) throw new Error(`The menu's program ${boot} is missing.`);
  const bootSectors = up(partsSize(bootFile.parts), SECTOR) / SECTOR;
  const iso = layoutIso([...files.filter((f) => !isBoot(f)), bootFile], {
    volume: "OPENMENU", lba: GD_START, lastFileAt: GD_END - 150 - bootSectors, endAt: GD_END, now,
  });
  const first = iso.files.find((f) => f.size > 0).sector;
  const lba4 = GD_START + first - 150 - up(track04.size, RAW) / RAW;
  if (lba4 - GD_START - 150 < iso.metaEnd) throw new Error("The menu disc is too big for a GD-ROM.");
  const lba5 = GD_START + first;

  const ip = ipBin.slice();
  for (let t = 0; t < 97; t++) { // the table of contents in the boot sector: tracks 3 to 99
    const [lba, type] = [[GD_START, 4], [lba4, 0], [lba5, 4]][t] ?? [];
    const v = lba === undefined ? 0xffffff : lba + 150;
    ip.set([v & 255, (v >> 8) & 255, (v >> 16) & 255, lba === undefined ? 255 : (type << 4) | 1], 0x104 + t * 4);
  }
  const gdi = ["5", "1 0 4 2048 track01.iso 0", "2 450 0 2352 track02.raw 0", `3 ${GD_START} 4 2048 track03.iso 0`,
    `4 ${lba4} 0 2352 track04.raw 0`, `5 ${lba5} 4 2048 track05.iso 0`, ""].join("\r\n");
  return [
    { name: "disc.gdi", parts: [enc.encode(gdi)] },
    { name: "track01.iso", parts: buildIso(low, { volume: "OPENMENU", now }) },
    { name: "track02.raw", parts: [track02] },
    { name: "track03.iso", parts: [ip, iso.meta] },
    { name: "track04.raw", parts: [track04] },
    { name: "track05.iso", parts: fileArea(iso) },
  ];
}

// ---- Reading ------------------------------------------------------------------------------------------------------------

/** The lines of a .gdi file: [{ number, lba, type, sectorSize, name, offset }]. */
export function parseGdi(text) {
  const tracks = [];
  for (const line of text.split(/\r?\n/).slice(1)) {
    const m = /^\s*(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(?:"([^"]+)"|(\S+))\s+(-?\d+)/.exec(line);
    if (m) tracks.push({ number: +m[1], lba: +m[2], type: +m[3], sectorSize: +m[4], name: m[5] ?? m[6], offset: +m[7] });
  }
  return tracks;
}

/** A disc's sectors across its track files. tracks: [{ lba, sectorSize, blob }]. */
export class Disc {
  constructor(tracks) {
    this.tracks = tracks.map((t) => {
      const count = Math.floor(t.blob.size / t.sectorSize);
      return { ...t, end: t.lba + count };
    }).sort((a, b) => b.lba - a.lba);
  }

  async #setup(t) { // where the 2048 data bytes sit in a sector
    if (t.skip === undefined) {
      t.skip = 0;
      if (t.sectorSize === RAW) t.skip = new Uint8Array(await t.blob.slice(15, 16).arrayBuffer())[0] === 2 ? 24 : 16;
      else if (t.sectorSize === 2336) t.skip = 8;
    }
    return t;
  }

  /** The Blob of a file that lies in 2048 byte sectors, or its bytes gathered from raw ones. */
  async read(lba, size) {
    const t = this.tracks.find((x) => lba >= x.lba && lba < x.end);
    if (!t) throw new Error("The disc image ends early.");
    await this.#setup(t);
    const from = (lba - t.lba) * t.sectorSize;
    if (t.sectorSize === SECTOR) return t.blob.slice(from, from + size);
    const count = Math.ceil(size / SECTOR);
    const raw = new Uint8Array(await t.blob.slice(from, from + count * t.sectorSize).arrayBuffer());
    const out = new Uint8Array(size);
    for (let i = 0; i < count; i++) {
      const o = i * t.sectorSize + t.skip;
      out.set(raw.subarray(o, o + Math.min(SECTOR, size - i * SECTOR)), i * SECTOR);
    }
    return new Blob([out]);
  }

  /** Every file of the file system that starts at sector `base`: Map of upper case path to { path, lba, size }. */
  async list(base, { depth = 8 } = {}) {
    const bytes = async (lba, size) => new Uint8Array(await (await this.read(lba, size)).arrayBuffer());
    const pvd = await bytes(base + 16, SECTOR);
    if (ascii(pvd.subarray(1, 6)) !== "CD001") throw new Error("No file system on this disc image.");
    const u32 = (b, o) => new DataView(b.buffer, b.byteOffset).getUint32(o, true);
    const files = new Map();
    const walk = async (lba, size, prefix, level) => {
      const b = await bytes(lba, size);
      for (let o = 0; o + 33 < b.length;) {
        const len = b[o];
        if (!len) {
          o = up(o + 1, SECTOR);
          continue;
        }
        const name = ascii(b.subarray(o + 33, o + 33 + b[o + 32]));
        if (name !== "\0" && name !== "\x01") {
          const path = prefix + name.replace(/;\d+$/, "").replace(/\.$/, "");
          if (b[o + 25] & 2) {
            if (level < depth) await walk(u32(b, o + 2), u32(b, o + 10), path + "/", level + 1);
          } else {
            files.set(path.toUpperCase(), { path, lba: u32(b, o + 2), size: u32(b, o + 10) });
          }
        }
        o += len;
      }
    };
    await walk(u32(pvd, 158), u32(pvd, 166), "", 1);
    return files;
  }
}
