"""Generate the extruded controls screen and its runtime OBJ."""

from pathlib import Path

import bpy


ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "project" / "Resources" / "UI" / "Controls"
ROWS = (
    ("操作説明", 2.95, 1.28),
    ("移動：A / D ・ 左スティック", 1.57, 0.68),
    ("ジャンプ：Space ・ パッドのA", 0.70, 0.68),
    ("空中ダッシュ：Shift ・ RB", -0.17, 0.68),
    ("踏みつけ：敵に上から着地", -1.04, 0.68),
    ("Enter / A：次へ　 Esc：戻る", -2.52, 0.52),
)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    texture_path = OUT / "controls.png"
    image = bpy.data.images.new("Controls pearl", width=4, height=4)
    image.pixels = [0.80, 0.94, 1.0, 1.0] * 16
    image.filepath_raw = str(texture_path)
    image.file_format = "PNG"
    image.save()

    material = bpy.data.materials.new("ControlsPearl")
    material.use_nodes = True
    shader = material.node_tree.nodes.get("Principled BSDF")
    texture = material.node_tree.nodes.new("ShaderNodeTexImage")
    texture.image = image
    material.node_tree.links.new(texture.outputs["Color"], shader.inputs["Base Color"])
    image.pack()

    font_path = Path("C:/Windows/Fonts/YuGothB.ttc")
    if not font_path.is_file():
        raise RuntimeError("Japanese font Yu Gothic Bold is required for this asset.")
    font = bpy.data.fonts.load(str(font_path))
    for index, (label, y, size) in enumerate(ROWS):
        object_name = f"ControlsRow{index}"
        curve = bpy.data.curves.new(object_name, "FONT")
        curve.body = label
        curve.align_x = "CENTER"
        curve.align_y = "CENTER"
        curve.size = size
        curve.extrude = 0.070 if index == 0 else 0.048
        curve.bevel_depth = 0.010 if index == 0 else 0.007
        curve.bevel_resolution = 1
        curve.resolution_u = 8
        curve.font = font
        obj = bpy.data.objects.new(object_name, curve)
        obj.location.y = y
        obj.data.materials.append(material)
        bpy.context.collection.objects.link(obj)
        bpy.context.view_layer.update()
        if obj.dimensions.x > 10.4:
            curve.size *= 10.4 / obj.dimensions.x

    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=str(OUT / "controls.blend"))
    bpy.ops.object.select_all(action="SELECT")
    bpy.context.view_layer.objects.active = bpy.data.objects["ControlsRow0"]
    bpy.ops.object.convert(target="MESH")
    bpy.ops.wm.obj_export(
        filepath=str(OUT / "controls.obj"), export_selected_objects=True,
        export_triangulated_mesh=True, export_materials=True, path_mode="STRIP")


if __name__ == "__main__":
    main()
