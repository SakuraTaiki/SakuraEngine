"""Build the low-poly sphere used by the title's sparkle particles."""

from pathlib import Path

import bpy

root = Path(__file__).resolve().parents[2]
out = root / "project/Resources/Particles/Action/title_sparkle_sphere.obj"
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=10, radius=1.0)
sphere = bpy.context.object
sphere.name = "TitleSparkleSphere"
for face in sphere.data.polygons:
    face.use_smooth = True
bpy.ops.wm.obj_export(
    filepath=str(out),
    export_selected_objects=True,
    export_materials=False,
    export_triangulated_mesh=True,
)
