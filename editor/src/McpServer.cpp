#include "McpServer.h"
#include "EditorApp.h"
#include "EditorContext.h"
#include "EditorLog.h"
#include "DevInput.h"
#include "HotReload.h"
#include "Packager.h"
#include "Panels.h"
#include "JsonUtil.h" // 엔진 내부: 리플렉션 ↔ JSON
#include "ce/Asset.h"
#include "ce/Components.h"
#include "ce/Console.h"
#include "ce/Video.h"
#include "ce/CrashReporter.h"
#include "ce/Ensemble.h"
#include "ce/GC.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"
#include "ce/Serialization.h"
#include "ce/Project.h"
#include "ce/Steam.h"
#include "ce/Profiler.h"
#include "ce/SceneRenderer.h"
#include "ce/Tilemap2D.h"
#include "Porting.h"
#include "ProjectTools.h"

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
using SOCKET = int;
#define INVALID_SOCKET (-1)
#define SD_BOTH SHUT_RDWR
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cinttypes>
#include <filesystem>
#include <functional>
#include <map>

namespace ce::editor {

using nlohmann::json;

namespace {

constexpr const char* kProtocolVersion = "2025-06-18";

// 요청 JSON 파싱 (중첩 깊이 제한). 파싱은 반복식이지만 json 복사·dump 는 재귀라 깊은 입력이면 스택이 넘친다
nlohmann::json ParseRequest(const std::string& body)
{
    constexpr int kMaxDepth = 64;
    bool tooDeep = false;
    nlohmann::json j = nlohmann::json::parse(
        body,
        [&](int depth, nlohmann::json::parse_event_t, nlohmann::json&) {
            if (depth > kMaxDepth) tooDeep = true;
            return !tooDeep;
        },
        false);
    return tooDeep ? nlohmann::json(nlohmann::json::value_t::discarded) : j;
}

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
    // 문자열 전체가 16진수일 때만 ID 로 본다 ("Bed"·"Face" 같은 이름이 ID 로 잡히지 않게). ID 로 못 찾으면 이름으로
    char* end = nullptr;
    const unsigned long long id = SDL_strtoull(s.c_str(), &end, 16);
    if (!s.empty() && end && *end == '\0')
        if (GameObject* o = w.Find(id)) return o;
    if (GameObject* o = w.FindByName(s)) return o;
    Fail("오브젝트를 찾지 못했습니다: " + s);
}

// 실행 취소 상태 (full = 기록 목록까지)
json HistoryJson(EditorContext& ctx, bool full)
{
    json j = { { "applied", ctx.AppliedCount() }, { "canUndo", ctx.CanUndo() }, { "canRedo", ctx.CanRedo() },
               { "undoLabel", ctx.UndoLabel() }, { "redoLabel", ctx.RedoLabel() }, { "dirty", ctx.IsDirty() },
               { "bytes", ctx.HistoryBytes() } };
    if (full) {
        json arr = json::array();
        for (const auto& h : ctx.History()) arr.push_back({ { "label", h.label }, { "asset", h.asset }, { "bytes", h.bytes } });
        j["entries"] = std::move(arr);
    }
    return j;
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

// ─── 경로 검사 (MCP 는 외부 프로그램이 부르므로 프로젝트 밖으로 쓰지 못하게) ───

std::filesystem::path ToFsPath(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string FromFsPath(const std::filesystem::path& p)
{
    const std::u8string s = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

bool HasDotDot(const std::filesystem::path& p)
{
    for (const auto& part : p)
        if (part == "..") return true;
    return false;
}

// full 이 root 폴더 안(또는 root 자신)인지 — 둘 다 weakly_canonical 로 정규화한 뒤 비교
bool IsInside(const std::filesystem::path& full, const std::filesystem::path& root)
{
    std::error_code ec;
    std::filesystem::path r = std::filesystem::weakly_canonical(root, ec);
    if (ec || r.empty()) return false;
    if (!r.has_filename() && r.has_relative_path()) r = r.parent_path(); // "C:/x/bin/" 처럼 끝 구분자가 있으면 떼어 비교
    const std::filesystem::path rel = full.lexically_relative(r);
    return !rel.empty() && !HasDotDot(rel) && !rel.is_absolute();
}

// 쓰기용 파일 경로 검사: '..' 금지, 상대 경로는 프로젝트 루트 기준, 결과는 프로젝트 폴더 또는 실행 파일 폴더 안이어야 한다
// ext 가 있으면 확장자를 강제한다 (MCP 로 소스·DLL 을 이미지·영상 데이터로 덮어쓰지 못하게)
std::string CheckWritePath(const std::string& path, const char* ext)
{
    if (path.empty()) Fail("path 가 비어 있습니다");
    std::filesystem::path in = ToFsPath(path);
    {
        if (!in.has_extension()) in += ext; // 확장자를 빼먹으면 붙여 준다
        std::string e = FromFsPath(in.extension());
        for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (e != ext) Fail(std::string("확장자가 ") + ext + " 여야 합니다: " + path);
    }
    if (HasDotDot(in)) Fail("경로에 '..' 를 쓸 수 없습니다: " + path);
    const std::filesystem::path projectRoot = ToFsPath(Project::ProjectDir()); // 열린 프로젝트 폴더 (엔진 폴더는 아래에서 따로 허용하지 않는다)
    if (!in.is_absolute()) {
        if (in.has_root_name() || in.has_root_directory()) Fail("드라이브 상대 경로는 쓸 수 없습니다: " + path);
        in = projectRoot / in;
    }
    std::error_code ec;
    const std::filesystem::path full = std::filesystem::weakly_canonical(in, ec);
    if (ec) Fail("경로를 해석할 수 없습니다: " + path);
    const char* base = SDL_GetBasePath();
    if (!IsInside(full, projectRoot) && !(base && IsInside(full, ToFsPath(base))))
        Fail("프로젝트 폴더 밖에는 쓸 수 없습니다: " + path);
    return FromFsPath(full);
}

// 콘텐츠 폴더 기준 상대 폴더 검사 (asset_create folder)
void CheckContentFolder(const std::string& folder)
{
    if (folder.empty()) return;
    const std::filesystem::path in = ToFsPath(folder);
    if (in.is_absolute() || in.has_root_name() || in.has_root_directory() || HasDotDot(in))
        Fail("folder 는 콘텐츠 폴더 기준 상대 경로여야 합니다 ('..'·절대 경로 금지): " + folder);
    std::error_code ec;
    const std::filesystem::path content = ToFsPath(AssetManager::ContentDir());
    const std::filesystem::path full = std::filesystem::weakly_canonical(content / in, ec);
    if (ec || !IsInside(full, content)) Fail("콘텐츠 폴더 밖입니다: " + folder);
}

// 애셋 이름 검사: 경로 구분자·'.'/'..' 금지
void CheckAssetName(const std::string& name)
{
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos)
        Fail("잘못된 애셋 이름: " + name);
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

// GC 상태 → JSON (gc_* 도구)
json VTableJson(const HotReload::VTableReport& v)
{
    return json{ { "cdos", v.cdos }, { "staleCdos", v.staleCdos }, { "instances", v.instances },
                 { "stale", v.stale }, { "removedClass", v.removedClass }, { "problems", v.problems } };
}

json HotReloadJson()
{
    const HotReload::Status& s = HotReload::GetStatus();
    return json{ { "state", HotReload::StateName(s.state) },  { "available", s.state != HotReload::State::Unavailable },
                 { "liveCoding", s.liveCoding },              { "sourcesChanged", s.sourcesChanged },
                 { "reloadCount", s.reloadCount },            { "finishedCompiles", s.finishedCompiles },
                 { "lastOk", s.lastOk },                      { "message", s.message },
                 { "lastBuildSeconds", s.lastBuildSeconds },  { "lastReplacedTypes", s.lastReplacedTypes },
                 { "lastReplacedComponents", s.lastReplacedComponents }, { "modulePath", s.modulePath },
                 { "moduleTypes", s.moduleTypes }, { "vtables", VTableJson(s.vtables) } };
}

json GcStatsJson()
{
    const GC::Stats s = GC::GetStats();
    const GC::Config& c = GC::GetConfig();
    static const char* kPhase[] = { "idle", "roots", "mark", "sweep" };
    return json{ { "phase", kPhase[static_cast<int>(s.phase)] }, { "cycles", s.cycles }, { "liveObjects", s.liveObjects },
                 { "gcObjects", s.gcObjects }, { "cachedAssets", s.cachedObjects }, { "rootObjects", s.rootObjects },
                 { "lastMarked", s.lastMarked }, { "lastFreed", s.lastFreed }, { "lastEvicted", s.lastEvicted },
                 { "lastSteps", s.lastSteps }, { "lastTotalMs", s.lastTotalMs }, { "lastMaxStepMs", s.lastMaxStepMs },
                 { "secondsUntilNext", s.secondsUntilNext },
                 { "config", { { "enabled", c.enabled }, { "intervalSeconds", c.intervalSeconds }, { "budgetMs", c.budgetMs } } } };
}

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
        { "object_create", "게임 오브젝트 생성. kind: empty|cube|sphere|plane|cylinder|light|camera|player|sprite|player2d|camera2d|ground2d|crate2d|ball2d|trigger2d|tilemap2d|ui_canvas|ui_panel|ui_text|ui_button|ui_progress (UI 요소는 캔버스가 없으면 자동 생성)",
          R"({"kind":{"type":"string"},"name":{"type":"string"},"parent":{"type":"string"},"position":{"type":"array","items":{"type":"number"}}})",
          [](ToolCtx& t, const json& a) {
              static const std::map<std::string, CreateKind> kinds = { { "empty", CreateKind::Empty }, { "cube", CreateKind::Cube },
                  { "sphere", CreateKind::Sphere }, { "plane", CreateKind::Plane }, { "cylinder", CreateKind::Cylinder },
                  { "light", CreateKind::Light }, { "camera", CreateKind::Camera }, { "player", CreateKind::Player },
                  { "sprite", CreateKind::Sprite }, { "player2d", CreateKind::Player2D }, { "camera2d", CreateKind::Camera2D }, { "ground2d", CreateKind::Ground2D },
                  { "crate2d", CreateKind::Crate2D }, { "ball2d", CreateKind::Ball2D }, { "trigger2d", CreateKind::Trigger2D }, { "tilemap2d", CreateKind::Tilemap2D },
                  { "ui_canvas", CreateKind::UICanvas }, { "ui_panel", CreateKind::UIPanel }, { "ui_text", CreateKind::UIText },
                  { "ui_button", CreateKind::UIButton }, { "ui_progress", CreateKind::UIProgressBar } };
              auto it = kinds.find(a.value("kind", "empty"));
              if (it == kinds.end()) Fail("알 수 없는 kind");
              GameObject* parent = a.contains("parent") ? FindObject(t.ctx, a, "parent") : nullptr;
              GameObject* o = t.ctx.CreateObject(it->second, parent);
              if (a.contains("name")) o->name = a["name"].get<std::string>();
              if (a.contains("position")) detail::JsonToVec(a["position"], o->position);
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
              if (!t.ctx.DuplicateSelected()) Fail("복제 실패");
              return ObjectSummary(*t.ctx.Selected());
          } },
        { "object_set_properties", "오브젝트 속성 설정 (name, active, position[3], rotation[3] 도, scale[3])",
          R"({"id":{"type":"string"},"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              t.ctx.BeginChange("속성 (MCP): " + o->name);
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
        { "asset_select", "애셋 선택 (Details 에 애셋 속성 표시, 콘텐츠 브라우저 강조)", R"({"guid":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              const std::string guid = a.value("guid", "");
              if (!AssetManager::Find(guid)) Fail("애셋을 찾지 못했습니다");
              t.ctx.SelectId(0);
              t.ctx.selectedAsset = guid;
              return json{ { "selectedAsset", guid } };
          } },
        { "object_select", "오브젝트 선택 (에디터 Details·기즈모 대상). focus=true 면 카메라 초점. id 를 비우면 선택 해제(오브젝트·애셋)", R"({"id":{"type":"string"},"focus":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              if (a.value("id", "").empty()) {
                  t.ctx.Select(nullptr);
                  t.ctx.SelectAsset(""); // 애셋 선택도 비운다 (스프라이트 편집기 "선택 따라가기" 가 옛 애셋을 잡지 않게)
                  return json{ { "selected", nullptr } };
              }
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
              t.ctx.BeginChange(std::string("컴포넌트 추가 (MCP): ") + type->displayName);
              Component* c = o->AddComponentWithRequirements(*type);
              if (!c) Fail("추가 실패");
              if (a.contains("properties")) detail::ReadProperties(*c, a["properties"]);
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        { "component_remove", "컴포넌트 제거", R"({"id":{"type":"string"},"component":{"type":"string"},"componentIndex":{"type":"integer"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              Component* c = FindComponent(*o, a);
              t.ctx.BeginChange(std::string("컴포넌트 제거 (MCP): ") + c->GetType().displayName);
              o->RemoveComponent(c);
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        { "component_set_properties", "컴포넌트 속성 설정 (애셋 속성은 GUID 문자열, enum 은 이름)",
          R"({"id":{"type":"string"},"component":{"type":"string"},"componentIndex":{"type":"integer"},"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              Component* c = FindComponent(*o, a);
              t.ctx.BeginChange(std::string("컴포넌트 속성 (MCP): ") + c->GetType().displayName);
              detail::ReadProperties(*c, a.value("properties", json::object()));
              t.ctx.MarkDirty();
              return ObjectFull(*o);
          } },
        // ── 타일맵 ──
        { "tilemap_set_tiles", "타일맵 칸 칠하기. cells=[[x,y,타일번호],...] (번호 -1 = 지우기), rect={x0,y0,x1,y1,tile} 사각형 채우기, clear=true 면 먼저 모두 지움",
          R"({"id":{"type":"string"},"cells":{"type":"array"},"rect":{"type":"object"},"clear":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              auto* tm = o->GetComponent<Tilemap>();
              if (!tm) Fail("타일맵 컴포넌트가 없습니다");
              t.ctx.BeginChange("타일 칠하기 (MCP): " + o->name);
              int changed = 0;
              if (a.value("clear", false)) {
                  changed += tm->TileCount();
                  tm->ClearAll();
              }
              if (a.contains("cells") && a["cells"].is_array())
                  for (const json& c : a["cells"]) {
                      if (!c.is_array() || c.size() < 3) Fail("cells 항목은 [x,y,타일번호]");
                      changed += tm->SetTile(c[0].get<int>(), c[1].get<int>(), c[2].get<int>()) ? 1 : 0;
                  }
              if (a.contains("rect") && a["rect"].is_object()) {
                  const json& r = a["rect"];
                  const int x0 = r.value("x0", 0), y0 = r.value("y0", 0), x1 = r.value("x1", 0), y1 = r.value("y1", 0);
                  // 좌표 범위를 먼저 막아 차이 계산·FillRect 루프의 정수 넘침을 없앤다
                  constexpr int kMaxCoord = 1000000;
                  for (int v : { x0, y0, x1, y1 })
                      if (v < -kMaxCoord || v > kMaxCoord) Fail("rect 좌표는 ±1000000 이내여야 합니다");
                  const long long w = std::llabs(static_cast<long long>(x1) - x0) + 1, h = std::llabs(static_cast<long long>(y1) - y0) + 1;
                  if (w * h > 1000000) Fail("사각형이 너무 큽니다 (최대 100만 칸)");
                  changed += tm->FillRect(x0, y0, x1, y1, r.value("tile", 0));
              }
              t.ctx.MarkDirty();
              return json{ { "changed", changed }, { "count", tm->TileCount() } };
          } },
        { "tilemap_get", "타일맵 칸 목록 [[x,y,타일번호],...] 과 타일셋 격자·충돌 사각형 수", R"({"id":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              auto* tm = o->GetComponent<Tilemap>();
              if (!tm) Fail("타일맵 컴포넌트가 없습니다");
              json cells = json::array();
              tm->ForEachTile([&](int x, int y, int tile) { cells.push_back({ x, y, tile }); });
              int cols = 1, rows = 1;
              tm->TilesetGrid(cols, rows);
              return json{ { "count", tm->TileCount() }, { "columns", cols }, { "rows", rows },
                           { "solidRects", tm->SolidRects().size() }, { "cells", cells } };
          } },
        { "viewport_world_to_screen", "월드 점들을 화면 좌표(데스크톱 픽셀)로 바꾼다 — 마우스 자동 조작용. points=[[x,y,z],...]", R"({"points":{"type":"array"}})",
          [](ToolCtx& t, const json& a) {
              const float* r = t.ctx.viewportRect;
              if (r[2] <= 0 || r[3] <= 0) Fail("뷰포트가 아직 그려지지 않았습니다");
              const Mat4 vp = t.ctx.viewportCamera.ViewProjMatrix(r[2] / r[3]);
              json out = json::array();
              for (const json& p : a.value("points", json::array())) {
                  if (!p.is_array() || p.size() < 2) Fail("points 항목은 [x,y,z]");
                  const Vec3 w{ p[0].get<float>(), p[1].get<float>(), p.size() > 2 ? p[2].get<float>() : 0.0f };
                  const Vec3 c = vp.TransformPoint(w);
                  out.push_back({ r[0] + (c.x * 0.5f + 0.5f) * r[2], r[1] + (0.5f - c.y * 0.5f) * r[3] });
              }
              return json{ { "points", out }, { "rect", { r[0], r[1], r[2], r[3] } } };
          } },
        // ── 스프라이트 슬라이스 (스프라이트 편집기) ──
        { "texture_slice", "텍스처를 슬라이스로 자르기·편집 (스프라이트 편집기와 같은 데이터, 바로 저장). asset=GUID 또는 이름. mode: grid(cellWidth,cellHeight,padding,skipEmpty)|auto|single|clear|set(slices=[{name,rect:[x,y,w,h],pivot:[x,y],border:[l,b,r,t]}])|edit(index 또는 name 의 name·pivot·border 만 바꿈)",
          R"({"asset":{"type":"string"},"mode":{"type":"string"},"cellWidth":{"type":"integer"},"cellHeight":{"type":"integer"},"padding":{"type":"integer"},"skipEmpty":{"type":"boolean"},"slices":{"type":"array"},"index":{"type":"integer"},"name":{"type":"string"},"newName":{"type":"string"},"pivot":{"type":"array"},"border":{"type":"array"}})",
          [](ToolCtx& t, const json& a) {
              const std::string key = a.value("asset", "");
              std::string guid;
              for (const AssetManager::Entry& e : AssetManager::Entries())
                  if (e.type == AssetType::Texture && (e.guid == key || e.name == key)) guid = e.guid;
              auto tex = AssetManager::Get<TextureAsset>(AssetRef{ guid });
              if (!tex) Fail("텍스처 애셋을 찾을 수 없습니다: " + key);
              const std::string mode = a.value("mode", "");
              const std::string before = tex->UndoState();
              if (mode == "grid") {
                  // 증가량(cell+padding)이 0 이하이거나 넘치면 SliceGrid 가 끝나지 않는다 → 범위를 먼저 막는다
                  const int cw = a.value("cellWidth", 16), ch = a.value("cellHeight", 16), pad = a.value("padding", 0);
                  const int maxSide = static_cast<int>(std::max(tex->width, tex->height));
                  if (cw < 1 || ch < 1 || cw > static_cast<int>(tex->width) || ch > static_cast<int>(tex->height))
                      Fail("cellWidth/cellHeight 는 1 이상, 텍스처 크기 이하여야 합니다");
                  if (pad < 0 || pad > maxSide) Fail("padding 은 0 이상, 텍스처 크기 이하여야 합니다");
                  tex->SliceGrid(cw, ch, 0, 0, pad, pad, a.value("skipEmpty", true));
              }
              else if (mode == "auto") tex->SliceAuto();
              else if (mode == "single") tex->SliceSingle();
              else if (mode == "clear") tex->slices.clear();
              else if (mode == "set" || mode == "edit") {
                  auto readSlice = [&](const json& e, SpriteSlice& s) {
                      if (e.contains("name") && mode == "set") s.name = e["name"].get<std::string>();
                      if (e.contains("newName")) s.name = e["newName"].get<std::string>();
                      if (auto r = e.find("rect"); r != e.end() && r->is_array() && r->size() == 4) {
                          s.x = (*r)[0]; s.y = (*r)[1]; s.w = (*r)[2]; s.h = (*r)[3];
                      }
                      if (auto p = e.find("pivot"); p != e.end() && p->is_array() && p->size() == 2) s.pivot = { (*p)[0].get<float>(), (*p)[1].get<float>() };
                      if (auto b = e.find("border"); b != e.end() && b->is_array() && b->size() == 4) {
                          s.borderL = (*b)[0]; s.borderB = (*b)[1]; s.borderR = (*b)[2]; s.borderT = (*b)[3];
                      }
                      s.x = std::clamp(s.x, 0, static_cast<int>(tex->width) - 1);
                      s.y = std::clamp(s.y, 0, static_cast<int>(tex->height) - 1);
                      s.w = std::clamp(s.w, 1, static_cast<int>(tex->width) - s.x);
                      s.h = std::clamp(s.h, 1, static_cast<int>(tex->height) - s.y);
                  };
                  if (mode == "set") {
                      tex->slices.clear();
                      for (const json& e : a.value("slices", json::array())) {
                          SpriteSlice s;
                          readSlice(e, s);
                          tex->slices.push_back(std::move(s));
                      }
                  } else {
                      int idx = a.value("index", -1);
                      if (a.contains("name")) idx = tex->FindSlice(a["name"].get<std::string>());
                      if (idx < 0 || idx >= static_cast<int>(tex->slices.size())) Fail("슬라이스를 찾을 수 없습니다 (index 또는 name)");
                      readSlice(a, tex->slices[static_cast<size_t>(idx)]);
                  }
              } else if (!mode.empty()) {
                  Fail("mode 는 grid|auto|single|clear|set|edit");
              }
              if (!mode.empty() && !AssetManager::Save(*tex)) Fail("텍스처 저장 실패");
              if (!mode.empty()) t.ctx.RecordAssetChange(tex->guid, "슬라이스 (" + mode + "): " + tex->name, before, true);
              json arr = json::array();
              for (const SpriteSlice& s : tex->slices)
                  arr.push_back({ { "name", s.name }, { "rect", { s.x, s.y, s.w, s.h } }, { "pivot", { s.pivot.x, s.pivot.y } },
                                  { "border", { s.borderL, s.borderB, s.borderR, s.borderT } } });
              return json{ { "asset", tex->guid }, { "width", tex->width }, { "height", tex->height }, { "slices", arr } };
          } },
        { "sprite_editor_open", "스프라이트 편집기 창을 열어 텍스처를 보여 준다 (asset=GUID 또는 이름)", R"({"asset":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              const std::string key = a.value("asset", "");
              for (const AssetManager::Entry& e : AssetManager::Entries())
                  if (e.type == AssetType::Texture && (e.guid == key || e.name == key)) {
                      OpenSpriteEditor(e.guid);
                      return json{ { "asset", e.guid } };
                  }
              Fail("텍스처 애셋을 찾을 수 없습니다: " + key);
          } },
        // ── 이벤트 (월드 이벤트 버스) ──
        { "events_recent", "플레이 중 월드 이벤트 버스에 오간 최근 이벤트 (최대 50개)", "{}",
          [](ToolCtx& t, const json&) {
              json arr = json::array();
              for (const auto& r : t.ctx.ActiveWorld().Events().Recent())
                  arr.push_back({ { "time", r.time }, { "name", r.name }, { "sender", r.sender }, { "other", r.other } });
              return json{ { "events", arr } };
          } },
        { "event_emit", "이벤트 보내기 (플레이 중). sender/other = 오브젝트 이름", R"({"name":{"type":"string"},"sender":{"type":"string"},"other":{"type":"string"},"value":{"type":"number"}})",
          [](ToolCtx& t, const json& a) {
              World& w = t.ctx.ActiveWorld();
              if (!w.IsPlaying()) Fail("플레이 중에만 보낼 수 있습니다");
              w.Events().Emit(a.value("name", ""), w.FindByName(a.value("sender", "")), w.FindByName(a.value("other", "")), a.value("value", 0.0f));
              return json{ { "ok", true } };
          } },
        { "tile_tool", "에디터 타일 칠하기 도구 선택: tool=none|brush|erase|rect, tile=칠할 타일 번호", R"({"tool":{"type":"string"},"tile":{"type":"integer"}})",
          [](ToolCtx& t, const json& a) {
              const std::string tool = a.value("tool", "");
              if (tool == "none") t.ctx.tileTool = TileTool::None;
              else if (tool == "brush") t.ctx.tileTool = TileTool::Brush;
              else if (tool == "erase") t.ctx.tileTool = TileTool::Erase;
              else if (tool == "rect") t.ctx.tileTool = TileTool::Rect;
              else if (!tool.empty()) Fail("tool 은 none|brush|erase|rect");
              if (a.contains("tile")) t.ctx.tileBrush = std::max(0, a["tile"].get<int>());
              return json{ { "tool", tool }, { "tile", t.ctx.tileBrush } };
          } },
        // ── 씬 파일·실행 취소 ──
        { "scene_save", "씬 저장 (path 가 있으면 다른 이름으로)", R"({"path":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              if (t.ctx.IsPlayingInEditor()) Fail("플레이 중에는 저장할 수 없습니다");
              const bool ok = a.contains("path") ? t.ctx.SaveSceneAs(CheckWritePath(a["path"].get<std::string>(), ".scene")) : t.ctx.SaveScene();
              if (!ok) Fail("저장 실패 (경로가 없으면 path 지정)");
              return json{ { "path", t.ctx.ScenePath() } };
          } },
        { "scene_open", "씬 열기 (저장 안 한 변경이 있으면 실패 — force=true 면 버리고 연다)", R"({"path":{"type":"string"},"force":{"type":"boolean"}})", [](ToolCtx& t, const json& a) {
              if (t.ctx.IsDirty() && !a.value("force", false)) Fail("저장하지 않은 변경이 있습니다 (scene_save 후 다시 하거나 force=true)");
              // 연 경로가 이후 인자 없는 scene_save 의 저장 위치가 되므로 쓰기 경로 규칙을 그대로 적용한다
              if (!t.ctx.OpenScene(CheckWritePath(a.value("path", ""), ".scene"))) Fail("열기 실패");
              return json{ { "scene", t.ctx.EditorWorld().name }, { "objects", t.ctx.EditorWorld().ObjectCount() } };
          } },
        { "scene_new", "새 씬 (demo=true 면 데모 내용). 저장 안 한 변경이 있으면 실패 — force=true 면 버린다", R"({"demo":{"type":"boolean"},"force":{"type":"boolean"}})", [](ToolCtx& t, const json& a) {
              if (t.ctx.IsDirty() && !a.value("force", false)) Fail("저장하지 않은 변경이 있습니다 (scene_save 후 다시 하거나 force=true)");
              t.ctx.NewScene(a.value("demo", false));
              return json{ { "objects", t.ctx.EditorWorld().ObjectCount() } };
          } },
        { "undo", "실행 취소 (steps 번, 기본 1)", R"({"steps":{"type":"integer"}})", [](ToolCtx& t, const json& a) {
              for (int i = std::max(1, a.value("steps", 1)); i > 0 && t.ctx.CanUndo(); --i) t.ctx.Undo();
              return HistoryJson(t.ctx, false);
          } },
        { "redo", "다시 실행 (steps 번, 기본 1)", R"({"steps":{"type":"integer"}})", [](ToolCtx& t, const json& a) {
              for (int i = std::max(1, a.value("steps", 1)); i > 0 && t.ctx.CanRedo(); --i) t.ctx.Redo();
              return HistoryJson(t.ctx, false);
          } },
        { "editor_ui_rect", "패널 버튼·항목의 화면 사각형(데스크톱 픽셀)과 가운데 점 — 마우스 자동 조작용. name 생략 시 이름 목록 (예: undo_row_3, undo_button, redo_button, menu_edit)",
          R"({"name":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              if (!a.contains("name")) {
                  json names = json::array();
                  for (const auto& [k, v] : t.ctx.uiRects) names.push_back(k);
                  return json{ { "names", names } };
              }
              auto it = t.ctx.uiRects.find(a["name"].get<std::string>());
              if (it == t.ctx.uiRects.end()) Fail("그런 이름의 항목이 없습니다 (패널이 보이는지 확인)");
              const auto& r = it->second;
              return json{ { "rect", { r[0], r[1], r[2], r[3] } }, { "center", { r[0] + r[2] * 0.5f, r[1] + r[3] * 0.5f } } };
          } },
        { "panel_focus", "패널 창을 앞으로 (탭이면 그 탭 선택). name: Viewport|Hierarchy|Details|Undo History|Output Log|Content Browser|Tile Palette|Sprite Editor|Ensemble",
          R"({"name":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              t.ctx.focusWindowRequest = a.value("name", "");
              return json{ { "requested", t.ctx.focusWindowRequest } };
          } },
        { "undo_history", "실행 취소 기록 목록 (오래된 것부터. applied = 지금까지 적용된 항목 수, 그 뒤는 다시 실행 가능)", "{}",
          [](ToolCtx& t, const json&) { return HistoryJson(t.ctx, true); } },
        { "undo_jump", "실행 취소 기록의 한 지점으로 이동 (applied = 그 지점까지 적용할 항목 수, 0 = 처음 상태)", R"({"applied":{"type":"integer"}})",
          [](ToolCtx& t, const json& a) {
              if (t.ctx.IsPlayingInEditor()) Fail("플레이 중에는 실행 취소할 수 없습니다");
              t.ctx.JumpTo(a.value("applied", t.ctx.AppliedCount()));
              return HistoryJson(t.ctx, false);
          } },
        { "undo_clear", "실행 취소 기록 지우기", "{}", [](ToolCtx& t, const json&) {
              t.ctx.ClearHistory();
              return HistoryJson(t.ctx, false);
          } },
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
        { "asset_import", "파일 가져오기 (FBX → 메시·스켈레톤·애니메이션, WAV → 사운드, PNG·JPG → 텍스처(2D 스프라이트)). 같은 뼈 이름 구조의 스켈레톤은 자동 공유",
          R"({"paths":{"type":"array","items":{"type":"string"}}})",
          [](ToolCtx& t, const json& a) {
              std::vector<std::string> paths = a.value("paths", std::vector<std::string>());
              if (paths.empty()) Fail("paths 가 필요합니다");
              ImportFiles(t.ctx, paths, false);
              return json{ { "assets", AssetManager::Entries().size() } };
          } },
        { "port_import", "다른 엔진 애셋 포팅 (docs/PORTING.md). source: unity(프로젝트 폴더·Assets 하위 폴더) | unreal(ce_export.py 결과 폴더) | auto. target = content 기준 저장 폴더(생략 시 Ported/<이름>), dryRun = 파일을 만들지 않고 목록·경고만",
          R"({"path":{"type":"string"},"source":{"type":"string"},"target":{"type":"string"},"subFolder":{"type":"string"},"scenes":{"type":"boolean"},"prefabs":{"type":"boolean"},"animations":{"type":"boolean"},"dryRun":{"type":"boolean"},"maxWarnings":{"type":"integer"}})",
          [](ToolCtx&, const json& a) {
              const std::string path = a.value("path", "");
              if (path.empty()) Fail("path 가 필요합니다");
              const std::string src = a.value("source", "auto");
              if (src != "unity" && src != "unreal" && src != "auto") Fail("source 는 unity | unreal | auto");
              PortOptions o;
              o.targetDir = a.value("target", "");
              if (!o.targetDir.empty()) CheckContentFolder(o.targetDir);
              o.subFolder = a.value("subFolder", "");
              if (o.subFolder.find("..") != std::string::npos) Fail("subFolder 에 .. 은 쓸 수 없습니다");
              o.importScenes = a.value("scenes", true);
              o.importPrefabs = a.value("prefabs", true);
              o.importAnimations = a.value("animations", true);
              o.dryRun = a.value("dryRun", false);
              const PortResult r = RunPort(path, src == "unity" ? 0 : src == "unreal" ? 1 : -1, o);
              if (!r.ok) Fail(r.error);
              const size_t maxW = static_cast<size_t>(std::clamp(a.value("maxWarnings", 50), 0, 1000));
              json warn = json::array();
              for (size_t i = 0; i < r.warnings.size() && i < maxW; ++i) warn.push_back(r.warnings[i]);
              return json{ { "summary", r.Summary() }, { "target", r.targetDir }, { "textures", r.textures }, { "meshes", r.meshes },
                           { "materials", r.materials }, { "sounds", r.sounds }, { "prefabs", r.prefabs }, { "scenes", r.scenes }, { "objects", r.objects },
                           { "scenePaths", r.scenePaths }, { "warningCount", r.warnings.size() }, { "warnings", warn } };
          } },
        { "port_window", "다른 엔진에서 가져오기 창 열기·닫기 (source: unity | unreal, path = 폴더 미리 채우기, close = 닫기). 버튼 위치는 editor_ui_rect port_run·port_dry·port_open_<i>",
          R"({"source":{"type":"string"},"path":{"type":"string"},"close":{"type":"boolean"}})",
          [](ToolCtx&, const json& a) {
              OpenPortWindow(a.contains("source") ? (a["source"] == "unreal" ? 1 : 0) : -1, a.value("path", ""), a.value("close", false));
              return json{ { "ok", true } };
          } },
        { "asset_create", "새 애셋 생성: type effect|ensemble|sound|material (sound 는 source = 같은 폴더의 wav 파일 이름)",
          R"({"type":{"type":"string"},"name":{"type":"string"},"folder":{"type":"string"},"properties":{"type":"object"}})",
          [](ToolCtx&, const json& a) {
              const AssetType type = AssetTypeFromName(a.value("type", ""));
              const std::string folder = a.value("folder", ""), name = a.value("name", "New");
              CheckContentFolder(folder);
              CheckAssetName(name);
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
        { "video_pack_test", "동영상 애셋을 패키징 설정으로 압축 시험 (Saved/VideoPack/<이름>.mp4). 용량·해상도·비트레이트·첫 프레임 로드 시간 전후 비교. 몇 초 걸린다",
          R"({"guid":{"type":"string"},"compression":{"type":"integer"},"maxHeight":{"type":"integer"}})", [](ToolCtx&, const json& a) {
              auto v = AssetManager::Get<VideoAsset>(AssetRef{ a.value("guid", "") });
              if (!v) Fail("동영상 애셋을 찾지 못했습니다");
              VideoPackSettings ps{ a.value("compression", static_cast<int>(v->compression)), a.value("maxHeight", v->maxHeight), v->audioKbps };
              SDL_CreateDirectory((Project::SavedDir() + "/VideoPack").c_str());
              VideoPackResult r;
              const bool ok = PackVideo(v->SourcePath(), Project::SavedDir() + "/VideoPack/" + v->name + "_" + v->guid.substr(0, 8) + ".mp4", ps, r);
              return json{ { "ok", ok }, { "compressed", r.compressed }, { "bytesBefore", r.bytesBefore }, { "bytesAfter", r.bytesAfter },
                           { "width", r.width }, { "height", r.height }, { "videoKbps", r.videoKbps }, { "encodeSeconds", r.encodeSeconds },
                           { "firstFrameBeforeMs", r.firstFrameBeforeMs }, { "firstFrameAfterMs", r.firstFrameAfterMs },
                           { "loadTimeOk", r.loadTimeOk }, { "note", r.note } };
          } },
        { "video_player_status", "오브젝트의 VideoPlayer 상태: playing·time·frame(width·height·revision)·firstFrameMs(열기~첫 프레임)·그릴 곳",
          R"({"id":{"type":"string"}})", [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              const VideoPlayer* vp = o ? o->GetComponent<VideoPlayer>() : nullptr;
              if (!vp) Fail("VideoPlayer 가 없습니다");
              const auto& f = vp->Frame();
              return json{ { "playing", vp->IsPlaying() }, { "time", vp->Time() }, { "hasFrame", vp->HasFrame() },
                           { "width", f ? f->width : 0u }, { "height", f ? f->height : 0u }, { "revision", f ? f->revision : 0u },
                           { "firstFrameMs", vp->FirstFrameMs() }, { "drawsOnMesh", vp->DrawsOnMesh() }, { "drawsOnUI", vp->DrawsOnUI() } };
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
          [](ToolCtx& t, const json& a) {
              auto asset = AssetManager::Load(a.value("guid", ""));
              if (!asset) Fail("애셋을 찾지 못했습니다");
              const std::string before = asset->UndoState();
              detail::ReadProperties(*asset, a.value("properties", json::object()));
              if (auto* s = asset->Cast<SoundAsset>()) s->decoded = false;
              if (auto* tx = asset->Cast<TextureAsset>()) ++tx->revision; // Details 와 같게 GPU 텍스처 갱신
              if (!AssetManager::Save(*asset)) Fail("저장 실패");
              t.ctx.RecordAssetChange(asset->guid, "애셋 속성: " + asset->name, before, true);
              json j;
              detail::WriteProperties(*asset, j);
              return j;
          } },
        { "asset_place", "애셋을 씬에 배치 (메시→모델 렌더러(+애니메이터), 이펙트→파티클, 사운드→오디오 소스, 앙상블→플레이어)",
          R"({"guid":{"type":"string"},"position":{"type":"array","items":{"type":"number"}}})",
          [](ToolCtx& t, const json& a) {
              Vec3 p = t.ctx.spawnPoint;
              if (a.contains("position")) detail::JsonToVec(a["position"], p);
              GameObject* o = t.ctx.PlaceAsset(a.value("guid", ""), p);
              if (!o) Fail("배치할 수 없는 애셋");
              return ObjectSummary(*o);
          } },
        // ── 앙상블 ──
        { "ensemble_add_track", "앙상블에 트랙 추가. kind: animation|effect|sound|event", R"({"guid":{"type":"string"},"kind":{"type":"string"},"name":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              auto en = AssetManager::Get<EnsembleAsset>(AssetRef{ a.value("guid", "") });
              if (!en) Fail("앙상블을 찾지 못했습니다");
              const std::string before = en->UndoState();
              const std::string k = a.value("kind", "animation");
              EnsembleTrack tr;
              tr.kind = k == "effect" ? EnsembleTrackKind::Effect : k == "sound" ? EnsembleTrackKind::Sound : k == "event" ? EnsembleTrackKind::Event : EnsembleTrackKind::Animation;
              tr.name = a.value("name", std::string(EnsembleTrackKindName(tr.kind)));
              en->tracks.push_back(std::move(tr));
              AssetManager::Save(*en);
              t.ctx.RecordAssetChange(en->guid, "트랙 추가: " + en->name, before, true);
              return json{ { "trackIndex", en->tracks.size() - 1 } };
          } },
        { "ensemble_add_task", "앙상블 트랙에 태스크 추가 (type = list_types kind=task 의 이름, 예: PlayAnimationTask). properties 에 clip/effect/sound GUID 등",
          R"({"guid":{"type":"string"},"track":{"type":"integer"},"type":{"type":"string"},"start":{"type":"number"},"duration":{"type":"number"},"properties":{"type":"object"}})",
          [](ToolCtx& t, const json& a) {
              auto en = AssetManager::Get<EnsembleAsset>(AssetRef{ a.value("guid", "") });
              if (!en) Fail("앙상블을 찾지 못했습니다");
              const std::string before = en->UndoState();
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
              t.ctx.RecordAssetChange(en->guid, "태스크 추가: " + en->name, before, true);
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
        { "viewport_set_camera", "에디터 뷰포트 카메라 위치·바라볼 점. 2D 보기에서는 position 의 x,y 가 화면 가운데, orthoHalfHeight = 보이는 높이의 절반(m)",
          R"({"position":{"type":"array","items":{"type":"number"}},"lookAt":{"type":"array","items":{"type":"number"}},"orthoHalfHeight":{"type":"number"}})",
          [](ToolCtx& t, const json& a) {
              Camera& cam = t.app.ViewportClient().Camera();
              if (a.contains("position")) detail::JsonToFloats(a["position"], cam.pos, 3);
              if (a.contains("orthoHalfHeight")) cam.orthoHalfHeight = std::max(a["orthoHalfHeight"].get<float>(), 0.1f);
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
              std::string path = a.value("path", "");
              if (!path.empty()) path = CheckWritePath(path, ".mp4");
              if (!t.app.StartRecording(rt, path, a.value("fps", 30), a.value("seconds", 0.0f))) Fail("녹화 시작 실패");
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
              if (path.empty()) path = SavedDir() + "mcp_capture.png";
              else path = CheckWritePath(path, ".png");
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
              if (path.empty()) path = SavedDir() + "mcp_editor.png";
              else path = CheckWritePath(path, ".png");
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
              j["projectFile"] = Project::ProjectFile();
              j["projectDir"] = Project::ProjectDir();
              j["projectName"] = Project::ProjectName();
              j["contentDir"] = Project::ContentDir();
              j["savedDir"] = SavedDir();
              j["engineDir"] = Project::EngineDir();
              j["hasCodeModule"] = Project::HasCodeModule();
              j["compiledModule"] = Project::CompiledProjectName();
              j["solution"] = ProjectTools::SolutionPath(Project::ProjectFile());
              return j;
          } },
        { "project_generate_solution", "Visual Studio 솔루션 생성 (<프로젝트>/<이름>.slnx, CMake 구성까지. 수십 초 걸릴 수 있음)", "{}",
          [](ToolCtx&, const json&) {
              std::string sln, err;
              std::vector<std::string> lines;
              if (HotReload::IsCompiling()) Fail("핫 리로드 컴파일 중입니다 — 끝난 뒤 다시 시도하세요");
              if (!ProjectTools::GenerateSolution(Project::ProjectFile(), sln, err, [&](const std::string& l) { lines.push_back(l); }))
                  Fail("솔루션 생성 실패: " + err);
              return json{ { "solution", sln }, { "outputTail", lines.size() > 20 ? std::vector<std::string>(lines.end() - 20, lines.end()) : lines } };
          } },
        { "project_add_cpp_component", "프로젝트 Source 에 C++ 컴포넌트(.h/.cpp) 추가 후 솔루션 재생성. C++ 프로젝트 에디터면 바로 컴파일·핫 리로드 (hot_reload_status 로 완료 확인)", R"({"name":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              std::string header, err, sln;
              if (!ProjectTools::AddCppComponent(Project::ProjectFile(), a.value("name", std::string()), header, err)) Fail(err);
              if (!HotReload::IsCompiling()) ProjectTools::GenerateSolution(Project::ProjectFile(), sln, err); // 컴파일 중이면 다음 컴파일이 구성부터
              const bool compiling = HotReload::Compile("MCP 새 C++ 컴포넌트");
              return json{ { "header", header }, { "solution", sln }, { "hotReload", compiling } };
          } },
        { "project_set", "프로젝트 설정 변경 후 <프로젝트>.ceproject 저장", R"({"properties":{"type":"object"}})",
          [](ToolCtx&, const json& a) {
              // steamworksSdkDir 는 시작 시 DLL 을 불러오는 경로라 MCP 로는 바꾸지 못한다 (에디터 UI 에서만)
              json props = a.value("properties", json::object());
              if (props.is_object() && props.contains("steamworksSdkDir")) Fail("steamworksSdkDir 은 MCP 로 바꿀 수 없습니다 (에디터 프로젝트 설정에서 변경)");
              detail::ReadProperties(Project::Settings(), props);
              if (!Project::Save()) Fail("저장 실패");
              json j;
              detail::WriteProperties(Project::Settings(), j);
              return j;
          } },
        { "project_package", "프로젝트 패키징 시작 (platform: windows|android|ios). 진행은 project_package_status 로 확인",
          R"({"platform":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              const std::string pf = a.value("platform", "windows");
              if (!t.app.StartPackage(pf.c_str())) Fail("이미 진행 중이거나 지원하지 않는 플랫폼"); // UI 와 같은 경로: 저장 안 된 씬을 먼저 저장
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
        // ─── GC·델타 직렬화 (docs/GC.md) ───
        { "hot_reload", "C++ 프로젝트 모듈 컴파일 + 핫 리로드 시작 (docs/HOT_RELOAD.md). 바로 돌아온다 — 완료는 hot_reload_status 의 finishedCompiles 증가로 확인",
          "{}", [](ToolCtx&, const json&) {
              const bool started = HotReload::Compile("MCP");
              json j = HotReloadJson();
              j["started"] = started;
              return j;
          } },
        { "console_exec", "콘솔 명령 실행 (docs/CONSOLE.md, 예: \"help\", \"obj.spawn cube; obj.set Cube position 0 2 0\"). ok·출력 글",
          R"({"command":{"type":"string"}})", [](ToolCtx&, const json& a) {
              const Console::Result r = Console::Execute(a.value("command", std::string()));
              return json{ { "ok", r.ok }, { "output", r.text } };
          } },
        { "console_guide", "콘솔 입력 가이드 (자동 완성 후보·사용법·오류). text = 입력 중인 글. show=true 면 에디터 입력 칸에도 넣어 가이드를 띄운다(select = 고를 후보)",
          R"({"text":{"type":"string"},"show":{"type":"boolean"},"select":{"type":"integer"}})", [](ToolCtx& t, const json& a) {
              const std::string text = a.value("text", std::string());
              if (a.value("show", false)) {
                  t.ctx.focusWindowRequest = kOutputLogWindow;
                  SetConsoleInput(text, a.value("select", -1));
              }
              const Console::Guide g = Console::BuildGuide(text);
              json items = json::array();
              for (const auto& s : g.items) items.push_back({ { "value", s.value }, { "label", s.label }, { "detail", s.detail } });
              std::string usage;
              for (const auto& p : g.usage) usage += (usage.empty() ? "" : " ") + (p.active ? "▶" + p.text : p.text);
              return json{ { "command", g.command }, { "usage", usage }, { "help", g.help }, { "argHelp", g.argHelp },
                           { "error", g.error }, { "items", items }, { "applied", g.items.empty() ? text : Console::Apply(text, g, 0) } };
          } },
        { "hot_reload_status", "핫 리로드 상태: state·liveCoding·sourcesChanged·reloadCount·finishedCompiles·lastOk·message·교체 수·모듈 클래스", "{}",
          [](ToolCtx&, const json&) { return HotReloadJson(); } },
        { "hot_reload_verify", "핫 리로드 vtable 점검: 지금 모듈 클래스 CDO·월드 컴포넌트의 vtable 이 지금 DLL 안에 있는지 (stale·staleCdos 가 0 이면 정상)", "{}",
          [](ToolCtx& t, const json&) { return VTableJson(HotReload::CheckVTables(t.ctx)); } },
        { "live_coding", "라이브 코딩 켜기/끄기 (Source/ 저장 시 자동 컴파일·적용)", R"({"enabled":{"type":"boolean"}})",
          [](ToolCtx&, const json& a) {
              HotReload::SetLiveCoding(a.value("enabled", true));
              return HotReloadJson();
          } },
        { "gc_stats", "GC 상태: 단계·오브젝트 수(GC 소유·캐시 애셋·루트)·지난 주기 결과(도달·해제·캐시에서 내린 애셋·단계 수·최대 단계 ms)·설정", "{}",
          [](ToolCtx&, const json&) { return GcStatsJson(); } },
        { "gc_collect", "GC 즉시 실행. full=true(기본) 면 지금 끝까지, false 면 증분 주기 시작", R"({"full":{"type":"boolean"}})",
          [](ToolCtx&, const json& a) {
              GC::Collect(a.value("full", true));
              return GcStatsJson();
          } },
        { "gc_config", "GC 설정 변경: intervalSeconds(기본 60), budgetMs(프레임당 예산, 기본 1), enabled",
          R"({"intervalSeconds":{"type":"number"},"budgetMs":{"type":"number"},"enabled":{"type":"boolean"}})",
          [](ToolCtx&, const json& a) {
              GC::Config c = GC::GetConfig();
              c.intervalSeconds = a.value("intervalSeconds", c.intervalSeconds);
              c.budgetMs = a.value("budgetMs", c.budgetMs);
              c.enabled = a.value("enabled", c.enabled);
              GC::SetConfig(c);
              return GcStatsJson();
          } },
        { "gc_selftest", "GC 자체 시험 (도달 가능성·약한 참조·증분 쓰기 장벽·pending-kill). 전체 GC 를 몇 번 돈다", "{}",
          [](ToolCtx&, const json&) {
              std::string report;
              const bool ok = GC::SelfTest(report);
              return json{ { "ok", ok }, { "report", report } };
          } },
        { "serialization_verify", "델타 직렬화 검증: 현재 에디터 월드를 델타로 쓰고 다시 읽어 전체 속성이 같은지, 크기 비교", "{}",
          [](ToolCtx& t, const json&) {
              std::string report;
              const bool ok = Serialization::VerifyDeltaRoundTrip(t.ctx.EditorWorld(), report);
              return json{ { "ok", ok }, { "report", report } };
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
              t.ctx.BeginChange("부하 시험 오브젝트 생성");
              GameObject* root = w.CreateGameObject("Stress_Root");
              for (int i = 0; i < count; ++i) {
                  GameObject* o = w.CreateGameObject("Stress_" + std::to_string(i), root);
                  const int col = i % side, row = i / side; // 격자 칸 (정수 나눗셈 의도)
                  o->position = { (static_cast<float>(col) - static_cast<float>(side) * 0.5f) * sp, 0.5f, -static_cast<float>(row) * sp - 4.0f };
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
                  t.ctx.BeginChange("월드 설정 (MCP)");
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
        // ─── 개발용 입력 재현 (docs/INPUT_SIM.md) ───
        { "input_key",
          "게임 키보드 입력 재현 (PIE 게임이 ce::Input 으로 읽음, 마우스 잡기 불필요). key = SDL 키 이름(W·Space·Left Shift·Up·F1·sc:44), "
          "action tap(기본, holdMs 뒤 뗌)|down|up, atMs = 지연",
          R"({"key":{"type":"string"},"action":{"type":"string","enum":["tap","down","up"]},"holdMs":{"type":"number"},"atMs":{"type":"number"}})",
          [](ToolCtx&, const json& a) { return DevInput::Key(a); } },
        { "input_mouse",
          "게임 마우스 입력 재현. action move(dx·dy 상대 이동 = 시점)|down|up|click(holdMs)|wheel(wheel)|pointer(x·y 게임 UI 포인터, 게임 렌더 픽셀 — "
          "input_state 의 viewport 크기)|pointer_off. button left|right|middle|x1|x2. down·up·click 에 x·y 를 주면 포인터도 옮김",
          R"({"action":{"type":"string","enum":["move","down","up","click","wheel","pointer","pointer_off"]},"button":{"type":"string"},"dx":{"type":"number"},"dy":{"type":"number"},"x":{"type":"number"},"y":{"type":"number"},"wheel":{"type":"number"},"holdMs":{"type":"number"},"atMs":{"type":"number"}})",
          [](ToolCtx&, const json& a) { return DevInput::Mouse(a); } },
        { "input_touch",
          "게임 터치 입력 재현 (x·y 는 화면 0..1, 왼쪽 절반 끌기 = 이동 스틱, 오른쪽 절반 끌기 = 시점, 오른쪽 탭 = 점프). "
          "action tap|down|move|up|swipe(x·y → toX·toY 를 durationMs 동안)|hold(swipe 뒤 holdMs 머묾). id = 손가락 번호(여러 손가락)",
          R"({"action":{"type":"string","enum":["tap","down","move","up","swipe","hold"]},"id":{"type":"integer"},"x":{"type":"number"},"y":{"type":"number"},"toX":{"type":"number"},"toY":{"type":"number"},"durationMs":{"type":"number"},"holdMs":{"type":"number"},"atMs":{"type":"number"}})",
          [](ToolCtx&, const json& a) { return DevInput::Touch(a); } },
        { "input_pad",
          "게임패드 입력 재현 (가상 패드, 실제 패드와 함께 읽힘). action button(button = south·east·west·north·a·b·x·y·start·dpup·lb·rb ..., "
          "mode tap(기본)|down|up)|stick(stick left|right, x·y -1..1, holdMs 뒤 0 으로)|axis(axis leftx·lefty·rightx·righty·lt·rt, value)|connect|disconnect",
          R"({"action":{"type":"string","enum":["button","stick","axis","connect","disconnect"]},"button":{"type":"string"},"mode":{"type":"string","enum":["tap","down","up"]},"stick":{"type":"string","enum":["left","right"]},"x":{"type":"number"},"y":{"type":"number"},"axis":{"type":"string"},"value":{"type":"number"},"holdMs":{"type":"number"},"atMs":{"type":"number"}})",
          [](ToolCtx&, const json& a) { return DevInput::Pad(a); } },
        { "input_sequence",
          "입력 여러 개를 시간표로 예약 (프레임 단위로 정확히 재생). steps = [{atMs, tool: input_key|input_mouse|input_touch|input_pad|editor_input, args}]",
          R"({"steps":{"type":"array","items":{"type":"object"}}})",
          [](ToolCtx& t, const json& a) {
              DevInput::SetMainWindow(t.app.Window()); // steps 의 editor_input 키 이벤트 대상 창
              return DevInput::Sequence(a);
          } },
        { "input_state", "ce::Input 이 지금 보는 입력(누른 키·마우스 버튼·패드 버튼·축·터치·이동/시점 축) + 가상 장치 상태 + 남은 예약 + 게임 렌더 크기", "{}",
          [](ToolCtx& t, const json&) {
              json j = DevInput::State();
              j["viewport"] = { t.app.ViewportWidth(), t.app.ViewportHeight() };
              j["playing"] = t.ctx.IsPlayingInEditor();
              return j;
          } },
        { "input_release_all", "가상 입력을 모두 뗌 (키·버튼·축·손가락·포인터 덮어쓰기) + 예약 취소", "{}",
          [](ToolCtx&, const json&) { return DevInput::ReleaseAll(); } },
        { "editor_input",
          "에디터 UI(ImGui) 입력 재현 — 실제 커서·키보드는 건드리지 않음. x·y = 데스크톱 픽셀 (editor_ui_rect 의 center). "
          "action click|doubleclick|move|down|up|drag(toX·toY, durationMs)|wheel(wheel)|key(key, mods \"ctrl+shift\", mode tap|down|up)|text(text, 한글 가능)|release",
          R"({"action":{"type":"string","enum":["click","doubleclick","move","down","up","drag","wheel","key","text","release"]},"x":{"type":"number"},"y":{"type":"number"},"toX":{"type":"number"},"toY":{"type":"number"},"button":{"type":"string"},"key":{"type":"string"},"mods":{"type":"string"},"mode":{"type":"string"},"text":{"type":"string"},"wheel":{"type":"number"},"holdMs":{"type":"number"},"durationMs":{"type":"number"},"atMs":{"type":"number"}})",
          [](ToolCtx& t, const json& a) { return DevInput::Editor(a, t.app.Window()); } },
        { "ui_click", "UI 버튼 클릭 (플레이 중 월드에서 이벤트 발생). id = 버튼 오브젝트", R"({"id":{"type":"string"}})",
          [](ToolCtx& t, const json& a) {
              GameObject* o = FindObject(t.ctx, a);
              if (!t.ctx.ActiveWorld().IsPlaying()) Fail("플레이 중이 아닙니다 (play_start 먼저)");
              // 핸들러가 버튼·부모를 지우면 Tick 밖이라 즉시 해제되므로 클릭 전에 복사해 둔다
              const UIButton* btn = o->GetComponent<UIButton>();
              const std::string eventName = btn ? btn->eventName : std::string();
              if (!t.ctx.ActiveWorld().UI().Click(*o)) Fail("누를 수 없는 버튼입니다 (UIButton 없음·비활성·interactable=false)");
              return json{ { "clicked", true }, { "event", eventName } };
          } },
        { "ui_events", "최근 UI 이벤트 (플레이 중 버튼 클릭 기록, 최대 50개) 와 포인터 상태", "{}",
          [](ToolCtx& t, const json&) {
              const UISystem& ui = t.ctx.ActiveWorld().UI();
              json ev = json::array();
              for (const auto& e : ui.RecentEvents())
                  ev.push_back({ { "time", e.time }, { "event", e.name }, { "source", IdStr(e.source) }, { "sourceName", e.sourceName } });
              return json{ { "events", ev }, { "pointerOverUI", ui.IsPointerOverUI() }, { "wantsCursor", ui.WantsCursor() } };
          } },
        { "log_get",
          "Output Log 최근 항목. category(쉼표로 여러 개: Physics,Render)·level(최소 수준 verbose|debug|info|warn|error)·filter(글자) 로 거른다. "
          "detailed=true 면 {time,level,category,text} 객체로 준다",
          R"({"count":{"type":"integer"},"filter":{"type":"string"},"category":{"type":"string"},"level":{"type":"string"},"detailed":{"type":"boolean"}})",
          [](ToolCtx&, const json& a) {
              const size_t count = std::clamp<size_t>(a.value("count", static_cast<size_t>(50)), 1, 5000);
              const std::string f = a.value("filter", "");
              const bool detailed = a.value("detailed", false);
              std::vector<bool> cats(static_cast<size_t>(LogCat::Count), true);
              const std::string catArg = a.value("category", "");
              if (!catArg.empty()) {
                  std::fill(cats.begin(), cats.end(), false);
                  size_t pos = 0;
                  while (pos <= catArg.size()) {
                      size_t end = catArg.find(',', pos);
                      if (end == std::string::npos) end = catArg.size();
                      const std::string n = catArg.substr(pos, end - pos);
                      pos = end + 1;
                      LogCat c{};
                      if (!LogCatFromName(n.c_str(), c)) Fail("모르는 카테고리: " + n + " (log_categories 참고)");
                      cats[static_cast<size_t>(c)] = true;
                  }
              }
              SDL_LogPriority minLevel = SDL_LOG_PRIORITY_TRACE;
              if (a.contains("level") && !ParsePriority(a.value("level", "").c_str(), minLevel)) Fail("level 은 verbose|debug|info|warn|error");
              const bool narrowed = !catArg.empty() || a.contains("level") || !f.empty();
              json out = json::array();
              EditorLog::Read([&](std::vector<EditorLog::Entry>& e) {
                  // 거르는 조건이 있으면 전체에서 찾고, 없으면 끝에서 count 개
                  for (size_t i = (!narrowed && e.size() > count) ? e.size() - count : 0; i < e.size(); ++i) {
                      const EditorLog::Entry& x = e[i];
                      if (!cats[static_cast<size_t>(x.cat)] || x.priority < minLevel) continue;
                      if (!f.empty() && !SDL_strcasestr(x.text.c_str(), f.c_str())) continue;
                      if (detailed)
                          out.push_back({ { "time", x.time }, { "level", LogPriorityName(x.priority) }, { "category", LogCatName(x.cat) }, { "text", x.text } });
                      else
                          out.push_back(x.text);
                  }
              });
              if (out.size() > count) out.erase(out.begin(), out.begin() + static_cast<long>(out.size() - count));
              return out;
          } },
        { "log_categories", "로그 카테고리 목록과 각 출력 수준, 지금 로그 파일 경로", "{}",
          [](ToolCtx&, const json&) {
              json cats = json::array();
              for (int i = 0; i < static_cast<int>(LogCat::Count); ++i) {
                  const LogCat c = static_cast<LogCat>(i);
                  cats.push_back({ { "name", LogCatName(c) }, { "level", LogPriorityName(GetLogLevel(c)) } });
              }
              return json{ { "categories", cats }, { "logFile", LogFilePath() }, { "logsDir", SavedDir() + "Logs/" } };
          } },
        { "log_set_level", "카테고리별 로그 출력 수준 바꾸기. spec 예: \"Physics=verbose,Render=warn\" 또는 \"*=info\"",
          R"({"spec":{"type":"string"}})",
          [](ToolCtx&, const json& a) {
              const std::string spec = a.value("spec", "");
              if (spec.empty()) Fail("spec 이 필요합니다 (예: Physics=verbose)");
              const bool ok = ApplyLogSpec(spec.c_str());
              CE_LOGI(Core, "로그 수준 변경: %s", spec.c_str());
              json cats = json::object();
              for (int i = 0; i < static_cast<int>(LogCat::Count); ++i)
                  cats[LogCatName(static_cast<LogCat>(i))] = LogPriorityName(GetLogLevel(static_cast<LogCat>(i)));
              if (!ok) Fail("일부 항목을 이해하지 못했습니다 (카테고리 이름·수준 확인). 나머지는 적용됨");
              return json{ { "levels", cats } };
          } },
        { "crash_list", "크래시 보고서 목록 (에디터·게임, 최신순). new=아직 확인 안 한 보고서", R"({"count":{"type":"integer"}})",
          [](ToolCtx&, const json& a) {
              json out = json::array();
              for (const Crash::ReportInfo& r : Crash::ListReports(std::clamp<size_t>(a.value("count", static_cast<size_t>(10)), 1, 200)))
                  out.push_back({ { "dir", r.dir }, { "app", r.app }, { "time", r.time }, { "summary", r.summary }, { "new", r.isNew } });
              return json{ { "reports", out }, { "crashesDir", Crash::CrashesDir() } };
          } },
        { "crash_get", "크래시 보고서 내용 (report.txt: 요약·콜스택·앱 상태·최근 동작·최근 로그). dir 비우면 가장 최근 것",
          R"({"dir":{"type":"string"},"maxBytes":{"type":"integer"}})",
          [](ToolCtx&, const json& a) {
              std::string dir = a.value("dir", "");
              if (dir.empty()) {
                  const auto list = Crash::ListReports(1);
                  if (list.empty()) Fail("크래시 보고서가 없습니다");
                  dir = list.front().dir;
              }
              if (dir.find("..") != std::string::npos) Fail("잘못된 경로");
              const std::string text = Crash::ReadReport(dir, std::clamp<size_t>(a.value("maxBytes", size_t{ 64 } * 1024), 1024, size_t{ 1024 } * 1024));
              if (text.empty()) Fail("report.txt 를 읽지 못했습니다: " + dir);
              return json{ { "dir", dir }, { "report", text } };
          } },
        { "crash_mark_seen", "지금까지의 크래시 보고서를 확인한 것으로 표시 (다음 시작 알림에서 빠짐)", "{}",
          [](ToolCtx&, const json&) {
              Crash::MarkReportsSeen();
              return json{ { "ok", true } };
          } },
        { "debug_crash",
          "시험용: 에디터를 일부러 크래시시켜 크래시 보고서를 만든다 (에디터가 종료됨!). confirm=true 필요. "
          "kind: access|divzero|abort|terminate|purecall|stack|invalidparam|throw",
          R"({"kind":{"type":"string"},"confirm":{"type":"boolean"}})",
          [](ToolCtx& t, const json& a) {
              if (!a.value("confirm", false)) Fail("에디터가 종료됩니다. 정말 하려면 confirm=true");
              const std::string kind = a.value("kind", "access");
              static const char* kKinds[] = { "access", "divzero", "abort", "terminate", "purecall", "stack", "invalidparam", "throw" };
              if (std::none_of(std::begin(kKinds), std::end(kKinds), [&](const char* k) { return kind == k; })) Fail("모르는 kind: " + kind);
              t.ctx.pendingTestCrash = kind; // 응답을 보낸 뒤 다음 프레임에 일으킨다
              return json{ { "scheduled", kind } };
          } },
    };
    return tools;
}

json HandleRpcImpl(EditorApp& app, EditorContext& ctx, const json& req, const json& id)
{
    auto result = [&](json r) { return json{ { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(r) } }; };
    auto error = [&](int code, const std::string& m) { return json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", m } } } }; };

    // 형식 검사: method 는 문자열, params 는 (있으면) 객체
    if (!req.contains("method") || !req["method"].is_string()) return error(-32600, "잘못된 요청: method 가 문자열이어야 합니다");
    const std::string method = req["method"].get<std::string>();
    static const json kEmpty = json::object();
    const json& params = req.contains("params") ? req["params"] : kEmpty;
    if (!params.is_object()) return error(-32602, "잘못된 요청: params 가 객체여야 합니다");

    if (method == "initialize") {
        return result({ { "protocolVersion", params.value("protocolVersion", std::string(kProtocolVersion)) },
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
        const std::string name = params.value("name", "");
        const json args = params.value("arguments", json::object());
        if (!args.is_object()) return error(-32602, "arguments 가 객체여야 합니다");
        for (const Tool& t : Tools()) {
            if (name != t.name) continue;
            ToolCtx tc{ app, ctx };
            Crash::Breadcrumb("MCP", name);
            try {
                json r = t.run(tc, args);
                json content = json::array({ { { "type", "text" }, { "text", r.dump(1, ' ', false, json::error_handler_t::replace) } } });
                for (auto& c : tc.extraContent) content.push_back(c);
                CE_LOGI(MCP, "%s", name.c_str());
                return result({ { "content", content }, { "isError", false } });
            } catch (const ToolError& e) {
                CE_LOGW(MCP, "%s 실패: %s", name.c_str(), e.message.c_str());
                return result({ { "content", json::array({ { { "type", "text" }, { "text", e.message } } }) }, { "isError", true } });
            } catch (const std::exception& e) {
                CE_LOGW(MCP, "%s 잘못된 인자: %s", name.c_str(), e.what());
                return result({ { "content", json::array({ { { "type", "text" }, { "text", std::string("잘못된 인자: ") + e.what() } } }) }, { "isError", true } });
            }
        }
        return error(-32602, "알 수 없는 도구: " + name);
    }
    return error(-32601, "지원하지 않는 메서드: " + method);
}

// 잘못된 JSON-RPC(타입이 다른 필드 등)로 예외가 나도 에디터가 죽지 않게 전부 JSON-RPC 오류로 바꾼다
json HandleRpc(EditorApp& app, EditorContext& ctx, const json& req)
{
    json id;
    if (req.is_object() && req.contains("id") && (req["id"].is_string() || req["id"].is_number())) id = req["id"];
    auto error = [&](int code, const std::string& m) { return json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", m } } } }; };
    if (!req.is_object()) return error(-32600, "잘못된 요청: JSON-RPC 객체가 아닙니다");
    try {
        return HandleRpcImpl(app, ctx, req, id);
    } catch (const std::exception& e) {
        return error(-32603, std::string("내부 오류: ") + e.what());
    } catch (...) {
        return error(-32603, "내부 오류");
    }
}

} // namespace

// ─── 콘솔에서 직접 호출 (EditorConsole 의 mcp 명령·편의 명령) ───
std::vector<McpToolInfo> McpToolList()
{
    std::vector<McpToolInfo> v;
    for (const Tool& t : Tools()) v.push_back({ t.name, t.description, t.schema });
    return v;
}

bool CallMcpTool(EditorApp& app, EditorContext& ctx, const std::string& name, const std::string& argsJson, std::string& result)
{
    for (const Tool& t : Tools()) {
        if (name != t.name) continue;
        try {
            const json args = argsJson.empty() ? json::object() : json::parse(argsJson);
            if (!args.is_object()) {
                result = "인자는 JSON 객체여야 합니다: " + argsJson;
                return false;
            }
            ToolCtx tc{ app, ctx };
            Crash::Breadcrumb("Console", name);
            result = t.run(tc, args).dump(1, ' ', false, json::error_handler_t::replace);
            return true;
        } catch (const ToolError& e) {
            result = e.message;
        } catch (const std::exception& e) {
            result = std::string("잘못된 인자: ") + e.what();
        }
        return false;
    }
    result = "알 수 없는 MCP 도구: " + name;
    return false;
}

namespace {

} // namespace

// ─── 네트워크 ───────────────────────────────────────────────────────────────

namespace {
constexpr size_t kMaxHeaderBytes = size_t(64) * 1024;       // 헤더 상한 (넘으면 431)
constexpr size_t kMaxBodyBytes = 64ull * 1024 * 1024; // 본문 상한 (넘으면 413)
constexpr size_t kMaxConnections = 16;               // 동시 연결 상한 (넘으면 503)
constexpr int    kSocketTimeoutMs = 120 * 1000;      // recv/send 시간 제한 (유휴 keep-alive 연결도 이 시간 뒤 끊는다)
} // namespace

McpServer::~McpServer()
{
    try {
        Stop();
    } catch (...) { // join/lock 의 system_error 가 소멸자 밖으로 나가 프로그램이 종료되지 않게
        CE_LOGE(MCP, "MCP 서버 정지 중 예외");
    }
}

bool McpServer::Start(int port)
{
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
#endif
#ifdef _WIN32
    // 상속 안 되게 만든다: 에디터가 띄운 자식(게임·다시 연 에디터)이 이 소켓을 물려받으면 종료 때 accept 가 안 깨어나 멈추고
    // 새 에디터는 포트가 사용 중이 된다. 받은 연결 소켓도 이 속성을 물려받는다
    SOCKET s = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
#else
    SOCKET s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#endif
    if (s == INVALID_SOCKET) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 로컬 전용
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 8) != 0) {
        CE_LOGW(MCP, "MCP 서버 시작 실패 (포트 %d 사용 중?)", port);
        closesocket(s);
        return false;
    }
    m_listen = static_cast<uintptr_t>(s);
    m_port = port;
    m_running = true;
    m_thread = std::thread([this] { ServeLoop(); });
    CE_LOGI(MCP, "MCP 서버: http://127.0.0.1:%d/mcp  (Claude Code: claude mcp add --transport http customengine http://127.0.0.1:%d/mcp)", port, port);
    return true;
}

void McpServer::Stop()
{
    if (!m_running.exchange(false)) return;
    closesocket(static_cast<SOCKET>(m_listen)); // accept 를 깨운다
    if (m_thread.joinable()) m_thread.join();   // 이후로는 새 연결이 생기지 않는다
    {
        // 열린 클라이언트 연결을 끊어 recv/send 에서 바로 빠져나오게 (소켓 닫기는 각 연결 스레드가 한다)
        std::lock_guard<std::mutex> lock(m_connMutex);
        for (const auto& c : m_conns)
            if (!c->finished && c->sock != ~uintptr_t(0)) {
                shutdown(static_cast<SOCKET>(c->sock), SD_BOTH);
#ifdef _WIN32
                // Windows 는 shutdown 만으로 다른 스레드의 막힌 recv 가 깨지 않는다 (keep-alive 연결이 수신 시간 제한까지 종료를 붙잡음)
                CancelIoEx(reinterpret_cast<HANDLE>(c->sock), nullptr);
#endif
            }
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& j : m_jobs) j->done = true;
        m_jobs.clear();
    }
    m_cv.notify_all();
    // 연결 스레드를 모두 기다린다 — 이 함수가 끝난 뒤에는 어떤 스레드도 this 를 건드리지 않는다
    std::list<std::unique_ptr<Connection>> conns;
    {
        std::lock_guard<std::mutex> lock(m_connMutex);
        conns.swap(m_conns);
    }
    for (auto& c : conns)
        if (c->thread.joinable()) c->thread.join();
#ifdef _WIN32
    WSACleanup();
#endif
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
// CORS 헤더는 보내지 않는다 (브라우저 페이지가 응답을 읽지 못하게)
void SendHttp(SOCKET s, int code, const char* status, const std::string& body, const std::string& extraHeaders = "", bool close = false)
{
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\n";
    h += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    h += std::string(close ? "Connection: close\r\n" : "Connection: keep-alive\r\n") + extraHeaders + "\r\n";
    SendAll(s, h + body);
}

void SetSocketTimeouts(SOCKET s)
{
#ifdef _WIN32
    const DWORD ms = kSocketTimeoutMs;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
#else
    timeval tv{};
    tv.tv_sec = kSocketTimeoutMs / 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

std::string ToLower(std::string s)
{
    for (char& ch : s) ch = static_cast<char>(SDL_tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string Trim(const std::string& s)
{
    const size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(" \t");
    return s.substr(b, e - b + 1);
}

// 요청 줄의 메서드와 헤더(이름은 소문자)를 나눈다. 같은 헤더가 두 번 오면 실패 (요청 밀반입 방지)
bool ParseHeaders(const std::string& header, std::string& method, std::map<std::string, std::string>& out)
{
    size_t lineEnd = header.find("\r\n");
    const std::string requestLine = header.substr(0, lineEnd);
    method = requestLine.substr(0, requestLine.find(' '));
    while (lineEnd != std::string::npos) {
        const size_t start = lineEnd + 2;
        lineEnd = header.find("\r\n", start);
        const std::string line = header.substr(start, lineEnd == std::string::npos ? std::string::npos : lineEnd - start);
        if (line.empty()) continue;
        const size_t colon = line.find(':');
        if (colon == std::string::npos) return false;
        const std::string name = ToLower(Trim(line.substr(0, colon)));
        if (!out.emplace(name, Trim(line.substr(colon + 1))).second) return false;
    }
    return true;
}

// DNS 리바인딩 방지: Host 는 127.0.0.1 / localhost (포트는 생략하거나 이 서버 포트)
bool HostAllowed(const std::string& host, int port)
{
    const std::string h = ToLower(host);
    const std::string portSuffix = ":" + std::to_string(port);
    for (const char* name : { "127.0.0.1", "localhost" })
        if (h == name || h == std::string(name) + portSuffix) return true;
    return false;
}
} // namespace

void McpServer::ServeLoop()
{
    while (m_running) {
        SOCKET c = accept(static_cast<SOCKET>(m_listen), nullptr, nullptr);
#ifdef _WIN32
        if (c != INVALID_SOCKET) SetHandleInformation(reinterpret_cast<HANDLE>(c), HANDLE_FLAG_INHERIT, 0); // 자식 프로세스에 상속 안 함
#endif
        if (c == INVALID_SOCKET) {
            if (m_running) SDL_Delay(50); // 소켓 부족(WSAEMFILE) 등으로 계속 실패할 때 CPU 를 태우지 않게
            continue;
        }
        if (!m_running) {
            closesocket(c);
            break;
        }
        // 끝난 연결 스레드 정리
        std::list<std::unique_ptr<Connection>> finished;
        size_t active = 0;
        {
            std::lock_guard<std::mutex> lock(m_connMutex);
            for (auto it = m_conns.begin(); it != m_conns.end();) {
                auto next = std::next(it);
                if ((*it)->finished) finished.splice(finished.end(), m_conns, it);
                it = next;
            }
            active = m_conns.size();
        }
        for (auto& f : finished)
            if (f->thread.joinable()) f->thread.join();
        if (active >= kMaxConnections) {
            SendHttp(c, 503, "Service Unavailable", R"({"error":"연결이 너무 많습니다"})", "", true);
            closesocket(c);
            continue;
        }
        SetSocketTimeouts(c);
        auto conn = std::make_unique<Connection>();
        conn->sock = static_cast<uintptr_t>(c);
        Connection* raw = conn.get();
        std::lock_guard<std::mutex> lock(m_connMutex);
        m_conns.push_back(std::move(conn));
        raw->thread = std::thread([this, raw] { HandleConnection(raw); });
    }
}

void McpServer::HandleConnection(Connection* conn)
{
    ServeRequests(conn->sock);
    // 송신만 먼저 닫고 남은 수신 데이터를 잠깐 비운다 — 읽지 않은 본문이 남은 채 닫으면 Windows 가 RST 를 보내
    // 클라이언트가 413/431 같은 오류 응답을 받기 전에 연결 리셋만 보게 된다 (Stop 은 소켓을 shutdown 만 하므로 안전)
    {
        const SOCKET s = static_cast<SOCKET>(conn->sock);
#ifdef _WIN32
        shutdown(s, SD_SEND);
        const DWORD ms = 200;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
#else
        shutdown(s, SHUT_WR);
        timeval tv{};
        tv.tv_usec = 200 * 1000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
        char drain[4096];
        for (size_t total = 0; total < (1u << 20);) { // 최대 1MB 까지만
            const int n = static_cast<int>(recv(s, drain, sizeof(drain), 0));
            if (n <= 0) break;
            total += static_cast<size_t>(n);
        }
    }
    std::lock_guard<std::mutex> lock(m_connMutex);
    closesocket(static_cast<SOCKET>(conn->sock));
    conn->sock = ~uintptr_t(0);
    conn->finished = true;
}

void McpServer::ServeRequests(uintptr_t sockValue)
{
    SOCKET s = static_cast<SOCKET>(sockValue);
    std::string buf;
    char tmp[8192];
    while (m_running) {
        // 헤더 끝까지 읽기 (상한 64KB)
        size_t headerEnd;
        while ((headerEnd = buf.find("\r\n\r\n")) == std::string::npos) {
            if (buf.size() > kMaxHeaderBytes) {
                SendHttp(s, 431, "Request Header Fields Too Large", "", "", true);
                return;
            }
            const int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) return; // 끊김·시간 초과
            buf.append(tmp, static_cast<size_t>(n));
        }
        if (headerEnd > kMaxHeaderBytes) {
            SendHttp(s, 431, "Request Header Fields Too Large", "", "", true);
            return;
        }
        std::string method;
        std::map<std::string, std::string> headers;
        if (!ParseHeaders(buf.substr(0, headerEnd), method, headers)) {
            SendHttp(s, 400, "Bad Request", "", "", true);
            return;
        }
        // 브라우저에서 온 요청 차단: Origin 이 있으면 거부, Host 는 루프백 이름만
        auto hostIt = headers.find("host");
        if (headers.count("origin") || hostIt == headers.end() || !HostAllowed(hostIt->second, m_port)) {
            SendHttp(s, 403, "Forbidden", R"({"error":"허용되지 않은 Origin/Host"})", "", true);
            return;
        }
        if (headers.count("transfer-encoding")) { // chunked 본문은 지원하지 않는다
            SendHttp(s, 501, "Not Implemented", "", "", true);
            return;
        }
        size_t contentLength = 0;
        if (auto it = headers.find("content-length"); it != headers.end()) {
            const std::string& v = it->second;
            if (v.empty() || v.size() > 12 || v.find_first_not_of("0123456789") != std::string::npos) {
                SendHttp(s, 400, "Bad Request", "", "", true);
                return;
            }
            contentLength = static_cast<size_t>(SDL_strtoull(v.c_str(), nullptr, 10));
        }
        if (contentLength > kMaxBodyBytes) {
            SendHttp(s, 413, "Payload Too Large", "", "", true);
            return;
        }
        while (buf.size() < headerEnd + 4 + contentLength) {
            const int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) return;
            buf.append(tmp, static_cast<size_t>(n));
        }
        const std::string body = buf.substr(headerEnd + 4, contentLength);
        buf.erase(0, headerEnd + 4 + contentLength);

        if (method == "OPTIONS") {
            SendHttp(s, 204, "No Content", "", "Allow: POST, GET, DELETE\r\n");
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
        if (method != "POST") {
            SendHttp(s, 405, "Method Not Allowed", "");
            continue;
        }
        // 본문은 JSON 만 (text/plain 같은 '단순 요청'을 브라우저가 보내는 것을 막는다)
        auto ctIt = headers.find("content-type");
        if (ctIt == headers.end() || ToLower(ctIt->second).rfind("application/json", 0) != 0) {
            SendHttp(s, 415, "Unsupported Media Type", R"({"error":"Content-Type: application/json 이 필요합니다"})");
            continue;
        }
        ++m_requests;
        auto job = std::make_shared<Job>(); // 시간 초과 뒤에 Poll 이 써도 안전하도록 공유 소유
        job->request = body;
        std::string response;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (!m_running) return;
            m_jobs.push_back(job);
            // 메인 스레드가 처리할 때까지 대기 (에디터가 멈춰 있으면 60초 후 타임아웃)
            if (!m_cv.wait_for(lock, std::chrono::seconds(60), [&] { return job->done || !m_running; })) {
                m_jobs.erase(std::remove(m_jobs.begin(), m_jobs.end(), job), m_jobs.end());
                // 요청 id 를 그대로 넣어야 클라이언트가 응답 짝을 맞춘다 (id:null 이면 계속 기다린다)
                const json req = ParseRequest(body);
                json err{ { "jsonrpc", "2.0" }, { "id", nullptr },
                          { "error", { { "code", -32000 }, { "message", "에디터 응답 시간 초과 (작업은 늦게라도 실행될 수 있으니 결과를 확인한 뒤 재시도)" } } } };
                if (req.is_object() && req.contains("id")) err["id"] = req["id"];
                response = err.dump();
            } else {
                response = job->response;
            }
        }
        if (!m_running) return;
        if (response.empty()) SendHttp(s, 202, "Accepted", "");
        else {
            const bool isInit = body.find("\"initialize\"") != std::string::npos;
            SendHttp(s, 200, "OK", response, isInit ? "Mcp-Session-Id: customengine-" + std::to_string(m_port) + "\r\n" : "");
        }
    }
}

void McpServer::Poll(EditorApp& app, EditorContext& ctx)
{
    std::deque<std::shared_ptr<Job>> jobs;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        jobs.swap(m_jobs);
    }
    for (const auto& job : jobs) {
        json req = ParseRequest(job->request);
        std::string response;
        if (req.is_discarded()) {
            response = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"JSON 파싱 실패"}})";
        } else if (req.is_array()) { // 일괄 요청
            json arr = json::array();
            for (const json& r : req)
                if (!r.is_object() || r.contains("id")) arr.push_back(HandleRpc(app, ctx, r));
            if (!arr.empty()) response = arr.dump(-1, ' ', false, json::error_handler_t::replace);
        } else if (!req.is_object() || req.contains("id")) {
            response = HandleRpc(app, ctx, req).dump(-1, ' ', false, json::error_handler_t::replace); // 객체가 아니면 HandleRpc 가 오류 응답을 만든다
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
