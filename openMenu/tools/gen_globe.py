#!/usr/bin/env python3
"""Makes openMenu/src/openmenu/src/globe_data.inc: the Internet screen's globe (globe.c).

  gen_globe.py countries-50m.json codes.json [zoneinfo folder] > globe_data.inc

countries-50m.json: npm package world-atlas 2.0.2 (Natural Earth, public domain). codes.json: npm package i18n-iso-countries 7.14.0 (the
countries' numbers and letters). zoneinfo: the time zone database (public domain), for each zone's city. Needs numpy, scipy, cairocffi.

The ball is an icosahedron with every side cut into 16: 320 flat faces. The picture is not a map: every pair of the icosahedron's 20 sides has
a square of 128 texels, painted for exactly those faces, so nothing is bent at the poles. Land is one green with a rounded edge, lit from the
upper left; the sea is one blue.
"""
import json, math, os, sys
import numpy as np
import cairocffi as C
from scipy import ndimage as N

topo = json.load(open(sys.argv[1]))
codes = {c[2]: c[0] for c in json.load(open(sys.argv[2]))}
ZI = sys.argv[3] if len(sys.argv) > 3 else '/usr/share/zoneinfo'

# ---- the map
sx, sy = topo['transform']['scale']
tx, ty = topo['transform']['translate']
arcs = []
for a in topo['arcs']:
    x = y = 0
    pts = []
    for dx, dy in a:
        x += dx
        y += dy
        pts.append((x * sx + tx, y * sy + ty))
    arcs.append(pts)


def ring(r):
    out = []
    for i in r:
        p = arcs[i] if i >= 0 else arcs[~i][::-1]
        out += p[1:] if out else p
    return out


lands = []  # (number, name, polygons)
for g in topo['objects']['countries']['geometries']:
    if not g.get('type'):
        continue
    polys = [g['arcs']] if g['type'] == 'Polygon' else g['arcs']
    lands.append((g.get('id'), g['properties']['name'], [[ring(r) for r in p] for p in polys]))


def unwrap(r, keep):
    u = [r[0]]
    for q in r[1:]:
        d = q[0] - u[-1][0]
        u.append((q[0] - (0 if keep or abs(d) <= 180 else 360 * round(d / 360)), q[1]))
    return u


W, H = 1024, 512
surf = C.ImageSurface(C.FORMAT_RGB24, 2 * W, 2 * H)
c = C.Context(surf)
c.scale(2 * W / 360, 2 * H / 180)
c.translate(180, 90)
c.scale(1, -1)
c.set_fill_rule(C.FILL_RULE_EVEN_ODD)
c.set_line_width(.35)
for num, name, polys in lands:
    ice = num in ('010', '304')
    for p in polys:
        if num == '242' and max(q[0] for q in p[0]) - min(q[0] for q in p[0]) > 300:
            continue
        keep = num == '010'
        c.new_path()
        for r in p:
            u = unwrap(r, keep)
            for off in (0,) if keep else (-360, 0, 360):
                c.move_to(u[0][0] + off, u[0][1])
                for q in u[1:]:
                    c.line_to(q[0] + off, q[1])
                c.close_path()
        c.set_source_rgb(1, 1 if ice else 0, 0)
        c.fill_preserve()
        c.stroke()
img = np.frombuffer(bytes(surf.get_data()), 'uint8').reshape(2 * H, 2 * W, 4)[::2, ::2]
land, ice = img[..., 2] > 127, img[..., 1] > 127
lat = 90 - (np.arange(H) + .5) * 180 / H
land[lat < -80] = ice[lat < -80] = True  # the map's edge


def smooth(m, r):  # as wide on the ball at every latitude
    m = N.gaussian_filter1d(m.astype(float), r, axis=0, mode='nearest')
    for y in range(H):
        m[y] = N.gaussian_filter1d(m[y], min(r / max(.06, math.cos(math.radians(lat[y]))), 40), mode='wrap')
    return m


def tidy(m, r, least):  # rounder coasts, without the smallest islands
    m = smooth(m, r) > .47
    l, n = N.label(m)
    k = np.bincount(l.ravel()) > least
    k[0] = False
    return k[l]


land = tidy(land, 2.6, 70)
ice = tidy(ice, 2.6, 70) & land
dist = np.clip(N.distance_transform_edt(np.pad(land, ((0, 0), (40, 40)), 'wrap'))[:, 40:-40] / 11, 0, 1)
hgt = smooth(np.sin(dist * np.pi / 2) * land, 2.2)
gy, gx = np.gradient(hgt)
shade = smooth(np.clip(1 + (gx + gy * 1.2) * 3.4, .70, 1.30), 1.2)
TOP = 1.1  # the corners' light goes up to this: it is in the picture already
base = np.where(ice[..., None], np.array([205., 212, 222]), np.array([34., 150, 84]))
rgb = np.where(land[..., None], base * shade[..., None], np.array([4., 16, 52]))
al = np.where(land, 1, smooth(np.roll(np.roll(land, 3, 0), 3, 1), 2.5) * .5)[..., None]
world = np.clip((np.array([24., 66, 172]) * (1 - al) + rgb * al) * TOP, 0, 255)


def look(la, lo):
    u, v = (lo + 180) / 360 * W - .5, np.clip((90 - la) / 180 * H - .5, 0, H - 1.001)
    i, j = np.floor(u).astype(int), v.astype(int)
    f, g = (u - i)[..., None], (v - j)[..., None]
    a = world[j, i % W] * (1 - f) + world[j, (i + 1) % W] * f
    b = world[j + 1, i % W] * (1 - f) + world[j + 1, (i + 1) % W] * f
    return a * (1 - g) + b * g


# ---- the ball
g = (1 + 5 ** .5) / 2
cor = [np.array(v) / math.sqrt(1 + g * g) for v in ((-1, g, 0), (1, g, 0), (-1, -g, 0), (1, -g, 0), (0, -1, g), (0, 1, g), (0, -1, -g),
                                                   (0, 1, -g), (g, 0, -1), (g, 0, 1), (-g, 0, -1), (-g, 0, 1))]
sides = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8),
         (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1)]
unit = lambda v: v / np.linalg.norm(v)
pairs, left = [], list(sides)
def pair_up(left):
    if not left:
        return []
    a = left[0]
    for b in left[1:]:
        m = set(a) & set(b)
        if len(m) == 2:
            rest = pair_up([s for s in left[1:] if s != b])
            if rest is not None:
                return [(a, b)] + rest
    return None
pairs = pair_up(left)
SQ, IN = 128, 122  # a square of the picture, and the part of it the faces take
tex = np.zeros((512, 512, 3))
tex[:] = np.array([24., 66, 172]) * TOP
verts, vid, faces = [], {}, []


def vertex(p):
    k = tuple(np.round(p, 6))
    if k not in vid:
        vid[k] = len(verts)
        verts.append(p)
    return vid[k]


def corners(A, B, D):
    """the sphere points of a side at (i, j), i + j <= 4: A at 0,0; B at 4,0; D at 0,4"""
    P = {(0, 0): A, (4, 0): B, (0, 4): D}
    mid = lambda a, b: unit(P[a] + P[b])
    P[2, 0], P[0, 2], P[2, 2] = mid((0, 0), (4, 0)), mid((0, 0), (0, 4)), mid((4, 0), (0, 4))
    for i in range(5):
        for j in range(5 - i):
            if (i, j) in P:
                continue
            for di, dj in ((1, 0), (0, 1), (1, -1)):
                a, b = (i - di, j - dj), (i + di, j + dj)
                if i % 2 == di % 2 and j % 2 == dj % 2 and a in P and b in P and a[0] % 2 == 0 and a[1] % 2 == 0:
                    P[i, j] = mid(a, b)
                    break
    return P


for n, (f1, f2) in enumerate(pairs):
    a = [v for v in f1 if v not in f2][0]
    k = f1.index(a)
    A, B, D = (cor[f1[(k + q) % 3]] for q in range(3))
    E_ = cor[[v for v in f2 if v not in f1][0]]
    ox, oy = (n % 4) * SQ, (n // 4) * SQ
    halves = (corners(A, B, D), corners(E_, D, B))
    yy, xx = np.mgrid[:SQ, :SQ]
    s, t = (xx + .5 - (SQ - IN) / 2) / IN * 4, (yy + .5 - (SQ - IN) / 2) / IN * 4
    pos = np.zeros((SQ, SQ, 3))
    for h, P in enumerate(halves):
        S, T = (s, t) if h == 0 else (4 - s, 4 - t)
        mine = (s + t <= 4) if h == 0 else (s + t > 4)
        ci = np.clip(np.floor(S), 0, 3)
        cj = np.clip(np.floor(T), 0, 3 - ci)
        cu = (S - ci + T - cj > 1) & (ci + cj <= 2)
        for i in range(4):
            for j in range(4 - i):
                for up in (0, 1):
                    q = ((i, j), (i + 1, j), (i, j + 1)) if not up else ((i + 1, j + 1), (i, j + 1), (i + 1, j))
                    if up and i + j > 2:
                        continue
                    uv = [(i_, j_) if h == 0 else (4 - i_, 4 - j_) for i_, j_ in q]
                    faces.append(([vertex(P[c_]) for c_ in q],
                                  [((ox + (SQ - IN) / 2 + u_ / 4 * IN) / 512, (oy + (SQ - IN) / 2 + v_ / 4 * IN) / 512) for u_, v_ in uv]))
                    # its texels, and on over the outer edges
                    fs, ft = S - i, T - j
                    m = (ci == i) & (cj == j) & (cu == up) & mine
                    if up:
                        l1, l2 = 1 - fs, 1 - ft
                    else:
                        l1, l2 = fs, ft
                    p = P[q[0]] + l1[..., None] * (P[q[1]] - P[q[0]]) + l2[..., None] * (P[q[2]] - P[q[0]])
                    pos[m] = p[m]
    pos /= np.linalg.norm(pos, axis=2, keepdims=True)
    # x to the right, y up, z towards the eye at longitude 0
    tex[oy:oy + SQ, ox:ox + SQ] = look(np.degrees(np.arcsin(np.clip(pos[..., 1], -1, 1))), np.degrees(np.arctan2(pos[..., 0], pos[..., 2])))
assert len(faces) == 320 and len(verts) == 162
for q, uv in faces:  # all the same way round, seen from outside
    a, b, d = (verts[i] for i in q)
    if np.dot(np.cross(b - a, d - a), a) < 0:
        q[1], q[2] = q[2], q[1]
        uv[1], uv[2] = uv[2], uv[1]

# ---- the picture as a VQ texture: 256 blocks of 2 x 2
blocks = tex.reshape(256, 2, 256, 2, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 12)
rs = np.random.RandomState(1)
book = np.unique(np.round(blocks), axis=0)
book = book[rs.choice(len(book), 256, replace=False)]


def nearest(b, k):
    out = np.zeros(len(b), int)
    kk = (k * k).sum(1)
    for i in range(0, len(b), 4096):
        out[i:i + 4096] = np.argmin(kk - 2 * b[i:i + 4096] @ k.T, 1)
    return out


for _ in range(25):
    idx = nearest(blocks, book)
    for k in range(256):
        m = idx == k
        book[k] = blocks[m].mean(0) if m.any() else blocks[rs.randint(len(blocks))]
idx = nearest(blocks, book).reshape(256, 256)
q = np.clip(np.round(book.reshape(256, 2, 2, 3) * np.array([31, 63, 31]) / 255), 0, (31, 63, 31)).astype(int)
c565 = q[..., 0] << 11 | q[..., 1] << 5 | q[..., 2]


def spread(v):
    return sum(((v >> b) & 1) << (2 * b) for b in range(8))


tw = np.zeros(65536, int)
for y in range(256):
    for x in range(256):
        tw[spread(y) | spread(x) << 1] = idx[y, x]

# ---- the places
P = print
rows = lambda v, n: ',\n    '.join(', '.join(map(str, v[i:i + n])) for i in range(0, len(v), n))
P('/* Made by openMenu/tools/gen_globe.py: do not edit. Coasts: Natural Earth; time zones: the tz database (both public domain). */')
P('static const short globe_vertex[%d][3] = { /* 16384 = the radius */\n    %s};' % (len(verts), rows(['{%d, %d, %d}' % tuple(np.round(v * 16384)) for v in verts], 6)))
P('static const struct {\n    unsigned char v[3];\n    short uv[3][2]; /* 1/8 texel */\n} globe_face[%d] = {\n    %s};' % (len(faces), rows(
    ['{{%d, %d, %d}, {%s}}' % (*q_, ', '.join('{%d, %d}' % (round(u * 4096), round(v * 4096)) for u, v in uv)) for q_, uv in faces], 2)))
order = [c565[k, y, x] for k in range(256) for x in (0, 1) for y in (0, 1)]
P('static const unsigned short globe_book[1024] = {\n    %s};' % rows(['0x%04X' % v for v in order], 16))
P('static const unsigned char globe_index[65536] = {\n    %s};' % rows(tw.tolist(), 40))


def middle(polys):
    def area(r):
        return abs(sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(r, r[1:]))) * math.cos(math.radians(sum(q_[1] for q_ in r) / len(r)))
    r = max((unwrap(p_[0], False) for p_ in polys), key=area)
    xs, ys = [q_[0] for q_ in r], [q_[1] for q_ in r]
    k = 200 / max(max(xs) - min(xs), max(ys) - min(ys), 1e-3)
    s_ = C.ImageSurface(C.FORMAT_A8, 208, 208)
    c_ = C.Context(s_)
    c_.translate(4, 4)
    c_.scale(k, k)
    c_.translate(-min(xs), -min(ys))
    c_.move_to(*r[0])
    for q_ in r[1:]:
        c_.line_to(*q_)
    c_.fill()
    m = np.frombuffer(bytes(s_.get_data()), 'uint8').reshape(208, s_.get_stride())[:, :208] > 127
    d = N.distance_transform_edt(m)
    yy, xx = np.nonzero(m)
    cy, cx = yy.mean(), xx.mean()
    y, x = np.mgrid[:208, :208]
    best = d - .12 * np.hypot(x - cx, y - cy)
    best[~m] = -1e9
    j, i = np.unravel_index(np.argmax(best), best.shape)
    lo = (i + .5 - 4) / k + min(xs)
    return (j + .5 - 4) / k + min(ys), (lo + 180) % 360 - 180, area(r)


places, big = [], []
short = {'United States of America': 'the USA', 'United Kingdom': 'the UK', 'Netherlands': 'the Netherlands', 'Dem. Rep. Congo': 'DR Congo', 'Philippines': 'the Philippines'}
for num, name, polys in lands:
    if num in codes and num != '010':
        la, lo, ar = middle(polys)
        if codes[num] == 'US':
            la, lo = 39.8, -98.6
        places.append((codes[num], la, lo, short.get(name, name).replace('ç', 'c').replace('ô', 'o').replace('é', 'e').encode('ascii', 'ignore').decode()[:19]))
        if ar > 60 and num != '304':
            big.append((num, polys))
places = sorted({p[0]: p for p in places}.values())
P('static const struct {\n    char code[2];\n    short lat, lon; /* 1/100 degree */\n    char name[20];\n} globe_country_at[%d] = {\n    %s};' % (len(places), rows(
    ['{{\'%s\', \'%s\'}, %d, %d, "%s"}' % (p[0][0], p[0][1], round(p[1] * 100), round(p[2] * 100), p[3]) for p in places], 3)))


def deg(s_):
    sg = -1 if s_[0] == '-' else 1
    s_ = s_[1:]
    n = 2 if len(s_) in (4, 6) else 3
    return sg * (int(s_[:n]) + int(s_[n:n + 2]) / 60)


zones = {}
for l in open(os.path.join(ZI, 'zone.tab')):
    if l[0] != '#':
        f = l.rstrip('\n').split('\t')
        k = max(f[1].rfind('+'), f[1].rfind('-'))
        zones[f[2]] = deg(f[1][:k]), deg(f[1][k:])
links = [l.split()[1:3] for l in open(os.path.join(ZI, 'tzdata.zi')) if l.startswith('L ')]
for _ in range(3):
    for to, frm in links:
        if to in zones and '/' in frm and not frm.startswith('Etc'):
            zones.setdefault(frm, zones[to])


def fnv(s_):
    h = 2166136261
    for ch in s_.encode():
        h = (h ^ ch) * 16777619 & 0xFFFFFFFF
    return h


zl = sorted((fnv(z), *p) for z, p in zones.items())
assert len({z[0] for z in zl}) == len(zl)
P('static const struct {\n    unsigned hash; /* FNV-1a of the zone\'s name; in this order */\n    short lat, lon;\n} globe_zone_at[%d] = {\n    %s};' % (len(zl), rows(
    ['{0x%08Xu, %d, %d}' % (z[0], round(z[1] * 100), round(z[2] * 100)) for z in zl], 4)))
# somewhere on land for those who say nothing: spread over the larger countries
spots = []
yy, xx = np.nonzero(land & ~ice)
inner = N.distance_transform_edt(land & ~ice)
while len(spots) < 96:
    k = rs.randint(len(yy))
    la = lat[yy[k]]
    lo = (xx[k] + .5) * 360 / W - 180
    if inner[yy[k], xx[k]] < 6 or not -48 < la < 62 or rs.rand() > math.cos(math.radians(la)):
        continue
    if all(math.hypot((lo - b) * math.cos(math.radians(la)), la - a) > 5.5 for a, b in spots):
        spots.append((la, lo))
P('static const signed char globe_spot[%d][2] = { /* degrees / 1.5 */\n    %s};' % (len(spots), rows(['{%d, %d}' % (round(a / 1.5), round(b / 1.5)) for a, b in spots], 12)))
if os.environ.get('GLOBE_PNG'):
    from PIL import Image
    Image.fromarray(np.clip(tex, 0, 255).astype('uint8')).save(os.environ['GLOBE_PNG'])
print('%d countries, %d zones' % (len(places), len(zl)), file=sys.stderr)
