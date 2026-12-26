# Builds the job site's dressing meshes. Run: blender -b --factory-startup -P site_props.py -- <SourceAssets folder>
import bpy, bmesh, math, os, random, sys
from mathutils import Matrix, Vector

ROOT = sys.argv[-1]
OUT = os.path.join(ROOT, "site")
os.makedirs(OUT, exist_ok=True)


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def material(name):
    return bpy.data.materials.get(name) or bpy.data.materials.new(name)


def add(name, verts, faces, mat, smooth=False):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.materials.append(material(mat))
    uv = mesh.uv_layers.new(name="UVMap")
    for poly in mesh.polygons:
        n = poly.normal
        drop = max(range(3), key=lambda i: abs(n[i]))
        axes = [i for i in range(3) if i != drop]
        for li in poly.loop_indices:
            co = mesh.vertices[mesh.loops[li].vertex_index].co
            uv.data[li].uv = (co[axes[0]], co[axes[1]])
        poly.use_smooth = smooth
    ob = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(ob)
    return ob


def box(center, size, mat, rot=None, bevel=0.0):
    x, y, z = (s / 2 for s in size)
    v = [Vector(p) for p in ((-x, -y, -z), (x, -y, -z), (x, y, -z), (-x, y, -z), (-x, -y, z), (x, -y, z), (x, y, z), (-x, y, z))]
    m = Matrix.Translation(center) @ (rot.to_4x4() if rot else Matrix.Identity(4))
    ob = add("box", v, [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)], mat)
    if bevel:
        b = ob.modifiers.new("b", "BEVEL")
        b.width = bevel
        b.segments = 2
    ob.data.transform(m)
    return ob


def tube(a, b, r0, r1, mat, sides=16, caps=True):
    a, b = Vector(a), Vector(b)
    q = (b - a).to_track_quat("Z", "Y").to_matrix()
    v, f = [], []
    for p, r in ((a, r0), (b, r1)):
        v += [p + q @ Vector((math.cos(t) * r, math.sin(t) * r, 0)) for t in (2 * math.pi * i / sides for i in range(sides))]
    f = [(i, (i + 1) % sides, (i + 1) % sides + sides, i + sides) for i in range(sides)]
    ob = add("tube", v, f, mat, True)
    if caps:
        add("cap", v[:sides], [tuple(reversed(range(sides)))], mat)
        add("cap", v[sides:], [tuple(range(sides))], mat)
    return ob


def ring(a, b, outer, inner, mat, sides=24):
    """An open pipe with visible wall thickness."""
    a, b = Vector(a), Vector(b)
    q = (b - a).to_track_quat("Z", "Y").to_matrix()
    v = []
    for p, r in ((a, outer), (b, outer), (b, inner), (a, inner)):
        v += [p + q @ Vector((math.cos(t) * r, math.sin(t) * r, 0)) for t in (2 * math.pi * i / sides for i in range(sides))]
    f = []
    for k in range(4):
        n = (k + 1) % 4
        f += [(k * sides + i, k * sides + (i + 1) % sides, n * sides + (i + 1) % sides, n * sides + i) for i in range(sides)]
    ob = add("ring", v, f, mat, True)
    e = ob.modifiers.new("e", "EDGE_SPLIT")
    e.split_angle = math.radians(40)
    return ob


def save(name):
    """Joins everything in the scene and exports it. Origins stay where the parts were built around."""
    obs = [o for o in bpy.data.objects if o.type == "MESH"]
    dg = bpy.context.evaluated_depsgraph_get()
    joined = bmesh.new()
    mats = []
    uv_name = "UVMap"
    for o in obs:
        me = bpy.data.meshes.new_from_object(o.evaluated_get(dg))
        me.transform(o.matrix_world)
        if me.uv_layers:
            me.uv_layers[0].name = uv_name
        remap = []
        for m in me.materials:
            if m not in mats:
                mats.append(m)
            remap.append(mats.index(m))
        for p in me.polygons:
            p.material_index = remap[p.material_index] if remap else 0
        joined.from_mesh(me)
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    out = bpy.data.meshes.new(name)
    joined.to_mesh(out)
    for m in mats:
        out.materials.append(m)
    ob = bpy.data.objects.new(name, out)
    bpy.context.collection.objects.link(ob)
    tris = sum(len(p.vertices) - 2 for p in out.polygons)
    bpy.ops.export_scene.fbx(filepath=os.path.join(OUT, name + ".fbx"), object_types={"MESH"}, mesh_smooth_type="FACE", add_leaf_bones=False, bake_anim=False)
    print("OUT", name, tris, [round(v, 2) for v in ob.dimensions], [m.name for m in mats])
    clear()


def rz(deg):
    return Matrix.Rotation(math.radians(deg), 3, "Z")


# --- Survey stake: a pointed lath with pink flagging tied near the top.
clear()
rnd = random.Random(1)
box((0, 0, 0.5), (0.04, 0.012, 1.3), "Lath", bevel=0.002)
box((0, 0, 1.05), (0.046, 0.018, 0.05), "Flagging")
for side, length in ((1, 0.32), (-1, 0.25)):
    v, f = [], []
    for i in range(9):
        t = i / 8
        x = side * (0.02 + 0.07 * math.sin(t * 2.2))
        y = 0.012 + 0.03 * math.sin(t * 6 + side)
        z = 1.05 - length * t
        v += [(x, y - 0.013, z), (x + side * 0.004, y + 0.013, z)]
    f = [(2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2) for i in range(8)]
    add("ribbon", v, f, "Flagging", True)
save("SM_Site_Stake")

# --- Silt fence: 2 m of slack black fabric. The origin is the left post at ground level; the panel runs along +X.
W, H = 2.0, 0.65
box((0, 0.02, 0.35), (0.04, 0.04, 1.1), "Lath", bevel=0.003)
nx, nz = 24, 8
v = []
for iz in range(nz + 1):
    for ix in range(nx + 1):
        u, h = ix / nx, iz / nz
        belly = 0.10 * math.sin(math.pi * u) * math.sin(math.pi * min(1, h * 1.1)) + 0.012 * math.sin(u * 38 + h * 5) * (1 - h * 0.5)
        sag = 0.05 * math.sin(math.pi * u) * h
        v.append((u * W, -belly, -0.1 + (H + 0.1) * h - sag))
f = [(a, a + 1, a + nx + 2, a + nx + 1) for iz in range(nz) for ix in range(nx) for a in (iz * (nx + 1) + ix,)]
add("fabric", v, f, "SiltFabric", True)
save("SM_Site_SiltFence")

# --- Traffic cone.
box((0, 0, 0.02), (0.38, 0.38, 0.04), "Rubber", bevel=0.01)
for z0, z1, mat in ((0.04, 0.33, "ConeOrange"), (0.33, 0.45, "Reflective"), (0.45, 0.52, "ConeOrange"), (0.52, 0.59, "Reflective"), (0.59, 0.71, "ConeOrange")):
    r = lambda z: 0.135 - 0.108 * (z - 0.04) / 0.67
    tube((0, 0, z0), (0, 0, z1), r(z0), r(z1), mat, 24, caps=z1 > 0.7)
save("SM_Site_Cone")

# --- Job trailer, 9 x 2.6 m, long side facing -Y, with steps up to the door.
L, D, Hh, F = 9.0, 2.6, 2.6, 0.75
box((0, 0, F + Hh / 2), (L, D, Hh), "PaintWhite", bevel=0.02)
box((0, 0, F + Hh + 0.04), (L + 0.12, D + 0.12, 0.09), "MetalGrey", bevel=0.01)
box((0, 0, F - 0.08), (L, D - 0.3, 0.18), "DarkMetal")
for i in range(int(L / 0.3)):
    x = -L / 2 + 0.15 + i * 0.3
    for y in (-D / 2, D / 2):
        box((x, y, F + Hh / 2), (0.025, 0.018, Hh - 0.1), "PaintWhite")
box((0, -D / 2 - 0.012, F + 0.3), (L, 0.02, 0.18), "PaintOrange")
for x in (-3.1, 3.0, 1.2):
    box((x, -D / 2 - 0.02, F + 1.55), (1.15, 0.05, 0.85), "MetalGrey", bevel=0.008)
    box((x, -D / 2 - 0.035, F + 1.55), (1.03, 0.04, 0.73), "Glass")
    box((x, -D / 2 - 0.06, F + 1.55), (0.03, 0.02, 0.73), "MetalGrey")
box((-1.0, -D / 2 - 0.02, F + 1.03), (0.98, 0.05, 2.06), "MetalGrey", bevel=0.008)
box((-1.0, -D / 2 - 0.035, F + 1.03), (0.88, 0.05, 1.96), "PaintWhite", bevel=0.008)
tube((-0.66, -D / 2 - 0.10, F + 1.0), (-0.66, -D / 2 - 0.10, F + 1.12), 0.012, 0.012, "DarkMetal", 8)
for i in range(3):
    box((-1.0, -D / 2 - 0.35 - 0.3 * i, F - 0.05 - 0.22 * i), (1.1, 0.3, 0.05), "DarkMetal", bevel=0.005)
for x in (-1.55, -0.45):
    tube((x, -D / 2 - 0.05, F + 0.85), (x, -D / 2 - 1.05, F + 0.2), 0.02, 0.02, "DarkMetal", 8)
    tube((x, -D / 2 - 1.05, F + 0.2), (x, -D / 2 - 1.05, 0), 0.02, 0.02, "DarkMetal", 8)
box((L / 2 + 0.28, 0.3, F + 1.5), (0.5, 0.85, 0.65), "MetalGrey", bevel=0.02)
for i in range(6):
    box((L / 2 + 0.54, 0.3, F + 1.27 + i * 0.09), (0.02, 0.72, 0.03), "DarkMetal")
for x in (-0.6, 0.35):
    for y in (-1.0, 1.0):
        tube((x, y - 0.12, 0.38), (x, y + 0.12, 0.38), 0.38, 0.38, "Rubber", 28)
        tube((x, y - 0.13, 0.38), (x, y + 0.13, 0.38), 0.19, 0.19, "MetalGrey", 20)
for x in (-4.0, -2.2, 2.4, 4.0):
    for y in (-1.0, 1.0):
        box((x, y, 0.33), (0.4, 0.2, 0.66), "Concrete", bevel=0.01)
tube((-L / 2, -0.45, F - 0.1), (-L / 2 - 1.2, 0, F - 0.15), 0.05, 0.05, "DarkMetal", 8)
tube((-L / 2, 0.45, F - 0.1), (-L / 2 - 1.2, 0, F - 0.15), 0.05, 0.05, "DarkMetal", 8)
tube((-L / 2 - 1.1, 0, F), (-L / 2 - 1.1, 0, 0), 0.035, 0.035, "DarkMetal", 8)
save("SM_Site_Trailer")

# --- Portable toilet, door facing -Y.
box((0, 0, 0.08), (1.15, 1.15, 0.16), "DarkMetal", bevel=0.02)
box((0, 0, 1.13), (1.08, 1.08, 1.95), "ToiletBlue", bevel=0.05)
for x in (-0.36, -0.12, 0.12, 0.36):
    for y in (0.545,):
        box((x, y, 1.13), (0.09, 0.03, 1.6), "ToiletBlue", bevel=0.01)
    for s in (-0.545, 0.545):
        box((s, x, 1.13), (0.03, 0.09, 1.6), "ToiletBlue", bevel=0.01)
box((0, -0.55, 1.08), (0.72, 0.035, 1.75), "PaintWhite", bevel=0.01)
box((0.28, -0.575, 1.1), (0.06, 0.03, 0.14), "DarkMetal", bevel=0.005)
box((0, -0.572, 1.6), (0.24, 0.01, 0.16), "ToiletBlue")
box((0, 0, 2.13), (1.14, 1.14, 0.08), "PaintWhite", bevel=0.03)
box((0, 0, 2.2), (0.85, 0.85, 0.1), "PaintWhite", bevel=0.04)
tube((0.42, 0.42, 2.1), (0.42, 0.42, 2.45), 0.05, 0.05, "DarkMetal", 12)
save("SM_Site_Toilet")

# --- Stack of drain pipe on timbers, 6 m long, along X.
R = 0.3
for x in (-2.0, 2.0):
    box((x, 0, 0.05), (0.12, 2.8, 0.1), "Lath", bevel=0.005)
rnd = random.Random(4)
for row, n in enumerate((4, 3, 2)):
    for i in range(n):
        y = (i - (n - 1) / 2) * 2 * R * 1.01
        z = 0.1 + R + row * R * 1.75
        dx = rnd.uniform(-0.12, 0.12)
        ring((-3 + dx, y, z), (3 + dx, y, z), R, R - 0.045, "Concrete")
for x in (-2.0, 2.0):
    for s in (-1, 1):
        box((x, s * (4 * R + 0.09), 0.17), (0.1, 0.12, 0.16), "Lath", bevel=0.005)
save("SM_Site_Pipes")

# --- Fuel tank on skids.
tube((-1.1, 0, 0.85), (1.1, 0, 0.85), 0.55, 0.55, "PaintWhite", 32)
for s in (-1, 1):
    tube((s * 1.1, 0, 0.85), (s * 1.22, 0, 0.85), 0.55, 0.42, "PaintWhite", 32)
    box((s * 0.75, 0, 0.3), (0.12, 0.95, 0.45), "DarkMetal", bevel=0.01)
    box((0, s * 0.45, 0.07), (2.5, 0.12, 0.14), "DarkMetal", bevel=0.01)
tube((0, 0, 1.4), (0, 0, 1.5), 0.1, 0.1, "DarkMetal", 16)
box((0.7, 0, 1.5), (0.35, 0.25, 0.28), "PaintOrange", bevel=0.02)
save("SM_Site_FuelTank")

# --- Light tower: trailer, generator box and raised mast.
box((0, 0, 0.75), (1.9, 1.1, 0.75), "PaintWhite", bevel=0.04)
box((0, 0, 0.36), (2.2, 1.0, 0.1), "DarkMetal")
for i in range(7):
    box((-0.4 + i * 0.13, -0.56, 0.8), (0.06, 0.02, 0.4), "DarkMetal")
for y in (-0.65, 0.65):
    tube((0, y - 0.09, 0.32), (0, y + 0.09, 0.32), 0.32, 0.32, "Rubber", 28)
    tube((0, y - 0.1, 0.32), (0, y + 0.1, 0.32), 0.15, 0.15, "MetalGrey", 16)
tube((1.1, 0, 0.36), (2.3, 0, 0.36), 0.04, 0.04, "DarkMetal", 8)
tube((2.2, 0, 0.45), (2.2, 0, 0), 0.03, 0.03, "DarkMetal", 8)
for x, y in ((-0.9, -0.9), (-0.9, 0.9), (0.9, -0.9), (0.9, 0.9)):
    tube((x, y * 0.5, 0.36), (x, y, 0.36), 0.03, 0.03, "DarkMetal", 8)
    tube((x, y, 0.45), (x, y, 0), 0.025, 0.025, "DarkMetal", 8)
for z0, z1, r in ((1.1, 3.4, 0.06), (3.2, 5.4, 0.05), (5.2, 7.4, 0.04)):
    tube((-0.6, 0, z0), (-0.6, 0, z1), r, r, "MetalGrey", 12)
box((-0.6, 0, 7.4), (0.06, 1.7, 0.06), "MetalGrey")
for y in (-0.65, -0.22, 0.22, 0.65):
    box((-0.5, y, 7.55), (0.14, 0.38, 0.3), "DarkMetal", rot=Matrix.Rotation(math.radians(25), 3, "Y"), bevel=0.01)
    box((-0.425, y, 7.52), (0.02, 0.32, 0.24), "Reflective", rot=Matrix.Rotation(math.radians(25), 3, "Y"))
save("SM_Site_LightTower")


# --- Poly Haven parts.
def load(asset):
    clear()
    bpy.ops.import_scene.gltf(filepath=os.path.join(ROOT, "polyhaven", asset, asset + "_1k.gltf"))
    bpy.context.view_layer.update()
    return {o.name: o for o in bpy.data.objects if o.type == "MESH"}


def bake(ob, matrix):
    """A loose copy of an object's mesh, moved by a matrix."""
    me = ob.data.copy()
    me.transform(matrix)
    return me


def rebuild(name, meshes):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    for m in meshes:
        bpy.context.collection.objects.link(bpy.data.objects.new("part", m))
    save(name)


def basis(ob):
    return ob.matrix_world.to_3x3().to_4x4()


for asset, prefix, out, scale in (("namaqualand_rocks_01", "namaqualand_rocks_02_", "SM_Site_Rock_", 1.0), ("shrub_02", "shrub_02_", "SM_Site_Shrub_", 1.0), ("wild_rooibos_bush", "wild_rooibos_bush_", "SM_Site_Bush_", 1.0)):
    for k in "abcd":
        if asset == "wild_rooibos_bush" and k == "d":
            continue
        obs = load(asset)
        ob = obs[prefix + k]
        rebuild(out + k.upper(), [bake(ob, basis(ob))])
obs = load("namaqualand_boulder_03")
ob = next(iter(obs.values()))
rebuild("SM_Site_Boulder", [bake(ob, basis(ob))])
obs = load("concrete_road_barrier_02")
ob = next(iter(obs.values()))
rebuild("SM_Site_Barrier", [bake(ob, basis(ob))])

# Grass clumps are 30 cm wide, so patches of them keep the instance count down.
for k, asset, picks, count, spread in (("A", "grass_medium_02", "abcde", 44, 0.9), ("B", "grass_medium_02", "cde", 26, 0.7), ("C", "grass_medium_01", ["large_a", "mid_a", "mid_b", "tall_a", "tall_b", "tall_c"], 40, 0.8)):
    obs = load(asset)
    rnd = random.Random(ord(k))
    parts = []
    for i in range(count):
        p = rnd.choice(picks)
        ob = obs["grass_medium_02_" + p] if asset.endswith("02") else obs["grass_medium_01_" + p + "_LOD0"]
        r, a = spread * math.sqrt(rnd.random()), rnd.random() * 2 * math.pi
        s = rnd.uniform(1.0, 1.9)
        parts.append(bake(ob, Matrix.Translation((r * math.cos(a), r * math.sin(a), -0.01)) @ Matrix.Rotation(rnd.random() * 6.28, 4, "Z") @ Matrix.Scale(s, 4) @ basis(ob)))
    rebuild("SM_Site_Grass_" + k, parts)

# A complete pole from preset 2, stretched to a line pole's height. Wire attaches along its crossarm.
obs = load("modular_electricity_poles")
parts = []
for n, ob in obs.items():
    if n.startswith("preset_02_"):
        parts.append(bake(ob, Matrix.Scale(1.6, 4) @ Matrix.Translation((4.5, 0, 0)) @ ob.matrix_world))
rebuild("SM_Site_PowerPole", parts)

# One unit of wire along +X, 1 m long with 1 m of sag. Instances are scaled to the span and sag.
n = 24
pts = [(i / n, 0, -4 * (i / n) * (1 - i / n)) for i in range(n + 1)]
v, f = [], []
for p in pts:
    v += [(p[0], 0.5, p[2]), (p[0], -0.5, p[2])]
f = [(2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2) for i in range(n)]
clear()
add("flat", v, f, "Wire", True)
save("SM_Site_Wire")
