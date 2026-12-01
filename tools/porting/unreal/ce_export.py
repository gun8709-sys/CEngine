# -*- coding: utf-8 -*-
"""
CustomEngine 포팅용 Unreal 내보내기 (UE 5.x 에디터 Python).

.uasset 은 비공개 바이너리라 엔진 밖에서 읽지 않고, UE 에디터 안에서 표준 형식으로 내보낸다:
  StaticMesh / SkeletalMesh / AnimSequence → FBX,  Texture2D → TGA,  SoundWave → WAV,
  Material(Instance) → 매개변수(JSON),  레벨 → 액터·컴포넌트 배치(JSON)
결과 폴더의 ce_export.json 을 CustomEngine 에디터 "파일 > 다른 엔진에서 가져오기 > Unreal 내보내기 폴더" 로 읽는다.

사용 (둘 중 하나):
  1) UE 에디터 출력 로그 Python:  py "C:/CustomEngine/tools/porting/unreal/ce_export.py" --out C:/Temp/UEExport --paths /Game/Props --level /Game/Maps/Demo
  2) 명령줄: UnrealEditor.exe <프로젝트>.uproject -ExecutePythonScript="C:/.../ce_export.py --out ... --paths ... --quit"
     (UnrealEditor-Cmd -run=pythonscript 는 렌더러가 없어 스켈레탈 메시 FBX 내보내기에서 UE 가 멈춘다)
인자:
  --out <폴더>          결과 폴더 (필수)
  --paths <경로,...>    내보낼 콘텐츠 폴더 (/Game/...). 하위 폴더 포함
  --assets <경로,...>   개별 애셋 경로
  --level <경로,...>    배치까지 내보낼 레벨 (/Game/Maps/X). 'current' = 현재 열린 레벨
  --no-deps            레벨·머티리얼이 참조하는 애셋을 자동으로 따라가지 않는다
"""
import json
import os
import sys

import unreal

VERSION = 1


def log(msg):
    unreal.log("[ce_export] " + msg)


def warn(msg):
    unreal.log_warning("[ce_export] " + msg)


def parse_args(argv):
    a = {"out": "", "paths": [], "assets": [], "level": [], "deps": True}
    i = 0
    while i < len(argv):
        k = argv[i]
        v = argv[i + 1] if i + 1 < len(argv) else ""
        if k == "--out":
            a["out"] = v; i += 1
        elif k == "--paths":
            a["paths"] += [p for p in v.split(",") if p]; i += 1
        elif k == "--assets":
            a["assets"] += [p for p in v.split(",") if p]; i += 1
        elif k == "--level":
            a["level"] += [p for p in v.split(",") if p]; i += 1
        elif k == "--no-deps":
            a["deps"] = False
        i += 1
    return a


def obj_path(o):
    """'/Game/A/B.B' → '/Game/A/B' (패키지 경로)"""
    if o is None:
        return ""
    p = o.get_path_name()
    return p.split(".")[0] if "." in p else p


def class_name(o):
    return o.get_class().get_name()


def rel_file(pkg, ext):
    p = pkg
    for root in ("/Game/", "/Engine/"):
        if p.startswith(root):
            p = ("Engine/" if root == "/Engine/" else "") + p[len(root):]
            break
    p = p.lstrip("/")
    return p + ext


def tf_json(t):
    """unreal.Transform → {t:[cm], q:[x,y,z,w], s:[]} (UE 좌표 그대로, 엔진 쪽에서 변환)"""
    q = t.rotation
    return {
        "t": [t.translation.x, t.translation.y, t.translation.z],
        "q": [q.x, q.y, q.z, q.w],
        "s": [t.scale3d.x, t.scale3d.y, t.scale3d.z],
    }


def color_json(c):
    if isinstance(c, unreal.LinearColor):
        return [c.r, c.g, c.b, c.a]
    return [c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0]


class Exporter:
    def __init__(self, out, deps):
        self.out = out.replace("\\", "/").rstrip("/")
        self.deps = deps
        self.done = {}      # 패키지 경로 → 매니페스트 항목
        self.order = []
        self.levels = []
        self.errors = []

    # ── 공통 ──
    def run_task(self, asset, filename, options=None, exporter=None):
        full = self.out + "/" + filename
        os.makedirs(os.path.dirname(full), exist_ok=True)
        task = unreal.AssetExportTask()
        task.object = asset
        task.filename = full
        task.automated = True
        task.prompt = False
        task.replace_identical = True
        if options is not None:
            task.options = options
        if exporter is not None:
            task.exporter = exporter
        ok = unreal.Exporter.run_asset_export_task(task)
        if not ok or not os.path.exists(full):
            self.errors.append("내보내기 실패: %s → %s" % (obj_path(asset), filename))
            warn(self.errors[-1])
            return False
        return True

    def fbx_options(self):
        o = unreal.FbxExportOption()
        o.set_editor_property("level_of_detail", False)
        o.set_editor_property("collision", False)
        o.set_editor_property("vertex_color", True)
        try:
            o.set_editor_property("force_front_x_axis", False)  # 엔진 쪽 변환은 이 설정(기본) 기준
        except Exception:
            pass
        try:
            # 머티리얼 굽기는 렌더러가 필요하고(명령줄에서 멈춤) 엔진 쪽은 머티리얼 매개변수를 따로 읽는다
            o.set_editor_property("bake_material_inputs", unreal.FbxMaterialBakeMode.DISABLED)
        except Exception:
            pass
        return o

    def add(self, asset):
        if asset is None:
            return None
        pkg = obj_path(asset)
        if pkg in self.done:
            return self.done[pkg]
        cls = class_name(asset)
        e = {"path": pkg, "name": asset.get_name(), "class": cls}
        self.done[pkg] = e  # 순환 참조 방지로 먼저 등록
        try:
            if isinstance(asset, unreal.StaticMesh):
                self.static_mesh(asset, e)
            elif isinstance(asset, unreal.SkeletalMesh):
                self.skeletal_mesh(asset, e)
            elif isinstance(asset, unreal.AnimSequence):
                self.anim(asset, e)
            elif isinstance(asset, unreal.Texture2D):
                self.texture(asset, e)
            elif isinstance(asset, unreal.MaterialInterface):
                self.material(asset, e)
            elif isinstance(asset, unreal.SoundWave):
                self.sound(asset, e)
            else:
                e["skipped"] = "지원하지 않는 형식"
        except Exception as ex:  # 한 애셋 실패가 전체를 멈추지 않게
            e["error"] = str(ex)
            self.errors.append("%s: %s" % (pkg, ex))
            warn(self.errors[-1])
        self.order.append(pkg)
        return e

    def material_slots(self, slots):
        out = []
        for s in slots:
            mi = s.get_editor_property("material_interface")
            out.append({"slot": str(s.get_editor_property("material_slot_name")), "material": obj_path(mi)})
            if mi is not None and self.deps:
                self.add(mi)
        return out

    # ── 형식별 ──
    def static_mesh(self, sm, e):
        e["file"] = rel_file(e["path"], ".fbx")
        self.run_task(sm, e["file"], self.fbx_options())
        e["materials"] = self.material_slots(sm.get_editor_property("static_materials"))
        b = sm.get_bounding_box()
        e["bounds"] = [[b.min.x, b.min.y, b.min.z], [b.max.x, b.max.y, b.max.z]]

    def skeletal_mesh(self, skm, e):
        e["file"] = rel_file(e["path"], ".fbx")
        self.run_task(skm, e["file"], self.fbx_options())
        e["materials"] = self.material_slots(skm.get_editor_property("materials"))
        skel = skm.get_editor_property("skeleton")
        e["skeleton"] = obj_path(skel)
        b = skm.get_bounds().box_extent if hasattr(skm, "get_bounds") else None
        if b is not None:
            e["extent"] = [b.x, b.y, b.z]

    def anim(self, an, e):
        e["file"] = rel_file(e["path"], ".fbx")
        self.run_task(an, e["file"], self.fbx_options())
        skel = an.get_editor_property("skeleton")
        e["skeleton"] = obj_path(skel)
        try:
            e["length"] = an.get_play_length()
        except Exception:
            pass

    def texture(self, tex, e):
        e["file"] = rel_file(e["path"], ".tga")
        exporter = None
        if hasattr(unreal, "TextureExporterTGA"):
            exporter = unreal.TextureExporterTGA()
        self.run_task(tex, e["file"], None, exporter)
        e["srgb"] = bool(tex.get_editor_property("srgb"))
        comp = tex.get_editor_property("compression_settings")
        e["compression"] = str(comp)
        e["normal"] = comp == unreal.TextureCompressionSettings.TC_NORMALMAP
        e["width"] = tex.blueprint_get_size_x()
        e["height"] = tex.blueprint_get_size_y()

    def sound(self, sw, e):
        e["file"] = rel_file(e["path"], ".wav")
        exporter = unreal.SoundExporterWAV() if hasattr(unreal, "SoundExporterWAV") else None
        self.run_task(sw, e["file"], None, exporter)
        try:
            e["loop"] = bool(sw.get_editor_property("looping"))
            e["volume"] = float(sw.get_editor_property("volume"))
            e["pitch"] = float(sw.get_editor_property("pitch"))
        except Exception:
            pass

    def material(self, m, e):
        mel = unreal.MaterialEditingLibrary
        inst = isinstance(m, unreal.MaterialInstance)
        scalars, vectors, textures = {}, {}, {}
        for n in mel.get_scalar_parameter_names(m):
            v = mel.get_material_instance_scalar_parameter_value(m, n) if inst else mel.get_material_default_scalar_parameter_value(m, n)
            scalars[str(n)] = float(v)
        for n in mel.get_vector_parameter_names(m):
            v = mel.get_material_instance_vector_parameter_value(m, n) if inst else mel.get_material_default_vector_parameter_value(m, n)
            vectors[str(n)] = color_json(v)
        for n in mel.get_texture_parameter_names(m):
            v = mel.get_material_instance_texture_parameter_value(m, n) if inst else mel.get_material_default_texture_parameter_value(m, n)
            textures[str(n)] = obj_path(v)
            if v is not None and self.deps:
                self.add(v)
        e["scalars"], e["vectors"], e["textures"] = scalars, vectors, textures
        # 매개변수가 아닌 상수 텍스처 샘플도 이름으로 분류할 수 있게 목록을 남긴다
        used = []
        base = m.get_base_material() if inst else m
        try:
            for t in mel.get_used_textures(base):
                used.append(obj_path(t))
                if self.deps:
                    self.add(t)
        except Exception:
            pass
        e["usedTextures"] = used
        if inst:
            e["parent"] = obj_path(m.get_editor_property("parent"))
        bm = m.get_base_material() if inst else m
        if bm is not None:
            e["shadingModel"] = str(bm.get_editor_property("shading_model"))
            e["blendMode"] = str(bm.get_editor_property("blend_mode"))
            e["twoSided"] = bool(bm.get_editor_property("two_sided"))

    # ── 레벨 ──
    def level(self, path):
        if path != "current":
            les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
            if not les.load_level(path):
                self.errors.append("레벨 열기 실패: " + path)
                warn(self.errors[-1])
                return
        world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
        name = world.get_name()
        actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
        out = []
        for a in actors:
            comps = []
            for c in a.get_components_by_class(unreal.SceneComponent):
                j = self.component(c)
                if j:
                    comps.append(j)
            if not comps and not a.get_attached_actors():
                continue
            parent = a.get_attach_parent_actor()
            out.append({
                "name": a.get_actor_label(),
                "id": a.get_name(),
                "class": class_name(a),
                "parent": parent.get_name() if parent else "",
                "hidden": bool(a.is_hidden_ed()),
                "transform": tf_json(a.get_actor_transform()),
                "components": comps,
            })
        self.levels.append({"name": name, "path": path, "actors": out})
        log("레벨 %s: 액터 %d" % (name, len(out)))

    def component(self, c):
        # 편집기 전용(카메라 모양 메시 등)·게임에서 숨김 컴포넌트는 옮기지 않는다
        for prop in ("is_editor_only", "hidden_in_game"):
            try:
                if c.get_editor_property(prop):
                    return None
            except Exception:
                pass
        j = None
        if isinstance(c, unreal.InstancedStaticMeshComponent):
            sm = c.get_editor_property("static_mesh")
            if sm is None:
                return None
            if self.deps:
                self.add(sm)
            inst = []
            for i in range(c.get_instance_count()):
                inst.append(tf_json(c.get_instance_transform(i, True)))
            j = {"type": "InstancedStaticMesh", "mesh": obj_path(sm), "instances": inst,
                 "materials": [obj_path(m) for m in c.get_materials()]}
        elif isinstance(c, unreal.StaticMeshComponent):
            sm = c.get_editor_property("static_mesh")
            if sm is None:
                return None
            if self.deps:
                self.add(sm)
            j = {"type": "StaticMesh", "mesh": obj_path(sm), "materials": [obj_path(m) for m in c.get_materials()]}
        elif isinstance(c, unreal.SkeletalMeshComponent):
            skm = None
            for prop in ("skeletal_mesh_asset", "skeletal_mesh"):
                try:
                    skm = c.get_editor_property(prop)
                    break
                except Exception:
                    continue
            if skm is None:
                return None
            if self.deps:
                self.add(skm)
            j = {"type": "SkeletalMesh", "mesh": obj_path(skm), "materials": [obj_path(m) for m in c.get_materials()]}
            try:
                anim = c.get_editor_property("animation_data").get_editor_property("anim_to_play")
                if anim is not None:
                    if self.deps:
                        self.add(anim)
                    j["anim"] = obj_path(anim)
            except Exception:
                pass
        elif isinstance(c, unreal.DirectionalLightComponent):
            j = {"type": "DirectionalLight", "intensity": float(c.get_editor_property("intensity")),
                 "color": color_json(c.get_editor_property("light_color"))}
        elif isinstance(c, unreal.PointLightComponent):  # SpotLight 포함
            j = {"type": "PointLight", "intensity": float(c.get_editor_property("intensity")),
                 "color": color_json(c.get_editor_property("light_color")),
                 "radius": float(c.get_editor_property("attenuation_radius")),
                 "spot": isinstance(c, unreal.SpotLightComponent)}
            try:
                j["units"] = str(c.get_editor_property("intensity_units"))
            except Exception:
                pass
        elif isinstance(c, unreal.CameraComponent):
            j = {"type": "Camera", "fov": float(c.get_editor_property("field_of_view")),
                 "aspect": float(c.get_editor_property("aspect_ratio")),
                 "ortho": c.get_editor_property("projection_mode") == unreal.CameraProjectionMode.ORTHOGRAPHIC,
                 "orthoWidth": float(c.get_editor_property("ortho_width"))}
        elif isinstance(c, unreal.BoxComponent):
            ext = c.get_editor_property("box_extent")
            j = {"type": "Box", "extent": [ext.x, ext.y, ext.z]}
        elif isinstance(c, unreal.AudioComponent):
            snd = c.get_editor_property("sound")
            if isinstance(snd, unreal.SoundWave):
                if self.deps:
                    self.add(snd)
                j = {"type": "Audio", "sound": obj_path(snd), "autoActivate": bool(c.get_editor_property("auto_activate"))}
        if j is None:
            return None
        j["name"] = c.get_name()
        j["visible"] = bool(c.is_visible())
        j["transform"] = tf_json(c.get_world_transform())
        return j

    def write(self, project):
        man = {
            "format": "CustomEngine.UnrealExport",
            "version": VERSION,
            "engine": unreal.SystemLibrary.get_engine_version(),
            "project": project,
            "units": "cm",
            "axes": "ue",  # 왼손, Z 위, X 앞. FBX 는 force_front_x_axis=False 로 내보냄
            "assets": [self.done[p] for p in self.order],
            "levels": self.levels,
            "errors": self.errors,
        }
        os.makedirs(self.out, exist_ok=True)
        with open(self.out + "/ce_export.json", "w", encoding="utf-8") as f:
            json.dump(man, f, ensure_ascii=False, indent=1)
        log("완료: 애셋 %d, 레벨 %d, 오류 %d → %s/ce_export.json" % (len(self.order), len(self.levels), len(self.errors), self.out))


def main(argv):
    a = parse_args(argv)
    if not a["out"]:
        unreal.log_error("[ce_export] --out <폴더> 가 필요합니다")
        return 1
    ex = Exporter(a["out"], a["deps"])
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    for p in a["paths"]:
        for ad in ar.get_assets_by_path(unreal.Name(p.rstrip("/")), recursive=True):
            asset = ad.get_asset()
            if asset is not None and not isinstance(asset, (unreal.World,)):
                ex.add(asset)
    for p in a["assets"]:
        asset = unreal.load_asset(p)
        if asset is None:
            ex.errors.append("애셋 없음: " + p)
            continue
        ex.add(asset)
    for lv in a["level"]:
        ex.level(lv)
    ex.write(unreal.Paths.get_base_filename(unreal.Paths.get_project_file_path()))
    return 0


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    finally:
        if "--quit" in sys.argv:
            unreal.SystemLibrary.quit_editor()
