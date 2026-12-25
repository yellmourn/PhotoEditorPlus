# Makes the little robot the checks open (our own model): blender --background --python make_robot.py -- <folder>
import math
import os
import sys

import bpy

out = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)


def material(name, color, rough=0.5, metal=0.0, image=None):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*color, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    if image:
        t = m.node_tree.nodes.new("ShaderNodeTexImage")
        t.image = image
        m.node_tree.links.new(t.outputs[0], b.inputs["Base Color"])
    return m


stripes = bpy.data.images.new("stripes", 32, 32)
stripes.pixels = [c for y in range(32) for x in range(32) for c in ((0.9, 0.9, 0.85, 1) if (y // 4) % 2 else (0.85, 0.35, 0.1, 1))]
stripes.pack()
body = material("Body", (0.75, 0.78, 0.8), 0.45)
steel = material("Steel", (0.45, 0.47, 0.5), 0.25, 1.0)
scarf = material("Scarf", (1, 1, 1), 0.9, 0.0, stripes)


def done(m, smooth=True, levels=0):
    o = bpy.context.object
    o.data.materials.append(m)
    for p in o.data.polygons:
        p.use_smooth = smooth
    if levels:
        s = o.modifiers.new("Round", "SUBSURF")
        s.levels = s.render_levels = levels
    return o


bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 1.15), scale=(1.5, 1.1, 1.5))
done(body, True, 2).name = "Belly"
bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 2.35), scale=(1.5, 1.3, 1.2))
done(body, True, 2).name = "Head"
bpy.ops.mesh.primitive_torus_add(location=(0, 0, 1.75), major_radius=0.42, minor_radius=0.13, major_segments=24, minor_segments=8)
done(scarf).name = "Scarf"
for x in (-1, 1):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=8, radius=0.13, location=(0.24 * x, -0.42, 2.42))
    done(steel).name = "Eye"
    bpy.ops.mesh.primitive_cylinder_add(vertices=16, radius=0.13, depth=0.8, location=(0.72 * x, 0, 1.15), rotation=(0, math.radians(-25 * x), 0))
    done(steel).name = "Arm"
    bpy.ops.mesh.primitive_cylinder_add(vertices=16, radius=0.16, depth=0.7, location=(0.3 * x, 0, 0.35))
    done(steel).name = "Leg"
bpy.ops.mesh.primitive_cone_add(vertices=12, radius1=0.06, radius2=0.02, depth=0.5, location=(0, 0, 3.0))
done(steel).name = "Antenna"

path = lambda n: os.path.join(out, n)
bpy.ops.wm.save_as_mainfile(filepath=path("robot.blend"), compress=True)
bpy.ops.export_scene.gltf(filepath=path("robot.glb"), export_apply=True)
bpy.ops.export_scene.fbx(filepath=path("robot.fbx"), use_mesh_modifiers=True)
bpy.ops.wm.obj_export(filepath=path("robot.obj"), path_mode="STRIP")
bpy.ops.export_mesh.stl(filepath=path("robot.stl"), global_scale=1)
