# 최적화 시험용 고폴리 메시 (Blender 5.x 헤드리스, 직접 생성 → 저작권 없음)
#   blender -b --factory-startup -P tools/blender/make_highpoly_rock.py -- <출력 폴더>
# Rock.fbx : 이코스피어 6단계 분할 + 노이즈 변위 (약 8만 삼각형), 재질 1개
import bpy, sys, os, math, random
from mathutils import Vector, noise

out_dir = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else os.getcwd()
os.makedirs(out_dir, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=7, radius=0.6, location=(0, 0, 0.6))
rock = bpy.context.active_object
rock.name = "Rock"
me = rock.data
random.seed(3)
for v in me.vertices:
    p = v.co.copy()
    n = p.normalized()
    d = noise.fractal(p * 2.2, 0.6, 2.0, 5) * 0.18 + noise.noise(p * 7.0) * 0.03
    v.co = p + n * d
    v.co.z *= 0.75
me.update()
for poly in me.polygons:
    poly.use_smooth = True
mat = bpy.data.materials.new("RockMat")
mat.use_nodes = True
mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.45, 0.42, 0.38, 1.0)
mat.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.85
me.materials.append(mat)
print("삼각형:", sum(len(p.vertices) - 2 for p in me.polygons))
bpy.ops.export_scene.fbx(filepath=os.path.join(out_dir, "Rock.fbx"), use_selection=False, object_types={"MESH"},
                         apply_scale_options="FBX_SCALE_ALL", bake_anim=False)
print("내보냄:", os.path.join(out_dir, "Rock.fbx"))
