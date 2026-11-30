#include "McpServer.h"
#include "EditorApp.h"
#include "EditorContext.h"
#include "EditorLog.h"
#include "Panels.h"
#include "JsonUtil.h" // 엔진 내부: 리플렉션 ↔ JSON
#include "ce/Asset.h"
#include "ce/Components.h"
#include "ce/Ensemble.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"
#include "ce/Serialization.h"
#include "ce/Project.h"
#include "ce/Steam.h"
#include "ce/Profiler.h"
#include "ce/SceneRenderer.h"
#include "Packager.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using SockLen = int;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
using SockLen = socklen_t;
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cinttypes>
#include <functional>
#include <map>

namespace ce::editor {

using nlohmann::json;

namespace {

constexpr const char* kProtocolVersion = "2025-06-18";

// ─── 작은 도우미 ─────────────────────────────────────────────────────────────

struct ToolError { std::string message; };
[[noreturn]] void Fail(const std::string& m) { throw ToolError{ m }; }

std::string IdStr(uint64_t id)
{
    char b[32];
    SDL_snprintf(b, sizeof(b), "%016" PRIx64, id);
    return b;
}

GameObject* FindObject(EditorContext& ctx, const json& args, const char* key = "id")
{
    if (!args.contains(key)) Fail(std::string("'") + key + "' 가 필요합니다 (오브젝트 ID 또는 이름)");
    World& w = ctx.ActiveWorld();
    const std::string s = args[key].get<std::string>();
    if (GameObject* o = w.Find(SDL_strtoull(s.c_str(), nullptr, 16))) return o;
    if (GameObject* o = w.FindByName(s)) return o;
    Fail("오브젝트를 찾지 못했습니다: " + s);
}

json ObjectSummary(const GameObject& o)
{
    json comps = json::array();
    for (const auto& c : o.Components()) comps.push_back(c->GetType().name);
    return { { "id", IdStr(o.Id()) }, { "name", o.name }, { "active", o.active }, { "parent", o.Parent() ? IdStr(o.Parent()->Id()) : "" },
             { "components", comps }, { "childCount", o.Children().size() } };
}

json ObjectFull(const GameObject& o)
{
    json j;
    j["id"] = IdStr(o.Id());
    detail::WriteProperties(o, j);
    json comps = json::array();
    for (size_t i = 0; i < o.Components().size(); ++i) {
        const Component& c = *o.Components()[i];
        json cj;
        cj["index"] = i;
        cj["type"] = c.GetType().name;
        detail::WriteProperties(c, cj);
        comps.push_back(cj);
    }
    j["components"] = comps;
    json ch = json::array();
    for (const auto& c : o.Children()) ch.push_back(IdStr(c->Id()));
    j["children"] = ch;
    j["parent"] = o.Parent() ? IdStr(o.Parent()->Id()) : "";
    return j;
}

json TypeSchema(const TypeInfo& t)
{
    json props = json::array();
    t.ForEachProperty([&](const PropertyInfo& p) {
        static const char* names[] = { "bool", "int", "float", "vec3", "color", "string", "enum", "asset", "vec2" };
        json pj = { { "name", p.name }, { "label", p.displayName }, { "type", names[static_cast<int>(p.type)] } };
        if (p.min < p.max) pj["range"] = { p.min, p.max };
        if (p.type == PropertyType::Enum) {
            json vals = json::array();
            for (const EnumEntry& e : p.enumEntries) vals.push_back(e.name);
            pj["values"] = vals;
        }
        if (p.type == PropertyType::Asset) pj["assetType"] = AssetTypeExtension(p.assetType);
        if (p.tooltip) pj["tooltip"] = p.tooltip;
        props.push_back(pj);
    });
    return { { "type", t.name }, { "label", t.displayName }, { "properties", props } };
}

Component* FindComponent(GameObject& o, const json& args)
{
    if (args.contains("componentIndex")) {
        const size_t i = args["componentIndex"].get<size_t>();
        if (i < o.Components().size()) return o.Components()[i].get();
        Fail("componentIndex 범위 밖");
    }
    if (args.contains("component")) {
        const std::string t = args["component"].get<std::string>();
        for (const auto& c : o.Components())
            if (t == c->GetType().name) return c.get();
        Fail("컴포넌트를 찾지 못했습니다: " + t);
    }
    Fail("'component'(타입 이름) 또는 'componentIndex' 가 필요합니다");
}

AssetType AssetTypeFromName(const std::string& s)
{
    std::string e = s;
    if (!e.empty() && e[0] != '.') e = "." + e;
    for (char& c : e) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    if (e == ".animation" || e == ".animclip" || e == ".clip") e = ".anim";
    return AssetTypeFromExtension(e.c_str());
}

std::string B64(const uint8_t* d, size_t n)
{
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (d[i] << 16) | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o += t[(v >> 18) & 63];
        o += t[(v >> 12) & 63];
        o += i + 1 < n ? t[(v >> 6) & 63] : '=';
        o += i + 2 < n ? t[v & 63] : '=';
    }
    return o;
}

// ─── 도구 정의 ──────────────────────────────────────────────────────────────

struct ToolCtx
{
    EditorApp&     app;
    EditorContext& ctx;
    json           extraContent = json::array(); // 이미지 등 추가 콘텐츠
};

struct Tool
{
    const char* name;
    const char* description;
    const char* schema; // JSON Schema (properties 객체만, 문자열)
    std::function<json(ToolCtx&, const json&)> run;
};

json Schema(const char* props, const char* required = nullptr)
{
    json s = { { "type", "object" }, { "properties", json::parse(props) } };
    if (required) s["required"] = json::parse(required);
    return s;
}

const std::vector<Tool>& Tools()
{
    static const std::vector<Tool> tools = {
        // ── 상태·조회 ──
        { "editor_get_state", "에디터 상태: 씬 이름·경로·변경 여부, 플레이 상태, 선택, 오브젝트 수, 플레이 방식", "{}",
          [](ToolCtx& t, const json&) {
              EditorContext& c = t.ctx;
              GameObject* sel = c.Selected();
              return json{ { "scene", c.EditorWorld().name }, { "scenePath", c.ScenePath() }, { "dirty", c.IsDirty() },
                           { "playingInEditor", c.IsPlayingInEditor() }, { "paused", c.IsPaused() },
                           { "externalProcesses", c.ExternalProcessCount() }, { "playMode", PlayModeName(c.play.mode) },
                           { "selected", sel ? IdStr(sel->Id()) : "" }, { "selectedAsset", c.selectedAsset },
                           { "objectCount", c.ActiveWorld().ObjectCount() }, { "contentDir", AssetManager::ContentDir() } };
          } },
        { "list_types", "리플렉션에 등록된 컴포넌트·앙상블 태스크·애셋 타입과 속성 목록 (속성 이름·종류·범위·열거값)",
          R"({"kind":{"type":"string","enum":["component","task","asset","all"]}})",
          [](ToolCtx&, const json& a) {
              const std::string kind = a.value("kind", "all");
              json out = json::array();
              for (const TypeInfo* t : TypeRegistry::All()) {
                  const bool comp = t->IsA(Component::StaticType()) && t->factory && !t->hiddenInEditor;
                  const bool task = t->IsA(EnsembleTask::StaticType()) && t->factory;
                  const bool asset = t->IsA(Asset::StaticType()) && t->factory;
                  if ((kind == "component" && comp) || (kind == "task" && task) || (kind == "asset" && asset) ||
                      (kind == "all" && (comp || task || asset)) || (kind == "all" && t == &GameObject::StaticType()))
                      out.push_back(TypeSchema(*t));
              }
              return out;
          } },
        { "scene_list_objects", "씬 오브젝트 계층 (id, 이름, 부모, 컴포넌트 타입). filter 로 이름 검색",
          R"({"filter":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              const std::string f = a.value("filter", "");
              json out = json::array();
              t.ctx.ActiveWorld().ForEach([&](GameObject& o) {
                  if (f.empty() || SDL_strcasestr(o.name.c_str(), f.c_str())) out.push_back(ObjectSummary(o));
                  return true;
              });
              return out;
          } },
        { "object_get", "오브젝트의 모든 속성(트랜스폼)과 컴포넌트 속성", R"({"id":{"type":"string","description":"오브젝트 ID(16진수) 또는 이름"}})",
          [](ToolCtx& t, const json& a) { return ObjectFull(*FindObject(t.ctx, a)); } },
        // ── 오브젝트 편집 ──
        { "object_create", "게임 오브젝트 생성. kind: empty|cube|sphere|plane|cylinder|light|camera|player|ui_canvas|ui_panel|ui_text|ui_button|ui_progress (UI 요소는 캔버스가 없으면 자동 생성)",
          R"({"kind":{"type":"string"},"name":{"type":"string"},"parent":{"type":"string"},"position":{"type":"array","items":{"type":"number"}}})",
          [](ToolCtx& t, const json& a) {
              static const std::map<std::string, CreateKind> kinds = { { "empty", CreateKind::Empty }, { "cube", CreateKind::Cube },
                  { "sphere", CreateKind::Sphere }, { "plane", CreateKind::Plane }, { "cylinder", CreateKind::Cylinder },
                  { "light", CreateKind::Light }, { "camera", CreateKind::Camera }, { "player", CreateKind::Player },
                  { "ui_canvas", CreateKind::UICanvas }, { "ui_panel", CreateKind::UIPanel }, { "ui_text", CreateKind::UIText },
                  { "ui_button", CreateKind::UIButton }, { "ui_progress", CreateKind::UIProgressBar } };
              auto it = kinds.find(a.value("kind", "empty"));
              if (it == kinds.end()) Fail("알 수 없는 kind");
              GameObject* parent = a.contains("parent") ? FindObject(t.ctx, a, "parent") : nullptr;
              GameObject* o = t.ctx.CreateObject(it->second, parent);
              if (a.contains("name")) o->name = a["name"].get<std::string>();
              if (a.contains("position")) detail::JsonToFloats(a["position"], o->position.Data(), 3);
              return ObjectSummary(*o);
          } },
        { "object_delete", "오브젝트 삭제 (자식 포함)", R"({"id":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              t.ctx.Select(FindObject(t.ctx, a));
              t.ctx.DeleteSelected();
              return json{ { "deleted", true } };
          } },
        { "object_duplicate", "오브젝트 복제 (새 ID)", R"({"id":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              t.ctx.Select(FindObject(t.ctx, a));
              t.ctx.DuplicateSelected();
              return ObjectSummary(*t.ctx.Selected());
          } },
        { "object_set_properties", "오브젝트 속성 설정 (name, active, position[3], rotation[3] 도, scale[3])",
          R"({"id":{"type":"string"},"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              t.ctx.BeginChange();
              detail::ReadProperties(*o, a.value("properties", json::object()));
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        { "object_reparent", "부모 변경 (parent 생략 = 루트). index = 형제 순서", R"({"id":{"type":"string"},"parent":{"type":"string"},"index":{"type":"integer"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              GameObject* p = a.contains("parent") && !a["parent"].get<std::string>().empty() ? FindObject(t.ctx, a, "parent") : nullptr;
              t.ctx.Reparent(o, p, a.value("index", -1));
              return ObjectSummary(*o);
          } },
        { "object_select", "오브젝트 선택 (에디터 Details·기즈모 대상). focus=true 면 카메라 초점", R"({"id":{"type":"string"},"focus":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              t.ctx.Select(o);
              t.ctx.focusRequested = a.value("focus", false);
              return ObjectSummary(*o);
          } },
        { "component_add", "컴포넌트 추가 (type = list_types 의 컴포넌트 이름). properties 로 초기값", R"({"id":{"type":"string"},"type":{"type":"string"},"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              const TypeInfo* type = TypeRegistry::Find(a.value("type", ""));
              if (!type || !type->IsA(Component::StaticType())) Fail("컴포넌트 타입이 아닙니다");
              t.ctx.BeginChange();
              Component* c = o->AddComponent(*type);
              if (!c) Fail("추가 실패");
              if (a.contains("properties")) detail::ReadProperties(*c, a["properties"]);
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        { "component_remove", "컴포넌트 제거", R"({"id":{"type":"string"},"component":{"type":"string"},"componentIndex":{"type":"integer"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              Component* c = FindComponent(*o, a);
              t.ctx.BeginChange();
              o->RemoveComponent(c);
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        { "component_set_properties", "컴포넌트 속성 설정 (애셋 속성은 GUID 문자열, enum 은 이름)",
          R"({"id":{"type":"string"},"component":{"type":"string"},"componentIndex":{"type":"integer"},"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              Component* c = FindComponent(*o, a);
              t.ctx.BeginChange();
              detail::ReadProperties(*c, a.value("properties", json::object()));
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        // ── 씬 파일·실행 취소 ──
        { "scene_save", "씬 저장 (path 가 있으면 다른 이름으로)", R"({"path":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              if (t.ctx.IsPlayingInEditor()) Fail("플레이 중에는 저장할 수 없습니다");
              const bool ok = a.contains("path") ? t.ctx.SaveSceneAs(a["path"].get<std::string>()) : t.ctx.SaveScene();
              if (!ok) Fail("저장 실패 (경로가 없으면 path 지정)");
              return json{ { "path", t.ctx.ScenePath() } };
          } },
        { "scene_open", "씬 열기", R"({"path":{"type":"string"}})", [](ToolCtx& t, const json& a) {
              if (!t.ctx.OpenScene(a.value("path", ""))) Fail("열기 실패");
              return json{ { "scene", t.ctx.EditorWorld().name }, { "objects", t.ctx.EditorWorld().ObjectCount() } };
          } },
        { "scene_new", "새 씬 (demo=true 면 데모 내용)", R"({"demo":{"type":"boolean"}})", [](ToolCtx& t, const json& a) {
              t.ctx.NewScene(a.value("demo", false));
              return json{ { "objects", t.ctx.EditorWorld().ObjectCount() } };
          } },
        { "undo", "실행 취소", "{}", [](ToolCtx& t, const json&) { t.ctx.Undo(); return json{ { "canUndo", t.ctx.CanUndo() } }; } },
        { "redo", "다시 실행", "{}", [](ToolCtx& t, const json&) { t.ctx.Redo(); return json{ { "canRedo", t.ctx.CanRedo() } }; } },
        // ── 플레이 ──
        { "play_start", "플레이 시작. mode: viewport(PIE)|standalone|pip|tray (생략 시 현재 설정). captureMouse=false 면 PIE 가 마우스를 잡지 않음 (시연 녹화 등)",
          R"({"mode":{"type":"string"},"captureMouse":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              const std::string m = a.value("mode", "");
              if (m == "viewport" || m == "pie") t.ctx.play.mode = PlayMode::Viewport;
              else if (m == "standalone") t.ctx.play.mode = PlayMode::Standalone;
              else if (m == "pip") t.ctx.play.mode = PlayMode::Pip;
              else if (m == "tray") t.ctx.play.mode = PlayMode::Tray;
              t.ctx.Play();
              if (!a.value("captureMouse", true)) t.ctx.pendingPieCapture = false;
              return json{ { "mode", PlayModeName(t.ctx.play.mode) }, { "playingInEditor", t.ctx.IsPlayingInEditor() },
                           { "externalProcesses", t.ctx.ExternalProcessCount() } };
          } },
        { "play_stop", "플레이 정지 (PIE + 외부 실행 창)", "{}", [](ToolCtx& t, const json&) { t.ctx.StopAll(); return json{ { "stopped", true } }; } },
        { "play_pause", "PIE 일시정지/계속", R"({"paused":{"type":"boolean"}})", [](ToolCtx& t, const json& a) {
              t.ctx.SetPaused(a.value("paused", !t.ctx.IsPaused()));
              return json{ { "paused", t.ctx.IsPaused() } };
          } },
        // ── 애셋 ──
        { "asset_list", "애셋 목록. type: mesh|skeleton|anim|sound|effect|ensemble (생략 시 전부)", R"({"type":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              const AssetType filter = a.contains("type") ? AssetTypeFromName(a["type"].get<std::string>()) : AssetType::Unknown;
              json out = json::array();
              for (const AssetManager::Entry& e : AssetManager::Entries())
                  if (filter == AssetType::Unknown || e.type == filter)
                      out.push_back({ { "guid", e.guid }, { "name", e.name }, { "type", AssetTypeExtension(e.type) + 1 }, { "folder", e.relDir },
                                      { "skeleton", e.skeleton } });
              return out;
          } },
        { "asset_import", "파일 가져오기 (FBX → 메시·스켈레톤·애니메이션, WAV → 사운드). 같은 뼈 이름 구조의 스켈레톤은 자동 공유",
          R"({"paths":{"type":"array","items":{"type":"string"}}})",
          [](ToolCtx& t, const json& a) {
              std::vector<std::string> paths = a.value("paths", std::vector<std::string>());
              if (paths.empty()) Fail("paths 가 필요합니다");
              ImportFiles(t.ctx, paths, false);
              return json{ { "assets", AssetManager::Entries().size() } };
          } },
        { "asset_create", "새 애셋 생성: type effect|ensemble|sound|material (sound 는 source = 같은 폴더의 wav 파일 이름)",
          R"({"type":{"type":"string"},"name":{"type":"string"},"folder":{"type":"string"},"properties":{"type":"object"}})",
          [](ToolCtx&, const json& a) {
              const AssetType type = AssetTypeFromName(a.value("type", ""));
              const std::string folder = a.value("folder", ""), name = a.value("name", "New");
              std::shared_ptr<Asset> asset;
              if (type == AssetType::Effect) asset = AssetManager::Create<EffectAsset>(folder, name);
              else if (type == AssetType::Ensemble) asset = AssetManager::Create<EnsembleAsset>(folder, name);
              else if (type == AssetType::Sound) asset = AssetManager::Create<SoundAsset>(folder, name);
              else if (type == AssetType::Material) asset = AssetManager::Create<MaterialAsset>(folder, name);
              else Fail("만들 수 있는 종류: effect, ensemble, sound, material");
              if (!asset) Fail("생성 실패");
              if (a.contains("properties")) {
                  detail::ReadProperties(*asset, a["properties"]);
                  AssetManager::Save(*asset);
              }
              return json{ { "guid", asset->guid }, { "name", asset->name }, { "path", asset->path } };
          } },
        { "asset_get", "애셋 내용 (편집 가능한 속성 + 요약 정보)", R"({"guid":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              auto asset = AssetManager::Load(a.value("guid", ""));
              if (!asset) Fail("애셋을 찾지 못했습니다");
              json j = { { "guid", asset->guid }, { "name", asset->name }, { "class", asset->GetType().name } };
              detail::WriteProperties(*asset, j);
              if (auto* m = asset->Cast<MeshAsset>()) j["info"] = { { "vertices", m->vertices.size() }, { "triangles", m->indices.size() / 3 }, { "skeleton", m->skeleton.guid }, { "submeshes", m->submeshes.size() } };
              if (auto* s = asset->Cast<SkeletonAsset>()) {
                  json bones = json::array();
                  for (const Bone& b : s->bones) bones.push_back({ { "name", b.name }, { "parent", b.parent } });
                  j["bones"] = bones;
              }
              if (auto* c = asset->Cast<AnimClipAsset>()) j["info"] = { { "duration", c->duration }, { "frames", c->frameCount }, { "tracks", c->trackBones.size() }, { "skeleton", c->skeleton.guid } };
              if (auto* e = asset->Cast<EnsembleAsset>()) {
                  std::string data;
                  std::vector<uint8_t> blob;
                  e->WriteData(data, blob);
                  j["ensemble"] = json::parse(data);
              }
              return j;
          } },
        { "asset_set_properties", "애셋 속성 설정 후 저장 (사운드·이펙트·앙상블 길이/반복 등)", R"({"guid":{"type":"string"},"properties":{"type":"object"}})",
          [](ToolCtx&, const json& a) {
              auto asset = AssetManager::Load(a.value("guid", ""));
              if (!asset) Fail("애셋을 찾지 못했습니다");
              detail::ReadProperties(*asset, a.value("properties", json::object()));
              if (auto* s = asset->Cast<SoundAsset>()) s->decoded = false;
              if (!AssetManager::Save(*asset)) Fail("저장 실패");
              json j;
              detail::WriteProperties(*asset, j);
              return j;
          } },
        { "asset_place", "애셋을 씬에 배치 (메시→모델 렌더러(+애니메이터), 이펙트→파티클, 사운드→오디오 소스, 앙상블→플레이어)",
          R"({"guid":{"type":"string"},"position":{"type":"array","items":{"type":"number"}}})",
          [](ToolCtx& t, const json& a) {
              Vec3 p = t.ctx.spawnPoint;
              if (a.contains("position")) detail::JsonToFloats(a["position"], p.Data(), 3);
              GameObject* o = t.ctx.PlaceAsset(a.value("guid", ""), p);
              if (!o) Fail("배치할 수 없는 애셋");
              return ObjectSummary(*o);
          } },
        // ── 앙상블 ──
        { "ensemble_add_track", "앙상블에 트랙 추가. kind: animation|effect|sound|event", R"({"guid":{"type":"string"},"kind":{"type":"string"},"name":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              auto en = AssetManager::Get<EnsembleAsset>(AssetRef{ a.value("guid", "") });
              if (!en) Fail("앙상블을 찾지 못했습니다");
              const std::string k = a.value("kind", "animation");
              EnsembleTrack tr;
              tr.kind = k == "effect" ? EnsembleTrackKind::Effect : k == "sound" ? EnsembleTrackKind::Sound : k == "event" ? EnsembleTrackKind::Event : EnsembleTrackKind::Animation;
              tr.name = a.value("name", std::string(EnsembleTrackKindName(tr.kind)));
              en->tracks.push_back(std::move(tr));
              AssetManager::Save(*en);
              return json{ { "trackIndex", en->tracks.size() - 1 } };
          } },
        { "ensemble_add_task", "앙상블 트랙에 태스크 추가 (type = list_types kind=task 의 이름, 예: PlayAnimationTask). properties 에 clip/effect/sound GUID 등",
          R"({"guid":{"type":"string"},"track":{"type":"integer"},"type":{"type":"string"},"start":{"type":"number"},"duration":{"type":"number"},"properties":{"type":"object"}})",
          [](ToolCtx&, const json& a) {
              auto en = AssetManager::Get<EnsembleAsset>(AssetRef{ a.value("guid", "") });
              if (!en) Fail("앙상블을 찾지 못했습니다");
              const size_t ti = a.value("track", 0);
              if (ti >= en->tracks.size()) Fail("track 범위 밖");
              const TypeInfo* type = TypeRegistry::Find(a.value("type", ""));
              if (!type || !type->factory || !type->IsA(EnsembleTask::StaticType())) Fail("태스크 타입이 아닙니다");
              std::unique_ptr<EnsembleTask> task(static_cast<EnsembleTask*>(type->factory()));
              if (task->Kind() != en->tracks[ti].kind) Fail(std::string("이 트랙 종류(") + EnsembleTrackKindName(en->tracks[ti].kind) + ")에 넣을 수 없는 태스크");
              if (a.contains("properties")) detail::ReadProperties(*task, a["properties"]);
              task->start = a.value("start", task->start);
              task->duration = a.value("duration", task->duration);
              en->tracks[ti].tasks.push_back(std::move(task));
              AssetManager::Save(*en);
              return json{ { "taskIndex", en->tracks[ti].tasks.size() - 1 } };
          } },
        { "ensemble_open", "앙상블 편집기 창에서 열기", R"({"guid":{"type":"string"}})", [](ToolCtx& t, const json& a) {
              t.ctx.openEnsemble = a.value("guid", "");
              t.ctx.showEnsembleEditor = true;
              return json{ { "opened", true } };
          } },
        { "ensemble_preview", "열린 앙상블을 대상 오브젝트로 미리보기 (time 초, play=true 면 재생)", R"({"target":{"type":"string"},"time":{"type":"number"},"play":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a, "target");
              EnsembleEditorPreview(t.ctx, o->Id(), a.value("time", 0.0f), a.value("play", true));
              return json{ { "previewing", true } };
          } },
        // ── 뷰포트·로그 ──
        { "viewport_set_camera", "에디터 뷰포트 카메라 위치·바라볼 점", R"({"position":{"type":"array","items":{"type":"number"}},"lookAt":{"type":"array","items":{"type":"number"}}})",
          [](ToolCtx& t, const json& a) {
              Camera& cam = t.app.ViewportClient().Camera();
              if (a.contains("position")) detail::JsonToFloats(a["position"], cam.pos, 3);
              if (a.contains("lookAt")) {
                  float target[3] = {};
                  detail::JsonToFloats(a["lookAt"], target, 3);
                  cam.LookAt(target);
              }
              return json{ { "position", { cam.pos[0], cam.pos[1], cam.pos[2] } } };
          } },
        // ── 개발용 동영상 녹화 (에디터 포커스 없이 동작) ──
        { "record_start", "동영상(MP4) 녹화 시작. target: viewport(뷰포트 렌더, 기본)|editor(에디터 창 전체 UI 포함). path 생략 시 Saved/Recordings. seconds>0 이면 자동 정지",
          R"({"target":{"type":"string"},"path":{"type":"string"},"fps":{"type":"integer"},"seconds":{"type":"number"}})",
          [](ToolCtx& t, const json& a) {
              const std::string target = a.value("target", "viewport");
              const auto rt = target == "editor" ? EditorContext::RecordTarget::Editor : EditorContext::RecordTarget::Viewport;
              if (!t.app.StartRecording(rt, a.value("path", ""), a.value("fps", 30), a.value("seconds", 0.0f))) Fail("녹화 시작 실패");
              return json{ { "recording", true }, { "target", target }, { "path", t.app.Recorder().Path() } };
          } },
        { "record_stop", "동영상 녹화 정지 (파일 마무리까지 기다린다)", "{}", [](ToolCtx& t, const json&) {
              const bool was = t.app.Recorder().IsRecording();
              t.app.StopRecording();
              const VideoRecorder& r = t.app.Recorder();
              return json{ { "wasRecording", was }, { "path", r.Path() }, { "seconds", r.Seconds() }, { "frames", r.FramesEncoded() },
                           { "dropped", r.FramesDropped() } };
          } },
        { "record_status", "동영상 녹화 상태", "{}", [](ToolCtx& t, const json&) {
              const VideoRecorder& r = t.app.Recorder();
              return json{ { "recording", r.IsRecording() }, { "path", r.Path() }, { "seconds", r.Seconds() }, { "frames", r.FramesEncoded() },
                           { "dropped", r.FramesDropped() } };
          } },
        { "viewport_capture", "뷰포트 화면을 PNG 로 캡처해 이미지로 돌려준다 (path 를 주면 파일로도 저장)", R"({"path":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              std::string path = a.value("path", "");
              if (path.empty()) path = std::string(SDL_GetBasePath()) + "Saved/mcp_capture.png";
              if (!t.app.CaptureViewport(path)) Fail("캡처 실패");
              size_t size = 0;
              void* data = SDL_LoadFile(path.c_str(), &size);
              if (data) {
                  t.extraContent.push_back({ { "type", "image" }, { "data", B64(static_cast<const uint8_t*>(data), size) }, { "mimeType", "image/png" } });
                  SDL_free(data);
              }
              return json{ { "path", path } };
          } },
        { "editor_capture", "에디터 창 전체(UI 포함)를 PNG 로 캡처해 이미지로 돌려준다", R"({"path":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              std::string path = a.value("path", "");
              if (path.empty()) path = std::string(SDL_GetBasePath()) + "Saved/mcp_editor.png";
              SDL_RaiseWindow(t.app.Window());
              if (!t.app.CaptureEditorWindow(path)) Fail("캡처 실패");
              size_t size = 0;
              if (void* data = SDL_LoadFile(path.c_str(), &size)) {
                  t.extraContent.push_back({ { "type", "image" }, { "data", B64(static_cast<const uint8_t*>(data), size) }, { "mimeType", "image/png" } });
                  SDL_free(data);
              }
              return json{ { "path", path } };
          } },
        { "project_get", "프로젝트 설정 (게임 이름·버전·번들 ID·시작 씬·창·Steam App ID)", "{}",
          [](ToolCtx&, const json&) {
              json j;
              detail::WriteProperties(Project::Settings(), j);
              j["settingsPath"] = Project::SettingsPath();
              return j;
          } },
        { "project_set", "프로젝트 설정 변경 후 project.json 저장", R"({"properties":{"type":"object"}})",
          [](ToolCtx&, const json& a) {
              detail::ReadProperties(Project::Settings(), a.value("properties", json::object()));
              if (!Project::Save()) Fail("저장 실패");
              json j;
              detail::WriteProperties(Project::Settings(), j);
              return j;
          } },
        { "project_package", "프로젝트 패키징 시작 (platform: windows|android|ios). 진행은 project_package_status 로 확인",
          R"({"platform":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              const std::string pf = a.value("platform", "windows");
              if (!t.app.GetPackager().Start(pf)) Fail("이미 진행 중이거나 지원하지 않는 플랫폼");
              return json{ { "started", pf } };
          } },
        { "project_package_status", "패키징 진행 상태", "{}",
          [](ToolCtx& t, const json&) {
              Packager& p = t.app.GetPackager();
              return json{ { "running", p.IsRunning() }, { "succeeded", p.LastSucceeded() }, { "progress", p.Progress() },
                           { "status", p.Status() }, { "outputDir", p.OutputDir() } };
          } },
        { "steam_status", "Steam 연동 상태 (연결 여부·사용자·App ID·DLL 검색 위치)", "{}",
          [](ToolCtx&, const json&) {
              return json{ { "available", Steam::IsAvailable() }, { "status", Steam::Status() }, { "player", Steam::PlayerName() },
                           { "steamId", std::to_string(Steam::SteamId()) }, { "appId", Project::Settings().steamAppId },
                           { "dllDir", Project::SteamDllDir() }, { "overlay", Steam::IsOverlayEnabled() } };
          } },
        { "steam_achievement", "Steam 업적 달성/초기화 시험 (clear=true 면 초기화)", R"({"name":{"type":"string"},"clear":{"type":"boolean"}})",
          [](ToolCtx&, const json& a) {
              const std::string n = a.value("name", "");
              if (n.empty()) Fail("name 이 필요합니다");
              const bool ok = a.value("clear", false) ? Steam::ClearAchievement(n.c_str()) : Steam::UnlockAchievement(n.c_str());
              return json{ { "ok", ok }, { "status", Steam::Status() } };
          } },
        { "profiler_stats", "성능 통계: 프레임 시간·FPS, CPU 구간별 ms(최근 평균), 뷰포트 렌더 통계(드로콜·삼각형·컬링·그림자·LOD)", "{}",
          [](ToolCtx& t, const json&) {
              json sections = json::array();
              for (const Profiler::Entry& e : Profiler::Entries())
                  sections.push_back({ { "name", e.name }, { "avgMs", std::round(e.avgMs * 1000.0) / 1000.0 }, { "lastMs", std::round(e.lastMs * 1000.0) / 1000.0 } });
              const RenderStats& rs = t.app.ViewportStats();
              const double ms = Profiler::AvgFrameMs();
              return json{ { "frameMs", std::round(ms * 100.0) / 100.0 }, { "fps", ms > 0 ? std::round(1000.0 / ms) : 0 }, { "cpu", sections },
                           { "render", { { "drawCalls", rs.drawCalls }, { "triangles", rs.triangles }, { "objects", rs.objects }, { "culled", rs.culled },
                                         { "shadowCasters", rs.shadowCasters }, { "shadowCulled", rs.shadowCulled }, { "lodSwitches", rs.lodSwitches },
                                         { "particles", rs.particles }, { "pointLights", rs.pointLights } } } };
          } },
        { "debug_spawn_grid", "부하 시험용: 격자로 오브젝트 대량 생성 (shape cube|sphere|cylinder 또는 mesh GUID). 이름 접두어 Stress_",
          R"({"count":{"type":"integer"},"spacing":{"type":"number"},"shape":{"type":"string"},"mesh":{"type":"string"},"rotate":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              World& w = t.ctx.ActiveWorld();
              const int count = std::clamp(a.value("count", 1000), 1, 100000);
              const float sp = a.value("spacing", 2.0f);
              const std::string shape = a.value("shape", "cube"), mesh = a.value("mesh", "");
              const int side = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
              t.ctx.BeginChange();
              GameObject* root = w.CreateGameObject("Stress_Root");
              for (int i = 0; i < count; ++i) {
                  GameObject* o = w.CreateGameObject("Stress_" + std::to_string(i), root);
                  o->position = { (i % side - side * 0.5f) * sp, 0.5f, -(i / side) * sp - 4.0f };
                  if (!mesh.empty()) {
                      o->position.y = 0.0f;
                      o->AddComponent<ModelRenderer>()->mesh.guid = mesh;
                  } else {
                      auto* mr = o->AddComponent<MeshRenderer>();
                      mr->shape = shape == "sphere" ? MeshShape::Sphere : shape == "cylinder" ? MeshShape::Cylinder : MeshShape::Cube;
                      mr->color = { 0.3f + 0.6f * ((i * 37) % 100) / 100.0f, 0.5f, 0.3f + 0.6f * ((i * 61) % 100) / 100.0f, 1 };
                  }
                  if (a.value("rotate", false)) o->AddComponent<Rotator>();
              }
              t.ctx.MarkDirty();
              return json{ { "root", IdStr(root->Id()) }, { "count", count } };
          } },
        { "world_settings", "월드 설정 조회·변경 (하늘·주변광·안개·그림자·노출·블룸·LOD·KillZ). properties 를 주면 변경", R"({"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              WorldSettings& ws = t.ctx.ActiveWorld().settings;
              if (a.contains("properties")) {
                  t.ctx.BeginChange();
                  detail::ReadProperties(ws, a["properties"]);
                  t.ctx.MarkDirty();
              }
              json j;
              detail::WriteProperties(ws, j);
              j["sceneName"] = t.ctx.ActiveWorld().name;
              return j;
          } },
        // ── 게임 UI ──
        { "ui_layout", "게임 UI 영역 계산 결과 (화면 픽셀, 왼쪽 위 기준, 그리기 순서). width·height 생략 시 현재 뷰포트 크기",
          R"({"width":{"type":"number"},"height":{"type":"number"}})",
          [](ToolCtx& t, const json& a) {
              const float w = a.value("width", static_cast<float>(t.app.ViewportWidth())), h = a.value("height", static_cast<float>(t.app.ViewportHeight()));
              std::vector<UINode> nodes;
              UISystem::Layout(t.ctx.ActiveWorld(), w, h, nodes);
              json out = json::array();
              for (const UINode& n : nodes) {
                  json comps = json::array();
                  for (const auto& c : n.obj->Components()) comps.push_back(c->GetType().name);
                  json j{ { "id", IdStr(n.obj->Id()) }, { "name", n.obj->name }, { "rect", { n.x0, n.y0, n.x1, n.y1 } }, { "canvas", n.canvas },
                          { "scale", n.scale }, { "components", comps } };
                  if (auto* b = n.obj->GetComponent<UIButton>()) j["button"] = { { "hovered", b->hovered }, { "pressed", b->pressed }, { "event", b->eventName } };
                  if (auto* tx = n.obj->GetComponent<UIText>()) j["text"] = tx->text;
                  out.push_back(j);
              }
              return json{ { "width", w }, { "height", h }, { "nodes", out } };
          } },
        { "ui_click", "UI 버튼 클릭 (플레이 중 월드에서 이벤트 발생). id = 버튼 오브젝트", R"({"id":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              if (!t.ctx.ActiveWorld().IsPlaying()) Fail("플레이 중이 아닙니다 (play_start 먼저)");
              if (!t.ctx.ActiveWorld().UI().Click(*o)) Fail("누를 수 없는 버튼입니다 (UIButton 없음·비활성·interactable=false)");
              return json{ { "clicked", true }, { "event", o->GetComponent<UIButton>()->eventName } };
          } },
        { "ui_events", "최근 UI 이벤트 (플레이 중 버튼 클릭 기록, 최대 50개) 와 포인터 상태", "{}",
          [](ToolCtx& t, const json&) {
              const UISystem& ui = t.ctx.ActiveWorld().UI();
              json ev = json::array();
              for (const auto& e : ui.RecentEvents())
                  ev.push_back({ { "time", e.time }, { "event", e.name }, { "source", IdStr(e.source) }, { "sourceName", e.sourceName } });
              return json{ { "events", ev }, { "pointerOverUI", ui.IsPointerOverUI() }, { "wantsCursor", ui.WantsCursor() } };
          } },
        { "log_get", "Output Log 최근 항목", R"({"count":{"type":"integer"},"filter":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              const size_t count = a.value("count", 50);
              const std::string f = a.value("filter", "");
              json out = json::array();
              EditorLog::Read([&](std::vector<EditorLog::Entry>& e) {
                  for (size_t i = e.size() > count * 4 ? e.size() - count * 4 : 0; i < e.size(); ++i)
                      if (f.empty() || SDL_strcasestr(e[i].text.c_str(), f.c_str())) out.push_back(e[i].text);
              });
              if (out.size() > count) out.erase(out.begin(), out.begin() + static_cast<long>(out.size() - count));
              return out;
          } },
    };
    return tools;
}

json HandleRpc(EditorApp& app, EditorContext& ctx, const json& req)
{
    const std::string method = req.value("method", "");
    const json id = req.contains("id") ? req["id"] : json();
    auto result = [&](json r) { return json{ { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(r) } }; };
    auto error = [&](int code, const std::string& m) { return json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", m } } } }; };

    if (method == "initialize") {
        return result({ { "protocolVersion", req["params"].value("protocolVersion", std::string(kProtocolVersion)) },
                        { "capabilities", { { "tools", { { "listChanged", false } } } } },
                        { "serverInfo", { { "name", "CustomEngine Editor" }, { "version", "0.2" } } },
                        { "instructions", "CustomEngine 에디터 조작 도구. 먼저 editor_get_state / list_types / scene_list_objects 로 상태를 보고, "
                                          "오브젝트는 16진수 ID 또는 이름으로 지정한다. 애셋 속성은 GUID 문자열." } });
    }
    if (method == "ping") return result(json::object());
    if (method == "tools/list") {
        json list = json::array();
        for (const Tool& t : Tools()) list.push_back({ { "name", t.name }, { "description", t.description }, { "inputSchema", Schema(t.schema) } });
        return result({ { "tools", list } });
    }
    if (method == "tools/call") {
        const std::string name = req["params"].value("name", "");
        const json args = req["params"].value("arguments", json::object());
        for (const Tool& t : Tools()) {
            if (name != t.name) continue;
            ToolCtx tc{ app, ctx };
            try {
                json r = t.run(tc, args);
                json content = json::array({ { { "type", "text" }, { "text", r.dump(1) } } });
                for (auto& c : tc.extraContent) content.push_back(c);
                CE_LOG_INFO("[MCP] %s", name.c_str());
                return result({ { "content", content }, { "isError", false } });
            } catch (const ToolError& e) {
                CE_LOG_WARN("[MCP] %s 실패: %s", name.c_str(), e.message.c_str());
                return result({ { "content", json::array({ { { "type", "text" }, { "text", e.message } } }) }, { "isError", true } });
            } catch (const std::exception& e) {
                return result({ { "content", json::array({ { { "type", "text" }, { "text", std::string("잘못된 인자: ") + e.what() } } }) }, { "isError", true } });
            }
        }
        return error(-32602, "알 수 없는 도구: " + name);
    }
    return error(-32601, "지원하지 않는 메서드: " + method);
}

} // namespace

// ─── 네트워크 ───────────────────────────────────────────────────────────────

bool McpServer::Start(int port)
{
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
#endif
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 로컬 전용
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 8) != 0) {
        CE_LOG_WARN("MCP 서버 시작 실패 (포트 %d 사용 중?)", port);
        closesocket(s);
        return false;
    }
    m_listen = static_cast<uintptr_t>(s);
    m_port = port;
    m_running = true;
    m_thread = std::thread([this] { ServeLoop(); });
    CE_LOG_INFO("MCP 서버: http://127.0.0.1:%d/mcp  (Claude Code: claude mcp add --transport http customengine http://127.0.0.1:%d/mcp)", port, port);
    return true;
}

void McpServer::Stop()
{
    if (!m_running) return;
    m_running = false;
    closesocket(static_cast<SOCKET>(m_listen));
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (Job* j : m_jobs) j->done = true;
        m_jobs.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
#ifdef _WIN32
    WSACleanup();
#endif
}

void McpServer::ServeLoop()
{
    while (m_running) {
        SOCKET c = accept(static_cast<SOCKET>(m_listen), nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        std::thread([this, c] { HandleConnection(static_cast<uintptr_t>(c)); }).detach();
    }
}

namespace {
bool SendAll(SOCKET s, const std::string& data)
{
    size_t off = 0;
    while (off < data.size()) {
        const int n = send(s, data.data() + off, static_cast<int>(data.size() - off), 0);
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}
void SendHttp(SOCKET s, int code, const char* status, const std::string& body, const std::string& extraHeaders = "")
{
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\n";
    h += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    h += "Access-Control-Allow-Origin: *\r\nConnection: keep-alive\r\n" + extraHeaders + "\r\n";
    SendAll(s, h + body);
}
} // namespace

void McpServer::HandleConnection(uintptr_t sockValue)
{
    SOCKET s = static_cast<SOCKET>(sockValue);
    std::string buf;
    char tmp[8192];
    while (m_running) {
        // 헤더 끝까지 읽기
        size_t headerEnd;
        while ((headerEnd = buf.find("\r\n\r\n")) == std::string::npos) {
            const int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) {
                closesocket(s);
                return;
            }
            buf.append(tmp, static_cast<size_t>(n));
        }
        const std::string header = buf.substr(0, headerEnd);
        size_t contentLength = 0;
        {
            std::string lower = header;
            for (char& ch : lower) ch = static_cast<char>(SDL_tolower(static_cast<unsigned char>(ch)));
            const size_t p = lower.find("content-length:");
            if (p != std::string::npos) contentLength = static_cast<size_t>(SDL_strtoull(lower.c_str() + p + 15, nullptr, 10));
        }
        while (buf.size() < headerEnd + 4 + contentLength) {
            const int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) {
                closesocket(s);
                return;
            }
            buf.append(tmp, static_cast<size_t>(n));
        }
        const std::string body = buf.substr(headerEnd + 4, contentLength);
        buf.erase(0, headerEnd + 4 + contentLength);

        const std::string method = header.substr(0, header.find(' '));
        if (method == "OPTIONS") {
            SendHttp(s, 204, "No Content", "", "Access-Control-Allow-Methods: POST, GET, DELETE\r\nAccess-Control-Allow-Headers: *\r\n");
            continue;
        }
        if (method == "GET") { // 서버→클라이언트 SSE 스트림은 제공하지 않음
            SendHttp(s, 405, "Method Not Allowed", "");
            continue;
        }
        if (method == "DELETE") {
            SendHttp(s, 200, "OK", "");
            continue;
        }
        ++m_requests;
        Job job;
        job.request = body;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_jobs.push_back(&job);
            // 메인 스레드가 처리할 때까지 대기 (에디터가 멈춰 있으면 60초 후 타임아웃)
            if (!m_cv.wait_for(lock, std::chrono::seconds(60), [&] { return job.done; })) {
                m_jobs.erase(std::remove(m_jobs.begin(), m_jobs.end(), &job), m_jobs.end());
                job.response = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32000,"message":"에디터 응답 시간 초과"}})";
            }
        }
        if (job.response.empty()) SendHttp(s, 202, "Accepted", "");
        else {
            const bool isInit = job.request.find("\"initialize\"") != std::string::npos;
            SendHttp(s, 200, "OK", job.response, isInit ? "Mcp-Session-Id: customengine-" + std::to_string(m_port) + "\r\n" : "");
        }
    }
    closesocket(s);
}

void McpServer::Poll(EditorApp& app, EditorContext& ctx)
{
    std::deque<Job*> jobs;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        jobs.swap(m_jobs);
    }
    for (Job* job : jobs) {
        json req = json::parse(job->request, nullptr, false);
        std::string response;
        if (req.is_discarded()) {
            response = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"JSON 파싱 실패"}})";
        } else if (req.is_array()) { // 일괄 요청
            json arr = json::array();
            for (const json& r : req)
                if (r.contains("id")) arr.push_back(HandleRpc(app, ctx, r));
            if (!arr.empty()) response = arr.dump();
        } else if (req.contains("id")) {
            response = HandleRpc(app, ctx, req).dump();
        } // 알림(notifications/*)은 응답 없음
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            job->response = std::move(response);
            job->done = true;
        }
    }
    if (!jobs.empty()) m_cv.notify_all();
}

} // namespace ce::editor
