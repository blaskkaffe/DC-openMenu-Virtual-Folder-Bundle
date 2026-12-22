// A card in memory with the browser's file system interface. `limit` cuts the power after that many changes, `canMove` is what desktop
// browsers can and phones cannot.
export class Card {
  constructor({ canMove = true } = {}) {
    this.canMove = canMove;
    this.limit = Infinity;
    this.root = new Dir(this, "");
  }
  change() {
    if (this.limit-- <= 0) throw new Error("power cut");
  }
}
const notFound = () => Object.assign(new Error("not found"), { name: "NotFoundError" });
class Dir {
  kind = "directory";
  entries = new Map();
  constructor(card, name) {
    Object.assign(this, { card, name });
  }
  get(name) {
    return [...this.entries.values()].find((e) => e.name.toLowerCase() === name.toLowerCase());
  }
  async *values() {
    yield* [...this.entries.values()];
  }
  async #open(name, create, Kind) {
    let e = this.get(name);
    if (e && !(e instanceof Kind)) throw Object.assign(new Error(), { name: "TypeMismatchError" });
    if (!e) {
      if (!create) throw notFound();
      this.card.change();
      this.entries.set(name, (e = new Kind(this.card, name)));
      e.parent = this;
    }
    return e;
  }
  getDirectoryHandle(name, { create = false } = {}) {
    return this.#open(name, create, Dir);
  }
  getFileHandle(name, { create = false } = {}) {
    return this.#open(name, create, FileEntry);
  }
  async removeEntry(name, { recursive = false } = {}) {
    const e = this.get(name);
    if (!e) throw notFound();
    if (e.entries?.size && !recursive) throw Object.assign(new Error("not empty"), { name: "InvalidModificationError" });
    this.card.change();
    this.entries.delete(e.name);
  }
}
class FileEntry {
  kind = "file";
  blob = new Blob([]);
  constructor(card, name) {
    Object.assign(this, { card, name });
    if (!card.canMove) this.move = undefined;
  }
  async getFile() {
    return new File([this.blob], this.name);
  }
  async move(dir, name) {
    this.card.change();
    this.parent.entries.delete(this.name);
    this.name = name;
    this.parent = dir;
    dir.entries.set(name, this);
  }
  async createWritable() {
    const parts = [];
    return {
      write: async (c) => (this.card.change(), parts.push(c.slice())),
      close: async () => (this.card.change(), (this.blob = new Blob(parts))),
      abort: async () => {},
    };
  }
}
export async function put(root, path, content) {
  const names = path.split("/");
  let dir = root;
  for (const n of names.slice(0, -1)) dir = await dir.getDirectoryHandle(n, { create: true });
  (await dir.getFileHandle(names.at(-1), { create: true })).blob = new Blob([content]);
}
export async function tree(dir, prefix = "") {
  const out = {};
  for await (const e of dir.values()) {
    if (e.kind === "file") out[prefix + e.name] = e.blob;
    else Object.assign(out, await tree(e, `${prefix}${e.name}/`));
  }
  return out;
}
