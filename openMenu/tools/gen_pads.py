#!/usr/bin/env python3
"""The models of the Dreamcast's devices (tools/peripherals/*.obj, the owner's) as tables for bios_models.c: src/bios_engine/src/bios_pads.inc.

    python3 openMenu/tools/gen_pads.py

Positions are in 1/1000 of the model's units, normals in 1/127, a face is three corners; the materials keep their Ka (ambient) and Kd (diffuse),
which are the ones of the BIOS's own controller (ROM model 17). gamepad.obj is not taken: the BIOS's controller stays."""
import os
HERE = os.path.dirname(os.path.abspath(__file__))
NAMES = ["mouse", "keyboard", "lightgun", "fishingrod", "maracas", "steeringwheel", "fightstick", "twinsticks", "traincontroller", "flightstick",
         "microphone", "rumblepack", "microphone:mic_ball"]  # after the colon: only this part, else all but it  # as BMODEL_PAD_*

# One colour for one thing on every device: what is close to a colour of the controller is that colour. The others (orange, navy, cream and the
# near black of the wheel and the reel) are on no controller and stay.
SAME = {"grip": "lilac", "pad": "lilac", "bright_red": "red"}

def argb(c): return "0xFF%02X%02X%02Xu" % tuple(int(float(x) * 255 + 0.5) for x in c)

def materials(name):
    mats, cur = {}, None
    for l in open(os.path.join(HERE, "peripherals", name + ".mtl")):
        p = l.split()
        if p[:1] == ["newmtl"]: cur = mats.setdefault(p[1], {})
        elif p and p[0] in ("Ka", "Kd"): cur[p[0]] = argb(p[1:4])
    return mats

palette = {}
for name in ["gamepad"] + [n.split(":")[0] for n in NAMES]:  # the controller's colours first: they win
    for m, c in materials(name).items():
        if m not in SAME:
            assert palette.setdefault(m, c) == c, "%s of %s is not the %s of the others" % (m, name, m)

out = ["/* Made by tools/gen_pads.py from tools/peripherals: do not edit. */"]
rows = []
for full in NAMES:
    name, _, only = full.partition(":")
    alone = [n.split(":")[1] for n in NAMES if n.startswith(name + ":")]
    v, n, faces, m, part = [], [], {}, None, None
    for l in open(os.path.join(HERE, "peripherals", name + ".obj")):
        p = l.split()
        if not p: continue
        if p[0] == "v": v.append([round(float(x) * 1000) for x in p[1:4]])
        elif p[0] == "vn": n.append([max(-127, min(127, round(float(x) * 127))) for x in p[1:4]])
        elif p[0] == "usemtl": m = SAME.get(p[1], p[1])
        elif p[0] == "o": part = p[1]
        elif p[0] == "f" and part != "plug" and (part == only if only else part not in alone):  # the contacts of a rumble pack are in the controller
            k = [tuple(int(x) for x in c.split("//")) for c in p[1:]]
            assert len(k) == 3
            faces.setdefault(m, []).append(k)
    corners = {}
    f = {m: [[corners.setdefault(c, len(corners)) for c in t] for t in ts] for m, ts in faces.items()}
    name += only and "_ball"
    verts = ["{%d,%d,%d,%d,%d,%d}" % (*v[a - 1], *n[b - 1]) for a, b in corners]
    idx = [i for ts in f.values() for t in ts for i in t]
    out.append("static const pad_vtx pad_%s_v[%d] = {\n%s};" % (name, len(verts), "".join(",".join(verts[i:i + 8]) + ",\n" for i in range(0, len(verts), 8))))
    out.append("static const uint16_t pad_%s_i[%d] = {\n%s};" % (name, len(idx), "".join(",".join(map(str, idx[i:i + 30])) + ",\n" for i in range(0, len(idx), 30))))
    out.append("static const pad_mat pad_%s_m[%d] = {%s};" % (name, len(f), ", ".join("{%s, %s, %d}" % (palette[m]["Kd"], palette[m]["Ka"], len(t)) for m, t in f.items())))
    rows.append("    {pad_%s_v, pad_%s_i, pad_%s_m, %d, %d}," % (name, name, name, len(verts), len(f)))
out.append("static const pad_model pad_models[%d] = {\n%s\n};" % (len(rows), "\n".join(rows)))
open(os.path.join(HERE, "../src/bios_engine/src/bios_pads.inc"), "w").write("\n".join(out) + "\n")
