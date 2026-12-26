# The bed's two orange side stripes sit 0.1 mm off the white paint, so they flicker. Moves them out about 1 cm. Safe to run again.
# Run: blender -b --factory-startup -P lift_stripes.py -- <SM_ADT_Bed.fbx>
import bpy, sys

LONG = 2.0  # Only the stripes are this long.
AT = 1.2255  # Where they belong, in meters from the middle. The paint is at about 1.216.

path = sys.argv[-1]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=path)
bed = next(o for o in bpy.data.objects if o.type == "MESH")
me = bed.data
orange = next(i for i, m in enumerate(me.materials) if "noir" in m.name)
verts = set()
for p in me.polygons:
    ys = [me.vertices[i].co.y for i in p.vertices]
    if p.material_index == orange and abs(p.normal.x) > 0.99 and max(ys) - min(ys) > LONG:
        verts.update(p.vertices)
for i in verts:
    x = me.vertices[i].co.x
    print("STRIPE", round(x, 4))
    me.vertices[i].co.x = AT if x > 0 else -AT
bpy.ops.object.select_all(action="DESELECT")
bed.select_set(True)
bpy.ops.export_scene.fbx(filepath=path, use_selection=True, object_types={"MESH"}, apply_unit_scale=True, mesh_smooth_type="FACE", bake_anim=False)
