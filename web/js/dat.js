// Cover art: the DAT files of the menu disc (BOX.DAT, ICON.DAT, DISC.DAT) and the PVR pictures in them.
import { ascii, enc, blobBytes, zeros } from "./util.js";

export const BOX_ENTRY = 0x20020; // 256 x 256
export const ICON_ENTRY = 0x8020; // 128 x 128

/** Regional versions that share their cover with another serial (SerialTranslator, table 2). */
const SHARED_ART = {
  T13001D05: "T13001D", T8111D58: "T8111D50", T45001D09: "T45001D05", T45001D18: "T45001D05", T45002D09: "T45002D05",
  T36815D06: "T36815D05", T36815D13: "T36815D05", T36815D18: "T36815D05", MK5109506: "MK5109505", MK5109509: "MK5109505",
  MK5109518: "MK5109505", T8103N18: "T8103N50",
};
export const artSerial = (serial) => {
  const s = (serial ?? "").toUpperCase().replace(/[^0-9A-Z]/g, "").slice(0, 10);
  return SHARED_ART[s] ?? s;
};

/** A DAT file: pictures of one size by serial. The pictures stay in the file they came from until they are needed. */
export class Dat {
  constructor(entrySize) {
    this.entrySize = entrySize;
    this.entries = new Map(); // serial -> Blob or Uint8Array of entrySize bytes
  }

  static async open(blob, entrySize) {
    const dat = new Dat(entrySize);
    if (!blob || blob.size < 16) return dat;
    const head = new DataView(await blob.slice(0, 16).arrayBuffer());
    if (head.getUint32(0, false) !== 0x44415401 || head.getUint32(4, true) !== entrySize) return dat;
    const count = head.getUint32(8, true);
    if (count > 65536) return dat;
    const index = await blobBytes(blob.slice(16, 16 + count * 16));
    const view = new DataView(index.buffer);
    for (let i = 0; i < Math.floor(index.length / 16); i++) {
      const name = ascii(index.subarray(i * 16, i * 16 + 10)).replace(/\0.*$/, "").trim().toUpperCase();
      const at = view.getUint32(i * 16 + 12, true) * entrySize;
      if (name && at + entrySize <= blob.size) dat.entries.set(name, blob.slice(at, at + entrySize));
    }
    return dat;
  }

  parts() {
    const n = this.entries.size;
    const first = Math.max(1, Math.ceil((16 + n * 16) / this.entrySize));
    const head = new Uint8Array(16 + n * 16);
    const view = new DataView(head.buffer);
    head.set([0x44, 0x41, 0x54, 1]);
    view.setUint32(4, this.entrySize, true);
    view.setUint32(8, n, true);
    let i = 0;
    for (const name of this.entries.keys()) {
      head.set(enc.encode(name).subarray(0, 10), 16 + i * 16);
      view.setUint32(16 + i * 16 + 12, first + i, true);
      i++;
    }
    return n ? [head, zeros(first * this.entrySize - head.length), ...this.entries.values()] : [head];
  }
}

// ---- PVR pictures -------------------------------------------------------------------------------------------------------

const spread = (n) => {
  let x = n & 0xffff;
  x = (x | (x << 8)) & 0x00ff00ff;
  x = (x | (x << 4)) & 0x0f0f0f0f;
  x = (x | (x << 2)) & 0x33333333;
  return (x | (x << 1)) & 0x55555555;
};
const twiddled = (x, y) => (spread(x) << 1) | spread(y);

const COLOR = [
  (v, o, i) => { o[i] = ((v >> 10) & 31) * 255 / 31; o[i + 1] = ((v >> 5) & 31) * 255 / 31; o[i + 2] = (v & 31) * 255 / 31; o[i + 3] = v & 0x8000 ? 255 : 0; },
  (v, o, i) => { o[i] = (v >> 11) * 255 / 31; o[i + 1] = ((v >> 5) & 63) * 255 / 63; o[i + 2] = (v & 31) * 255 / 31; o[i + 3] = 255; },
  (v, o, i) => { o[i] = ((v >> 8) & 15) * 17; o[i + 1] = ((v >> 4) & 15) * 17; o[i + 2] = (v & 15) * 17; o[i + 3] = (v >> 12) * 17; },
];

/** Decodes a PVR file: { width, height, data: RGBA }. Throws on formats the games' disc labels and the menu's covers do not use. */
export function decodePvr(bytes) {
  const find = ascii(bytes.subarray(0, 64)).indexOf("PVRT");
  if (find < 0) throw new Error("Not a PVR picture.");
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const color = COLOR[bytes[find + 8]], format = bytes[find + 9];
  const w = view.getUint16(find + 12, true), h = view.getUint16(find + 14, true);
  if (!color || !w || !h || w > 1024 || h > 1024) throw new Error("This PVR format is not supported.");
  const out = new Uint8ClampedArray(w * h * 4);
  let at = find + 16;
  const u16 = (o) => view.getUint16(o, true);
  if (format === 1 || format === 2 || format === 0x0d) {
    if (format === 2) for (let s = 1, first = true; s < w; s *= 2, first = false) at += first ? 6 : s * s * 2; // the smaller copies come first
    const side = Math.min(w, h); // a rectangle is a row of twiddled squares
    for (let y = 0; y < h; y++) {
      for (let x = 0; x < w; x++) {
        const square = w > h ? Math.floor(x / side) : Math.floor(y / side);
        color(u16(at + (square * side * side + twiddled(x % side, y % side)) * 2), out, (y * w + x) * 4);
      }
    }
  } else if (format === 3 || format === 4) {
    const book = at;
    at += 2048;
    if (format === 4) for (let s = 1; s < w; s *= 2) at += Math.max(1, (s * s) / 4);
    for (let y = 0; y < h; y++) {
      for (let x = 0; x < w; x++) {
        const code = bytes[at + twiddled(x >> 1, y >> 1)];
        color(u16(book + code * 8 + (((x & 1) << 1) | (y & 1)) * 2), out, (y * w + x) * 4);
      }
    }
  } else if (format === 9) {
    for (let i = 0; i < w * h; i++) color(u16(at + i * 2), out, i * 4);
  } else {
    throw new Error("This PVR format is not supported.");
  }
  return { width: w, height: h, data: out };
}

/** RGBA pixels of a square picture as a PVR file, in the colour format that fits its transparency (as the desktop app's PvrEncoder). */
export function encodePvr(rgba, size) {
  let see = false, partly = false;
  for (let i = 3; i < rgba.length; i += 4) {
    if (rgba[i] !== 255) see = true;
    if (rgba[i] !== 255 && rgba[i] !== 0) partly = true;
  }
  const format = !see ? 1 : partly ? 2 : 0;
  const out = new Uint8Array(32 + size * size * 2);
  const view = new DataView(out.buffer);
  out.set(enc.encode("GBIX"));
  view.setUint32(4, 8, true);
  view.setUint32(8, 1001, true);
  out.set(enc.encode("PVRT"), 16);
  view.setUint32(20, size * size * 2 + 8, true);
  out[24] = format;
  out[25] = 1;
  view.setUint16(28, size, true);
  view.setUint16(30, size, true);
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      const [r, g, b, a] = rgba.subarray((y * size + x) * 4, (y * size + x) * 4 + 4);
      const v = format === 1 ? ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        : format === 2 ? ((a >> 4) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4)
        : ((a >= 128 ? 1 : 0) << 15) | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
      view.setUint16(32 + twiddled(x, y) * 2, v, true);
    }
  }
  return out;
}

/** Averages (or repeats) pixels to a square of `size`: enough for the 128 pixel icons and disc labels. */
export function resizeSquare({ width, height, data }, size) {
  const out = new Uint8ClampedArray(size * size * 4);
  for (let y = 0; y < size; y++) {
    const y0 = Math.floor((y * height) / size), y1 = Math.max(y0 + 1, Math.floor(((y + 1) * height) / size));
    for (let x = 0; x < size; x++) {
      const x0 = Math.floor((x * width) / size), x1 = Math.max(x0 + 1, Math.floor(((x + 1) * width) / size));
      const sum = [0, 0, 0, 0];
      for (let sy = y0; sy < y1; sy++) for (let sx = x0; sx < x1; sx++) for (let c = 0; c < 4; c++) sum[c] += data[(sy * width + sx) * 4 + c];
      for (let c = 0; c < 4; c++) out[(y * size + x) * 4 + c] = sum[c] / ((y1 - y0) * (x1 - x0));
    }
  }
  return out;
}
