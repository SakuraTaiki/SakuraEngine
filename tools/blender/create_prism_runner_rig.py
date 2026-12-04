"""Convert the current Prism Runner into an animation-ready Blender asset.

The runtime OBJ remains untouched so the current game appearance is preserved.
The generated BLEND/GLB contain an armature and deterministic rigid-ish weights
that can be refined when animation clips are authored.
"""

from pathlib import Path
import math
import sys
import bpy
from mathutils import Quaternion, Vector


ROOT = Path(__file__).resolve().parents[2]
PLAYER_DIR = ROOT / "project" / "Resources" / "Player"
SOURCE_OBJ = PLAYER_DIR / "prism_runner.obj"
RIG_BLEND = PLAYER_DIR / "prism_runner_rigged.blend"
RIG_GLB = PLAYER_DIR / "prism_runner_rigged.glb"

def mirror_face_panel():
    """Add the missing far-side visor and eye without mirroring the whole runner."""
    lines = SOURCE_OBJ.read_text(encoding="utf-8").splitlines()
    marker = "# Far-side face panel"
    if marker in lines:
        return
    vertices = [tuple(map(float, line.split()[1:])) for line in lines if line.startswith("v ")]
    uvs = [tuple(map(float, line.split()[1:])) for line in lines if line.startswith("vt ")]
    faces = []
    for line in lines:
        if not line.startswith("f "):
            continue
        indices = [tuple(map(int, ref.split("/"))) for ref in line.split()[1:]]
        if all(
            -0.22 <= vertices[vi-1][0] <= -0.055
            and 0.27 <= vertices[vi-1][1] <= 0.34
            and vertices[vi-1][2] < -0.175
            and uvs[ti-1] in {(0.875, 0.75), (0.125, 0.25)}
            for vi, ti in indices
        ):
            faces.append(indices)
    if not faces:
        raise RuntimeError("No near-side face panel found")
    mirrored = {}
    extra_vertices = []
    extra_faces = []
    for face in faces:
        refs = []
        for vi, ti in reversed(face):
            if vi not in mirrored:
                x, y, z = vertices[vi-1]
                extra_vertices.append(f"v {x:.6f} {y:.6f} {-z:.6f}")
                mirrored[vi] = len(vertices) + len(extra_vertices)
            refs.append(f"{mirrored[vi]}/{ti}")
        extra_faces.append("f " + " ".join(refs))
    first_uv = next(i for i, line in enumerate(lines) if line.startswith("vt "))
    lines[first_uv:first_uv] = [marker, *extra_vertices]
    SOURCE_OBJ.write_text("\n".join([*lines, *extra_faces]) + "\n", encoding="utf-8")

def clear_scene():
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)


def import_runner():
    bpy.ops.wm.obj_import(filepath=str(SOURCE_OBJ), forward_axis="NEGATIVE_Y", up_axis="Z")
    meshes = [obj for obj in bpy.context.selected_objects if obj.type == "MESH"]
    if not meshes:
        raise RuntimeError("Prism Runner OBJ did not contain a mesh")
    mesh = meshes[0]
    mesh.name = "PrismRunner_Mesh"
    mesh.data.name = "PrismRunner_Geometry"
    return mesh


BOOSTER_BONES = ("Booster_Upper", "Booster_Lower")
LIMB_BONES = tuple(f"{part}_{side}" for side in ("Near", "Far")
                   for part in ("Forearm", "Hand", "Shin", "Foot"))


def add_booster_parts(body):
    """Keep the original silhouette and atlas; add recessed core and hinged plates."""
    parts = []
    def box(name, center, size, uv, bone):
        x, y, z = center
        a, b, c = (d / 2 for d in size)
        vertices = [(x+i*a, y+j*b, z+k*c) for i,j,k in
                    [(-1,-1,-1),(1,-1,-1),(1,1,-1),(-1,1,-1),
                     (-1,-1,1),(1,-1,1),(1,1,1),(-1,1,1)]]
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(vertices, [], [(3,2,1,0),(4,5,6,7),(0,1,5,4),
                                        (1,2,6,5),(2,3,7,6),(3,0,4,7)])
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(obj)
        obj.matrix_world = body.matrix_world.copy()
        mesh.materials.append(body.data.materials[0])
        layer = mesh.uv_layers.new(name=body.data.uv_layers.active.name)
        for loop in layer.data:
            loop.uv = uv
        obj.vertex_groups.new(name=bone).add(list(range(8)), 1.0, "REPLACE")
        parts.append(obj)

    box("Booster socket", (.292,.058,.023), (.12,.17,.24), (.875,.25), "Backpack")
    box("Recessed blue core", (.366,.058,.023), (.025,.07,.16), (.375,.25), "Backpack")
    for sign, bone in zip((1,-1), BOOSTER_BONES):
        box(bone + " white plate", (.352,.058+sign*.056,.023),
            (.13,.095,.235), (.125,.75), bone)
        box(bone + " cyan seam", (.419,.058+sign*.022,.023),
            (.010,.013,.17), (.375,.25), bone)
    bpy.ops.object.select_all(action="DESELECT")
    for obj in [body, *parts]:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = body
    bpy.ops.object.join()


def make_armature():
    armature_data = bpy.data.armatures.new("PrismRunner_Armature")
    armature = bpy.data.objects.new("PrismRunner_Rig", armature_data)
    bpy.context.collection.objects.link(armature)
    armature.show_in_front = True
    bpy.context.view_layer.objects.active = armature
    armature.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")

    def bone(name, head, tail, parent=None):
        result = armature_data.edit_bones.new(name)
        result.head = head
        result.tail = tail
        if parent:
            result.parent = armature_data.edit_bones[parent]
        return result

    # The CG2 model is authored in the X/Y gameplay plane, with Z as depth.
    bone("Root", (0.0, -0.46, 0.0), (0.0, -0.31, 0.0))
    bone("Pelvis", (0.0, -0.31, 0.0), (0.0, -0.10, 0.0), "Root")
    bone("Spine", (0.0, -0.10, 0.0), (0.0, 0.18, 0.0), "Pelvis")
    bone("Neck", (0.0, 0.115, 0.0), (0.0, 0.18, 0.0), "Spine")
    bone("Head", (0.0, 0.18, 0.0), (0.0, 0.47, 0.0), "Neck")
    for side, arm_x, arm_z, leg_x, leg_z in (
        ("Near", -.173, -.128, -.077, -.068),
        ("Far", .134, .122, .083, .073),
    ):
        shoulder, elbow = (arm_x,.084,arm_z), (arm_x,.044,arm_z)
        wrist, fingers = (arm_x,-.097,arm_z), (arm_x,-.168,arm_z)
        hip, knee = (leg_x,-.111,leg_z), (leg_x,-.248,leg_z)
        ankle, toe = (leg_x,-.378,leg_z), (leg_x-.10,-.402,leg_z)
        bone(f"Arm_{side}", shoulder, elbow, "Spine")
        bone(f"Forearm_{side}", elbow, wrist, f"Arm_{side}")
        bone(f"Hand_{side}", wrist, fingers, f"Forearm_{side}")
        bone(f"Leg_{side}", hip, knee, "Pelvis")
        bone(f"Shin_{side}", knee, ankle, f"Leg_{side}")
        bone(f"Foot_{side}", ankle, toe, f"Shin_{side}")
    # OBJ local +X is the rear (the engine reflects X on import).
    bone("Backpack", (0.17, 0.11, 0.025), (0.30, 0.05, 0.025), "Spine")
    for sign, name in zip((1,-1), BOOSTER_BONES):
        y = .058 + sign*.098
        bone(name, (.285,y,.023), (.410,y,.023), "Backpack")

    bpy.ops.object.mode_set(mode="OBJECT")
    return armature


def limb_shells(mesh):
    """Classify entire connected OBJ shells so armor panels stay rigid."""
    vertices = mesh.data.vertices
    parent = list(range(len(vertices)))
    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    points = {}
    for face in mesh.data.polygons:
        # The source OBJ duplicates vertices per triangle, including UV seams.
        for i in face.vertices:
            key = tuple(round(x, 6) for x in vertices[i].co)
            parent[root(i)] = root(points.setdefault(key, i))
            parent[root(i)] = root(face.vertices[0])
    shells = {}
    for vertex in vertices:
        shells.setdefault(root(vertex.index), []).append(vertex)
    weights = {}
    for shell in shells.values():
        lo = [min(v.co[i] for v in shell) for i in range(3)]
        hi = [max(v.co[i] for v in shell) for i in range(3)]
        side = "Near" if lo[2] + hi[2] < 0.0 else "Far"
        part = None
        if lo[1] < -.13 and hi[1] < -.10 and lo[1] < -.22:
            part = "Foot" if hi[1] <= -.385 else ("Shin" if hi[1] <= -.22 else "Leg")
        elif hi[1] <= .13 and lo[1] >= -.175 and (hi[2] < -.058 or lo[2] > .050):
            if lo[1] <= -.10:
                part = "Hand"
            elif lo[1] < -.045:
                part = "Forearm"
            elif lo[1] >= .04 and (hi[0] < -.11 or lo[0] > .075):
                part = "Arm"
        if part:
            weights.update((v.index, f"{part}_{side}") for v in shell)
    return weights


def assign_weights(mesh, armature):
    names = [
        "Root", "Pelvis", "Spine", "Neck", "Head", "Arm_Near", "Arm_Far",
        "Leg_Near", "Leg_Far", "Backpack", *BOOSTER_BONES, *LIMB_BONES,
    ]
    groups = {name: mesh.vertex_groups.get(name) or mesh.vertex_groups.new(name=name) for name in names}
    tagged = {groups[name].index for name in ("Backpack", *BOOSTER_BONES)}
    backpack_vertices = set()
    for face in mesh.data.polygons:
        coords = [mesh.data.vertices[i].co for i in face.vertices]
        if all(.169 <= p.x <= .322 and -.017 <= p.y <= .137 and
               -.086 <= p.z <= .147 for p in coords):
            backpack_vertices.update(face.vertices)
    if not backpack_vertices:
        raise RuntimeError("Prism Runner backpack geometry not found")
    limbs = limb_shells(mesh)

    for vertex in mesh.data.vertices:
        if any(weight.group in tagged for weight in vertex.groups):
            continue
        x, y, z = vertex.co
        # Use one dominant bone per vertex to preserve the intentionally blocky
        # hard-surface construction instead of bending armour like rubber.
        if vertex.index in backpack_vertices:
            group = "Backpack"
        elif vertex.index in limbs:
            group = limbs[vertex.index]
        elif y >= 0.16:
            group = "Head"
        elif y <= -0.13:
            group = "Leg_Near" if z < 0.0 else "Leg_Far"
        elif abs(z) >= 0.13 and y < 0.16:
            group = "Arm_Near" if z < 0.0 else "Arm_Far"
        elif y < -0.04:
            group = "Pelvis"
        else:
            group = "Spine"
        groups[group].add([vertex.index], 1.0, "REPLACE")

    counts = {name: 0 for name in LIMB_BONES}
    by_index = {groups[name].index: name for name in LIMB_BONES}
    for vertex in mesh.data.vertices:
        for weight in vertex.groups:
            if weight.group in by_index:
                counts[by_index[weight.group]] += 1
    if not all(counts.values()):
        raise RuntimeError(f"Unweighted limb joint: {counts}")
    print(f"Rig limb vertex counts: {counts}")

    modifier = mesh.modifiers.new("PrismRunnerArmature", "ARMATURE")
    modifier.object = armature
    mesh.parent = armature


def add_animation_slots(armature):
    # Empty named actions establish the clip contract without changing the rest pose.
    for name in ("Idle", "Run", "Jump", "Land", "Damage", "Respawn"):
        action = bpy.data.actions.new(name=name)
        action.use_fake_user = True
    armature["animation_clip_contract"] = "Idle,Run,Jump,Land,Damage,Respawn"
    armature["forward_axis_runtime"] = "+X"


def save_and_export(mesh, armature):
    bpy.ops.object.select_all(action="DESELECT")
    mesh.select_set(True)
    armature.select_set(True)
    bpy.context.view_layer.objects.active = armature
    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=str(RIG_BLEND))
    bpy.ops.export_scene.gltf(
        filepath=str(RIG_GLB),
        export_format="GLB",
        use_selection=True,
        export_skins=True,
        export_animations=True,
        export_yup=True,
    )

POSE_BONES = ("Leg_Near", "Leg_Far", "Arm_Near", "Arm_Far", "Backpack", *BOOSTER_BONES,
              *LIMB_BONES, "Spine", "Neck", "Head")


def set_pose(armature, angles, details=None):
    rotations = dict(zip(POSE_BONES[:7], angles))
    rotations.update(details or {})
    for name in POSE_BONES:
        bone = armature.pose.bones[name]
        axis = bone.bone.matrix_local.to_3x3().inverted() @ Vector((0, 0, 1))
        bone.rotation_quaternion = Quaternion(axis, rotations.get(name, 0.0))


def add_keyed_action(armature, name, keys):
    armature.animation_data_create()
    armature.animation_data.action = bpy.data.actions.new(name)
    armature.animation_data.action.use_fake_user = True
    for frame, angles, details in keys:
        set_pose(armature, angles, details)
        for bone_name in POSE_BONES:
            armature.pose.bones[bone_name].keyframe_insert(data_path="rotation_quaternion", frame=frame)


BOOST_POSE = (-.34, .14, -.46, .27, -.16, .95, -.95)
BOOST_DETAIL = {"Shin_Near": .55, "Shin_Far": .26, "Foot_Near": -.14,
                "Foot_Far": -.15, "Forearm_Near": .38, "Forearm_Far": .26,
                "Spine": -.06, "Neck": .04}
# OBJ +X faces the rear. Negative hip rotation raises the knee forward;
# positive knee rotation folds the lower leg back under the body.
JUMP_DETAIL = {"Shin_Near": .57, "Shin_Far": .43, "Foot_Near": -.15,
               "Foot_Far": -.13, "Forearm_Near": .36, "Forearm_Far": .25,
               "Spine": -.05, "Neck": .035}
FALL_DETAIL = {"Shin_Near": .22, "Shin_Far": .18, "Foot_Near": -.09, "Foot_Far": -.08,
               "Forearm_Near": .28, "Forearm_Far": .32}
LAND_DETAIL = {"Shin_Near": .60, "Shin_Far": .60, "Foot_Near": -.28,
               "Foot_Far": -.28, "Forearm_Near": .32, "Forearm_Far": .32, "Spine": -.10}
VERTICAL_BOOST = ((-.25, -.17, -.30, .19, -.10, .95, -.95),
                  {"Shin_Near": .52, "Shin_Far": .44, "Foot_Near": -.18,
                   "Foot_Far": -.14, "Forearm_Near": .30, "Forearm_Far": .25})
VERTICAL_AIR = ((-.22, -.13, -.25, .16),
                {"Shin_Near": .45, "Shin_Far": .36, "Foot_Near": -.15,
                 "Foot_Far": -.12, "Forearm_Near": .26, "Forearm_Far": .20})
MOVING_AIR = ((-.36, -.16, -.41, .25), JUMP_DETAIL)


def midpoint(start, end):
    a, da = start
    b, db = end
    angles = tuple((x+y)*.5 for x,y in zip((*a, 0., 0., 0.)[:7], (*b, 0., 0., 0.)[:7]))
    details = {name: (da.get(name, 0.) + db.get(name, 0.))*.5 for name in sorted(da.keys() | db.keys())}
    return angles, details


def game_poses():
    poses = [("idle", (), {})]
    for i in range(12):
        phase = i * math.tau / 12
        stride = math.sin(phase)
        near = max(0, math.cos(phase))
        far = max(0, -math.cos(phase))
        poses.append((f"walk_{i:02d}", (.48*stride, -.48*stride, -.32*stride, .32*stride),
                      {"Shin_Near": -.48*near, "Shin_Far": -.48*far,
                       "Foot_Near": .22*near, "Foot_Far": .22*far,
                       "Forearm_Near": .23-.13*stride, "Forearm_Far": .23+.13*stride,
                       "Hand_Near": .07*stride, "Hand_Far": -.07*stride,
                       "Spine": -.055, "Head": .045}))
    poses.extend([
        ("jump", *MOVING_AIR),
        ("jump_boost", BOOST_POSE, BOOST_DETAIL),
        ("jump_mid", *midpoint((BOOST_POSE, BOOST_DETAIL), MOVING_AIR)),
        ("jump_vertical", *VERTICAL_AIR),
        ("jump_vertical_boost", *VERTICAL_BOOST),
        ("jump_vertical_mid", *midpoint(VERTICAL_BOOST, VERTICAL_AIR)),
        ("fall", (-.13, -.06, -.62, -.46), FALL_DETAIL),
        ("land", (-.32, -.32, -.24, -.24), LAND_DETAIL),
    ])
    return poses


def export_game_poses(mesh, armature):
    """Bake lightweight poses for the game's OBJ renderer, using the same atlas."""
    bpy.ops.object.select_all(action="DESELECT")
    mesh.select_set(True)
    for name, angles, details in game_poses():
        if "--boost-only" in sys.argv and name != "jump_boost":
            continue
        set_pose(armature, angles, details)
        bpy.context.view_layer.update()
        path = PLAYER_DIR / f"prism_runner_{name}.obj"
        bpy.ops.wm.obj_export(filepath=str(path), export_selected_objects=True,
                              apply_modifiers=True, export_triangulated_mesh=True,
                              export_materials=False, forward_axis="NEGATIVE_Y", up_axis="Z")
        data = path.read_text(encoding="utf-8")
        first_face = data.index("\nf ")
        path.write_text("mtllib prism_runner.mtl\n" + data[:first_face] +
                        "\nusemtl PrismRunnerAtlas" + data[first_face:], encoding="utf-8")


if "--mirror-face-panel" in sys.argv:
    mirror_face_panel()
clear_scene()
runner = import_runner()
add_booster_parts(runner)
rig = make_armature()
assign_weights(runner, rig)
if "--game-poses" not in sys.argv or "--save-rig" in sys.argv:
    add_animation_slots(rig)
    library = {name: (angles, details) for name, angles, details in game_poses()}
    add_keyed_action(rig, "Walk_Cycle",
        [(1 + i*2, *library[f"walk_{i % 12:02d}"]) for i in range(13)])
    add_keyed_action(rig, "Jump_Land",
        [(frame, *library[pose]) for frame, pose in
         [(1,"idle"), (5,"jump"), (12,"fall"), (18,"land"), (24,"idle")]])
    add_keyed_action(rig, "JumpBoost_OpenClose",
        [(frame, *library[pose]) for frame, pose in
         [(1,"idle"), (4,"jump_boost"), (8,"jump_boost"), (12,"jump_mid"), (16,"jump")]])
    add_keyed_action(rig, "JumpBoost_Vertical",
        [(frame, *library[pose]) for frame, pose in
         [(1,"idle"), (4,"jump_vertical_boost"), (8,"jump_vertical_boost"),
          (12,"jump_vertical_mid"), (16,"jump_vertical"), (24,"land"), (29,"idle")]])
    rig.animation_data.action = bpy.data.actions["JumpBoost_OpenClose"]
    bpy.context.scene.frame_set(1)
    save_and_export(runner, rig)
    print(f"PRISM_RUNNER_RIG_EXPORTED:{RIG_BLEND}:{RIG_GLB}")
    rig.animation_data.action = None
if "--game-poses" in sys.argv:
    export_game_poses(runner, rig)
