#!/usr/bin/env python3
"""
gen_vmu_icons.py - bake the animated VMU LCD art for openMenu.

Produces two C headers of 48x32 1bpp frames in the console's native VMU LCD
packing (the same byte layout dcnow_vmu.c's pack() hands to
crayon_peripheral_vmu_display_icon):

  openmenu_vmu_waves.h   - a looping animation of the BIOS cloud/water
                           background ("the waves"), dithered black & white.
  openmenu_vmu_icons.h   - for every BIOS ROM icon model, a short rotation
                           ("spin") loop, dithered, plus a model-index -> slot
                           lookup.

Both are rendered from the Dreamcast BIOS decompilation, NOT from any data in
this repo:

  - the waves come from  <decomp>/background/preview_20s.mp4  (the reference
    render of the BIOS background; needs ffmpeg), and
  - the icons from       <decomp>/models/model??.obj          (the BIOS icon
    models exported as OBJ).

The decomp is BIOS-derived material that belongs to whoever dumped their own
console, exactly like the dc_boot.bin this project already needs.  Keep it out
of the repo; point this tool at your local copy.  See README.md.

Usage:
  python3 gen_vmu_icons.py --decomp /path/to/dc_boot_decomp \
                           --out ../../openMenu/src/openmenu_settings/include \
                           [--preview out_preview] \
                           [--wave-frames 24] [--spin-frames 8]

Dithering is ordered (Bayer 8x8): on a tiny moving 1bpp panel it stays stable
frame to frame, where Floyd-Steinberg shimmers.
"""
import argparse, os, re, glob, subprocess, sys
import numpy as np
from PIL import Image

LCD_W, LCD_H = 48, 32

# ---- ordered dither -------------------------------------------------------
BAYER8 = np.array([
    [ 0, 32,  8, 40,  2, 34, 10, 42],
    [48, 16, 56, 24, 50, 18, 58, 26],
    [12, 44,  4, 36, 14, 46,  6, 38],
    [60, 28, 52, 20, 62, 30, 54, 22],
    [ 3, 35, 11, 43,  1, 33,  9, 41],
    [51, 19, 59, 27, 49, 17, 57, 25],
    [15, 47,  7, 39, 13, 45,  5, 37],
    [63, 31, 55, 23, 61, 29, 53, 21]], np.float32) / 64.0

def dither(gray01):
    """gray01 in 0..1 (1=white).  Returns bits: 1=white/off, 0=dark/lit."""
    h, w = gray01.shape
    t = np.tile(BAYER8, (h // 8 + 1, w // 8 + 1))[:h, :w]
    return (gray01 > t).astype(np.uint8)

# ---- native VMU LCD packing ----------------------------------------------
# Matches dcnow_vmu.c pack(): the panel is shown rotated 180 degrees, MSB is
# the leftmost pixel, a set bit is a lit (dark) pixel.  `lit` is a 32x48 array
# of 0/1 where 1 = ink.
def pack_lcd(lit):
    frame = bytearray(192)
    for y in range(LCD_H):
        for x in range(LCD_W):
            if lit[y, x]:
                hx = LCD_W - 1 - x
                hy = LCD_H - 1 - y
                frame[hy * 6 + hx // 8] |= (0x80 >> (hx % 8))
    return bytes(frame)

def bits_to_lit(bits):
    return (bits == 0).astype(np.uint8)   # dark pixel = lit on the VMU

# ---- image helpers --------------------------------------------------------
def luma(img):
    a = np.asarray(img.convert('RGB'), np.float32)
    return 0.299 * a[..., 0] + 0.587 * a[..., 1] + 0.114 * a[..., 2]

def resize_gray(g, w, h):
    im = Image.fromarray(np.clip(g, 0, 255).astype(np.uint8))
    return np.asarray(im.resize((w, h), Image.LANCZOS), np.float32)

# ===========================================================================
#  WAVES
# ===========================================================================
def extract_mp4_frames(mp4, tmp):
    os.makedirs(tmp, exist_ok=True)
    if not glob.glob(os.path.join(tmp, '*.png')):
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', mp4,
                        os.path.join(tmp, 'f%04d.png')], check=True)
    return sorted(glob.glob(os.path.join(tmp, '*.png')))

def wave_crop(g, top_frac):
    """Keep the water-pool band at the bottom, 3:2 to match the panel."""
    H, W = g.shape
    y0 = int(H * top_frac)
    bandH = H - y0
    bandW = int(bandH * LCD_W / LCD_H)
    x0 = max(0, (W - bandW) // 2)
    return g[y0:, x0:x0 + bandW]

def enhance(c, lo_p, hi_p):
    lo, hi = np.percentile(c, [lo_p, hi_p])
    return np.clip((c - lo) / max(1e-3, (hi - lo)), 0, 1)

def build_waves(frames, n, top_frac, lo_p, hi_p):
    idx = np.linspace(0, len(frames), n, endpoint=False).astype(int)
    out = []
    for i in idx:
        g = luma(Image.open(frames[i]))
        c = resize_gray(wave_crop(g, top_frac), LCD_W, LCD_H)
        bits = dither(enhance(c, lo_p, hi_p))
        out.append(bits_to_lit(bits))
    return out

# ===========================================================================
#  ICON MODELS  (smooth-shaded OBJ rasteriser, z-buffered, Gouraud)
#
#  Shading matches the look of the on-screen menu icons:
#   - smooth per-vertex normals (no flat facets),
#   - a soft frontal light with plenty of ambient, lit from the upper front,
#   - the lit side reads LIGHTER (less ink) and the shadow side darker, and the
#     whole silhouette stays filled so the icon reads as a solid dark shape.
#  Motion is the subtle back-and-forth "wag" the BIOS icons do while selected
#  (a small yaw oscillation), not a full spin.
# ===========================================================================
def load_obj(path):
    V, F = [], []
    for line in open(path):
        if line.startswith('v '):
            p = line.split()
            V.append((float(p[1]), float(p[2]), float(p[3])))
        elif line.startswith('f '):
            idx = [int(t.split('/')[0]) for t in line.split()[1:]]
            for k in range(1, len(idx) - 1):
                F.append((idx[0] - 1, idx[k] - 1, idx[k + 1] - 1))
    return np.array(V, np.float32), np.array(F, np.int32)

def dark_faces(path, materials):
    """One flag a triangle (in load_obj's order): is its material one of `materials`? A picture without
    colours needs them, e.g. the land of the globe."""
    dark, on = [], False
    for line in open(path):
        if line.startswith('usemtl '):
            on = line.split()[1] in materials
        elif line.startswith('f '):
            dark += [on] * (len(line.split()) - 3)
    return np.array(dark, bool)

def vertex_normals(V, F):
    """Area-weighted smooth normals, one per vertex."""
    N = np.zeros_like(V)
    for tri in F:
        p = V[tri]
        n = np.cross(p[1] - p[0], p[2] - p[0])   # length ~ 2*area
        N[tri[0]] += n; N[tri[1]] += n; N[tri[2]] += n
    ln = np.linalg.norm(N, axis=1, keepdims=True)
    ln[ln < 1e-9] = 1.0
    return N / ln

# Lit from the front, slightly from the top (symmetric: no left/right bias, so
# the front face reads lightest and the underside falls into shadow).
LIGHT = np.array([0.0, 0.50, 0.86], np.float32)
LIGHT = LIGHT / np.linalg.norm(LIGHT)
# Solid-fill ink range (the 'fill' / 'outfill' styles): bright areas still carry
# some ink so the shape stays filled.
INK_LIT = 0.30
INK_DARK = 0.80
AMBIENT = 0.55

def render_model(Vc, F, Vn, SS, yaw, tilt, fill, dark=None):
    """Ortho Gouraud render. Returns (litbuf, cover, zbuf, nbuf) where litbuf is
    the raw front-top diffuse term 0..1 per pixel (1 = fully lit)."""
    cy, sy = np.cos(yaw), np.sin(yaw)
    cx, sx = np.cos(tilt), np.sin(tilt)
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]], np.float32)
    Rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]], np.float32)
    R = Rx @ Ry
    Vr = Vc @ R.T
    Nr = Vn @ R.T
    lit_v = np.clip(Nr @ LIGHT, 0.0, 1.0)                 # raw diffuse per vertex

    w, h = LCD_W * SS, LCD_H * SS
    litbuf = np.zeros((h, w), np.float32)
    cover = np.zeros((h, w), bool)
    zbuf = np.full((h, w), -1e9, np.float32)
    nbuf = np.zeros((h, w, 3), np.float32)       # per-pixel rotated normal (for creases)
    scale = fill * min(w, h) / 2.0
    xs_all = Vr[:, 0] * scale + w / 2.0
    ys_all = -Vr[:, 1] * scale + h / 2.0
    for i, tri in enumerate(F):
        xs = xs_all[tri]; ys = ys_all[tri]; z = Vr[tri, 2]
        lv = lit_v[tri]; nv = Nr[tri]
        if dark is not None and dark[i]:
            lv = lv * 0.25
        minx = max(int(np.floor(xs.min())), 0); maxx = min(int(np.ceil(xs.max())), w - 1)
        miny = max(int(np.floor(ys.min())), 0); maxy = min(int(np.ceil(ys.max())), h - 1)
        if maxx < minx or maxy < miny:
            continue
        x0, y0 = xs[0], ys[0]; x1, y1 = xs[1], ys[1]; x2, y2 = xs[2], ys[2]
        den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if abs(den) < 1e-9:
            continue
        yy, xx = np.mgrid[miny:maxy + 1, minx:maxx + 1]
        a = ((y1 - y2) * (xx - x2) + (x2 - x1) * (yy - y2)) / den
        b = ((y2 - y0) * (xx - x2) + (x0 - x2) * (yy - y2)) / den
        g = 1 - a - b
        m = (a >= -0.001) & (b >= -0.001) & (g >= -0.001)
        if not m.any():
            continue
        zz = a * z[0] + b * z[1] + g * z[2]
        sub_z = zbuf[miny:maxy + 1, minx:maxx + 1]
        upd = m & (zz > sub_z)
        if not upd.any():
            continue
        ll = a * lv[0] + b * lv[1] + g * lv[2]
        nn = a[..., None] * nv[0] + b[..., None] * nv[1] + g[..., None] * nv[2]
        sub_z[upd] = zz[upd]
        litbuf[miny:maxy + 1, minx:maxx + 1][upd] = ll[upd]
        cover[miny:maxy + 1, minx:maxx + 1][upd] = True
        nbuf[miny:maxy + 1, minx:maxx + 1][upd] = nn[upd]
    return litbuf, cover, zbuf, nbuf

# Edge extraction for the outline / toon styles, at supersample resolution.
def _edges(cover, zbuf, nbuf, crease_cos, crease_z):
    H, W = cover.shape
    sil = np.zeros_like(cover)
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        sh = np.zeros_like(cover)
        ys = slice(max(dy, 0), H + min(dy, 0)); yd = slice(max(-dy, 0), H + min(-dy, 0))
        xs = slice(max(dx, 0), W + min(dx, 0)); xd = slice(max(-dx, 0), W + min(-dx, 0))
        sh[yd, xd] = cover[ys, xs]
        sil |= cover & (~sh)                           # silhouette: cover next to paper
    zrange = (zbuf[cover].max() - zbuf[cover].min()) if cover.any() else 1.0
    crease = np.zeros_like(cover)
    for dy, dx in ((1, 0), (0, 1), (1, 1), (1, -1)):   # interior creases
        ys = slice(max(dy, 0), H + min(dy, 0)); yd = slice(max(-dy, 0), H + min(-dy, 0))
        xs = slice(max(dx, 0), W + min(dx, 0)); xd = slice(max(-dx, 0), W + min(-dx, 0))
        both = np.zeros_like(cover); both[yd, xd] = cover[ys, xs]; both &= cover
        nd = np.ones((H, W), np.float32)
        nd[yd, xd] = np.sum(nbuf[yd, xd] * nbuf[ys, xs], axis=2)
        zd = np.zeros((H, W), np.float32)
        zd[yd, xd] = np.abs(zbuf[yd, xd] - zbuf[ys, xs])
        crease |= both & ((nd < crease_cos) | (zd > crease_z * zrange))
    return sil, crease

def _down_any(mask, SS):
    return mask.reshape(LCD_H, SS, LCD_W, SS).any(axis=(1, 3))

def _dilate1(m):
    d = m.copy()
    d[1:, :] |= m[:-1, :]; d[:-1, :] |= m[1:, :]
    d[:, 1:] |= m[:, :-1]; d[:, :-1] |= m[:, 1:]
    return d

def _outline(cover):
    """1px boundary of a footprint, including interior holes (so a '0' or '8'
    reads as a hollow outline, not a blob)."""
    H, W = cover.shape
    out = np.zeros_like(cover)
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        sh = np.zeros_like(cover)
        ys = slice(max(dy, 0), H + min(dy, 0)); yd = slice(max(-dy, 0), H + min(-dy, 0))
        xs = slice(max(dx, 0), W + min(dx, 0)); xd = slice(max(-dx, 0), W + min(-dx, 0))
        sh[yd, xd] = cover[ys, xs]
        out |= cover & (~sh)
    return out

def on_gradient(bits, cover, bg_bits):
    """Composite an element over the gradient: the element stays opaque within
    its footprint, the gradient fills outside, and a 1px halo around the element
    is cleared to white so it reads cleanly off the dithered backdrop."""
    if bg_bits is None:
        return bits
    out = bits | (bg_bits & ~cover)
    ring = _dilate1(cover) & ~cover        # the white halo
    return out & ~ring

def _dither_ink(ink_hi, cover):
    """Downsample a supersampled ink field (0..1) + coverage, then dither."""
    ink = np.asarray(Image.fromarray((np.clip(ink_hi, 0, 1) * 255).astype(np.uint8))
                     .resize((LCD_W, LCD_H), Image.LANCZOS), np.float32) / 255.0
    cov = np.asarray(Image.fromarray((cover * 255).astype(np.uint8))
                     .resize((LCD_W, LCD_H), Image.LANCZOS), np.float32) / 255.0
    gray = 1.0 - ink * cov
    return dither(gray) == 0           # True = lit (ink)

def _fill_solid(litbuf, cover):
    """Solid filled body: bright areas still ~INK_LIT, shadow up to INK_DARK."""
    full = AMBIENT + (1.0 - AMBIENT) * litbuf
    ink = INK_LIT + (INK_DARK - INK_LIT) * (1.0 - full)
    return _dither_ink(ink, cover)

def _fill_shadow(litbuf, cover, gain, floor):
    """Lit body: lit (front-top) faces stay clean paper; only the shadowed
    side picks up ink, so the icon reads as lit from the front/top."""
    ink = np.clip((1.0 - litbuf - floor) / max(1e-3, (1.0 - floor)), 0.0, 1.0) * gain
    return _dither_ink(ink, cover)

def _stipple(mask, density):
    """Thin a 48x32 bool mask to ~density coverage with an ordered pattern, so
    toon crease lines read lighter than the solid silhouette."""
    if density >= 0.999:
        return mask
    h, w = mask.shape
    bay = np.tile(BAYER8, (h // 8 + 1, w // 8 + 1))[:h, :w]
    return mask & (bay < density)

def build_bg_gradient(frames, bg_ink, invert=False):
    """A static dithered vertical gradient from the BIOS background's luminance
    profile, to sit the icons on (like the menu's blue backdrop). None disables."""
    if bg_ink <= 0 or not frames:
        return None
    im = Image.open(frames[len(frames) // 2]).convert('RGB')
    a = np.asarray(im, np.float32)
    lum = 0.299 * a[..., 0] + 0.587 * a[..., 1] + 0.114 * a[..., 2]
    prof = lum.mean(axis=1)                                     # top -> bottom
    prof = np.interp(np.linspace(0, len(prof) - 1, LCD_H), np.arange(len(prof)), prof)
    rng = prof.max() - prof.min()
    prof = (prof - prof.min()) / (rng if rng > 1e-6 else 1.0)   # 0..1, 1 = bright
    dens = (prof if invert else (1.0 - prof)) * bg_ink          # darker scene -> more ink
    field = np.repeat(dens[:, None], LCD_W, axis=1)
    bay = np.tile(BAYER8, (LCD_H // 8 + 1, LCD_W // 8 + 1))[:LCD_H, :LCD_W]
    return field > bay

def spin_mesh(Vc, F, Vn, n, SS, tilt, fill, yaw0, wag, style, crease_cos, crease_z,
              crease_density=0.45, shadow_gain=0.72, lit_floor=0.35, bg_bits=None, dark=None):
    """Render a normalised mesh through the wag loop. style: lit | fill | outline |
    toon | outfill. Returns a list of (content_bits, cover): the bare lit shape and
    its footprint, with NO gradient - the runtime composites content over the fixed
    gradient so only the content moves during a slide. bg_bits is ignored (kept for
    signature compatibility)."""
    out = []
    for k in range(n):
        yaw = yaw0 + wag * np.sin(2.0 * np.pi * k / n)   # gentle back-and-forth wag
        litbuf, cover, zbuf, nbuf = render_model(Vc, F, Vn, SS, yaw, tilt, fill, dark)
        if style == 'fill':
            lit = _fill_solid(litbuf, cover)
        else:
            sil, crease = _edges(cover, zbuf, nbuf, crease_cos, crease_z)
            sil_d = _down_any(sil, SS)
            crease_light = _stipple(_down_any(crease, SS), crease_density) & ~sil_d
            if style == 'outline':
                lit = sil_d
            elif style == 'toon':
                # solid silhouette; interior creases stippled so they read lighter
                lit = sil_d | crease_light
            elif style == 'lit':
                # lit from the front/top: clean lit face, shadowed underside,
                # a crisp silhouette and light interior creases
                lit = sil_d | _fill_shadow(litbuf, cover, shadow_gain, lit_floor) | crease_light
            else:  # outfill: solid dithered fill under a solid outline
                lit = _fill_solid(litbuf, cover) | sil_d
        out.append((lit.astype(np.uint8), _down_any(cover, SS).astype(np.uint8)))
    return out

def model_spin(path, *args, **kw):
    """Load an OBJ, normalise it, and run spin_mesh. Returns None if empty."""
    V, F = load_obj(path)
    if len(V) == 0 or len(F) == 0:
        return None
    c = (V.max(0) + V.min(0)) / 2.0
    Vc = (V - c)
    r = np.abs(Vc).max() or 1.0
    Vc = Vc / r
    Vn = vertex_normals(V, F)
    dark = DARK.get(os.path.basename(path)[:-4])
    return spin_mesh(Vc, F, Vn, *args, dark=dark_faces(path, dark) if dark else None, **kw)

# ---------------------------------------------------------------------------
#  The boot / idle swirl logo: the BIOS "Dreamcast" header swirl, lifted into a
#  rounded 3D ribbon (a dome over the swirl shape) so it renders through the
#  same lit pipeline as the icons.
# ---------------------------------------------------------------------------
def find_swirl_texture(decomp):
    """The 128x32 header-logo texture whose left columns hold the orange swirl."""
    best, best_n = None, -1
    for p in glob.glob(os.path.join(decomp, 'textures', '*gbix114*.png')):
        a = np.asarray(Image.open(p).convert('RGBA'), np.float32)
        if a.shape[1] < 30:
            continue
        left = a[:, :30, :]
        n = int(((left[..., 3] > 80) & (left[..., 0] > 120) &
                 (left[..., 0] - left[..., 2] > 40)).sum())
        if n > best_n:
            best_n, best = n, p
    return best if best_n > 20 else None

def swirl_flat_frames(texpath, bg_bits, n, fill, thin, rock_deg, ss=8):
    """The swirl drawn flat and clean (a spiral is a tangle in 3D at 48x32), with
    a gentle in-plane rock. `thin` erosion steps keep it light; it sits opaque on
    the gradient. Returns a list of `lit` bitmaps, or None."""
    try:
        from scipy import ndimage
        erode = lambda b: ndimage.binary_erosion(b)
    except Exception:
        def erode(b):  # 4-neighbour erosion fallback, no scipy
            e = b.copy()
            e[1:, :] &= b[:-1, :]; e[:-1, :] &= b[1:, :]
            e[:, 1:] &= b[:, :-1]; e[:, :-1] &= b[:, 1:]
            return e
    a = np.asarray(Image.open(texpath).convert('RGBA'), np.float32)
    left = a[:, :30, :]
    mask = (left[..., 3] > 80) & (left[..., 0] > 120) & (left[..., 0] - left[..., 2] > 40)
    if mask.sum() < 20:
        return None
    ys, xs = np.where(mask)
    sub = mask[ys.min():ys.max() + 1, xs.min():xs.max() + 1].astype(np.float32)
    H0, W0 = sub.shape
    cw, ch = LCD_W * ss, LCD_H * ss
    tw = int(LCD_W * fill * ss); th = int(tw * H0 / W0)
    if th > int(LCD_H * fill * ss):
        th = int(LCD_H * fill * ss); tw = int(th * W0 / H0)
    himask = Image.fromarray((sub * 255).astype(np.uint8)).resize((tw, th), Image.LANCZOS)
    base = Image.new('L', (cw, ch), 0)
    base.paste(himask, ((cw - tw) // 2, (ch - th) // 2))
    out = []
    for k in range(n):
        ang = rock_deg * np.sin(2.0 * np.pi * k / n)
        r = base.rotate(ang, resample=Image.BILINEAR, center=(cw // 2, ch // 2))
        small = np.asarray(r.resize((LCD_W, LCD_H), Image.LANCZOS), np.float32) / 255.0
        b = small > 0.45
        for _ in range(int(thin)):
            b = erode(b)
        b = b.astype(np.uint8)
        out.append((b, b))                   # content + cover (swirl is its own footprint)
    return out

def render_cell(Vc, F, Vn, W, H, yaw, tilt=0.14, fill=0.95, ss=6,
                shadow_gain=0.72, lit_floor=0.35):
    """Lit render of a normalised mesh into a W x H cell. Returns (bits, cover),
    bits with 1 = ink. Used for the big 3D digit sprites."""
    cy, sy = np.cos(yaw), np.sin(yaw); cx, sx = np.cos(tilt), np.sin(tilt)
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]], np.float32)
    Rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]], np.float32)
    R = Rx @ Ry; Vr = Vc @ R.T; Nr = Vn @ R.T
    lit_v = np.clip(Nr @ LIGHT, 0.0, 1.0)
    w, h = W * ss, H * ss
    litbuf = np.zeros((h, w), np.float32); cover = np.zeros((h, w), bool)
    zb = np.full((h, w), -1e9, np.float32); nb = np.zeros((h, w, 3), np.float32)
    scale = fill * min(w, h) / 2.0; xa = Vr[:, 0] * scale + w / 2.0; ya = -Vr[:, 1] * scale + h / 2.0
    for tri in F:
        xs = xa[tri]; ys = ya[tri]; z = Vr[tri, 2]; lv = lit_v[tri]; nv = Nr[tri]
        mnx = max(int(xs.min()), 0); mxx = min(int(xs.max()) + 1, w - 1)
        mny = max(int(ys.min()), 0); mxy = min(int(ys.max()) + 1, h - 1)
        if mxx < mnx or mxy < mny: continue
        x0, y0, x1, y1, x2, y2 = xs[0], ys[0], xs[1], ys[1], xs[2], ys[2]
        den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if abs(den) < 1e-9: continue
        yy, xx = np.mgrid[mny:mxy + 1, mnx:mxx + 1]
        a = ((y1 - y2) * (xx - x2) + (x2 - x1) * (yy - y2)) / den
        b = ((y2 - y0) * (xx - x2) + (x0 - x2) * (yy - y2)) / den
        g = 1 - a - b; mm = (a >= -.001) & (b >= -.001) & (g >= -.001)
        if not mm.any(): continue
        zz = a * z[0] + b * z[1] + g * z[2]; sz = zb[mny:mxy + 1, mnx:mxx + 1]; upd = mm & (zz > sz)
        if not upd.any(): continue
        ll = a * lv[0] + b * lv[1] + g * lv[2]; nn = a[..., None] * nv[0] + b[..., None] * nv[1] + g[..., None] * nv[2]
        sz[upd] = zz[upd]; litbuf[mny:mxy + 1, mnx:mxx + 1][upd] = ll[upd]
        cover[mny:mxy + 1, mnx:mxx + 1][upd] = True; nb[mny:mxy + 1, mnx:mxx + 1][upd] = nn[upd]
    sil, cr = _edges(cover, zb, nb, 0.55, 0.06)
    da = lambda m: m.reshape(H, ss, W, ss).any(axis=(1, 3))
    sil_d = da(sil); cr_d = da(cr); cov_d = da(cover)
    ink = np.clip((1.0 - litbuf - lit_floor) / max(1e-3, 1.0 - lit_floor), 0, 1) * shadow_gain
    inkL = np.asarray(Image.fromarray((ink * 255).astype(np.uint8)).resize((W, H), Image.LANCZOS), np.float32) / 255
    covL = np.asarray(Image.fromarray((cover * 255).astype(np.uint8)).resize((W, H), Image.LANCZOS), np.float32) / 255
    fillb = dither(1.0 - inkL * covL) == 0
    bits = sil_d | fillb | (_stipple(cr_d, 0.45) & ~sil_d)
    return bits, cov_d

def bake_digits(decomp, n, dw, dh, yaw0, wag):
    """10 digit sprites (models 21..30) at dw x dh, n wag frames each.
    Returns an array [10][n][dh][dw] of 0/1, with a matching coverage array."""
    out = np.zeros((10, n, dh, dw), np.uint8)
    cov = np.zeros((10, n, dh, dw), np.uint8)
    for d in range(10):
        V, F = load_obj(os.path.join(decomp, 'models', 'model%02d.obj' % (21 + d)))
        c = (V.max(0) + V.min(0)) / 2.0; Vc = (V - c) / (np.abs(V - c).max() or 1.0); Vn = vertex_normals(V, F)
        for k in range(n):
            yaw = yaw0 + wag * np.sin(2.0 * np.pi * k / n)
            _, cv = render_cell(Vc, F, Vn, dw, dh, yaw)
            out[d, k] = _outline(cv).astype(np.uint8)   # hollow 1px-border digit
            cov[d, k] = cv.astype(np.uint8)             # footprint, for the halo
    return out, cov

def wag_poses(n):
    """The wag passes most angles twice (there and back). Returns (pose, keep): pose[k] is the
    picture frame k shows, keep the frames that have a picture of their own."""
    seen, pose, keep = {}, [], []
    for k in range(n):
        key = round(float(np.sin(2.0 * np.pi * k / n)), 6) + 0.0
        if key not in seen:
            seen[key] = len(keep); keep.append(k)
        pose.append(seen[key])
    return pose, keep

def emit_digits(path, big, big_cov, small, small_cov):
    """[digit][pose][row], one word a row: bit x is the pixel in column x."""
    n = big.shape[1]
    pose, keep = wag_poses(n)
    def arr(name, ctype, a):
        h, w = a.shape[2:]
        s = ['static const %s %s[10][VMU_DIGIT_POSES][%d] = {' % (ctype, name, h)]
        for d in range(10):
            s.append('    { /* %d */' % d)
            for k in keep:
                s.append('        {' + ', '.join('0x%x' % sum(int(a[d, k, y, x]) << x for x in range(w)) for y in range(h)) + '},')
            s.append('    },')
        s.append('};')
        return '\n'.join(s)
    hb, wb = big.shape[2:]; hs, ws = small.shape[2:]
    with open(path, 'w') as f:
        f.write('#ifndef OPENMENU_VMU_DIGITS_H\n#define OPENMENU_VMU_DIGITS_H\n')
        f.write('/* Generated by tools/vmu-icons/gen_vmu_icons.py - do not edit by hand. */\n')
        f.write('#include <stdint.h>\n\n')
        f.write('#define VMU_DIGIT_FRAMES %d\n#define VMU_DIGIT_POSES %d\n' % (n, len(keep)))
        f.write('#define VMU_DIGIT_BIG_W %d\n#define VMU_DIGIT_BIG_H %d\n' % (wb, hb))
        f.write('#define VMU_DIGIT_SMALL_W %d\n#define VMU_DIGIT_SMALL_H %d\n\n' % (ws, hs))
        f.write('/* the picture frame k of the wag shows (it passes most angles twice) */\n')
        f.write('static const uint8_t vmu_digit_pose[VMU_DIGIT_FRAMES] = {%s};\n' % ', '.join(map(str, pose)))
        f.write('/* [digit][pose][row], bit x = column x, 1 = ink; the _cov arrays mark the glyph footprint\n'
                ' * so it can occlude the gradient when blitted. */\n')
        f.write(arr('vmu_digit_big', 'uint32_t', big) + '\n')
        f.write(arr('vmu_digit_big_cov', 'uint32_t', big_cov) + '\n')
        f.write(arr('vmu_digit_small', 'uint16_t', small) + '\n')
        f.write(arr('vmu_digit_small_cov', 'uint16_t', small_cov) + '\n')
        f.write('\n#endif\n')

def build_idle(args, frames, bg_bits):
    """The base content shown when nothing is selected (and at boot), as a list of
    (content_bits, cover) composited over the fixed gradient by the runtime."""
    z = np.zeros((LCD_H, LCD_W), np.uint8)
    if args.idle == 'gradient':
        return [(z, z)]                      # no content: just the gradient
    if args.idle == 'waves':
        return [(b.astype(np.uint8), b.astype(np.uint8)) for b in
                build_waves(frames, args.wave_frames, args.wave_top, args.wave_lo, args.wave_hi)]
    # swirl
    tex = find_swirl_texture(args.decomp)
    if tex is None:
        print('  swirl texture not found; idle falls back to the plain gradient')
        return [(z, z)]
    swirl = swirl_flat_frames(tex, bg_bits, args.spin_frames, args.swirl_fill,
                              args.swirl_thin, args.swirl_rock)
    if swirl is None:
        print('  swirl not found in texture; idle falls back to the plain gradient')
        return [(z, z)]
    return swirl

# The models the menu can show on the VMU: the main menu's icons, the Settings rows' (digits
# included; their clock, 45, is shown as the alarm clock, 3), the File screen's cards and empty socket. The rest would only make the program bigger.
USED = [1, 2, 3, 4, 5, 16, 17] + list(range(21, 31)) + [43, 44, 46, 61] + list(range(62, 70))
# openMenu's own models (bios_models.h, BMODEL_BASE + n), as bios_engine/tools/bmodel_obj writes them
BUILTIN = {0x100: 'phone', 0x101: 'globe', 0x102: 'case_white', 0x105: 'podium'}
# their materials that are drawn dark: the land of the globe, the picture on the case
DARK = {'globe': ['mat1'], 'case_white': ['front_art']}

# ===========================================================================
#  C emitters
# ===========================================================================
def c_array_192(lit):
    return ', '.join('0x%02x' % b for b in pack_lcd(lit))

def emit_waves(path, idle):
    """idle: list of (content_bits, cover). Emits the base content and its cover
    (vmu_waves / vmu_waves_cov) packed; the runtime composites it on the gradient."""
    n = len(idle)
    with open(path, 'w') as f:
        f.write('#ifndef OPENMENU_VMU_WAVES_H\n#define OPENMENU_VMU_WAVES_H\n')
        f.write('/* Generated by tools/vmu-icons/gen_vmu_icons.py - do not edit by hand. */\n')
        f.write('#include <stdint.h>\n\n')
        f.write('#define VMU_WAVES_FRAMES %d\n\n' % n)
        f.write('static const uint8_t vmu_waves[VMU_WAVES_FRAMES][192] __attribute__((aligned(4))) = {\n')
        for bits, _ in idle:
            f.write('    { %s },\n' % c_array_192(bits))
        f.write('};\n')
        f.write('static const uint8_t vmu_waves_cov[VMU_WAVES_FRAMES][192] __attribute__((aligned(4))) = {\n')
        for _, cov in idle:
            f.write('    { %s },\n' % c_array_192(cov))
        f.write('};\n\n#endif\n')

def emit_gradient(path, bg_bits):
    """The background gradient as an UNPACKED 32x48 bitmap (1 = ink/lit), shared
    with the Dreamcast Now! screen so its stat cards sit on the same backdrop."""
    g = bg_bits if bg_bits is not None else np.zeros((LCD_H, LCD_W), bool)
    with open(path, 'w') as f:
        f.write('#ifndef OPENMENU_VMU_GRADIENT_H\n#define OPENMENU_VMU_GRADIENT_H\n')
        f.write('/* Generated by tools/vmu-icons/gen_vmu_icons.py - do not edit by hand. */\n')
        f.write('#include <stdint.h>\n\n')
        f.write('/* vmu_gradient[y][x] = 1 where the backdrop has a lit (dark) pixel. */\n')
        f.write('static const uint8_t vmu_gradient[%d][%d] = {\n' % (LCD_H, LCD_W))
        for y in range(LCD_H):
            f.write('    {' + ','.join('%d' % int(g[y, x]) for x in range(LCD_W)) + '},\n')
        f.write('};\n\n#endif\n')

def emit_icons(path, models, spin_frames):
    """models: sorted list of (model_index, [frame,...]). Frames of the same angle are stored once."""
    pose, keep = wag_poses(spin_frames)
    with open(path, 'w') as f:
        f.write('#ifndef OPENMENU_VMU_ICONS_H\n#define OPENMENU_VMU_ICONS_H\n')
        f.write('/* Generated by tools/vmu-icons/gen_vmu_icons.py - do not edit by hand. */\n')
        f.write('#include <stdint.h>\n\n')
        f.write('#define VMU_ICON_FRAMES %d\n' % spin_frames)
        f.write('#define VMU_ICON_POSES  %d\n' % len(keep))
        f.write('#define VMU_ICON_COUNT  %d\n\n' % len(models))
        f.write('/* the picture frame k of the wag shows (it passes most angles twice) */\n')
        f.write('static const uint8_t vmu_icon_pose[VMU_ICON_FRAMES] = {%s};\n\n' % ', '.join(map(str, pose)))
        f.write('/* Model index for each slot (ROM models, 256 and up: BMODEL_* of bios_models.h), ascending (binary-searchable). */\n')
        f.write('static const uint16_t vmu_icon_model[VMU_ICON_COUNT] = {\n    ')
        f.write(', '.join(str(m) for m, _ in models))
        f.write('\n};\n\n')
        f.write('static const uint8_t vmu_icon_frames[VMU_ICON_COUNT][VMU_ICON_POSES][192] = {\n')
        for m, frs in models:
            f.write('    { /* model %d */\n' % m)
            for bits, _ in (frs[k] for k in keep):
                f.write('        { %s },\n' % c_array_192(bits))
            f.write('    },\n')
        f.write('};\n')
        f.write('static const uint8_t vmu_icon_cov[VMU_ICON_COUNT][VMU_ICON_POSES][192] = {\n')
        for m, frs in models:
            f.write('    {\n')
            for _, cov in (frs[k] for k in keep):
                f.write('        { %s },\n' % c_array_192(cov))
            f.write('    },\n')
        f.write('};\n\n')
        f.write('/* slot for a model index, or -1 if this model has no baked icon. */\n')
        f.write('static inline int vmu_icon_slot(int model) {\n')
        f.write('    int lo = 0, hi = VMU_ICON_COUNT - 1;\n')
        f.write('    while (lo <= hi) {\n')
        f.write('        int mid = (lo + hi) / 2;\n')
        f.write('        if (vmu_icon_model[mid] == model) return mid;\n')
        f.write('        if (vmu_icon_model[mid] < model) lo = mid + 1; else hi = mid - 1;\n')
        f.write('    }\n    return -1;\n}\n\n#endif\n')

# ---- preview sheets (optional) -------------------------------------------
def save_preview_strip(frames, path, scale=5):
    bg = np.array([170, 204, 153], np.uint8); ink = np.array([30, 43, 28], np.uint8)
    cells = []
    for lit in frames:
        rgb = np.where(lit[..., None] == 1, ink, bg).astype(np.uint8)
        cells.append(Image.fromarray(rgb).resize((LCD_W * scale, LCD_H * scale), Image.NEAREST))
    gap = 6
    W = sum(c.width for c in cells) + gap * (len(cells) - 1)
    strip = Image.new('RGB', (W, cells[0].height), (245, 245, 245))
    x = 0
    for c in cells:
        strip.paste(c, (x, 0)); x += c.width + gap
    strip.save(path)

def save_preview_gif(frames, path, ms=160, scale=6):
    bg = np.array([170, 204, 153], np.uint8); ink = np.array([30, 43, 28], np.uint8)
    ims = []
    for lit in frames:
        rgb = np.where(lit[..., None] == 1, ink, bg).astype(np.uint8)
        ims.append(Image.fromarray(rgb).resize((LCD_W * scale, LCD_H * scale), Image.NEAREST))
    ims[0].save(path, save_all=True, append_images=ims[1:], duration=ms, loop=0)

# ===========================================================================
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--decomp', required=True, help='path to dc_boot_decomp')
    ap.add_argument('--out', required=True, help='dir for the generated .h files')
    ap.add_argument('--preview', default=None, help='dir for PNG/GIF previews')
    ap.add_argument('--wave-frames', type=int, default=24)
    ap.add_argument('--spin-frames', type=int, default=12,
                    help='frames in the icon wag loop')
    ap.add_argument('--wave-top', type=float, default=0.50,
                    help='top of the water-pool crop as a fraction of frame height')
    ap.add_argument('--wave-lo', type=float, default=8.0)
    ap.add_argument('--wave-hi', type=float, default=92.0)
    ap.add_argument('--tilt', type=float, default=0.16, help='icon down-tilt (radians)')
    ap.add_argument('--yaw0', type=float, default=0.0,
                    help='base yaw of the icon (degrees); 0 = faces front, wag swings equally each way')
    ap.add_argument('--wag-deg', type=float, default=16.0,
                    help='amplitude of the back-and-forth wag each side of centre (degrees)')
    ap.add_argument('--fill', type=float, default=0.82, help='icon size as fraction of panel')
    ap.add_argument('--style', choices=['lit', 'fill', 'outline', 'toon', 'outfill'], default='lit',
                    help='icon look: lit (front-top shaded body + silhouette + light creases), '
                         'fill (dithered solid), outline (silhouette), '
                         'toon (silhouette + interior crease lines), outfill (solid fill + outline)')
    ap.add_argument('--shadow-gain', type=float, default=0.72,
                    help='lit: how dark the shadowed side gets, 0..1')
    ap.add_argument('--lit-floor', type=float, default=0.35,
                    help='lit: diffuse below this starts taking shadow ink (higher = larger clean lit area)')
    ap.add_argument('--bg-ink', type=float, default=0.30,
                    help='peak dither density of the background gradient behind icons, 0..1 (0 = none)')
    ap.add_argument('--bg-invert', action='store_true',
                    help='flip the gradient (dense at top instead of bottom)')
    ap.add_argument('--idle', choices=['swirl', 'gradient', 'waves'], default='swirl',
                    help='the base screen when nothing is selected (and at boot): '
                         'swirl (the Dreamcast swirl logo, lit + wag), gradient (the plain '
                         'background gradient, static) or waves (the animated water)')
    ap.add_argument('--swirl-fill', type=float, default=0.95, help='swirl size (fraction of panel)')
    ap.add_argument('--swirl-thin', type=int, default=0,
                    help='erosion steps to lighten the swirl stroke (0 = full solid black)')
    ap.add_argument('--swirl-rock', type=float, default=14.0,
                    help='gentle in-plane rock of the swirl, degrees each way (0 = static)')
    ap.add_argument('--crease-cos', type=float, default=0.55,
                    help='toon: adjacent-normal dot below this draws a crease line (lower = fewer lines)')
    ap.add_argument('--crease-z', type=float, default=0.06,
                    help='toon: relative depth jump that draws a crease line')
    ap.add_argument('--crease-density', type=float, default=0.45,
                    help='toon: stipple density of interior crease lines, 0..1 '
                         '(lower = lighter/sparser; 1 = solid like the silhouette)')
    ap.add_argument('--ss', type=int, default=8, help='icon supersample factor')
    ap.add_argument('--only', default=None,
                    help='comma list of ROM model numbers to bake, or "all" (default: the ones the menu shows)')
    ap.add_argument('--builtin', default=None,
                    help="folder with openMenu's own models as OBJ (bios_engine/tools/bmodel_obj writes them)")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    if args.preview:
        os.makedirs(args.preview, exist_ok=True)

    # --- waves ---
    mp4 = os.path.join(args.decomp, 'background', 'preview_20s.mp4')
    if not os.path.exists(mp4):
        sys.exit('missing %s' % mp4)
    frames = extract_mp4_frames(mp4, os.path.join(args.decomp, 'background', '_frames'))
    bg_bits = build_bg_gradient(frames, args.bg_ink, args.bg_invert)
    print('background gradient: %s' % ('off' if bg_bits is None else 'peak ink %.2f' % args.bg_ink))

    # --- idle / boot screen (emitted as vmu_waves: the runtime shows it when
    #     nothing is selected and at boot) ---
    idle = build_idle(args, frames, bg_bits)
    emit_waves(os.path.join(args.out, 'openmenu_vmu_waves.h'), idle)
    emit_gradient(os.path.join(args.out, 'openmenu_vmu_gradient.h'), bg_bits)
    print('idle (%s): %d frame(s)' % (args.idle, len(idle)))

    # --- 3D digit sprites for the Dreamcast Now! stat cards ---
    big, big_cov = bake_digits(args.decomp, args.spin_frames, 22, 30,
                               np.radians(args.yaw0), np.radians(args.wag_deg))
    small, small_cov = bake_digits(args.decomp, args.spin_frames, 14, 26,
                                   np.radians(args.yaw0), np.radians(args.wag_deg))
    emit_digits(os.path.join(args.out, 'openmenu_vmu_digits.h'), big, big_cov, small, small_cov)
    print('digits: 10 x %d frames (big 22x30, small 14x26)' % args.spin_frames)
    if args.preview:
        save_preview_strip([b for b,_ in idle], os.path.join(args.preview, "idle_strip.png"))
        save_preview_gif([b for b,_ in idle], os.path.join(args.preview, "idle.gif"))

    # --- icons ---
    want = set(USED)
    if args.only == 'all':
        want = None
    elif args.only:
        want = set(int(x) for x in args.only.split(','))
    if args.builtin is None:
        print('  no --builtin folder: the globe, phone, podium and case rows show the swirl')
    model_files = sorted(glob.glob(os.path.join(args.decomp, 'models', 'model*.obj')),
                         key=lambda p: int(re.search(r'(\d+)', os.path.basename(p)).group(1)))
    jobs = [(int(re.search(r'(\d+)', os.path.basename(p)).group(1)), p) for p in model_files]
    if args.builtin:
        jobs += [(num, os.path.join(args.builtin, name + '.obj')) for num, name in BUILTIN.items()]
    models = []
    for num, p in jobs:
        if num < 0x100 and want is not None and num not in want:
            continue
        spin = model_spin(p, args.spin_frames, args.ss, args.tilt, args.fill,
                          np.radians(args.yaw0), np.radians(args.wag_deg),
                          args.style, args.crease_cos, args.crease_z, args.crease_density,
                          args.shadow_gain, args.lit_floor, bg_bits)
        if spin is None:
            print('  skip model %d (empty)' % num); continue
        models.append((num, spin))
    models.sort(key=lambda t: t[0])
    emit_icons(os.path.join(args.out, 'openmenu_vmu_icons.h'), models, args.spin_frames)
    print('icons: %d models x %d frames' % (len(models), args.spin_frames))
    if args.preview:
        # first frame of each model, in a grid
        firsts = [frs[0][0] for _, frs in models]
        save_preview_strip(firsts, os.path.join(args.preview, 'icons_first.png'), scale=4)

if __name__ == '__main__':
    main()
