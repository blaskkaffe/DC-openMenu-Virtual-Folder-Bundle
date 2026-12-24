#!/usr/bin/env python3
"""make_disc.py <1ST_READ.BIN> <folder>: a disc image (disc.gdi) of the menu with 16 made-up games, to run in Flycast. Needs genisoimage."""
import os, shutil, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))
tools = os.path.join(here, "../../../GD MENU Card Manager/src/GDMENUCardManager.Core/tools/openMenu")
program, out = sys.argv[1:]
data = os.path.join(out, "data")
os.makedirs(out, exist_ok=True)
shutil.copytree(os.path.join(tools, "menu_data"), data, dirs_exist_ok=True)
shutil.copy(program, os.path.join(data, "1ST_READ.BIN"))
for f in ("BOX.DAT", "ICON.DAT"):  # Git LFS pointers unless LFS is installed
    if os.path.exists(os.path.join(data, f)) and os.path.getsize(os.path.join(data, f)) < 1000:
        os.remove(os.path.join(data, f))
names = ["Alpine Circuit", "Blue Harbor", "City Runner 2", "Deep Signal", "Echo Valley", "Four Kingdoms", "Four Kingdoms", "Galaxy Post",
         "Harvest Moonlight Festival Deluxe", "Iron Pilots", "Jungle Tempo", "Kite Fighters", "Lantern Quest", "Metro Drift", "Night Ferry", "Orbit Golf"]
rows = [("openMenu", "NEODC_1", "1/1")] + [(n, "T%04dN" % (100 + k), {5: "1/2", 6: "2/2"}.get(k, "1/1")) for k, n in enumerate(names)]
ini = ["[OPENMENU]", "num_items=%d" % len(rows), "", "[ITEMS]"]
for i, (name, product, disc) in enumerate(rows, 1):
    for key, value in (("name", name), ("disc", disc), ("vga", 1), ("region", "JUE"), ("version", "V1.000"), ("date", "20001114"),
                       ("product", product), ("folder", ""), ("type", "game")):
        ini.append("%02d.%s=%s" % (i, key, value))
open(os.path.join(data, "OPENMENU.INI"), "w").write("\r\n".join(ini))
subprocess.check_call(["genisoimage", "-quiet", "-C", "0,45000", "-V", "OPENMENU", "-G", os.path.join(tools, "IP.BIN"), "-l",
                       "-o", os.path.join(out, "track03.iso"), data])
shutil.copy(os.path.join(tools, "menu_gdi/track01.iso"), out)
open(os.path.join(out, "track02.raw"), "wb").write(bytes(2352 * 300))
open(os.path.join(out, "disc.gdi"), "w").write("3\n1 0 4 2048 track01.iso 0\n2 450 0 2352 track02.raw 0\n3 45000 4 2048 track03.iso 0\n")
