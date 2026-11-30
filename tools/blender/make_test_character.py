# CustomEngine 테스트용 캐릭터 생성 (Blender 5.x, 헤드리스)
#   blender -b --factory-startup -P tools/blender/make_test_character.py -- <출력 폴더>
# 만드는 파일 (모두 이 스크립트로 직접 생성 → 저작권 문제 없음):
#   Bot.fbx        : 로봇 캐릭터 메시 + 스켈레톤 + 애니메이션 Idle / Wave / Walk
#   BotHeavy.fbx   : 같은 뼈 구조의 다른 체형 메시 (애니메이션 없음) → 스켈레톤 공유 시험
#   Bot_Dance.fbx  : 스켈레톤 + 애니메이션 Dance 만 (메시 없음) → 공유 스켈레톤에 애니메이션 추가 시험
import bpy, sys, math, os
from mathutils import Vector

out_dir = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else os.getcwd()
os.makedirs(out_dir, exist_ok=True)

# 뼈: 이름, 머리, 꼬리, 부모 (Blender Z-up, 단위 m, T 포즈)
BONES = [
    ("Hips",       (0, 0, 0.95), (0, 0, 1.10), None),
    ("Spine",      (0, 0, 1.10), (0, 0, 1.45), "Hips"),
    ("Head",       (0, 0, 1.45), (0, 0, 1.80), "Spine"),
    ("UpperArm.L", (0.18, 0, 1.40), (0.45, 0, 1.40), "Spine"),
    ("LowerArm.L", (0.45, 0, 1.40), (0.72, 0, 1.40), "UpperArm.L"),
    ("UpperArm.R", (-0.18, 0, 1.40), (-0.45, 0, 1.40), "Spine"),
    ("LowerArm.R", (-0.45, 0, 1.40), (-0.72, 0, 1.40), "UpperArm.R"),
    ("Thigh.L",    (0.10, 0, 0.95), (0.10, 0, 0.50), "Hips"),
    ("Shin.L",     (0.10, 0, 0.50), (0.10, 0, 0.06), "Thigh.L"),
    ("Thigh.R",    (-0.10, 0, 0.95), (-0.10, 0, 0.50), "Hips"),
    ("Shin.R",     (-0.10, 0, 0.50), (-0.10, 0, 0.06), "Thigh.R"),
]


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_material(name, rgb):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (*rgb, 1.0)
    m.diffuse_color = (*rgb, 1.0)
    return m


def make_armature():
    arm_data = bpy.data.armatures.new("BotRig")
    arm = bpy.data.objects.new("Armature", arm_data)
    bpy.context.collection.objects.link(arm)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode="EDIT")
    eb = {}
    for name, head, tail, parent in BONES:
        b = arm_data.edit_bones.new(name)
        b.head, b.tail = Vector(head), Vector(tail)
        if parent:
            b.parent = eb[parent]
            b.use_connect = False
        eb[name] = b
    bpy.ops.object.mode_set(mode="OBJECT")
    return arm


def box(bm_verts, bm_faces, center, size):
    cx, cy, cz = center
    sx, sy, sz = (s * 0.5 for s in size)
    base = len(bm_verts)
    for dz in (-sz, sz):
        for dy in (-sy, sy):
            for dx in (-sx, sx):
                bm_verts.append((cx + dx, cy + dy, cz + dz))
    f = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    for q in f:
        bm_faces.append(tuple(base + i for i in q))
    return list(range(base, base + 8))


def make_body(arm, name, thick, colors):
    """뼈마다 상자 하나 (강체 가중치). thick = 몸 두께 배율"""
    verts, faces, groups, face_mat = [], [], {}, []
    for bname, head, tail, _ in BONES:
        h, t = Vector(head), Vector(tail)
        c = (h + t) * 0.5
        d = t - h
        L = d.length
        w = 0.16 * thick
        if bname == "Head":
            size = (0.30 * thick, 0.28 * thick, L * 0.95)
        elif bname in ("Hips", "Spine"):
            size = (0.34 * thick, 0.22 * thick, L * 1.02)
        else:
            size = (w, w, L * 0.92) if abs(d.z) > abs(d.x) else (L * 0.92, w, w)
        idx = box(verts, faces, c, size)
        groups[bname] = idx
        mat = 1 if bname in ("Head", "LowerArm.L", "LowerArm.R") else 0
        face_mat += [mat] * 6
    me = bpy.data.meshes.new(name + "Mesh")
    me.from_pydata(verts, [], faces)
    me.update()
    obj = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(make_material(name + "_Body", colors[0]))
    obj.data.materials.append(make_material(name + "_Accent", colors[1]))
    for i, p in enumerate(me.polygons):
        p.material_index = face_mat[i]
    for bname, idx in groups.items():
        vg = obj.vertex_groups.new(name=bname)
        vg.add(idx, 1.0, "REPLACE")
    obj.parent = arm
    mod = obj.modifiers.new("Armature", "ARMATURE")
    mod.object = arm
    return obj


def key_rot(arm, action_name, frames, keys):
    """keys: {bone: [(frame, (x, y, z) 도), ...]}"""
    act = bpy.data.actions.new(action_name)
    act.use_fake_user = True
    arm.animation_data_create()
    arm.animation_data.action = act
    for pb in arm.pose.bones:
        pb.rotation_mode = "XYZ"
    for bone, ks in keys.items():
        pb = arm.pose.bones[bone]
        for frame, rot in ks:
            pb.rotation_euler = tuple(math.radians(a) for a in rot)
            pb.keyframe_insert("rotation_euler", frame=frame)
    for bone in [b[0] for b in BONES]:  # 키 없는 뼈도 기본 자세 키
        pb = arm.pose.bones[bone]
        if bone not in keys:
            pb.rotation_euler = (0, 0, 0)
            pb.keyframe_insert("rotation_euler", frame=1)
    act.frame_range = (1, frames)
    return act


def key_loc(arm, bone, ks):
    pb = arm.pose.bones[bone]
    for frame, loc in ks:
        pb.location = loc
        pb.keyframe_insert("location", frame=frame)


def make_actions(arm, with_dance=False, only_dance=False):
    acts = []
    if not only_dance:
        a = key_rot(arm, "Idle", 61, {
            "Spine": [(1, (0, 0, 0)), (31, (4, 0, 0)), (61, (0, 0, 0))],
            "UpperArm.L": [(1, (0, 0, -70)), (31, (0, 0, -66)), (61, (0, 0, -70))],
            "UpperArm.R": [(1, (0, 0, 70)), (31, (0, 0, 66)), (61, (0, 0, 70))],
            "Head": [(1, (0, 0, 0)), (31, (0, 0, 8)), (61, (0, 0, 0))],
        })
        key_loc(arm, "Hips", [(1, (0, 0, 0)), (31, (0, -0.03, 0)), (61, (0, 0, 0))])
        acts.append(a)
        acts.append(key_rot(arm, "Wave", 49, {
            "UpperArm.L": [(1, (0, 0, -70)), (49, (0, 0, -70))],
            "UpperArm.R": [(1, (0, 0, 70)), (9, (0, 0, -60)), (49, (0, 0, -60))],
            "LowerArm.R": [(1, (0, 0, 0)), (9, (0, 0, -20)), (17, (0, 0, 25)), (25, (0, 0, -20)), (33, (0, 0, 25)), (41, (0, 0, -20)), (49, (0, 0, 0))],
            "Head": [(1, (0, 0, 0)), (9, (0, 0, -12)), (49, (0, 0, -12))],
        }))
        acts.append(key_rot(arm, "Walk", 33, {
            "Thigh.L": [(1, (30, 0, 0)), (17, (-30, 0, 0)), (33, (30, 0, 0))],
            "Thigh.R": [(1, (-30, 0, 0)), (17, (30, 0, 0)), (33, (-30, 0, 0))],
            "Shin.L": [(1, (-10, 0, 0)), (9, (-45, 0, 0)), (17, (-5, 0, 0)), (33, (-10, 0, 0))],
            "Shin.R": [(1, (-5, 0, 0)), (17, (-10, 0, 0)), (25, (-45, 0, 0)), (33, (-5, 0, 0))],
            "UpperArm.L": [(1, (-25, 0, -72)), (17, (25, 0, -72)), (33, (-25, 0, -72))],
            "UpperArm.R": [(1, (25, 0, 72)), (17, (-25, 0, 72)), (33, (25, 0, 72))],
        }))
    if with_dance or only_dance:
        acts.append(key_rot(arm, "Dance", 41, {
            "Hips": [(1, (0, 0, 0)), (11, (0, 0, 20)), (21, (0, 0, 0)), (31, (0, 0, -20)), (41, (0, 0, 0))],
            "UpperArm.L": [(1, (0, 0, -10)), (11, (0, 0, 40)), (21, (0, 0, -10)), (31, (0, 0, 40)), (41, (0, 0, -10))],
            "UpperArm.R": [(1, (0, 0, 10)), (11, (0, 0, -40)), (21, (0, 0, 10)), (31, (0, 0, -40)), (41, (0, 0, 10))],
            "Head": [(1, (0, 0, 0)), (11, (15, 0, 0)), (21, (0, 0, 0)), (31, (15, 0, 0)), (41, (0, 0, 0))],
            "Thigh.L": [(1, (0, 0, 0)), (11, (20, 0, 0)), (21, (0, 0, 0)), (41, (0, 0, 0))],
            "Thigh.R": [(1, (0, 0, 0)), (21, (0, 0, 0)), (31, (20, 0, 0)), (41, (0, 0, 0))],
        }))
    arm.animation_data.action = acts[0]
    return acts


def export(path, objs, anims):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.export_scene.fbx(
        filepath=path, use_selection=True, object_types={"ARMATURE", "MESH"},
        add_leaf_bones=False, bake_anim=anims, bake_anim_use_all_actions=anims,
        bake_anim_use_nla_strips=False, bake_anim_force_startend_keying=True,
        apply_scale_options="FBX_SCALE_ALL", armature_nodetype="NULL")
    print("내보냄:", path)


# 1) Bot: 메시 + Idle/Wave/Walk
reset()
arm = make_armature()
body = make_body(arm, "Bot", 1.0, ((0.30, 0.45, 0.70), (0.95, 0.60, 0.20)))
make_actions(arm)
export(os.path.join(out_dir, "Bot.fbx"), [arm, body], True)

# 2) BotHeavy: 같은 뼈 구조, 두꺼운 체형·다른 색, 애니메이션 없음
reset()
arm = make_armature()
body = make_body(arm, "BotHeavy", 1.6, ((0.55, 0.25, 0.25), (0.90, 0.85, 0.30)))
export(os.path.join(out_dir, "BotHeavy.fbx"), [arm, body], False)

# 3) Bot_Dance: 스켈레톤 + Dance 애니메이션만
reset()
arm = make_armature()
make_actions(arm, only_dance=True)
export(os.path.join(out_dir, "Bot_Dance.fbx"), [arm], True)
