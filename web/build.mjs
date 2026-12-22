// Puts the site together: node web/build.mjs <output folder> [1ST_READ.BIN]
// Copies the page, the menu disc's files from the Card Manager's tools folder, and splits the cover art pack into one file per game, so
// that a phone only downloads the covers it needs. Files that are still Git LFS pointers are left out.
import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const out = path.resolve(process.argv[2] ?? "site");
const core = path.join(here, "../GD MENU Card Manager/src/GDMENUCardManager.Core/tools/openMenu");
const data = path.join(core, "menu_data");
const program = process.argv[3] ?? path.join(data, "1ST_READ.BIN");
const isPointer = (file) => fs.statSync(file).size < 1024 && fs.readFileSync(file, "latin1").startsWith("version https://git-lfs");
const put = (file, content) => {
  fs.mkdirSync(path.dirname(path.join(out, file)), { recursive: true });
  fs.writeFileSync(path.join(out, file), content);
};

fs.rmSync(out, { recursive: true, force: true });
for (const f of ["index.html", "style.css", "manifest.webmanifest", "sw.js", "icon.svg", "icon-192.png", "icon-512.png", "js"]) {
  fs.cpSync(path.join(here, f), path.join(out, f), { recursive: true });
}
put(".nojekyll", "");

// this openMenu has the look of the console's own menu: it reads no themes and fonts from the disc
const files = [];
const walk = (dir) => {
  for (const e of fs.readdirSync(path.join(data, dir), { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1))) {
    const name = path.posix.join(dir, e.name);
    if (e.isDirectory()) {
      if (!/^(theme|font)$/i.test(name)) walk(name);
    } else if (!/^(box|icon)\.dat$|\.pvr$/i.test(name) && !isPointer(path.join(data, name))) {
      const content = fs.readFileSync(name === "1ST_READ.BIN" ? program : path.join(data, name));
      put(`menu/menu_data/${name}`, content);
      files.push({ path: name, size: content.length });
    }
  }
};
walk("");
for (const f of ["IP.BIN", "menu_gdi/track02.raw", "menu_gdi/track04.raw"]) put(`menu/${f}`, fs.readFileSync(path.join(core, f)));

const art = {};
for (const [kind, name, size] of [["box", "BOX.DAT", 0x20020], ["icon", "ICON.DAT", 0x8020]]) {
  art[kind] = [];
  const file = path.join(data, name);
  if (isPointer(file)) {
    console.warn(`${name} is a Git LFS pointer: this site has no cover art pack.`);
    continue;
  }
  const dat = fs.readFileSync(file);
  if (dat.toString("latin1", 0, 3) !== "DAT" || dat.readUInt32LE(4) !== size) throw new Error(`${name} is not what it should be.`);
  for (let i = 0; i < dat.readUInt32LE(8); i++) {
    const serial = dat.toString("latin1", 16 + i * 16, 26 + i * 16).replace(/\0.*$/, "").trim().toUpperCase();
    const at = dat.readUInt32LE(28 + i * 16) * size;
    if (!/^[0-9A-Z]+$/.test(serial) || at + size > dat.length) continue;
    put(`menu/art/${kind}/${serial}.gz`, zlib.gzipSync(dat.subarray(at, at + size), { level: 9 }));
    art[kind].push(serial);
  }
}
const version = `openMenu ${fs.readFileSync(path.join(here, "../openMenu/VERSION.TXT"), "utf8").trim()} (blaskkaffe${process.env.GITHUB_SHA ? `, ${process.env.GITHUB_SHA.slice(0, 7)}` : ""})`;
put("menu/files.json", JSON.stringify({ version, files, art }));
console.log(`${version}: ${files.length} files, ${art.box.length} covers`);
