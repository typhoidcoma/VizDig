# Builds the yard: what is being built, what it is built from, and what the crew leaves around.
# Run: blender -b --factory-startup -P build_yard_props.py -- <SourceAssets folder>
import os, sys
sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from site_kit import *


def rx(deg):
    return Matrix.Rotation(math.radians(deg), 3, "X")


def ry(deg):
    return Matrix.Rotation(math.radians(deg), 3, "Y")


def corrugated(a, b, z0, z1, depth, pitch, mat):
    """A trapezoid-ribbed steel sheet from a to b, ribs pushed out to the right of the run."""
    a, b = Vector((a[0], a[1], 0)), Vector((b[0], b[1], 0))
    run = b - a
    n = max(1, round(run.length / pitch))
    d = run.normalized()
    out = Vector((d.y, -d.x, 0)) * depth
    pts = []
    for i in range(n):
        for t, o in ((0.0, 0), (0.28, 0), (0.5, 1), (0.78, 1)):
            pts.append(a + run * ((i + t) / n) + out * o)
    pts.append(b)
    v = []
    for p in pts:
        v += [(p.x, p.y, z0), (p.x, p.y, z1)]
    f = [(2 * i, 2 * i + 2, 2 * i + 3, 2 * i + 1) for i in range(len(pts) - 1)]
    return add("sheet", v, f, mat)


def words(text, size, center, mat, rot, thick=0.002):
    curve = bpy.data.curves.new("t", "FONT")
    curve.body = text
    curve.size = size
    curve.align_x = curve.align_y = "CENTER"
    curve.extrude = thick
    ob = bpy.data.objects.new("t", curve)
    bpy.context.collection.objects.link(ob)
    bpy.context.view_layer.update()
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    bpy.data.objects.remove(ob)
    me.transform(Matrix.Translation(center) @ rot.to_4x4())
    me.materials.clear()
    me.materials.append(material(mat))
    bpy.context.collection.objects.link(bpy.data.objects.new("t", me))


def pallet(at=(0, 0, 0)):
    x0, y0, z0 = at
    for i in range(7):
        box((x0 - 0.51 + i * 0.17, y0, z0 + 0.133), (0.1, 1.0, 0.02), "Lath", bevel=0.002)
    for y in (-0.45, 0, 0.45):
        box((x0, y0 + y, z0 + 0.07), (1.2, 0.045, 0.1), "Lath", bevel=0.002)
        for x in (-0.5, 0, 0.5):
            box((x0 + x, y0 + y, z0 + 0.01), (0.1, 0.1, 0.02), "Lath")


# --- A foundation being formed: 8.4 x 5.6 m of footing, a mat of rebar, and column cages.
clear()
rnd = random.Random(7)
L, W, H, F = 8.4, 5.6, 0.36, 0.5
box((0, 0, 0.015), (L - 0.1, W - 0.1, 0.03), "Sheeting")
for s in (-1, 1):
    box((0, s * (W - F) / 2, H / 2), (L, F, H), "FreshConcrete", bevel=0.008)
    box((s * (L - F) / 2, 0, H / 2), (F, W - 2 * F, H), "FreshConcrete", bevel=0.008)
    # Forms still up on the outside, staked and braced.
    for k in range(4):
        w = L / 4
        box((-L / 2 + w * (k + 0.5), s * (W / 2 + 0.02), H / 2 + 0.03), (w - 0.012, 0.036, H + 0.06), "Plywood", bevel=0.003)
    for k in range(3):
        w = W / 3
        box((s * (L / 2 + 0.02), -W / 2 + w * (k + 0.5), H / 2 + 0.03), (0.036, w - 0.012, H + 0.06), "Plywood", bevel=0.003)
    for k in range(9):
        x = -L / 2 + 0.2 + k * (L - 0.4) / 8
        box((x, s * (W / 2 + 0.065), 0.27), (0.045, 0.05, 0.62), "Lath", bevel=0.002)
        box((x, s * (W / 2 + 0.27), 0.17), (0.04, 0.55, 0.045), "Lath", rot=rx(-s * 38), bevel=0.002)
    for k in range(6):
        y = -W / 2 + 0.2 + k * (W - 0.4) / 5
        box((s * (L / 2 + 0.065), y, 0.27), (0.05, 0.045, 0.62), "Lath", bevel=0.002)
        box((s * (L / 2 + 0.27), y, 0.17), (0.55, 0.04, 0.045), "Lath", rot=ry(s * 38), bevel=0.002)


def bar(a, b, r=0.009):
    tube(a, b, r, r, "Rust", 6, caps=False)


def dowel(x, y, z0, z1):
    bar((x, y, z0), (x, y, z1))
    tube((x, y, z1 - 0.035), (x, y, z1 + 0.012), 0.017, 0.022, "ConeOrange", 10)


for s in (-1, 1):
    for k in range(20):
        x = -L / 2 + 0.25 + k * (L - 0.5) / 19
        dowel(x + rnd.uniform(-0.01, 0.01), s * (W - F) / 2, H - 0.05, H + 0.55 + rnd.uniform(-0.02, 0.02))
    for k in range(1, 12):
        y = -W / 2 + 0.25 + k * (W - 0.5) / 12
        dowel(s * (L - F) / 2, y, H - 0.05, H + 0.55 + rnd.uniform(-0.02, 0.02))
ix, iy = L - 2 * F, W - 2 * F
for k in range(int(ix / 0.25) + 1):
    x = -ix / 2 + 0.05 + k * 0.25
    bar((x, -iy / 2 - 0.02, 0.10), (x, iy / 2 + 0.02, 0.10), 0.007)
for k in range(int(iy / 0.25) + 1):
    y = -iy / 2 + 0.05 + k * 0.25
    bar((-ix / 2 - 0.02, y, 0.114), (ix / 2 + 0.02, y, 0.114), 0.007)
for x in (-1.9, 1.9):
    box((x, 0, 0.09), (1.1, 1.1, 0.12), "FreshConcrete", bevel=0.01)
    for a in (-0.15, 0, 0.15):
        for b in (-0.15, 0, 0.15):
            if a or b:
                dowel(x + a, b, 0.1, 1.75)
    for z in range(8):
        h = 0.3 + z * 0.18
        for p, q in (((-1, -1), (1, -1)), ((1, -1), (1, 1)), ((1, 1), (-1, 1)), ((-1, 1), (-1, -1))):
            bar((x + p[0] * 0.163, p[1] * 0.163, h), (x + q[0] * 0.163, q[1] * 0.163, h), 0.005)
save("SM_Site_Foundation")

# --- 20 ft container, doors at -X.
L, W, H = 6.06, 2.44, 2.59
B = 0.12
for s in (-1, 1):
    for x in (-L / 2 + 0.07, L / 2 - 0.07):
        box((x, s * (W / 2 - 0.05), B + H / 2), (0.14, 0.1, H - 0.02), "SteelBlue", bevel=0.008)
        for z in (B + 0.06, B + H - 0.06):
            box((x, s * (W / 2 - 0.08), z), (0.18, 0.165, 0.12), "DarkMetal", bevel=0.012)
    box((0, s * (W / 2 - 0.04), B + 0.08), (L - 0.3, 0.07, 0.15), "SteelBlue", bevel=0.005)
    box((0, s * (W / 2 - 0.04), B + H - 0.06), (L - 0.3, 0.07, 0.09), "SteelBlue", bevel=0.005)
    box((0, s * 0.8, B / 2), (0.2, 0.3, B), "Lath")
    box((-2.7, s * 0.8, B / 2), (0.2, 0.3, B), "Lath")
    box((2.7, s * 0.8, B / 2), (0.2, 0.3, B), "Lath")
y = W / 2 - 0.055
corrugated((-L / 2 + 0.12, -y), (L / 2 - 0.12, -y), B + 0.14, B + H - 0.09, 0.036, 0.275, "SteelBlue")
corrugated((L / 2 - 0.12, y), (-L / 2 + 0.12, y), B + 0.14, B + H - 0.09, 0.036, 0.275, "SteelBlue")
corrugated((L / 2 - 0.055, -y), (L / 2 - 0.055, y), B + 0.05, B + H - 0.05, 0.036, 0.24, "SteelBlue")
box((0, 0, B + H - 0.03), (L - 0.1, W - 0.1, 0.03), "SteelBlue")
for i in range(21):
    box((-L / 2 + 0.3 + i * 0.273, 0, B + H - 0.01), (0.12, W - 0.24, 0.025), "SteelBlue", bevel=0.006)
box((0, 0, B + 0.07), (L - 0.1, W - 0.1, 0.05), "DarkMetal")
for s in (-1, 1):
    box((-L / 2 + 0.05, s * 0.59, B + H / 2 + 0.01), (0.05, 1.13, H - 0.24), "SteelBlue", bevel=0.008)
    for z in (0.62, 1.3, 1.98):
        box((-L / 2 + 0.02, s * 0.59, B + z), (0.02, 0.96, 0.42), "SteelBlue", bevel=0.008)
    for q in (0.27, 0.86):
        tube((-L / 2 - 0.025, s * q, B + 0.1), (-L / 2 - 0.025, s * q, B + H - 0.08), 0.017, 0.017, "MetalGrey", 10)
        for z in (0.16, 0.85, 1.75, 2.42):
            box((-L / 2 - 0.02, s * q, B + z), (0.05, 0.1, 0.06), "MetalGrey", bevel=0.005)
        box((-L / 2 - 0.045, s * (q - 0.13), B + 1.12), (0.015, 0.3, 0.035), "MetalGrey", bevel=0.004)
save("SM_Site_Container")

# --- Roll-off dumpster with offcuts in it.
rnd = random.Random(11)
L, W, H = 5.6, 2.35, 1.45
for s in (-1, 1):
    box((0, s * W / 2, 0.22 + H / 2), (L, 0.05, H), "DumpsterGreen", bevel=0.004)
    for i in range(10):
        box((-L / 2 + 0.3 + i * (L - 0.6) / 9, s * (W / 2 + 0.05), 0.22 + H / 2), (0.09, 0.07, H - 0.04), "DumpsterGreen", bevel=0.006)
    box((0, s * (W / 2 + 0.02), 0.22 + H), (L + 0.1, 0.12, 0.1), "DumpsterGreen", bevel=0.01)
    box((0, s * 0.45, 0.14), (L, 0.1, 0.16), "DarkMetal", bevel=0.005)
    for x in (-L / 2 + 0.35, L / 2 - 0.35):
        tube((x, s * 0.62, 0.11), (x, s * 0.82, 0.11), 0.11, 0.11, "DarkMetal", 16)
for x in (-L / 2, L / 2):
    box((x, 0, 0.22 + H / 2), (0.05, W, H), "DumpsterGreen", bevel=0.004)
    box((x, 0, 0.22 + H), (0.1, W + 0.1, 0.1), "DumpsterGreen", bevel=0.01)
    for y in (-0.7, 0, 0.7):
        box((x + math.copysign(0.05, x), y, 0.22 + H / 2), (0.07, 0.09, H - 0.04), "DumpsterGreen", bevel=0.006)
box((0, 0, 0.25), (L, W, 0.06), "DarkMetal")
box((0, 0, 0.75), (L - 0.1, W - 0.1, 0.5), "DarkMetal")
for i in range(46):
    size = rnd.choice([(rnd.uniform(0.8, 2.4), 0.09, 0.04), (rnd.uniform(0.6, 1.8), 0.14, 0.04), (rnd.uniform(0.4, 1.1), rnd.uniform(0.3, 0.8), 0.018), (rnd.uniform(0.3, 0.6), 0.3, 0.25)])
    mat = "Plywood" if size[2] < 0.02 else "Cardboard" if size[2] > 0.2 else "Lath"
    box((rnd.uniform(-L / 2 + 1.1, L / 2 - 1.1), rnd.uniform(-0.6, 0.6), 1.0 + rnd.uniform(0, 0.42)), size, mat, rot=rz(rnd.uniform(-60, 60)) @ rx(rnd.uniform(-22, 22)) @ ry(rnd.uniform(-16, 16)), bevel=0.003)
save("SM_Site_Dumpster")

# --- Lumber: two banded lifts of boards on bearers, with formwork ply beside them.
rnd = random.Random(12)
z = 0
for lift in range(2):
    for x in (-1.7, 0, 1.7):
        box((x, 0, z + 0.045), (0.09, 1.2, 0.09), "Lath", bevel=0.003)
    z += 0.09
    for r in range(9):
        for c in range(8):
            # Rough-sawn boards never quite line up. A few are a shade off, as they are from different logs.
            box((rnd.uniform(-0.05, 0.05), -0.5 + c * 0.143 + rnd.uniform(-0.002, 0.002), z + 0.02 + r * 0.0405), (4.8 + rnd.uniform(-0.03, 0.03), rnd.uniform(0.130, 0.139), 0.035), rnd.choice(("Lath", "Lath", "Plywood", "Cardboard")), bevel=0.003)
    for x in (-1.5, 1.5):
        for s in (-1, 1):
            box((x, s * 0.574, z + 0.182), (0.03, 0.003, 0.37), "DarkMetal")
        box((x, 0, z + 0.367), (0.03, 1.15, 0.003), "DarkMetal")
    z += 9 * 0.0405
for i in range(14):
    box((rnd.uniform(-0.02, 0.02) - 0.9, 1.5 + rnd.uniform(-0.015, 0.015), 0.1 + i * 0.0185), (2.44, 1.22, 0.018), "Plywood", rot=rz(rnd.uniform(-0.7, 0.7)))
for x in (-1.8, 0.0):
    box((x, 1.5, 0.045), (0.09, 1.2, 0.09), "Lath", bevel=0.003)
save("SM_Site_Lumber")

# --- Rebar in tied bundles.
rnd = random.Random(13)
for x in (-2.0, 0, 2.0):
    box((x, 0, 0.05), (0.12, 1.7, 0.1), "Lath", bevel=0.004)
for k, y in enumerate((-0.55, 0.0, 0.55)):
    spots = [(a * 0.026 + (b % 2) * 0.013, b * 0.0225) for b in range(5) for a in range(-4 + b // 2, 5 - b // 2)]
    for a, b in spots:
        dx = rnd.uniform(-0.16, 0.16)
        tube((-3 + dx, y + a, 0.113 + b), (3 + dx, y + a + rnd.uniform(-0.01, 0.01), 0.113 + b), 0.0125, 0.0125, "Rust", 6)
    for x in (-1.4, 1.4):
        tube((x, y, 0.155), (x + 0.02, y, 0.155), 0.135, 0.135, "DarkMetal", 12, caps=False).data.transform(Matrix.Translation((0, 0, 0.155)) @ Matrix.Diagonal((1, 1, 0.42, 1)) @ Matrix.Translation((0, 0, -0.155)))
save("SM_Site_Rebar")

# --- Trench box: two steel walls held apart by spreaders, for people working in deep cuts.
L, H, W = 4.8, 2.1, 1.5
for s in (-1, 1):
    y = s * W / 2
    box((0, y, H / 2 + 0.02), (L, 0.06, H), "PaintYellow", bevel=0.006)
    for x in (-L / 2 + 0.08, L / 2 - 0.08):
        box((x, y, H / 2 + 0.02), (0.16, 0.13, H), "PaintYellow", bevel=0.01)
    for z in (0.12, H - 0.08, H / 2):
        box((0, y + s * 0.05, z), (L - 0.3, 0.07, 0.12), "PaintYellow", bevel=0.008)
    for x in (-1.2, 0, 1.2):
        box((x, y + s * 0.05, H / 2), (0.1, 0.07, H - 0.2), "PaintYellow", bevel=0.008)
    box((0, y - s * 0.02, 0.03), (L, 0.1, 0.06), "Rust", bevel=0.01)
for x in (-L / 2 + 0.12, L / 2 - 0.12):
    for z in (0.75, 1.75):
        tube((x, -W / 2 + 0.05, z), (x, W / 2 - 0.05, z), 0.055, 0.055, "MetalGrey", 16)
        for s in (-1, 1):
            tube((x, s * (W / 2 - 0.2), z), (x, s * (W / 2 - 0.05), z), 0.075, 0.075, "PaintYellow", 16)
            tube((x, s * (W / 2 - 0.13), z - 0.12), (x, s * (W / 2 - 0.13), z + 0.12), 0.012, 0.012, "DarkMetal", 8)
save("SM_Site_TrenchBox")

# --- Precast manhole rings.
def precast(x, y, n):
    for i in range(n):
        z = 0.1 + i * 0.605
        ring((x, y, z), (x, y, z + 0.6), 0.66, 0.54, "Concrete", 40)
        for a in (20, 200):
            c = Vector((math.cos(math.radians(a)), math.sin(math.radians(a)), 0))
            tube(Vector((x, y, z + 0.4)) + c * 0.655, Vector((x, y, z + 0.4)) + c * 0.67, 0.035, 0.035, "DarkMetal", 10)
    for s in (-0.4, 0.4):
        box((x, y + s, 0.05), (1.3, 0.1, 0.1), "Lath", bevel=0.004)


precast(-0.78, 0, 3)
precast(0.78, 0.1, 2)
box((0.1, 1.5, 0.05), (0.1, 1.3, 0.1), "Lath", bevel=0.004)
tube((0.1, 1.5, 0.1), (0.1, 1.5, 0.28), 0.66, 0.66, "Concrete", 40)
tube((0.1, 1.5, 0.28), (0.1, 1.5, 0.30), 0.34, 0.34, "DarkMetal", 32)
save("SM_Site_Manholes")

# --- Pallet of cement bags. The bags are Poly Haven's.
bag = bake(next(iter(load("cement_bag").values())), Matrix.Identity(4))
bag.use_fake_user = True
name = bag.name
rnd = random.Random(14)
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
pallet()
for r in range(5):
    for i in range(5):
        # Three lying across and two along, turned each layer, as they are stacked to bind.
        side = 1 if r % 2 == 0 else -1
        if i < 3:
            x, y, a = side * -0.24, -0.34 + i * 0.34, 90
        else:
            x, y, a = side * 0.36, -0.25 + (i - 3) * 0.5, 0
        if r == 4 and i in (1, 4):
            continue
        m = Matrix.Translation((x + rnd.uniform(-0.012, 0.012), y * 0.95, 0.143 + r * 0.142)) @ Matrix.Rotation(math.radians(a + rnd.uniform(-3, 3)), 4, "Z") @ Matrix.Diagonal((0.92, 0.95, 0.86, 1))
        me = bpy.data.meshes[name].copy()
        me.transform(m)
        bpy.context.collection.objects.link(bpy.data.objects.new("bag", me))
save("SM_Site_CementPallet")

# --- Empty pallets, stacked.
rnd = random.Random(15)
for i in range(7):
    n = len(bpy.data.objects)
    pallet((rnd.uniform(-0.03, 0.03), rnd.uniform(-0.03, 0.03), i * 0.146))
save("SM_Site_Pallets")

# --- Drums and worn tires, both from Poly Haven.
rnd = random.Random(16)
obs = load("barrel_03")
ob = next(iter(obs.values()))
rebuild("SM_Site_Drums", [bake(ob, Matrix.Translation(p) @ Matrix.Rotation(rnd.random() * 6.28, 4, "Z") @ ob.matrix_world) for p in ((0, 0, 0), (0.68, 0.08, 0), (0.3, 0.64, 0), (1.05, 0.7, 0))])
obs = load("old_tyre")
ob = next(iter(obs.values()))
flat = Matrix.Rotation(math.radians(90), 4, "X")
parts = [bake(ob, Matrix.Translation((rnd.uniform(-0.05, 0.05), rnd.uniform(-0.05, 0.05), 0.14 + i * 0.27)) @ Matrix.Rotation(rnd.random() * 6.28, 4, "Z") @ Matrix.Scale(1.7, 4) @ flat @ ob.matrix_world) for i in range(4)]
parts.append(bake(ob, Matrix.Translation((0.78, 0.15, 0.48)) @ Matrix.Rotation(math.radians(80), 4, "Z") @ Matrix.Rotation(math.radians(-16), 4, "X") @ Matrix.Scale(1.7, 4) @ ob.matrix_world))
rebuild("SM_Site_Tires", parts)

obs = load("portable_generator")
rebuild("SM_Site_Generator", [bake(o, o.matrix_world) for o in obs.values()])

# --- Chain-link fence, one 2 m bay. The post is at the origin and the bay runs along +X.
# The wire is a flat sheet whose material draws the diamonds, because real wire is too fine to see as triangles from across a site.
obs = load("modular_chainlink_fence")
post = obs["modular_chainlink_post_middle"]
parts = [bake(post, Matrix.Translation((-1.0, -1.0, 0)) @ post.matrix_world)]
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
for m in parts:
    bpy.context.collection.objects.link(bpy.data.objects.new("part", m))
add("wire", [(0, 0, 0.06), (2, 0, 0.06), (2, 0, 2.35), (0, 0, 2.35)], [(0, 1, 2, 3)], "ChainLink")
for z in (0.08, 2.36):
    tube((0, 0, z), (2, 0, z), 0.02, 0.02, "MetalGrey", 10)
save("SM_Site_Fence")

# --- Site sign at the way in, facing -Y.
for x in (-0.95, 0.95):
    box((x, 0.05, 1.05), (0.09, 0.09, 2.3), "Lath", bevel=0.004)
box((0, 0, 1.5), (2.2, 0.02, 1.3), "PaintWhite", bevel=0.003)
box((0, -0.012, 1.98), (2.12, 0.004, 0.27), "PaintOrange")
face = rx(90)
words("CONSTRUCTION AREA", 0.185, (0, -0.016, 1.98), "PaintWhite", face)
words("AUTHORIZED PERSONNEL ONLY", 0.115, (0, -0.013, 1.72), "DarkMetal", face)
for i, t in enumerate(("HARD HAT", "HIGH-VIS VEST", "SAFETY BOOTS", "EYE PROTECTION")):
    x, y = (-0.98 if i < 2 else 0.06), 1.47 - (i % 2) * 0.2
    box((x + 0.05, -0.013, y), (0.1, 0.004, 0.1), "PaintOrange")
    words(t, 0.095, (x + 0.54, -0.013, y), "DarkMetal", face)
words("ALL VISITORS REPORT TO SITE OFFICE", 0.085, (0, -0.013, 0.98), "DarkMetal", face)
save("SM_Site_Sign")

# --- GNSS base station: what machine guidance measures from.
head = Vector((0, 0, 1.5))
for a in (90, 210, 330):
    c = Vector((math.cos(math.radians(a)), math.sin(math.radians(a)), 0))
    knee = head.lerp(c * 0.62, 0.5)
    for s in (-1, 1):
        w = Vector((-c.y, c.x, 0)) * 0.028 * s
        tube(head + c * 0.07 + w, knee + w, 0.012, 0.012, "PaintYellow", 8)
    tube(head.lerp(c * 0.62, 0.38), c * 0.62, 0.014, 0.01, "MetalGrey", 8)
    tube(knee + Vector((0, 0, 0.03)), knee - Vector((0, 0, 0.03)), 0.028, 0.028, "DarkMetal", 10)
tube((0, 0, 1.48), (0, 0, 1.53), 0.09, 0.09, "DarkMetal", 20)
tube((0, 0, 1.53), (0, 0, 1.72), 0.016, 0.016, "MetalGrey", 10)
tube((0, 0, 1.72), (0, 0, 1.77), 0.075, 0.1, "DarkMetal", 28)
tube((0, 0, 1.77), (0, 0, 1.80), 0.1, 0.095, "PaintWhite", 28)
tube((0, 0, 1.80), (0, 0, 1.83), 0.095, 0.055, "PaintWhite", 28)
tube((0.12, 0, 1.2), (0.12, 0, 1.36), 0.05, 0.05, "PaintOrange", 12)
save("SM_Site_SurveyBase")
