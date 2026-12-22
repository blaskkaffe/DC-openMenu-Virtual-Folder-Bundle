// node --test web/test/
import assert from "node:assert/strict";
import { test } from "node:test";
import zlib from "node:zlib";
import { artSerial, BOX_ENTRY, Dat, decodePvr, encodePvr, ICON_ENTRY } from "../js/dat.js";
import { loadCard, loadFiles, makeItem, planSave, readMenu, saveToCard, saveToZip } from "../js/card.js";
import { cleanFolder, cleanSerial, findGames } from "../js/disc.js";
import { blobBytes, enc, folderName, folderNumber, partsBytes, partsSize } from "../js/util.js";
import { readZip, writeZip } from "../js/zip.js";
import { Card, put, tree } from "./fakefs.mjs";
import { cdi, dataTrack, gdi, ipSector, raw } from "./fixtures.mjs";

const picture = (v) => encodePvr(new Uint8Array(256 * 256 * 4).fill(v), 256);
const small = encodePvr(new Uint8Array(128 * 128 * 4).fill(255), 128);
const site = {
  version: "test", files: [{ path: "1ST_READ.BIN" }, { path: "CHEATS/A.BIN" }, { path: "EMPTY.VMU" }],
  async blob(p) {
    if (p === "IP.BIN") {
      const ip = new Uint8Array(32768);
      ip.set(ipSector({ name: "openMenu", serial: "NEODC_1" }));
      return new Blob([ip]);
    }
    return new Blob([p.endsWith(".raw") ? new Uint8Array(2352) : `site ${p}`]);
  },
  art: async (kind, serial) => (serial === "T1" ? new Blob([kind === "box" ? picture(255) : small]) : null),
};
const options = { update: true, allCovers: true, sdWarning: false, clone: false };
const game = async (info, dir = "x/") => (await findGames(await gdi(info, dir))).games[0];
const addTo = (card, g) => card.items.push(makeItem(0, { ...g, isNew: true }));
const menuOf = async (root) => readMenu(Object.entries(await tree(await root.getDirectoryHandle("01"))).map(([path, blob]) => ({ path, blob })));
const iniOf = async (root) => (await menuOf(root)).files.get("OPENMENU.INI").text();

async function cardWith(names, opts) {
  const fake = new Card(opts);
  const card = await loadCard(fake.root);
  for (const n of names) addTo(card, await game({ name: n, serial: n }));
  await saveToCard(card, planSave(card), site, options);
  return { fake, card: await loadCard(fake.root) };
}
/** Every folder holds the game that the database and the menu say, and there are no gaps. */
async function check(fake, names) {
  const card = await loadCard(fake.root);
  assert.deepEqual(card.items.map((i) => [i.number, i.name]), names.map((n, x) => [x + 2, n]));
  const files = await tree(fake.root);
  for (const i of card.items) {
    const t3 = await files[`${folderName(i.number)}/track03.bin`].text();
    assert.ok(t3.includes(`program of ${i.name}`), `folder ${i.number} holds ${i.name}`);
    assert.equal(await files[`${folderName(i.number)}/name.txt`].text(), i.name);
  }
  return { card, files };
}

test("folder names", () => {
  assert.deepEqual([1, 99, 100, 1000].map(folderName), ["01", "99", "100", "1000"]);
  assert.deepEqual(["01", "1", "099", "100", "0", "abc"].map(folderNumber), [1, 0, 0, 100, 0, 0]);
});

test("values", () => {
  assert.equal(cleanSerial("MK-51035", "20000120"), "MK5103550");
  assert.equal(cleanSerial("t-40205n  "), "T40205N");
  assert.equal(cleanFolder(" Racing / Arcade\\\\é "), "Racing\\Arcade\\e");
  assert.equal(artSerial("T36815D18"), "T36815D05");
});

test("pictures and DAT files", async () => {
  const rgba = new Uint8Array(256 * 256 * 4).map((_, i) => (i % 4 === 3 ? 255 : (i * 7) & 0xf8));
  const back = decodePvr(encodePvr(rgba, 256));
  assert.ok(back.data.every((v, i) => Math.abs(v - rgba[i]) <= 8));
  const dat = new Dat(BOX_ENTRY);
  dat.entries.set("T1", picture(0));
  dat.entries.set("MK5100050", new Blob([picture(255)]));
  const bytes = await partsBytes(dat.parts());
  const read = await Dat.open(new Blob([bytes]), BOX_ENTRY);
  assert.deepEqual([...read.entries.keys()], ["T1", "MK5100050"]);
  assert.deepEqual(await blobBytes(read.entries.get("MK5100050")), picture(255));
  assert.equal((await Dat.open(new Blob([bytes]), ICON_ENTRY)).entries.size, 0);
});

test("GDI, CDI, CUE and ZIP", async () => {
  const one = await findGames(await gdi({ name: "SOUL_TEST", serial: "T-1401N", disc: "2/3", region: "JUE", vga: "0" }, "Soul/"));
  assert.deepEqual(one.problems, []);
  const g = one.games[0];
  assert.deepEqual([g.name, g.serial, g.disc, g.vga, g.type, g.region], ["SOUL TEST", "T1401N", "2/3", false, "game", "JUE"]);
  assert.deepEqual(g.files.map((f) => f.name), ["disc.gdi", "track01.iso", "track02.raw", "track03.bin"]);
  assert.match(new TextDecoder().decode(g.files[0].parts[0]), /^3\r\n1 0 4 2048 track01.iso 0\r\n2 600 0 2352 track02.raw 0\r\n3 45000 4 2352 track03.bin 0\r\n$/);
  assert.equal(g.label.length, ICON_ENTRY);

  const two = await findGames([cdi({ name: "HOMEBREW", serial: "X1" }, "a.cdi"), { path: "b/Music.cdi", blob: new Blob(["nothing"]) },
    { path: "ps/Racer.ccd", blob: new Blob(["x"]) }, { path: "ps/Racer.img", blob: new Blob([new Uint8Array(40000), "\x01CD001\x01\x00PLAYSTATION", new Uint8Array(5000), "BOOT = cdrom:\\SLUS_005.94;1"]) }]);
  assert.deepEqual(two.games.map((x) => [x.name, x.serial, x.type, x.files.length]), [["HOMEBREW", "X1", "game", 1], ["Music", "", "other", 1], ["Racer", "SLUS00594", "psx", 2]]);

  // a boot sector across two pieces of a stream
  const edge = await findGames([cdi({ name: "EDGE", serial: "E1" }, "e.cdi", 65536 * 3 - 100)]);
  assert.equal(edge.games[0].name, "EDGE");

  const t3 = raw(await dataTrack({ name: "CUE GAME", serial: "C1" })), audio = new Uint8Array(2352 * 300).map((_, i) => (i < 2352 * 150 ? 0 : 9));
  const cue = `REM SINGLE-DENSITY AREA\nFILE "t (Track 1).bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\nFILE "t (Track 2).bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\nREM HIGH-DENSITY AREA\nFILE "t (Track 3).bin" BINARY\n  TRACK 03 MODE1/2352\n    INDEX 01 00:00:00\n`;
  const set = { "t.cue": cue, "t (Track 1).bin": new Uint8Array(2352 * 400), "t (Track 2).bin": audio, "t (Track 3).bin": t3 };
  const c = await findGames(Object.entries(set).map(([path, b]) => ({ path, blob: new Blob([b]) })));
  assert.deepEqual(c.problems, []);
  assert.match(new TextDecoder().decode(c.games[0].files[0].parts[0]), /2 550 0 2352 track02.raw 0\r\n3 45000 4 2352 track03.bin/);
  assert.ok((await partsBytes(c.games[0].files[2].parts)).every((v) => v === 9));

  // the same out of a ZIP with compressed files, made here by hand
  const chunks = [], central = [];
  let at = 0;
  for (const [name, b] of Object.entries(set)) {
    const data = Buffer.from(typeof b === "string" ? enc.encode(b) : b), z = zlib.deflateRawSync(data), n = Buffer.from(name);
    const h = Buffer.alloc(30);
    h.writeUInt32LE(0x04034b50);
    h.writeUInt16LE(8, 8);
    h.writeUInt16LE(n.length, 26);
    const d = Buffer.alloc(46);
    d.writeUInt32LE(0x02014b50);
    d.writeUInt16LE(8, 10);
    d.writeUInt32LE(z.length, 20);
    d.writeUInt32LE(data.length, 24);
    d.writeUInt16LE(n.length, 28);
    d.writeUInt32LE(at, 42);
    chunks.push(h, n, z);
    central.push(d, n);
    at += 30 + n.length + z.length;
  }
  const dir = Buffer.concat(central), e = Buffer.alloc(22);
  e.writeUInt32LE(0x06054b50);
  e.writeUInt16LE(4, 10);
  e.writeUInt32LE(dir.length, 12);
  e.writeUInt32LE(at, 16);
  const z = await findGames([{ path: "game.zip", blob: new Blob([...chunks, dir, e]) }]);
  assert.deepEqual(z.problems, []);
  for (let i = 0; i < 4; i++) assert.deepEqual(await partsBytes(z.games[0].files[i].parts), await partsBytes(c.games[0].files[i].parts));
  assert.equal(partsSize(z.games[0].files[2].parts), 2352 * 150);
});

test("what cannot be added says so", async () => {
  const files = await gdi({ name: "A", serial: "A" }, "a/");
  assert.match((await findGames(files.filter((f) => !f.path.includes("02")))).problems[0], /track 02.raw is missing/);
  assert.match((await findGames([{ path: "x.chd", blob: new Blob(["x"]) }])).problems[0], /CHD/);
  assert.match((await findGames([{ path: "x.txt", blob: new Blob(["x"]) }])).problems[0], /No disc image/);
});

test("a new card, and what the desktop app expects on it", async () => {
  const { fake } = await cardWith(["T1", "T2", "T3"]);
  const { files } = await check(fake, ["T1", "T2", "T3"]);
  const db = JSON.parse(await files["DISCDB.JSON"].text());
  assert.deepEqual(db.items["02"], { name: "T1", serial: "T1", type: "game", disc: "1/1", vga: true, region: "JUE", version: "V1.000", date: "20000101", folder: "", altFolders: [], shrunk: false });
  assert.equal(await files["04/vga.txt"].text(), "1");
  assert.ok(!Object.keys(files).some((f) => /tmp|WEBMOVE/i.test(f)));
  assert.match(await files["GDEMU.INI"].text(), /open_time = 500/);
  const menu = await menuOf(fake.root);
  assert.deepEqual([...menu.box.entries.keys()], ["T1"]);
  assert.deepEqual([...menu.disc.entries.keys()], ["T1", "T2", "T3"]);
  assert.equal(await menu.files.get("CHEATS/A.BIN").text(), "site menu_data/CHEATS/A.BIN");
  const ini = await iniOf(fake.root);
  assert.match(ini, /^\[OPENMENU\]\r\nnum_items=4\r\n\r\n\[ITEMS\]\r\n01\.name=openMenu\r\n/);
  assert.match(ini, /03\.name=T2\r\n03\.disc=1\/1\r\n03\.vga=1\r\n03\.region=JUE\r\n03\.version=V1\.000\r\n03\.date=20000101\r\n03\.product=T2\r\n03\.folder=\r\n03\.type=game\r\n/);
});

test("edits, options, and the menu that is there is kept", async () => {
  const { fake, card } = await cardWith(["T1", "T2"]);
  const extra = card.menu.files;
  extra.set("BGM.ADP", new Blob(["music"]));
  Object.assign(card.items[1], { name: "Renamed", folder: "A\\B", alt: ["C"], cover: { box: picture(9), icon: small } });
  await saveToCard(card, planSave(card), { ...site, blob: async (p) => (p.includes("menu_data") ? assert.fail("not asked for") : site.blob(p)) }, { ...options, update: false, sdWarning: true });
  const files = await tree(fake.root);
  assert.equal(await files["03/folder.txt"].text(), "A\\B");
  assert.equal(await files["03/folder_alt1.txt"].text(), "C");
  const menu = await menuOf(fake.root);
  assert.equal(await menu.files.get("BGM.ADP").text(), "music");
  assert.equal(await menu.files.get("DEFAULTS.INI").text(), "[MISC]\r\nserial_sd_warning=1\r\n");
  assert.deepEqual([...menu.box.entries.keys()], ["T1", "T2"]);
  assert.match(await iniOf(fake.root), /03\.folder=A\\B\r\n03\.folder_alt1=C\r\n/);
  const again = await loadCard(fake.root);
  Object.assign(again.items[1], { alt: [], folder: "" });
  await saveToCard(again, planSave(again), site, { ...options, update: false });
  assert.ok(!(await tree(fake.root))["03/folder_alt1.txt"]);
  assert.ok(!(await menuOf(fake.root)).files.has("DEFAULTS.INI"));
});

test("a card without database: text files, the menu's list, or the discs", async () => {
  const { fake } = await cardWith(["T1", "T2", "T3"]);
  await fake.root.removeEntry("DISCDB.JSON");
  assert.deepEqual((await loadCard(fake.root)).items.map((i) => i.name), ["T1", "T2", "T3"]);
  for (const n of ["02", "03"]) await (await fake.root.getDirectoryHandle(n)).removeEntry("name.txt");
  assert.deepEqual((await loadCard(fake.root)).items.map((i) => i.name), ["T1", "T2", "T3"]);
  await fake.root.removeEntry("01", { recursive: true });
  assert.deepEqual((await loadCard(fake.root)).items.map((i) => [i.name, i.serial]), [["T1", "T1"], ["T2", "T2"], ["T3", "T3"]]);
  await put(fake.root, "05/readme.txt", "hello");
  assert.match((await loadCard(fake.root)).items[3].broken, /no disc image/);
  await put(fake.root, "GDMCM_SAVE.JSON", "{}");
  await assert.rejects(loadCard(fake.root), /desktop app first/);
});

for (const canMove of [true, false]) {
  test(`delete, add and renumber, ${canMove ? "moving" : "copying"} files`, async () => {
    const { fake, card } = await cardWith(["T1", "T2", "T3", "T4", "T5"], { canMove });
    card.items[0].deleted = card.items[2].deleted = true;
    addTo(card, await game({ name: "N1", serial: "N1" }));
    await saveToCard(card, planSave(card), site, options);
    await check(fake, ["T4", "T2", "T5", "N1"]); // the last games fill the gaps
    const next = await loadCard(fake.root);
    addTo(next, await game({ name: "N2", serial: "N2" }));
    const order = ["N1", "N2", "T2", "T4", "T5"].map((n) => next.items.find((i) => i.name === n).id);
    await saveToCard(next, planSave(next, order), site, options);
    await check(fake, ["N1", "N2", "T2", "T4", "T5"]);
  });

  test(`power cut at every step, ${canMove ? "moving" : "copying"} files`, async () => {
    for (let limit = 0; ; limit += canMove ? 1 : 3) {
      const { fake, card } = await cardWith(["T1", "T2", "T3", "T4"], { canMove });
      card.items[1].deleted = true;
      addTo(card, await game({ name: "N1", serial: "N1" }));
      const want = ["N1", "T1", "T3", "T4"];
      const order = (c) => want.map((n) => c.items.find((i) => i.name === n)?.id).filter(Boolean);
      fake.limit = limit;
      let cut = false;
      await saveToCard(card, planSave(card, order(card)), site, options).catch((e) => {
        assert.equal(e.message, "power cut");
        cut = true;
      });
      fake.limit = Infinity;
      // the user opens the card again, adds what is missing, saves: everything is as it should be
      const again = await loadCard(fake.root);
      for (const n of ["T1", "T3", "T4"]) assert.ok(again.items.some((i) => i.name === n && !i.deleted), `${n} is still there after ${limit} changes`);
      again.items.forEach((i) => i.name === "T2" && (i.deleted = true));
      if (!order(again).includes(again.items.find((i) => i.name === "N1")?.id)) addTo(again, await game({ name: "N1", serial: "N1" }));
      await saveToCard(again, planSave(again, order(again)), site, options);
      const { files } = await check(fake, want);
      assert.ok(!Object.keys(files).some((f) => /tmp|WEBMOVE/i.test(f)), "nothing is left over");
      if (!cut) break;
    }
  });
}

test("without access to the card: files in, ZIP out", async () => {
  const { fake } = await cardWith(["T1", "T2", "T3"]);
  const files = Object.entries(await tree(await fake.root.getDirectoryHandle("01"))).map(([path, blob]) => ({ path, blob }));
  await assert.rejects(loadFiles([files[0]]), /Pick disc.gdi/);
  const card = await loadFiles(files);
  assert.deepEqual(card.items.map((i) => [i.number, i.name, i.version]), [[2, "T1", "V1.000"], [3, "T2", "V1.000"], [4, "T3", "V1.000"]]);
  card.items[0].deleted = true;
  addTo(card, await game({ name: "N1", serial: "N1" }));
  const { zip, steps } = await saveToZip(card, planSave(card), site, options);
  assert.deepEqual(steps.slice(0, 2), ["Delete the folder 02 (T1).", "Rename the folder 04 to 02."]);
  const list = await readZip(Object.assign(zip, { name: "x.zip" }));
  assert.ok(list.find((f) => f.path === "04/track03.bin") && list.find((f) => f.path === "DISCDB.JSON"));
  const menu = await readMenu(list.filter((f) => f.path.startsWith("01/")));
  assert.match(await menu.files.get("OPENMENU.INI").text(), /02\.name=T3[^]*03\.name=T2[^]*04\.name=N1/);
});

test("the ZIP is one other programs open", async () => {
  const zip = await writeZip([{ path: "a/b.txt", parts: [enc.encode("hello")] }, { path: "ö.bin", parts: [{ zeros: 3000000 }] }]);
  const fs = await import("node:fs"), os = await import("node:os"), { execFileSync } = await import("node:child_process");
  const file = `${os.tmpdir()}/card-manager-test.zip`;
  fs.writeFileSync(file, await blobBytes(zip));
  const out = execFileSync("python3", ["-c", "import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);print(z.testzip(),[(i.filename,i.file_size) for i in z.infolist()])", file]).toString();
  assert.equal(out.trim(), "None [('a/b.txt', 5), ('ö.bin', 3000000)]");
});
