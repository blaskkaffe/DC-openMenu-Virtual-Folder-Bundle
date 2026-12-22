// Made-up discs: small, but with everything the app looks at.
import { encodePvr } from "../js/dat.js";
import { buildIso, GD_START, layoutIso, SECTOR } from "../js/iso.js";
import { enc, partsBytes } from "../js/util.js";

export function ipSector({ name, serial, disc = "1/1", region = "JUE", date = "20000101", version = "V1.000", vga = "1" }) {
  const b = new Uint8Array(256).fill(32);
  const put = (at, s) => b.set(enc.encode(s), at);
  put(0, "SEGA SEGAKATANA SEGA ENTERPRISES");
  put(0x20, `ABCD GD-ROM${disc}`);
  put(0x30, region);
  put(0x38, `E0000${vga}0`);
  put(0x40, serial);
  put(0x4a, version);
  put(0x50, date);
  put(0x60, "1ST_READ.BIN");
  put(0x80, name);
  return b;
}
export const raw = (data) => { // 2048 byte sectors as 2352 byte ones, mode 1
  const n = Math.ceil(data.length / SECTOR), out = new Uint8Array(n * 2352);
  for (let i = 0; i < n; i++) {
    out.set([0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 1], i * 2352);
    out.set(data.subarray(i * SECTOR, (i + 1) * SECTOR), i * 2352 + 16);
  }
  return out;
};
const pixels = new Uint8Array(256 * 256 * 4).fill(255);

/** Track 3 of a GD-ROM: boot sector and file system, 2048 byte sectors. */
export async function dataTrack(info) {
  const files = [{ path: "0GDTEX.PVR", parts: [encodePvr(pixels, 256)] }, { path: "1ST_READ.BIN", parts: [enc.encode(`program of ${info.name}`)] }];
  const iso = layoutIso(files, { volume: "GAME", lba: GD_START });
  const parts = [ipSector(info), new Uint8Array(16 * SECTOR - 256), iso.meta];
  let at = iso.metaEnd;
  for (const f of iso.files) {
    parts.push(new Uint8Array((f.sector - at) * SECTOR), ...f.parts, new Uint8Array((SECTOR - (f.size % SECTOR)) % SECTOR));
    at = f.sector + Math.ceil(f.size / SECTOR);
  }
  return partsBytes(parts);
}
export async function gdi(info, dir = "", sectorSize = 2352) {
  const t1 = await partsBytes(buildIso([{ path: "A.TXT", parts: [enc.encode("low")] }], { volume: "LOW" }));
  const t3 = await dataTrack(info);
  const list = `3\r\n1 0 4 2048 track01.iso 0\r\n2 600 0 2352 "track 02.raw" 0\r\n3 45000 4 ${sectorSize} track03.bin 0\r\n`;
  return Object.entries({ "game.gdi": enc.encode(list), "track01.iso": t1, "track 02.raw": new Uint8Array(2352 * 10).fill(7), "track03.bin": sectorSize === 2352 ? raw(t3) : t3 })
    .map(([n, b]) => ({ path: dir + n, blob: new Blob([b]) }));
}
export const cdi = (info, path, before = 5_000_000) => ({ path, blob: new Blob([new Uint8Array(before), ipSector(info), new Uint8Array(3000)]) });
