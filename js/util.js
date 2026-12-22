// Small helpers shared by the other modules. No DOM in here: the tests run them in Node.

export const enc = new TextEncoder();
export const dec = new TextDecoder("utf-8");
export const ascii = (bytes) => String.fromCharCode(...bytes);

/** Text for the menu: accents removed, printable ASCII only (the menu's font has nothing else). */
export const plainText = (s) => (s ?? "").normalize("NFD").replace(/\p{Mn}/gu, "").replace(/[^\x20-\x7e]/g, "");

export const pad = (n, width = 2) => String(n).padStart(width, "0");
/** Folder names on the card: 01..99, 100..999, 1000..9999. */
export const folderName = (n) => {
  if (!(n >= 1 && n < 10000)) throw new Error("A card can hold 9999 folders at most.");
  return pad(n, 2);
};
/** The number of a folder this app would name itself, else 0. */
export const folderNumber = (name) => (/^\d{2,4}$/.test(name) && Number(name) >= 1 && folderName(Number(name)) === name ? Number(name) : 0);

export function formatSize(bytes) {
  if (bytes < 1024 * 1024) return `${Math.max(1, Math.round(bytes / 1024))} KB`;
  if (bytes < 1024 ** 3) return `${(bytes / 1024 ** 2).toFixed(bytes < 10 * 1024 ** 2 ? 1 : 0)} MB`;
  return `${(bytes / 1024 ** 3).toFixed(2)} GB`;
}

export const extOf = (name) => (/\.([^.\/\\]+)$/.exec(name)?.[1] ?? "").toLowerCase();
export const baseOf = (name) => name.replace(/^.*[\/\\]/, "").replace(/\.[^.]*$/, "");
export const leafOf = (name) => name.replace(/^.*[\/\\]/, "");

// ---- "Parts": a file to be written as a list of byte arrays, Blobs (slices of files, never read into memory whole), runs of zeros and
// streams ({ size, stream(), skip }: files packed in an archive, of which the first `skip` bytes are left out).

export const zeros = (n) => ({ zeros: n });
export const partSize = (p) => (p instanceof Blob ? p.size : p.zeros ?? (p.stream ? p.size - (p.skip ?? 0) : p.byteLength));
export const partsSize = (parts) => parts.reduce((n, p) => n + partSize(p), 0);

const CHUNK = 4 * 1024 * 1024;

/** The bytes of a list of parts, a few megabytes at a time. */
export async function* chunksOf(parts) {
  for (const p of parts) {
    if (p instanceof Blob) {
      for (let at = 0; at < p.size; at += CHUNK) yield new Uint8Array(await p.slice(at, Math.min(p.size, at + CHUNK)).arrayBuffer());
    } else if (p.zeros !== undefined) {
      for (let left = p.zeros; left > 0; left -= CHUNK) yield new Uint8Array(Math.min(left, CHUNK));
    } else if (p.stream) {
      let skip = p.skip ?? 0, got = 0;
      const reader = (await p.stream()).getReader();
      for (let r = await reader.read(); !r.done; r = await reader.read()) {
        const drop = Math.min(skip, r.value.length);
        skip -= drop;
        got += r.value.length;
        if (drop < r.value.length) yield r.value.subarray(drop);
      }
      if (got !== p.size) throw new Error("The archive is damaged: a file in it ends early.");
    } else if (p.byteLength) {
      yield p;
    }
  }
}

/** Everything as one array: for small things and tests. */
export async function partsBytes(parts) {
  const out = new Uint8Array(partsSize(parts));
  let at = 0;
  for await (const c of chunksOf(parts)) {
    out.set(c, at);
    at += c.byteLength;
  }
  return out;
}

export const blobBytes = async (blob) => new Uint8Array(await blob.arrayBuffer());

/** A Blob of parts; zeros become arrays that are shared, so a long run costs little. */
export function partsBlob(parts) {
  const block = new Uint8Array(1024 * 1024);
  const list = [];
  for (const p of parts) {
    if (p.stream && !(p instanceof Blob)) throw new Error("Unpack the archive first: this browser can only pass on whole files.");
    if (p instanceof Blob || p.zeros === undefined) {
      list.push(p);
    } else {
      let left = p.zeros;
      for (; left >= block.length; left -= block.length) list.push(block);
      if (left) list.push(block.subarray(0, left));
    }
  }
  return new Blob(list);
}
