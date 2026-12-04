"""Run with Blender --background --python tools/build_particle_models.py."""
from pathlib import Path
from math import cos, sin, tau, pi
import sys
import bpy

OUT = Path(__file__).resolve().parents[1] / "project/Resources/Particles/Action"
OUT.mkdir(parents=True, exist_ok=True)


def ring(n, x, y, inner=1.0, phase=0.0):
    return [(cos(phase + i * tau / n) * x * (inner if i % 2 else 1),
             sin(phase + i * tau / n) * y * (inner if i % 2 else 1)) for i in range(n)]


SPECS = {
    "title_glint": (ring(8, .57, .65, .30), .13),
    "title_launch": (ring(10, .72, .72, .51, pi/2), .17),
    "countdown_spark": ([(-.67,-.24),(-.18,-.18),(0,-.70),(.18,-.18),
                         (.67,-.24),(.30,.08),(.41,.50),(0,.27),(-.41,.50),(-.30,.08)], .15),
    "clear_confetti": ([(-.59,-.17),(-.15,-.37),(.54,-.26),(.60,.19),
                        (.04,.33),(-.46,.27)], .07),
    "defeat_shard": ([(-.66,-.41),(.48,-.34),(.26,-.03),(.59,.48),
                       (.01,.34),(-.21,.59)], .25),
    "respawn_fragment": (ring(6, .54, .55), .52),
    "floor_chip": ([(-.58,-.25),(.37,-.51),(.62,.16),(.11,.49),(-.46,.38)], .34),
    "unlock_sliver": ([(-.43,-.51),(.04,-.44),(.52,.62),(.10,.49)], .17),
    "key_glint": (ring(10, .70, .70, .55, pi/2), .16),
    "spring_streak": ([(-.28,-.64),(.28,-.64),(.27,-.06),(.53,-.06),
                       (0,.78),(-.53,-.06),(-.27,-.06)], .15),
    "save_prism": ([(0,-.77),(.47,-.35),(.47,.29),(0,.77),(-.47,.29),(-.47,-.35)], .36),
    "checkpoint_light": (ring(8, .32, .82, .40), .14),
    "goal_firework": (ring(8, .65, .65, .27), .13),
    "dash_streak": ([(-1.12,0),(-.39,-.18),(.77,-.22),(1.12,0),
                     (.77,.22),(-.39,.18)], .13),
    "jump_streak": ([(-.43,-.36),(-.20,-.10),(-.17,.16),(0,.69),(.17,.16),
                     (.20,-.10),(.43,-.36),(0,-.51)][::-1], .14),
    # Keep the existing asset path; this is now a beveled glass-light chip.
    "landing_dust": ([(-.83,-.08),(-.31,-.28),(.48,-.20),(.83,.02),
                       (.29,.28),(-.43,.20)], .16),
}

if "--" in sys.argv:
    names = sys.argv[sys.argv.index("--") + 1:]
    if names:
        SPECS = {name: SPECS[name] for name in names}

for name, (outline, depth) in SPECS.items():
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    n = len(outline)
    signed_area = sum(x * outline[(i+1)%n][1] - y * outline[(i+1)%n][0]
                      for i, (x,y) in enumerate(outline))
    if signed_area < 0:
        outline = outline[::-1]
    vertices = [(x*s, y*s, z) for s,z in ((.67,-depth),(1,0),(.68,depth))
                for x,y in outline]
    faces = [tuple(reversed(range(n))), tuple(range(2*n,3*n))]
    for layer in range(2):
        for i in range(n):
            j = (i+1) % n
            a,b = layer*n, (layer+1)*n
            faces.append((a+i,a+j,b+j,b+i))
    mesh = bpy.data.meshes.new(name)
    # Author silhouettes in game XY, then convert to Blender Z-up.
    mesh.from_pydata([(x, -z, y) for x,y,z in vertices], [], faces)
    mesh.update()
    uv = mesh.uv_layers.new()
    for poly in mesh.polygons:
        for li in poly.loop_indices:
            x,y,_ = vertices[mesh.loops[li].vertex_index]
            uv.data[li].uv = (.5 + x/2.5, .5 + y/2)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.select_set(True)
    size = 64
    img = bpy.data.images.new(name, size, size, alpha=False)
    pixels = []
    for y in range(size):
        for x in range(size):
            h = max(.57, .98 - .24 * abs(x/63-.42) - .30*abs(y/63-.64))
            if name == "landing_dust":
                # Blue glass body with a crisp diagonal reflection.
                highlight = max(0, 1 - abs(y - .72*x - 9) / 6)
                pixels.extend((.55 + .45*highlight, .82 + .18*highlight, .97 + .03*highlight, 1))
                continue
            if name in {"floor_chip", "defeat_shard"}:
                h *= .91 + .09 * ((x*17+y*31+x*y*7)%29)/28
            else:
                h = min(1, h + .10 * max(0, 1-abs(y-x-7)/7))
            pixels.extend((h,h,h,1))
    img.pixels.foreach_set(pixels)
    img.filepath_raw = str(OUT / f"{name}.png")
    img.file_format = "PNG"
    img.save()
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    tex = mat.node_tree.nodes.new("ShaderNodeTexImage")
    tex.image = img
    shader = next(node for node in mat.node_tree.nodes if node.type == "BSDF_PRINCIPLED")
    mat.node_tree.links.new(tex.outputs[0], shader.inputs[0])
    mesh.materials.append(mat)
    bpy.ops.wm.obj_export(filepath=str(OUT / f"{name}.obj"),
                          export_selected_objects=True, forward_axis="NEGATIVE_Z",
                          up_axis="Y", export_triangulated_mesh=True, path_mode="RELATIVE")
