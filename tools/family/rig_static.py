"""Turns a static character GLB into a skinned one for the family window.

  node simplify.mjs in.glb who.json work/      (writes P/N/U/idx .bin)
  python3 -I rig_static.py in.glb who.json work/ out.glb

Everything is described in the model's own units by the JSON next to this file:
joint positions, limb capsules, the trunk split, hair colour, eyes and mouth.
Rest rotations are identity, so the app can pose joints in model axes.
Needs numpy, and ImageMagick to read the base-colour texture.
"""
import json, struct, subprocess, sys
import numpy as np

src, cfg_path, work, dst = sys.argv[1:5]
cfg = json.load(open(cfg_path))
blob = open(src, 'rb').read()
n = struct.unpack('<I', blob[12:16])[0]
gltf, body = json.loads(blob[20:20 + n]), blob[28 + n:]

# --- geometry -------------------------------------------------------------
P0 = np.fromfile(work + '/P.bin', '<f4').reshape(-1, 3)
N0 = np.fromfile(work + '/N.bin', '<f4').reshape(-1, 3)
U0 = np.fromfile(work + '/U.bin', '<f4').reshape(-1, 2)
idx = np.fromfile(work + '/idx.bin', '<u4')
nface = int(open(work + '/nface.txt').read())
used, idx = np.unique(idx, return_inverse=True)
P, N, U = P0[used].astype(float), N0[used].astype(float), U0[used]
N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9)

mat = gltf['materials'][0]['pbrMetallicRoughness']['baseColorTexture']['index']
image = gltf['images'][gltf['textures'][mat]['source']]
view = gltf['bufferViews'][image['bufferView']]
o = view.get('byteOffset', 0)
picture = body[o:o + view['byteLength']]
rgb = subprocess.run(['magick', '-', '-resize', '1024x1024!', '-depth', '8', 'rgb:-'],
                     input=picture, stdout=subprocess.PIPE, check=True).stdout
jpeg = subprocess.run(['magick', '-', '-resize', '1024x1024!', '-quality', '93', 'jpeg:-'],
                      input=picture, stdout=subprocess.PIPE, check=True).stdout
tex = np.frombuffer(rgb, 'u1').reshape(1024, 1024, 3).astype(float)
C = tex[np.clip((U[:, 1] * 1024).astype(int), 0, 1023), np.clip((U[:, 0] * 1024).astype(int), 0, 1023)]
r, g, b = C.T
sat = (C.max(1) - C.min(1)) / np.maximum(C.max(1), 1)
COLORS = {
    'pink': (r > 140) & (sat > .26) & (b > g * .9) & (r > g * 1.25),
    'black': C.max(1) < 75,
    'white': (C.min(1) > 150) & (sat < .15),
}

# --- skeleton ---------------------------------------------------------------
names = list(cfg['joints'])
J = {k: i for i, k in enumerate(names)}
pos = np.array([cfg['joints'][k][1] for k in names], float)
parent = [J[cfg['joints'][k][0]] if cfg['joints'][k][0] else -1 for k in names]
smooth = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
point = lambda v: pos[J[v]] if isinstance(v, str) else np.array(v, float)


def capsule(a, b, radius):
    a, b = point(a), point(b)
    t = np.clip((P - a) @ (b - a) / ((b - a) @ (b - a)), 0, 1)
    return np.linalg.norm(P - a - t[:, None] * (b - a), axis=1) / radius


V = len(P)
W = np.zeros((V, len(names)))
# Trunk by height, limbs by relative capsule distance.
order = sorted(cfg['trunk'].items(), key=lambda kv: kv[1])
trunk = np.zeros_like(W)
ys = [y for _, y in order]
for i, (k, y) in enumerate(order):
    up = smooth(ys[i - 1], y, P[:, 1]) if i else np.ones(V)
    down = 1 - smooth(y, ys[i + 1], P[:, 1]) if i + 1 < len(order) else np.ones(V)
    trunk[:, J[k]] = up * down
best = np.min([capsule(*c) for c in cfg['trunkCapsules']], axis=0)
label = np.full(V, -1)
for k, c in cfg['capsules'].items():
    d = capsule(*c)
    leg = k[:-1] in ('Leg', 'Shin', 'Foot')
    allowed = P[:, 1] < cfg.get('legTop', 9) if leg else P[:, 1] < cfg.get('armTop', 9)
    d = np.where(allowed & (d < 1.6), d, 9e9)
    if leg:
        d = d * 0.05  # below the hem there is nothing but legs
    label = np.where(d < best, J[k], label)
    best = np.minimum(best, d)
W[:] = trunk
W[label >= 0] = 0
W[np.nonzero(label >= 0)[0], label[label >= 0]] = 1

# Head: everything above the neck, plus hair hanging below it.
hc = cfg['hair']
hair = COLORS[hc['color']] & (P[:, 1] > hc['minY']) & (np.abs(P[:, 0]) < hc['maxAbsX'])
lo, hi = cfg['neck']

# --- smoothing over the welded surface ---------------------------------------
_, weld = np.unique(np.round(P, 5), axis=0, return_inverse=True)
weld = weld.ravel()
M = weld.max() + 1
F = weld[idx].reshape(-1, 3)
E = np.unique(np.sort(np.concatenate([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]]), axis=1), axis=0)
E = E[E[:, 0] != E[:, 1]]
deg = np.bincount(E.ravel(), minlength=M).astype(float)
cnt = np.bincount(weld, minlength=M).astype(float)


def gather(x):
    return np.stack([np.bincount(weld, x[:, k], M) for k in range(x.shape[1])], 1) / cnt[:, None]


def relax(x, rounds, keep=None):
    base = x.copy()
    for _ in range(rounds):
        s = np.stack([np.bincount(E[:, 0], x[E[:, 1], k], M) + np.bincount(E[:, 1], x[E[:, 0], k], M)
                      for k in range(x.shape[1])], 1)
        x = 0.5 * x + 0.5 * s / np.maximum(deg, 1)[:, None]
        if keep is not None:
            x[keep] = base[keep]
    return x


hairW = gather(hair[:, None].astype(float))[:, 0] > 0.5
Q = gather(P)
w = relax(gather(W), cfg['smooth'])
sk = cfg.get('skirt')
if sk:  # hem follows its own joint
    t = smooth(sk[0], sk[1], Q[:, 1]) * (w[:, [J['Hips'], J['Spine']]].sum(1))
    move = np.minimum(t, w[:, J['Hips']] + w[:, J['Spine']])
    total = np.maximum(w[:, J['Hips']] + w[:, J['Spine']], 1e-9)
    for k in ('Hips', 'Spine'):
        w[:, J[k]] *= 1 - move / total
    w[:, J['Skirt']] += move
up = np.where(hairW, 1.0, smooth(lo, hi, Q[:, 1]))
w *= (1 - up)[:, None]
headpart = np.where(hairW, 1.0, smooth(0.35, 1.0, up))
w[:, J['Head']] += up * headpart
w[:, J['Neck']] += up * (1 - headpart)
# Hanging hair gets its own soft joints; the scalp stays with the skull.
sway = np.where(hairW, 1 - smooth(hc['sway'][1], hc['sway'][0], Q[:, 1]), 0)[:, None]
sway = relax(sway, 6)[:, 0] * np.where(hairW, 1, 0) * 0.85
locks = [k for k in ('HairL', 'HairR', 'HairBack') if k in J]
if 'rest' in hc:  # long hair lies on the chest: its ends stay there when she turns
    lie = np.where(hairW, 1 - smooth(hc['rest'][1], hc['rest'][0], Q[:, 1]), 0) * w[:, J['Head']] * 0.9
    lie *= Q[:, 2] > pos[J['Neck']][2]
    w[:, J['Chest']] += lie
    w[:, J['Head']] -= lie
d = np.stack([np.linalg.norm((Q - pos[J[k]]) * [1, .35, 1], axis=1) for k in locks], 1)
s = np.exp(-(d / hc.get('spread', 0.14)) ** 2) + 1e-6
s /= s.sum(1, keepdims=True)
for i, k in enumerate(locks):
    w[:, J[k]] += w[:, J['Head']] * sway * s[:, i]
w[:, J['Head']] *= 1 - sway
W = w[weld]
top = np.argsort(-W, axis=1)[:, :4]
tw = np.take_along_axis(W, top, 1)
tw /= tw.sum(1, keepdims=True)
top = np.where(tw > 0, top, 0)

# --- face shapes --------------------------------------------------------------
inface = np.zeros(V, bool)
inface[idx[:nface]] = True
# Face shapes work in axes that follow a tilted head ("roll", radians).
roll = cfg.get('roll', 0.0)
cr, sr = np.cos(roll), np.sin(roll)
level = lambda x, y: (x * cr - y * sr, x * sr + y * cr)
X, Y = level(P[:, 0], P[:, 1])


# Strand edges are shaded too dark to pass for hair by colour: widen the mask.
# Only what hangs together with the scalp counts; blush and lid creases do not.
wide = hairW & (Q[:, 1] > cfg['faceBox'][3])
both = E[hairW[E[:, 0]] & hairW[E[:, 1]]]
count = -1
while count != wide.sum():
    count = wide.sum()
    wide[both[wide[both[:, 0]], 1]] = True
    wide[both[wide[both[:, 1]], 0]] = True


def fringe(rings):
    """Scalp hair plus a margin of `rings` edges around it."""
    mask = wide.copy()
    for _ in range(rings):
        grown = mask.copy()
        grown[E[mask[E[:, 0]], 1]] = True
        grown[E[mask[E[:, 1]], 0]] = True
        mask = grown
    return mask[weld]


def patch(seed, zone, tolerance, skip):
    """Face vertices joined to `seed` through `zone`, near one smooth surface.

    Hair strands in front of the face and the hollow of the mouth are left out
    because they leave that surface. Returns the mask and the surface z(x, y).
    """
    A = lambda x, y: np.stack([np.ones_like(x), x, y, x * x, x * y, y * y], 1)
    core = zone & seed
    for _ in range(4):
        c = np.linalg.lstsq(A(X[core], Y[core]), P[core, 2], rcond=None)[0]
        off = np.abs(A(X, Y) @ c - P[:, 2])
        core = zone & seed & (off < tolerance)
    f = lambda x, y: A(x, y) @ c
    ok = np.zeros(M, bool)
    ok[weld[zone & ~skip & (np.abs(f(X, Y) - P[:, 2]) < tolerance)]] = True
    reach = np.zeros(M, bool)
    reach[weld[core]] = True
    e = E[ok[E[:, 0]] & ok[E[:, 1]]]
    while True:
        before = reach.sum()
        reach[e[reach[e[:, 0]], 1]] = True
        reach[e[reach[e[:, 1]], 0]] = True
        if reach.sum() == before:
            return reach[weld], f


def remap(y, knots, values):
    """Per-vertex piecewise-linear map; knots/values are lists of arrays."""
    out = y.copy()
    for a, b, p, q in zip(knots[:-1], knots[1:], values[:-1], values[1:]):
        inside = (y >= a) & (y <= b)
        t = (y - a) / np.maximum(b - a, 1e-9)
        out = np.where(inside, p + t * (q - p), out)
    return out


def shell(u, n):
    """1 in the middle, 0 at the corners: how open an eye or mouth is there."""
    return np.clip(1 - np.abs(u) ** n, 0, 1) ** (1 / n)


mouth_shape = 'mouthOpen' if 'closedMouth' in cfg else 'mouthClose'
targets = {k: np.zeros((V, 3)) for k in ('eyeBlink_L', 'eyeBlink_R', 'eyeHappy', mouth_shape, 'mouthNarrow')}
ones = np.ones(V)
for eye, side in zip(cfg.get('eyes', []), 'LR'):
    (cx, cy), (rx, ry) = level(*eye['c']), eye['r']
    u = (X - cx) / rx
    arc = shell(u, 2.6)
    floor, brow = cy - ry * 1.35, cy + ry + eye['fold']
    zone = inface & (np.abs(u) < 1) & (Y > floor) & (Y < brow)
    inner = u * u + ((Y - cy) / ry) ** 2 < 0.5
    zone, f = patch(inner, zone, eye.get('tolerance', 0.034), fringe(eye.get('margin', 2)))
    low, high, lash = cy - ry * arc, cy + ry * arc, eye['lash'] * arc
    for key, line in (('eyeBlink_' + side, cy - ry * 0.62 * arc), ('eyeHappy', cy + ry * (0.62 * arc - 0.35))):
        rim = np.maximum(high - lash, low)
        ny = remap(Y, [floor * ones, low, rim, high, brow * ones],
                   [floor * ones, line, line + .001, line + .001 + lash * .9, brow * ones])
        dy = np.where(zone, (ny - Y) * smooth(0, 0.35, arc), 0)
        targets[key][:, 1] += dy
        targets[key][:, 2] += np.where(zone, f(X, Y + dy) - f(X, Y), 0)
if 'mouth' in cfg:
    m = cfg['mouth']
    cx, rx, top_y, low_y, chin = m['c'], m['rx'], m['top'], m['bottom'], m['chin']
    u = (X - cx) / rx
    arc = shell(u, 2.4)
    low = top_y - (top_y - low_y) * arc
    line = top_y - m['smile'] * arc
    zone = inface & (np.abs(u) < 1.6) & (Y > chin) & (Y < top_y + .03) & (P[:, 2] > m['minZ'])
    ring = zone & ((np.abs(u) > 1.08) | (Y < low - .008) | (Y > top_y + .008))
    _, f = patch(ring, zone, 0.03, np.zeros(V, bool))
    ny = remap(Y, [chin * ones, low, top_y * ones, (top_y + .03) * ones],
               [chin * ones, line - .002 * arc, line + .001 * arc, (top_y + .03) * ones])
    dy = np.where(zone, ny - Y, 0)
    depth = P[:, 2] - f(X, Y)
    shut = smooth(0, 0.3, arc) * (Y > low - .004) * (Y < top_y + .004)
    # Lips slide along the face; the hollow behind them is tucked further in.
    goal = f(X, Y + dy) + np.where(depth < -.006, np.minimum(depth, -.02) * shut + depth * (1 - shut), depth)
    targets['mouthClose'][:, 1] = dy
    targets['mouthClose'][:, 2] = np.where(zone, goal - P[:, 2], 0)
    k = zone * (1 - smooth(0.9, 1.6, np.abs(u))) * smooth(chin, low_y, Y)
    k = k * (1 - smooth(top_y, top_y + .03, Y))
    targets['mouthNarrow'][:, 0] = -0.42 * (X - cx) * k
extra = None
if 'closedMouth' in cfg:
    # Lips sculpted shut have nothing behind them. A small dark opening with a
    # tongue is folded into the lip line and unfolds over the face to speak.
    m = cfg['closedMouth']
    (cx, cy), w, drop = level(*m['c']), m['w'], m['drop']
    lip = lambda x: cy - m['sag'] * np.clip(1 - ((x - cx) / w) ** 2, 0, 1)
    u = (X - cx) / w
    zone = inface & (np.abs(u) < 1.7) & (Y > m['chin']) & (Y < cy + .02)
    _, f = patch(zone, zone, m['tolerance'], np.zeros(V, bool))
    zone &= np.abs(f(X, Y) - P[:, 2]) < 2 * m['tolerance']
    k = zone * (1 - smooth(0.8, 1.7, np.abs(u))) * smooth(m['chin'], (m['chin'] + cy) / 2, Y)
    jaw = -0.45 * drop * k * (1 - smooth(lip(X) - .002, lip(X) + .001, Y))
    targets['mouthOpen'][:, 1] = jaw
    targets['mouthOpen'][:, 2] = np.where(zone, f(X, Y + jaw) - f(X, Y), 0)
    k = zone * (1 - smooth(0.8, 1.7, np.abs(u))) * smooth(m['chin'], cy - .01, Y) * (1 - smooth(cy, cy + .015, Y))
    targets['mouthNarrow'][:, 0] = -0.35 * (X - cx) * k

    lipzone = np.nonzero(zone & (np.abs(u) < 1.2))[0]

    def sheet(width, top, bottom, lift, color):
        xs = np.linspace(-1, 1, 21)
        x = cx + w * width * xs
        a = lip(x) + 0 * x
        body = np.clip(1 - np.abs(xs) ** 2.2, 0, 1) ** (1 / 2.2)
        hi, lo = a - drop * top * body, a - drop * bottom * body
        gx, gy, sx, sy = [], [], [], []
        for t in np.linspace(0, 1, 6):
            gx.append(x), gy.append(hi + (lo - hi) * t), sx.append(x), sy.append(a)
        gx, gy, sx, sy = map(np.concatenate, (gx, gy, sx, sy))
        near = [lipzone[np.argsort((X[lipzone] - p) ** 2 + (Y[lipzone] - q) ** 2)[:6]] for p, q in zip(gx, gy)]
        gz = np.array([P[i, 2].max() for i in near]) + lift
        start = np.stack([sx, sy, gz - lift - .001], 1)
        tri = [t for r_ in range(5) for c_ in range(20) for q in [r_ * 21 + c_]
               for t in ((q, q + 21, q + 1), (q + 1, q + 21, q + 22))]
        # A texel whose surroundings already have the wanted colour.
        cost = np.abs(tex - np.array(color, float)).sum(2)
        cost = sum(np.roll(cost, (dy_, dx_), (0, 1)) for dy_ in (-2, 0, 2) for dx_ in (-2, 0, 2))
        v_, u_ = np.unravel_index(np.argmin(cost), cost.shape)
        return start, np.stack([gx, gy, gz], 1) - start, np.array(tri), N[[i[0] for i in near]], \
            np.tile([(u_ + .5) / 1024, (v_ + .5) / 1024], (len(gx), 1)), -0.35 * (gx - cx)

    extra = [sheet(m.get('width', .62), 0.0, 1.0, m['lift'], m['inside']),
             sheet(m.get('width', .62) * .66, 0.55, 0.96, m['lift'] * 1.9, m['tongue'])]


def surface_normals(points):
    q = np.zeros((M, 3))
    q[weld] = points
    n = np.cross(q[F[:, 1]] - q[F[:, 0]], q[F[:, 2]] - q[F[:, 0]])
    s = np.stack([sum(np.bincount(F[:, c], n[:, k], M) for c in range(3)) for k in range(3)], 1)
    return (s / np.maximum(np.linalg.norm(s, axis=1, keepdims=True), 1e-12))[weld]


if roll:  # back to model axes
    for d in targets.values():
        dx, dy = d[:, 0].copy(), d[:, 1].copy()
        d[:, 0], d[:, 1] = dx * cr + dy * sr, -dx * sr + dy * cr
flat = surface_normals(P)
bends = {}
for key, d in targets.items():
    moved = np.abs(d).max(1) > 1e-6
    bends[key] = np.where(moved[:, None], surface_normals(P + d) - flat, 0)

if extra:
    unlevel = lambda a: np.stack([a[:, 0] * cr + a[:, 1] * sr, -a[:, 0] * sr + a[:, 1] * cr, a[:, 2]], 1)
    for start, opened, tri, normal, uv, narrow in extra:
        count = len(start)
        moves = {'mouthOpen': unlevel(opened), 'mouthNarrow': unlevel(np.stack([narrow, 0 * narrow, 0 * narrow], 1))}
        idx = np.concatenate([idx[:nface], (tri + len(P)).ravel(), idx[nface:]])
        nface += tri.size
        P, N, U = np.concatenate([P, unlevel(start)]), np.concatenate([N, normal]), np.concatenate([U, uv])
        top = np.concatenate([top, np.tile([J['Head'], 0, 0, 0], (count, 1))])
        tw = np.concatenate([tw, np.tile([1., 0, 0, 0], (count, 1))])
        for key in targets:
            targets[key] = np.concatenate([targets[key], moves.get(key, np.zeros((count, 3)))])
            bends[key] = np.concatenate([bends[key], np.zeros((count, 3))])

# --- write --------------------------------------------------------------------
scale = cfg['height'] / (P[:, 1].max() - P[:, 1].min())
base = np.array([0, P[:, 1].min(), 0])
P, pos = (P - base) * scale, (pos - base) * scale
out = bytearray()
G = {'asset': {'version': '2.0', 'generator': 'catmascot family rigger'}, 'scene': 0, 'scenes': [{'nodes': [0]}],
     'nodes': [], 'meshes': [], 'accessors': [], 'bufferViews': [], 'skins': [], 'animations': [],
     'samplers': [{}], 'images': [], 'textures': [{'sampler': 0, 'source': 0}],
     'materials': [{'name': 'Baked', 'doubleSided': True,
                    'pbrMetallicRoughness': {'baseColorTexture': {'index': 0}, 'metallicFactor': 0}}]}
TYPES = {'<f4': 5126, '<u4': 5125, 'u1': 5121}


def view_of(data):
    while len(out) % 4:
        out.append(0)
    G['bufferViews'].append({'buffer': 0, 'byteOffset': len(out), 'byteLength': len(data)})
    out.extend(data)
    return len(G['bufferViews']) - 1


def put(a, dtype, kind, bounds=False):
    a = np.ascontiguousarray(np.asarray(a).astype(dtype))
    q = {'bufferView': view_of(a.tobytes()), 'componentType': TYPES[dtype], 'count': len(a), 'type': kind}
    if bounds:
        q['min'], q['max'] = np.atleast_1d(a.min(0)).tolist(), np.atleast_1d(a.max(0)).tolist()
    G['accessors'].append(q)
    return len(G['accessors']) - 1


G['images'].append({'mimeType': 'image/jpeg', 'bufferView': view_of(jpeg)})
meshes = []
for name, part in (('Face', idx[:nface]), ('Body', idx[nface:])):
    if len(part) == 0:
        continue
    vs, local = np.unique(part, return_inverse=True)
    prim = {'attributes': {'POSITION': put(P[vs], '<f4', 'VEC3', True), 'NORMAL': put(N[vs], '<f4', 'VEC3'),
                           'TEXCOORD_0': put(U[vs], '<f4', 'VEC2'), 'JOINTS_0': put(top[vs], 'u1', 'VEC4'),
                           'WEIGHTS_0': put(tw[vs], '<f4', 'VEC4')},
            'indices': put(local, '<u4', 'SCALAR'), 'material': 0}
    mesh = {'name': name, 'primitives': [prim]}
    if name == 'Face':
        prim['targets'] = [{'POSITION': put(d[vs] * scale, '<f4', 'VEC3', True),
                            'NORMAL': put(bends[k][vs], '<f4', 'VEC3')} for k, d in targets.items()]
        mesh['weights'] = [0.0] * len(targets)
        mesh['extras'] = {'targetNames': list(targets)}
    G['meshes'].append(mesh)
    meshes.append(name)
first = 1 + len(meshes)
G['nodes'].append({'name': 'Character', 'children': list(range(1, 1 + len(meshes))) + [first + parent.index(-1)]})
for i, name in enumerate(meshes):
    G['nodes'].append({'name': name + 'Mesh', 'mesh': i, 'skin': 0})
for i, name in enumerate(names):
    node = {'name': name, 'translation': (pos[i] - (pos[parent[i]] if parent[i] >= 0 else 0)).tolist()}
    kids = [first + k for k in range(len(names)) if parent[k] == i]
    if kids:
        node['children'] = kids
    G['nodes'].append(node)
ibm = np.tile(np.eye(4), (len(names), 1, 1))
ibm[:, 3, :3] = -pos  # transposed: glTF is column-major
G['skins'].append({'joints': [first + i for i in range(len(names))],
                   'inverseBindMatrices': put(ibm.reshape(-1, 16), '<f4', 'MAT4')})
rest = {'input': put([0.0, 1.0], '<f4', 'SCALAR', True), 'output': put([[0, 0, 0, 1]] * 2, '<f4', 'VEC4')}
G['animations'].append({'name': 'rest', 'samplers': [rest],
                        'channels': [{'sampler': 0, 'target': {'node': first, 'path': 'rotation'}}]})
while len(out) % 4:
    out.append(0)
G['buffers'] = [{'byteLength': len(out)}]
text = json.dumps(G, separators=(',', ':')).encode()
text += b' ' * (-len(text) % 4)
open(dst, 'wb').write(struct.pack('<III', 0x46546C67, 2, 28 + len(text) + len(out)) +
                      struct.pack('<II', len(text), 0x4E4F534A) + text +
                      struct.pack('<II', len(out), 0x004E4942) + out)
print(dst, 'vertices', V, 'triangles', len(idx) // 3, 'joints', len(names),
      'feet y', {k: round(float(P[top[:, 0] == J[k], 1].min()), 3) for k in ('FootL', 'FootR') if k in J})
