# -*- coding: utf-8 -*-
"""
CustomEngine 포팅 시험용 UE 레벨 만들기 (UE 5.x 에디터 Python).
CustomEngine 의 Rock.fbx·Bot.fbx·벽돌 텍스처를 가져와 머티리얼·레벨(/Game/Maps/PortDemo)을 만든 뒤 ce_export 로 내보낸다.
  UnrealEditor-Cmd.exe <시험프로젝트>.uproject -run=pythonscript -script="make_test_level.py --src C:/CustomEngine/Samples/BotShowcase/Content/source --out C:/Temp/CEPortTest/UEExport"
"""
import os
import sys

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ce_export  # noqa: E402


def arg(name, default=""):
    a = sys.argv
    return a[a.index(name) + 1] if name in a and a.index(name) + 1 < len(a) else default


SRC = arg("--src", "C:/CustomEngine/Samples/BotShowcase/Content/source").replace("\\", "/")
OUT = arg("--out", "C:/Temp/CEPortTest/UEExport").replace("\\", "/")
atools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary


def import_file(path, dest, skeletal=None):
    t = unreal.AssetImportTask()
    t.filename = path
    t.destination_path = dest
    t.automated = True
    t.replace_existing = True
    t.save = True
    if skeletal is not None:
        o = unreal.FbxImportUI()
        o.import_mesh = True
        o.import_as_skeletal = skeletal
        o.import_animations = skeletal
        o.import_materials = False
        o.import_textures = False
        o.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH if skeletal else unreal.FBXImportType.FBXIT_STATIC_MESH
        o.static_mesh_import_data.combine_meshes = True
        t.options = o
    atools.import_asset_tasks([t])
    return list(t.imported_object_paths)


def main():
    for d in ("/Game/Port", "/Game/Maps"):
        if eal.does_directory_exist(d):
            eal.delete_directory(d)
    for d in ("/Game/Port", "/Game/Maps"):
        if not eal.does_directory_exist(d):
            eal.make_directory(d)
    import_file(SRC + "/textures/Brick_BaseColor.png", "/Game/Port/Textures")
    import_file(SRC + "/textures/Brick_Normal.png", "/Game/Port/Textures")
    nrm = unreal.load_asset("/Game/Port/Textures/Brick_Normal")
    nrm.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
    nrm.set_editor_property("srgb", False)
    eal.save_loaded_asset(nrm)
    import_file(SRC + "/Rock.fbx", "/Game/Port/Meshes", skeletal=False)
    import_file(SRC + "/Bot.fbx", "/Game/Port/Characters", skeletal=True)

    # 벽돌 머티리얼 (텍스처 매개변수 2개 + 거칠기 상수)
    m = atools.create_asset("M_PortBrick", "/Game/Port/Materials", unreal.Material, unreal.MaterialFactoryNew())
    bc = mel.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -400, 0)
    bc.set_editor_property("parameter_name", "BaseColorTex")
    bc.set_editor_property("texture", unreal.load_asset("/Game/Port/Textures/Brick_BaseColor"))
    mel.connect_material_property(bc, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
    nm = mel.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -400, 300)
    nm.set_editor_property("parameter_name", "NormalTex")
    nm.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    nm.set_editor_property("texture", nrm)
    mel.connect_material_property(nm, "RGB", unreal.MaterialProperty.MP_NORMAL)
    r = mel.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -400, 600)
    r.set_editor_property("parameter_name", "Roughness")
    r.set_editor_property("default_value", 0.8)
    mel.connect_material_property(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(m)
    eal.save_loaded_asset(m)

    # 금색 인스턴스 (BasicShapeMaterial 의 Color 매개변수)
    base = unreal.load_asset("/Engine/BasicShapes/BasicShapeMaterial")
    mi = atools.create_asset("MI_Gold", "/Game/Port/Materials", unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, base)
    mel.set_material_instance_vector_parameter_value(mi, "Color", unreal.LinearColor(1.0, 0.75, 0.25, 1))
    eal.save_loaded_asset(mi)
    mi2 = atools.create_asset("MI_Red", "/Game/Port/Materials", unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi2, base)
    mel.set_material_instance_vector_parameter_value(mi2, "Color", unreal.LinearColor(0.8, 0.12, 0.1, 1))
    eal.save_loaded_asset(mi2)

    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    les.new_level("/Game/Maps/PortDemo")
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)

    def mesh_actor(label, mesh, loc, rot=(0, 0, 0), scale=(1, 1, 1), mat=None):
        a = eas.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(*loc), unreal.Rotator(roll=rot[0], pitch=rot[1], yaw=rot[2]))
        a.set_actor_label(label)
        a.set_actor_scale3d(unreal.Vector(*scale))
        c = a.static_mesh_component
        c.set_static_mesh(unreal.load_asset(mesh))
        if mat is not None:
            c.set_material(0, mat)
        return a

    # UE: X 앞, Y 오른쪽, Z 위. 카메라는 -X 쪽에서 +X 를 본다 → +Y 에 둔 것이 화면 오른쪽
    mesh_actor("Ground", "/Engine/BasicShapes/Plane", (0, 0, 0), scale=(12, 12, 1), mat=m)
    mesh_actor("GoldCube_Left", "/Engine/BasicShapes/Cube", (0, -250, 50), rot=(0, 0, 30), mat=mi)
    mesh_actor("RedSphere_Right", "/Engine/BasicShapes/Sphere", (100, 250, 75), scale=(1.5, 1.5, 1.5), mat=mi2)
    pillar = mesh_actor("Pillar_Back", "/Engine/BasicShapes/Cylinder", (300, -100, 100), scale=(0.5, 0.5, 2))
    top = mesh_actor("PillarTop", "/Engine/BasicShapes/Cube", (300, -100, 230), scale=(0.7, 0.7, 0.3), mat=mi)
    top.attach_to_actor(pillar, "", unreal.AttachmentRule.KEEP_WORLD, unreal.AttachmentRule.KEEP_WORLD, unreal.AttachmentRule.KEEP_WORLD, False)
    mesh_actor("Rock", "/Game/Port/Meshes/Rock", (150, 30, 0), rot=(0, 0, 45), scale=(1.2, 1.2, 1.2))

    bot = eas.spawn_actor_from_class(unreal.SkeletalMeshActor, unreal.Vector(-100, 100, 0), unreal.Rotator(0, 0, 200))
    bot.set_actor_label("Bot")
    skm = None
    for ad in unreal.AssetRegistryHelpers.get_asset_registry().get_assets_by_path("/Game/Port/Characters", recursive=True):
        o = ad.get_asset()
        if isinstance(o, unreal.SkeletalMesh):
            skm = o
    if skm is not None:
        # 명령줄(-run=pythonscript)에는 렌더러가 없어 set_skeletal_mesh 가 렌더 상태를 만들다 멈춘다 → 속성만 바꾼다
        bot.skeletal_mesh_component.set_editor_property("skeletal_mesh_asset", skm)

    sun = eas.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 500), unreal.Rotator(roll=0, pitch=-50, yaw=30))
    sun.set_actor_label("Sun")
    lamp = eas.spawn_actor_from_class(unreal.PointLight, unreal.Vector(-150, 250, 150), unreal.Rotator(0, 0, 0))
    lamp.set_actor_label("Lamp")
    lamp.point_light_component.set_editor_property("light_color", unreal.Color(255, 128, 50, 255))
    lamp.point_light_component.set_editor_property("attenuation_radius", 600.0)
    cam = eas.spawn_actor_from_class(unreal.CameraActor, unreal.Vector(-900, 0, 400), unreal.Rotator(roll=0, pitch=-20, yaw=0))
    cam.set_actor_label("MainCamera")
    les.save_current_level()

    ex = ce_export.Exporter(OUT, True)
    ex.level("current")
    for p in ("/Game/Port",):
        for ad in unreal.AssetRegistryHelpers.get_asset_registry().get_assets_by_path(p, recursive=True):
            o = ad.get_asset()
            if o is not None and not isinstance(o, unreal.World):
                ex.add(o)
    ex.write("CEPortTestUE")


try:
    main()
except Exception as e:
    unreal.log_error("[ce_export] 시험 레벨 실패: %s" % e)

if "--quit" in sys.argv:
    unreal.SystemLibrary.quit_editor()
