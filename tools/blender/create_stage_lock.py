"""Bake the stage-select lock props to OBJ and keep the editable scene."""
from pathlib import Path
from math import cos, sin, tau, pi
import bpy

out = Path(__file__).resolve().parents[2] / "project/Resources/UI/StageSelect"
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
palette = [(.10,.16,.23), (.30,.43,.56), (.66,.80,.90),
           (.27,.15,.045), (.57,.34,.09), (.83,.63,.26), (.10,.66,.76)]
image = bpy.data.images.new("StageLockPalette", 112, 16)
image.pixels.foreach_set([c for _ in range(16) for x in range(112)
                          for c in (*palette[x//16], 1.0)])
image.filepath_raw = str(out / "stage_lock_palette.png")
image.file_format = "PNG"
image.save()
material = bpy.data.materials.new("StageLockMetal")
material.use_nodes = True
node = material.node_tree.nodes.new("ShaderNodeTexImage")
node.image = image
shader = next(n for n in material.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
material.node_tree.links.new(node.outputs[0], shader.inputs[0])

def mesh(name, verts, faces, tones):
    data = bpy.data.meshes.new(name)
    data.from_pydata(verts, [], faces)
    data.update()
    obj = bpy.data.objects.new(name, data)
    bpy.context.collection.objects.link(obj)
    data.materials.append(material)
    uv = data.uv_layers.new()
    for face, tone in zip(data.polygons, tones):
        for loop in face.loop_indices:
            uv.data[loop].uv = ((tone+.5)/len(palette), .5)
    return obj

def tube(name, points, radius, colors, closed=True):
    verts, faces, tones = [], [], []
    n, sides = len(points), 8
    for i, (x,y) in enumerate(points):
        before = points[(i-1)%n] if closed or i else points[i]
        after = points[(i+1)%n] if closed or i<n-1 else points[i]
        dx,dy = after[0]-before[0],after[1]-before[1]
        length = (dx*dx+dy*dy)**.5
        for j in range(sides):
            a = tau*j/sides
            verts.append((x+dy/length*radius*cos(a), y-dx/length*radius*cos(a), radius*sin(a)))
    for i in range(n if closed else n-1):
        for j in range(sides):
            k,l = (i+1)%n,(j+1)%sides
            faces.append((i*sides+j,k*sides+j,k*sides+l,i*sides+l))
            tones.append(colors[j])
    if not closed:
        faces += [tuple(reversed(range(sides))), tuple(range((n-1)*sides,n*sides))]
        tones += [colors[0],colors[0]]
    return mesh(name, verts, faces, tones)

def plate(name, outline, front, back, face_color, edge_color):
    n=len(outline)
    verts=[(x,y,z) for z in (front,back) for x,y in outline]
    faces=[tuple(reversed(range(n))),tuple(range(n,2*n))]
    faces += [(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)]
    return mesh(name,verts,faces,[face_color,edge_color]+[edge_color]*n)

link=tube("stage_chain_link", [(0.174*cos(i*tau/20),.074*sin(i*tau/20)) for i in range(20)],
          .027,[0,0,1,2,1,1,0,0])
arc=[(.215*cos(a),.13+.205*sin(a)) for a in [i*pi/12 for i in range(13)]]
shackle=tube("stage_lock_shackle", [(.215,-.12),*arc,(-.215,-.12)],
             .051,[0,1,1,2,2,1,0,0],False)
def octagon(w,h,cut,y=0):
    return [(-w+cut,y-h),(w-cut,y-h),(w,y-h+cut),(w,y+h-cut),
            (w-cut,y+h),(-w+cut,y+h),(-w,y+h-cut),(-w,y-h+cut)]
case=plate("case",octagon(.39,.245,.065,-.10),-.10,.12,4,3)
rim=plate("bezel",octagon(.34,.20,.056,-.095),-.125,-.10,5,4)
key=plate("keyhole",[(-.037,-.20),(.037,-.20),(.020,-.105),(.047,-.075),
                     (.036,-.030),(-.036,-.030),(-.047,-.075),(-.020,-.105)],-.14,-.125,0,0)
pins=[plate("pin",[(x+.033*cos(i*tau/8),y+.033*sin(i*tau/8)) for i in range(8)],
            -.139,-.125,6,3) for x in (-.247,.247) for y in (-.21,.024)]

# Game coordinates are XY with Z depth. Convert the editable meshes to Blender Z-up.
for obj in bpy.context.scene.objects:
    for vert in obj.data.vertices:
        x,y,z=vert.co
        vert.co=(x,-z,y)
bpy.context.preferences.filepaths.save_version = 0
bpy.ops.wm.save_as_mainfile(filepath=str(out / "stage_lock.blend"))
for name, parts in [(link.name,[link]),(shackle.name,[shackle]),("stage_lock_body",[case,rim,key,*pins])]:
    bpy.ops.object.select_all(action="DESELECT")
    for obj in parts:
        obj.select_set(True)
    bpy.ops.wm.obj_export(filepath=str(out/f"{name}.obj"), export_selected_objects=True,
                          export_triangulated_mesh=True, forward_axis="NEGATIVE_Z",
                          up_axis="Y", path_mode="RELATIVE")
