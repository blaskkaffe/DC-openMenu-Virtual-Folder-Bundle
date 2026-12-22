// ZIP: reading games out of an archive without unpacking it to memory, and writing the package for browsers that cannot write to a card.
import { chunksOf, dec, enc, partsBlob, partsSize } from "./util.js";

const CRC = new Uint32Array(256).map((_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? (n >>> 1) ^ 0xedb88320 : n >>> 1;
  return n >>> 0;
});
export function crc32(bytes, crc = 0) {
  let c = ~crc;
  for (let i = 0; i < bytes.length; i++) c = (c >>> 8) ^ CRC[(c ^ bytes[i]) & 255];
  return ~c >>> 0;
}

/** The files of an archive: [{ path, size, blob | null, stream() }]. A stored file is a slice of the archive, a deflated one a stream. */
export async function readZip(file) {
  const tailAt = Math.max(0, file.size - 66000);
  const tail = new DataView(await file.slice(tailAt).arrayBuffer());
  let e = tail.byteLength - 22;
  while (e >= 0 && tail.getUint32(e, true) !== 0x06054b50) e--;
  if (e < 0) throw new Error(`${file.name}: not a ZIP archive, or it is damaged.`);
  let count = tail.getUint16(e + 10, true), size = tail.getUint32(e + 12, true), at = tail.getUint32(e + 16, true);
  const u64 = (v, o) => Number(v.getBigUint64(o, true));
  if (e >= 20 && tail.getUint32(e - 20, true) === 0x07064b50) { // ZIP64
    const v = new DataView(await file.slice(u64(tail, e - 12), u64(tail, e - 12) + 56).arrayBuffer());
    count = u64(v, 32);
    size = u64(v, 40);
    at = u64(v, 48);
  }
  const dirBuf = await file.slice(at, at + size).arrayBuffer();
  const v = new DataView(dirBuf);
  const list = [];
  for (let o = 0, i = 0; i < count && o + 46 <= v.byteLength && v.getUint32(o, true) === 0x02014b50; i++) {
    const flags = v.getUint16(o + 8, true), method = v.getUint16(o + 10, true);
    const nameLen = v.getUint16(o + 28, true), extraLen = v.getUint16(o + 30, true), noteLen = v.getUint16(o + 32, true);
    let packed = v.getUint32(o + 20, true), full = v.getUint32(o + 24, true), local = v.getUint32(o + 42, true);
    const path = dec.decode(new Uint8Array(dirBuf, o + 46, nameLen)).replace(/\\/g, "/");
    for (let x = o + 46 + nameLen; x + 4 <= o + 46 + nameLen + extraLen; x += 4 + v.getUint16(x + 2, true)) {
      if (v.getUint16(x, true) !== 1) continue;
      let q = x + 4;
      if (full === 0xffffffff) (full = u64(v, q)), (q += 8);
      if (packed === 0xffffffff) (packed = u64(v, q)), (q += 8);
      if (local === 0xffffffff) local = u64(v, q);
    }
    o += 46 + nameLen + extraLen + noteLen;
    if (path.endsWith("/")) continue;
    if (flags & 1) throw new Error(`${file.name}: the archive has a password.`);
    if (method !== 0 && method !== 8) throw new Error(`${file.name}: a compression method this app does not know (${method}).`);
    const data = async () => {
      const h = new DataView(await file.slice(local, local + 30).arrayBuffer());
      const from = local + 30 + h.getUint16(26, true) + h.getUint16(28, true);
      return file.slice(from, from + packed);
    };
    list.push({
      path, size: full, blob: method === 0 ? await data() : null,
      async stream() {
        const s = (await data()).stream();
        return method === 0 ? s : s.pipeThrough(new DecompressionStream("deflate-raw"));
      },
    });
  }
  return list;
}

/** A ZIP of files as a Blob, stored without compression. files: [{ path, parts }]. The game files are not copied to memory. */
export async function writeZip(files, onBytes = () => {}) {
  const out = [], central = [];
  let at = 0;
  const now = new Date();
  const time = (now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1);
  const date = ((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate();
  for (const f of files) {
    const name = enc.encode(f.path), size = partsSize(f.parts);
    let crc = 0;
    for await (const c of chunksOf(f.parts)) {
      crc = crc32(c, crc);
      onBytes(c.length);
    }
    const big = size >= 0xffffffff || at >= 0xffffffff;
    const extra = new DataView(new ArrayBuffer(big ? 28 : 0));
    if (big) {
      extra.setUint16(0, 1, true);
      extra.setUint16(2, 24, true);
      extra.setBigUint64(4, BigInt(size), true);
      extra.setBigUint64(12, BigInt(size), true);
      extra.setBigUint64(20, BigInt(at), true);
    }
    const localExtra = big ? new Uint8Array(extra.buffer.slice(0, 20)) : new Uint8Array(0);
    if (big) localExtra[2] = 16;
    const common = (v, o) => { // from "version needed" to the lengths
      v.setUint16(o, big ? 45 : 20, true);
      v.setUint16(o + 2, 0x0800, true); // UTF-8 names
      v.setUint16(o + 6, time, true);
      v.setUint16(o + 8, date, true);
      v.setUint32(o + 10, crc, true);
      v.setUint32(o + 14, big ? 0xffffffff : size, true);
      v.setUint32(o + 18, big ? 0xffffffff : size, true);
      v.setUint16(o + 22, name.length, true);
    };
    const head = new DataView(new ArrayBuffer(30));
    head.setUint32(0, 0x04034b50, true);
    common(head, 4);
    head.setUint16(28, localExtra.length, true);
    out.push(new Uint8Array(head.buffer), name, localExtra, partsBlob(f.parts));
    const c = new DataView(new ArrayBuffer(46));
    c.setUint32(0, 0x02014b50, true);
    c.setUint16(4, 45, true);
    common(c, 6);
    c.setUint16(30, extra.byteLength, true);
    c.setUint32(42, big ? 0xffffffff : at, true);
    central.push(new Uint8Array(c.buffer), name, new Uint8Array(extra.buffer));
    at += 30 + name.length + localExtra.length + size;
  }
  const dirSize = partsSize(central);
  const tail = [];
  if (at >= 0xffffffff || files.length >= 0xffff) {
    const v = new DataView(new ArrayBuffer(76));
    v.setUint32(0, 0x06064b50, true);
    v.setBigUint64(4, 44n, true);
    v.setUint16(12, 45, true);
    v.setUint16(14, 45, true);
    v.setBigUint64(24, BigInt(files.length), true);
    v.setBigUint64(32, BigInt(files.length), true);
    v.setBigUint64(40, BigInt(dirSize), true);
    v.setBigUint64(48, BigInt(at), true);
    v.setUint32(56, 0x07064b50, true);
    v.setBigUint64(64, BigInt(at + dirSize), true);
    v.setUint32(72, 1, true);
    tail.push(new Uint8Array(v.buffer));
  }
  const end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, 0x06054b50, true);
  end.setUint16(8, Math.min(files.length, 0xffff), true);
  end.setUint16(10, Math.min(files.length, 0xffff), true);
  end.setUint32(12, dirSize, true);
  end.setUint32(16, Math.min(at, 0xffffffff), true);
  return new Blob([...out, ...central, ...tail, new Uint8Array(end.buffer)], { type: "application/zip" });
}
