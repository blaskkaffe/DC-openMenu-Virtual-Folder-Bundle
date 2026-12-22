// What this site serves for the menu disc: the menu's files and the cover art pack (made by web/build.mjs).
const url = (path) => new URL(`../menu/${path}`, import.meta.url);
const cache = new Map();

export async function openSite() {
  const get = async (path) => {
    const r = await fetch(url(path));
    if (!r.ok) throw new Error(`Could not download ${path} from this site (${r.status}).`);
    return r;
  };
  let index;
  try {
    index = await (await get("files.json")).json();
  } catch {
    throw new Error("Could not reach this site for the menu's files. Check the internet connection and try again.");
  }
  const has = { box: new Set(index.art?.box), icon: new Set(index.art?.icon) };
  return {
    version: index.version, files: index.files, artCount: has.box.size,
    hasArt: (serial) => has.box.has(serial),
    async blob(path) {
      if (!cache.has(path)) cache.set(path, await (await get(path)).blob());
      return cache.get(path);
    },
    /** A cover of the pack, or null. */
    async art(kind, serial) {
      if (!has[kind].has(serial)) return null;
      const r = await get(`art/${kind}/${serial}.gz`);
      return new Response(r.body.pipeThrough(new DecompressionStream("gzip"))).blob();
    },
  };
}
