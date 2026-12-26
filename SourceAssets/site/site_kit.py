# Shared by the scripts that build the job site's meshes.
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
