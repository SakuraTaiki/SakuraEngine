"""Create the Prism Beacon goal and export OBJ/MTL/PNG runtime assets."""

from pathlib import Path
import math
import bpy
from mathutils import Matrix, Vector


ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "project" / "Resources" / "Goal" / "PrismBeacon"
OUT.mkdir(parents=True, exist_ok=True)
PNG = OUT / "prism_beacon.png"

COLORS = [
    (0.035, 0.045, 0.075, 1.0), # dark foundation
    (0.34, 0.22, 0.07, 1.0),    # aged gold shadow
    (0.82, 0.57, 0.13, 1.0),    # restrained gold
    (1.00, 0.82, 0.30, 1.0),    # gold highlight
    (0.055, 0.72, 0.82, 1.0),   # cyan prism
    (0.58, 0.94, 1.00, 1.0),    # bright cyan core
    (0.76, 0.79, 0.84, 1.0),    # pale stone metal
    (0.24, 0.10, 0.32, 1.0),    # violet inset
]


def clear_scene():
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)


def make_texture():
    width, height = 512, 64
    image = bpy.data.images.new("PrismBeaconPalette", width=width, height=height, alpha=True)
    pixels = [0.0] * (width * height * 4)
    band = width // len(COLORS)
    for y in range(height):
        for x in range(width):
            local_x = x % band
            color = list(COLORS[min(x // band, len(COLORS) - 1)])
            # Sparse intentional wear on the metal rather than procedural noise.
            if (y == 17 and 10 < local_x < 32) or (y == 46 and 38 < local_x < 56):
                color[0] *= 0.78
                color[1] *= 0.78
                color[2] *= 0.78
            if min(local_x, band - 1 - local_x, y, height - 1 - y) < 2:
                color[0] *= 0.82
                color[1] *= 0.82
                color[2] *= 0.82
            p = (y * width + x) * 4
            pixels[p:p + 4] = color
    image.pixels = pixels
    image.filepath_raw = str(PNG)
    image.file_format = "PNG"
    image.save()
    return image


def make_material(image):
    material = bpy.data.materials.new("PrismBeaconMaterial")
    material.use_nodes = True
    nodes = material.node_tree.nodes
    links = material.node_tree.links
    for node in list(nodes):
        nodes.remove(node)
    output = nodes.new("ShaderNodeOutputMaterial")
    shader = nodes.new("ShaderNodeBsdfPrincipled")
    texture = nodes.new("ShaderNodeTexImage")
    texture.image = image
    texture.interpolation = "Closest"
    shader.inputs["Roughness"].default_value = 0.48
    shader.inputs["Metallic"].default_value = 0.28
    links.new(texture.outputs["Color"], shader.inputs["Base Color"])
    links.new(shader.outputs["BSDF"], output.inputs["Surface"])
    return material


def set_uv(obj, palette):
    layer = obj.data.uv_layers.active or obj.data.uv_layers.new(name="UVMap")
    u = (palette + 0.5) / len(COLORS)
    for loop in layer.data:
        loop.uv = (u, 0.5)


def box(name, location, size, palette, material, bevel=0.025, rotation=(0, 0, 0)):
    bpy.ops.mesh.primitive_cube_add(location=location, rotation=rotation)
    obj = bpy.context.object
    obj.name = name
    obj.scale = tuple(value * 0.5 for value in size)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    modifier = obj.modifiers.new("Crafted bevel", "BEVEL")
    modifier.width = bevel
    modifier.segments = 2
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.modifier_apply(modifier=modifier.name)
    obj.data.materials.append(material)
    set_uv(obj, palette)
    return obj


def crystal(name, location, radius, scale, palette, material):
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=radius, location=location)
    obj = bpy.context.object
    obj.name = name
    obj.scale = scale
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    obj.data.materials.append(material)
    set_uv(obj, palette)
    return obj


def build(material):
    parts = []
    for side in (-1, 1):
        parts.append(box("Pillar", (side*.36, .17, 0), (.13, .92, .52), 2, material))
        parts.append(box("PillarInlay", (side*.36, .17, -.27), (.055,.72,.025), 4, material, .01))
    parts.append(box("Lintel", (0,.64,0), (.92,.16,.56), 2, material, .04))
    parts.append(box("Interior", (0,.16,.25), (.63,.85,.04), 7, material, .01))
    parts.append(crystal("CrownPrism", (0,.89,0), .22, (.82,.78,.62), 5, material))
    return parts, [
        box("DoorLeaf", (0,.16,-.24), (.58,.83,.065), 1, material),
        box("DoorGlass", (0,.19,-.278), (.40,.64,.025), 4, material, .012),
        box("DoorInlay", (0,.19,-.295), (.065,.46,.016), 5, material, .007),
        box("DoorHandle", (.205,.12,-.306), (.05,.095,.04), 3, material, .01),
    ]


def export(parts, filename, pivot=(0,0,0)):
    bpy.ops.object.select_all(action="DESELECT")
    for part in parts:
        part.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    bpy.ops.object.join()
    model = bpy.context.object
    model.name = filename
    # Convert authored game XY to Blender Z-up before OBJ export.
    basis = Matrix(((1,0,0,0),(0,0,-1,0),(0,1,0,0),(0,0,0,1)))
    model.data.transform(basis @ Matrix.Translation(-Vector(pivot)) @ model.matrix_world)
    model.matrix_world = Matrix.Identity(4)
    bpy.ops.wm.obj_export(
        filepath=str(OUT / (filename + ".obj")),
        export_selected_objects=True,
        export_materials=True,
        export_triangulated_mesh=True,
        forward_axis="NEGATIVE_Z",
        up_axis="Y",
        path_mode="RELATIVE",
    )


clear_scene()
texture = make_texture()
material = make_material(texture)
frame, door = build(material)
# Keep the editable source as separate frame/door pieces; export disposable copies.
bpy.context.preferences.filepaths.save_version = 0
bpy.ops.wm.save_as_mainfile(filepath=str(OUT / "prism_beacon.blend"))

def copies(parts):
    result = []
    for part in parts:
        obj = part.copy()
        obj.data = part.data.copy()
        bpy.context.collection.objects.link(obj)
        result.append(obj)
    return result

export(copies(frame + door), "prism_beacon")
export(copies(frame), "prism_beacon_frame")
export(copies(door), "prism_beacon_door", (-.29, 0, -.24))
print(f"PRISM_BEACON_EXPORTED:{OUT}")
