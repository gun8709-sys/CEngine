#include "EditorConsole.h"

#include "EditorApp.h"
#include "EditorContext.h"
#include "HotReload.h"
#include "McpServer.h"

#include "ce/Components.h"
#include "ce/Console.h"
#include "ce/GC.h"
#include "ce/GameObject.h"
#include "ce/MediaComponents.h"
#include "ce/Physics2D.h"
#include "ce/Project.h"
#include "ce/Reflection.h"
#include "ce/World.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace ce::editor {

namespace {

using json = nlohmann::json;
using Cands = std::vector<std::pair<std::string, std::string>>;
using Console::Args;
using Console::Output;

EditorApp*     g_app = nullptr;
EditorContext* g_ctx = nullptr;

std::string Lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return s;
}

// MCP 도구 호출 → 결과를 줄로 출력 (길면 앞부분만)
bool Tool(const std::string& name, const json& args, Output& out, bool printResult = true)
{
    std::string result;
    const bool ok = CallMcpTool(*g_app, *g_ctx, name, args.dump(), result);
    if (!ok) {
        out.Error("%s", result.c_str());
        return false;
    }
    if (printResult) {
        constexpr size_t kMax = 4000;
        if (result.size() > kMax) result = result.substr(0, kMax) + "\n... (" + std::to_string(result.size()) + "바이트 중 일부)";
        out.Line(result);
    }
    return true;
}

// 콘솔에 적은 값 → JSON: 숫자·true/false·[..]·{..} 는 그대로, "1 2 3" / "1,2,3" 은 숫자 배열, 나머지는 문자열
json ParseValue(const std::string& v)
{
    // bool 속성에 쓰는 말 (콘솔 bool 인자와 같은 표기)
    const std::string l = Lower(v);
    if (l == "on" || l == "yes" || l == "켬") return json(true);
    if (l == "off" || l == "no" || l == "끔") return json(false);
    try {
        return json::parse(v);
    } catch (...) { // NOLINT(bugprone-empty-catch) JSON 이 아니면 아래에서 해석
    }
    std::vector<double> nums;
    std::string cur;
    bool allNum = true;
    auto flush = [&] {
        if (cur.empty()) return;
        char* end = nullptr;
        const double d = std::strtod(cur.c_str(), &end);
        if (*end != '\0') allNum = false;
        nums.push_back(d);
        cur.clear();
    };
    for (char c : v) {
        if (c == ' ' || c == ',') flush();
        else cur += c;
    }
    flush();
    if (allNum && nums.size() > 1) return json(nums);
    return json(v);
}

// 속성 종류에 맞춰 변환 (속성 쪽은 형식이 다르면 조용히 무시하므로, 맞지 않으면 여기서 오류로 알린다)
bool TypedValue(const PropertyInfo* p, const std::string& v, json& out, std::string& err)
{
    if (!p) { // 모르는 속성: 추측
        out = ParseValue(v);
        return true;
    }
    const std::string l = Lower(v);
    switch (p->type) {
    case PropertyType::Bool:
        if (l == "1" || l == "true" || l == "on" || l == "yes" || l == "켬") out = true;
        else if (l == "0" || l == "false" || l == "off" || l == "no" || l == "끔") out = false;
        else {
            err = std::string(p->name) + " 은(는) on/off · 1/0 · true/false 여야 합니다";
            return false;
        }
        return true;
    case PropertyType::Int:
    case PropertyType::Float: {
        char* end = nullptr;
        const double d = std::strtod(v.c_str(), &end);
        if (v.empty() || *end != '\0') {
            err = std::string(p->name) + " 은(는) 숫자여야 합니다: " + v;
            return false;
        }
        out = p->type == PropertyType::Int ? json(static_cast<long long>(d)) : json(d);
        return true;
    }
    case PropertyType::Vec2:
    case PropertyType::Vec3:
    case PropertyType::Color: {
        json j = ParseValue(v);
        const size_t need = p->type == PropertyType::Vec2 ? 2 : p->type == PropertyType::Vec3 ? 3 : 4;
        if (!j.is_array() || j.size() < (p->type == PropertyType::Color ? 3 : need)) {
            err = std::string(p->name) + " 은(는) 숫자 " + std::to_string(need) + "개여야 합니다 (예: 1 2 3)";
            return false;
        }
        if (p->type == PropertyType::Color && j.size() == 3) j.push_back(1.0);
        out = j;
        return true;
    }
    case PropertyType::String:
    case PropertyType::Enum:
    case PropertyType::Asset:
        out = v; // 숫자처럼 보여도 문자열 그대로 (이름 "2024" 등)
        return true;
    }
    out = ParseValue(v);
    return true;
}

std::vector<const TypeInfo*> ComponentTypes()
{
    std::vector<const TypeInfo*> v;
    for (const TypeInfo* t : TypeRegistry::All())
        if (t->factory && !t->hiddenInEditor && t->IsA(Component::StaticType())) v.push_back(t);
    return v;
}

std::string IdOf(const GameObject* o)
{
    char id[24];
    SDL_snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(o->Id()));
    return id;
}

GameObject* FindObj(const std::string& name);

// 인자 "name" 의 오브젝트 (없으면 오류 출력 후 nullptr)
GameObject* Need(const Args& a, Output& out)
{
    GameObject* o = FindObj(a.Str("name"));
    if (!o) out.Error("오브젝트가 없습니다: %s", a.Str("name").c_str());
    return o;
}

GameObject* FindObj(const std::string& name)
{
    World& w = g_ctx->ActiveWorld();
    if (GameObject* o = w.FindByName(name)) return o;
    char* end = nullptr;
    const unsigned long long id = std::strtoull(name.c_str(), &end, 16);
    return (end && *end == '\0') ? w.Find(id) : nullptr;
}

void InstallCandidates()
{
    Console::RegisterCandidates("object", [](const std::string&, const std::vector<std::string>&) {
        Cands v;
        g_ctx->ActiveWorld().ForEach([&](GameObject& o) {
            char id[24];
            SDL_snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(o.Id()));
            std::string comps;
            for (const auto& c : o.Components()) comps += (comps.empty() ? "" : ", ") + std::string(c->GetType().name);
            v.emplace_back(o.name, comps.empty() ? std::string(id) : comps);
            return v.size() < 500;
        });
        return v;
    }, "현재 월드의 오브젝트 이름 (또는 16진 ID)");
    Console::RegisterCandidates("scene", [](const std::string&, const std::vector<std::string>&) {
        Cands v;
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path root(reinterpret_cast<const char8_t*>(Project::ContentDir().c_str()));
        for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".scene") continue;
            const std::u8string rel = fs::relative(it->path(), root, ec).generic_u8string();
            v.emplace_back(std::string(reinterpret_cast<const char*>(rel.data()), rel.size()), "Content/");
        }
        return v;
    }, "Content/ 기준 씬 경로");
    Console::RegisterCandidates("bone", [](const std::string&, const std::vector<std::string>& previous) {
        Cands v{ { "clear", "모든 뼈 크기 해제" } };
        GameObject* o = previous.empty() ? nullptr : FindObj(previous[0]);
        auto* mr = o ? o->GetComponent<ModelRenderer>() : nullptr;
        if (auto skel = mr ? mr->Skeleton() : nullptr)
            for (const auto& b : skel->bones) {
                v.emplace_back(b.name, b.parent >= 0 ? skel->bones[b.parent].name : std::string("(루트)"));
                if (v.size() >= 500) break;
            }
        return v;
    }, "앞 인자 오브젝트 ModelRenderer 스켈레톤의 뼈 이름");
    Console::RegisterCandidates("component", [](const std::string&, const std::vector<std::string>&) {
        Cands v;
        for (const TypeInfo* t : ComponentTypes()) v.emplace_back(t->name, t->displayName);
        return v;
    }, "컴포넌트 타입");
    // 앞 인자(오브젝트)에 붙은 컴포넌트
    Console::RegisterCandidates("objcomponent", [](const std::string&, const std::vector<std::string>& prev) {
        Cands v;
        if (GameObject* o = prev.empty() ? nullptr : FindObj(prev[0]))
            for (const auto& c : o->Components()) v.emplace_back(c->GetType().name, c->GetType().displayName);
        return v;
    }, "그 오브젝트에 붙은 컴포넌트");
    // 앞 인자(오브젝트, 컴포넌트)의 속성과 현재 값
    Console::RegisterCandidates("compprop", [](const std::string&, const std::vector<std::string>& prev) {
        Cands v;
        GameObject* o = prev.empty() ? nullptr : FindObj(prev[0]);
        if (!o || prev.size() < 2) return v;
        for (const auto& c : o->Components()) {
            if (Lower(c->GetType().name) != Lower(prev[1])) continue;
            c->GetType().ForEachProperty([&](const PropertyInfo& p) {
                std::string val;
                switch (p.type) {
                case PropertyType::Bool: val = p.Get<bool>(c.get()) ? "true" : "false"; break;
                case PropertyType::Int: val = std::to_string(p.Get<int>(c.get())); break;
                case PropertyType::Float: {
                    char b[32];
                    SDL_snprintf(b, sizeof(b), "%g", static_cast<double>(p.Get<float>(c.get())));
                    val = b;
                    break;
                }
                case PropertyType::String: val = "\"" + p.Get<std::string>(c.get()) + "\""; break;
                case PropertyType::Vec3: {
                    const Vec3& x = p.Get<Vec3>(c.get());
                    char b[96];
                    SDL_snprintf(b, sizeof(b), "%g %g %g", static_cast<double>(x.x), static_cast<double>(x.y), static_cast<double>(x.z));
                    val = b;
                    break;
                }
                default: break;
                }
                v.emplace_back(p.name, std::string(p.displayName) + (val.empty() ? "" : "  = " + val));
            });
            break;
        }
        return v;
    }, "그 컴포넌트의 속성 (현재 값 표시)");
    Console::RegisterCandidates("mcptool", [](const std::string&, const std::vector<std::string>&) {
        Cands v;
        for (const McpToolInfo& t : McpToolList()) v.emplace_back(t.name, t.description);
        return v;
    }, "MCP 도구 이름");
    // mcp 도구 인자: 스키마로 만든 JSON 틀 하나 (필드 이름·형식 안내)
    Console::RegisterCandidates("mcpargs", [](const std::string&, const std::vector<std::string>& prev) {
        Cands v;
        if (prev.empty()) return v;
        for (const McpToolInfo& t : McpToolList()) {
            if (prev[0] != t.name) continue;
            json schema = json::parse(t.schema, nullptr, false);
            if (!schema.is_object()) break;
            json tmpl = json::object();
            std::string fields;
            for (auto it = schema.begin(); it != schema.end(); ++it) {
                const std::string ty = it->is_object() ? it->value("type", "string") : "string";
                tmpl[it.key()] = ty == "number" || ty == "integer" ? json(0) : ty == "boolean" ? json(false) : ty == "array" ? json::array()
                                 : ty == "object" ? json::object() : json("");
                fields += (fields.empty() ? "" : ", ") + it.key() + ":" + ty;
            }
            v.emplace_back(tmpl.dump(), fields.empty() ? std::string("인자 없음") : fields);
            break;
        }
        return v;
    }, "JSON 객체 (Tab = 필드 틀)");
}

void InstallCommands()
{
    using Console::Register;
    // ── 플레이 ──
    Register("play", "[mode:enum(pie|standalone|pip|tray)]", "플레이 시작 (모드 생략 = 툴바에서 고른 방식)", [](const Args& a, Output& out) {
        const std::string m = a.Str("mode");
        if (m.empty()) g_ctx->Play();
        else if (m == "pie") g_ctx->StartPIE();
        else g_ctx->LaunchExternal(m == "pip" ? PlayMode::Pip : m == "tray" ? PlayMode::Tray : PlayMode::Standalone);
        out.Print("플레이 시작 (%s)", m.empty() ? PlayModeName(g_ctx->play.mode) : m.c_str());
    });
    Register("view.2d", "[on:bool]", "에디터 뷰포트 2D 보기 켜기/끄기 (생략 = 전환)", [](const Args& a, Output& out) {
        g_ctx->view2D = a.Has("on") ? a.Bool("on") : !g_ctx->view2D;
        out.Print("2D 보기 %s", g_ctx->view2D ? "켬" : "끔");
    });
    Register("stop", "", "플레이 정지 (PIE·외부 실행 모두)", [](const Args&, Output& out) {
        g_ctx->StopAll();
        out.Print("정지");
    });
    Register("pause", "[paused:bool]", "PIE 일시정지/계속 (생략 = 전환)", [](const Args& a, Output& out) {
        if (!g_ctx->IsPlayingInEditor()) {
            out.Error("PIE 중이 아닙니다");
            return;
        }
        g_ctx->SetPaused(a.Has("paused") ? a.Bool("paused") : !g_ctx->IsPaused());
        out.Print(g_ctx->IsPaused() ? "일시정지" : "계속");
    });
    Register("step", "", "일시정지 중 한 프레임 진행", [](const Args&, Output&) { g_ctx->StepFrame(); });
    // ── 씬 ──
    Register("scene.open", "<path:scene>", "씬 열기 (Content/ 기준 경로 또는 절대 경로, 저장 안 한 변경은 버림)", [](const Args& a, Output& out) {
        std::string p = a.Str("path");
        if (!std::filesystem::path(reinterpret_cast<const char8_t*>(p.c_str())).is_absolute()) p = Project::ContentDir() + "/" + p;
        if (Tool("scene_open", { { "path", p }, { "force", true } }, out, false)) out.Print("씬: %s", g_ctx->ScenePath().c_str());
    });
    Register("scene.save", "", "현재 씬 저장", [](const Args&, Output& out) {
        if (g_ctx->SaveScene()) out.Print("저장: %s", g_ctx->ScenePath().c_str());
        else out.Error("저장 실패 (경로 없음 — 파일 > 다른 이름으로 저장)");
    });
    Register("scene.new", "", "빈 새 씬 (저장 안 한 변경은 버림)", [](const Args&, Output& out) { Tool("scene_new", { { "force", true } }, out, false); });
    // ── 오브젝트 ──
    Register("obj.list", "[filter:string]", "현재 월드의 오브젝트 (이름 일부로 거르기)", [](const Args& a, Output& out) {
        const std::string f = Lower(a.Str("filter"));
        int n = 0;
        g_ctx->ActiveWorld().ForEach([&](GameObject& o) {
            if (!f.empty() && Lower(o.name).find(f) == std::string::npos) return true;
            std::string comps;
            for (const auto& c : o.Components()) comps += (comps.empty() ? "" : ", ") + std::string(c->GetType().name);
            int depth = 0;
            for (GameObject* p = o.Parent(); p; p = p->Parent()) ++depth;
            out.Print("%*s%s  [%s]", depth * 2, "", o.name.c_str(), comps.c_str());
            ++n;
            return true;
        });
        out.Print("%d개", n);
    });
    Register("obj.select", "<name:object>", "오브젝트 선택 (none = 선택 해제)", [](const Args& a, Output& out) {
        GameObject* o = FindObj(a.Str("name"));
        if (!o && a.Str("name") == "none") { // 이름이 none 인 오브젝트가 없을 때만 선택 해제
            g_ctx->Select(nullptr);
            out.Print("선택 해제");
            return;
        }
        if (!o) {
            out.Error("오브젝트가 없습니다: %s", a.Str("name").c_str());
            return;
        }
        g_ctx->Select(o);
        out.Print("선택: %s", o->name.c_str());
    });
    Register("obj.focus", "[name:object]", "뷰포트를 오브젝트로 (생략 = 선택)", [](const Args& a, Output& out) {
        if (a.Has("name")) {
            GameObject* o = FindObj(a.Str("name"));
            if (!o) {
                out.Error("오브젝트가 없습니다: %s", a.Str("name").c_str());
                return;
            }
            g_ctx->Select(o);
        }
        g_ctx->focusRequested = true;
    });
    Register("obj.spawn",
             "<kind:enum(empty|cube|sphere|plane|cylinder|light|camera|player|sprite|player2d|camera2d|ground2d|crate2d|ball2d|trigger2d|tilemap2d|ui_canvas|ui_panel|ui_text|ui_button|ui_progress)> [name:string]",
             "오브젝트 생성 (실행 취소 가능)", [](const Args& a, Output& out) {
                 json j = { { "kind", a.Str("kind") } };
                 if (a.Has("name")) j["name"] = a.Str("name");
                 if (Tool("object_create", j, out, false)) out.Print("생성: %s", g_ctx->Selected() ? g_ctx->Selected()->name.c_str() : a.Str("kind").c_str());
             });
    Register("obj.delete", "[name:object]", "오브젝트 삭제 (생략 = 선택)", [](const Args& a, Output& out) {
        GameObject* o = a.Has("name") ? FindObj(a.Str("name")) : g_ctx->Selected();
        if (!o) {
            out.Error("지울 오브젝트가 없습니다");
            return;
        }
        const std::string name = o->name;
        // 이름이 아니라 ID 로 (같은 이름이 여럿이면 다른 오브젝트를 지울 수 있다)
        if (Tool("object_delete", { { "id", IdOf(o) } }, out, false)) out.Print("삭제: %s", name.c_str());
    });
    Register("obj.get", "<name:object>", "오브젝트 정보 (트랜스폼·컴포넌트 속성)", [](const Args& a, Output& out) {
        if (GameObject* o = Need(a, out)) Tool("object_get", { { "id", IdOf(o) } }, out);
    });
    Register("obj.set", "<name:object> <property:enum(name|active|position|rotation|scale)> <value:string...>",
             "오브젝트 속성 (position 1 2 3 · active off ...)", [](const Args& a, Output& out) {
                 GameObject* o = Need(a, out);
                 if (!o) return;
                 json v;
                 std::string err;
                 if (!TypedValue(o->GetType().FindProperty(a.Str("property")), a.Str("value"), v, err)) {
                     out.Error("%s", err.c_str());
                     return;
                 }
                 if (Tool("object_set_properties", { { "id", IdOf(o) }, { "properties", { { a.Str("property"), v } } } }, out, false))
                     out.Print("%s.%s = %s", a.Str("name").c_str(), a.Str("property").c_str(), a.Str("value").c_str());
             });
    // ── 컴포넌트 ──
    Register("comp.add", "<name:object> <type:component>", "컴포넌트 추가 (필수 컴포넌트도 함께)", [](const Args& a, Output& out) {
        GameObject* o = Need(a, out);
        if (o && Tool("component_add", { { "id", IdOf(o) }, { "type", a.Str("type") } }, out, false))
            out.Print("%s 에 %s 추가", a.Str("name").c_str(), a.Str("type").c_str());
    });
    Register("comp.remove", "<name:object> <component:objcomponent>", "컴포넌트 제거", [](const Args& a, Output& out) {
        GameObject* o = Need(a, out);
        if (o && Tool("component_remove", { { "id", IdOf(o) }, { "component", a.Str("component") } }, out, false))
            out.Print("%s 에서 %s 제거", a.Str("name").c_str(), a.Str("component").c_str());
    });
    Register("comp.set", "<name:object> <component:objcomponent> <property:compprop> <value:string...>",
             "컴포넌트 속성 (Vec3 는 1 2 3, enum 은 이름, 애셋은 GUID)", [](const Args& a, Output& out) {
                 GameObject* o = Need(a, out);
                 if (!o) return;
                 const Component* comp = nullptr;
                 for (const auto& c : o->Components())
                     if (Lower(c->GetType().name) == Lower(a.Str("component"))) comp = c.get();
                 if (!comp) {
                     out.Error("%s 에 %s 가 없습니다", o->name.c_str(), a.Str("component").c_str());
                     return;
                 }
                 const PropertyInfo* p = comp->GetType().FindProperty(a.Str("property"));
                 if (!p) {
                     out.Error("%s 에 속성 %s 가 없습니다", comp->GetType().name, a.Str("property").c_str());
                     return;
                 }
                 json v;
                 std::string err;
                 if (!TypedValue(p, a.Str("value"), v, err)) {
                     out.Error("%s", err.c_str());
                     return;
                 }
                 const json j = { { "id", IdOf(o) }, { "component", comp->GetType().name }, { "properties", { { p->name, v } } } };
                 if (Tool("component_set_properties", j, out, false))
                     out.Print("%s.%s.%s = %s", a.Str("name").c_str(), a.Str("component").c_str(), a.Str("property").c_str(), a.Str("value").c_str());
             });
    Register("types", "[filter:string]", "컴포넌트 추가 메뉴에 나오는 타입", [](const Args& a, Output& out) {
        const std::string f = Lower(a.Str("filter"));
        for (const TypeInfo* t : ComponentTypes())
            if (f.empty() || Lower(t->name).find(f) != std::string::npos || Lower(t->displayName).find(f) != std::string::npos)
                out.Print("%-28s %s", t->name, t->displayName);
    });
    // ── 스키닝 (개발 도구) ──
    Register("model.bonescale", "<name:object> <bone:bone> [x:float] [y:float] [z:float]",
             "뼈에 축별 크기를 곱한다 (저장·실행 취소 없음, 자식 뼈도 따라감, y·z 생략 = x). bone 을 clear 로 주면 모두 해제. 비균등 스케일 스키닝 법선 확인용 — 컬링 경계·뼈 보조선은 반영 안 함",
             [](const Args& a, Output& out) {
                 GameObject* o = Need(a, out);
                 if (!o) return;
                 auto* mr = o->GetComponent<ModelRenderer>();
                 if (!mr) {
                     out.Error("%s 에 ModelRenderer 가 없습니다", o->name.c_str());
                     return;
                 }
                 const std::string bone = a.Str("bone");
                 if (Lower(bone) == "clear") {
                     mr->ClearBoneScales();
                     out.Print("%s 뼈 크기 해제", o->name.c_str());
                     return;
                 }
                 auto skel = mr->Skeleton();
                 int index = -1;
                 if (skel)
                     for (size_t i = 0; i < skel->bones.size(); ++i)
                         if (skel->bones[i].name == bone) {
                             index = static_cast<int>(i); // 같은 이름이 여럿이면 첫 뼈
                             break;
                         }
                 if (index < 0) {
                     out.Error("뼈가 없습니다: %s", bone.c_str());
                     return;
                 }
                 // 0 이면 뼈 행렬이 특이해져 역행렬·법선이 깨지므로 절댓값 하한 0.001 (부호는 유지 — 음수 = 거울)
                 auto clampScale = [](float v) { return std::fabs(v) < 0.001f ? (v < 0.0f ? -0.001f : 0.001f) : v; };
                 const float x = a.Float("x", 1.0f);
                 const Vec3 s{ clampScale(x), clampScale(a.Float("y", x)), clampScale(a.Float("z", x)) };
                 mr->SetBoneScale(index, s);
                 out.Print("%s.%s 크기 = %.3f %.3f %.3f (덮어쓰기 %zu개)", o->name.c_str(), bone.c_str(), s.x, s.y, s.z, mr->BoneScaleCount());
             });
    Register("collider2d.info", "<name:object>", "2D 다각형 충돌체 상태 (꼭짓점·볼록 조각·교차 여부·플레이 중 모양 수)", [](const Args& a, Output& out) {
        GameObject* o = Need(a, out);
        if (!o) return;
        auto* pc = o->GetComponent<PolygonCollider2D>();
        if (!pc) {
            out.Error("%s 에 PolygonCollider2D 가 없습니다", o->name.c_str());
            return;
        }
        std::vector<Vec2> pts;
        std::vector<std::vector<Vec2>> pieces;
        bool simple = true;
        const bool okPts = pc->Points(pts);
        const bool okPieces = pc->Pieces(pieces, &simple);
        size_t maxVerts = 0;
        for (const auto& p : pieces) maxVerts = std::max(maxVerts, p.size());
        out.Print("points=%zu pieces=%zu maxPieceVerts=%zu simple=%d valid=%d shapes=%zu", pts.size(), pieces.size(), maxVerts,
                  simple ? 1 : 0, (okPts && okPieces) ? 1 : 0, pc->ShapeCount());
    });
    Register("collider2d.set", "<name:object> <points:string...>",
             "2D 다각형 충돌체 점 바꾸기 (\"x y; x y; ...\", 실행 취소 가능). 플레이 중이면 모양을 바로 다시 만든다", [](const Args& a, Output& out) {
                 GameObject* o = Need(a, out);
                 if (!o) return;
                 auto* pc = o->GetComponent<PolygonCollider2D>();
                 if (!pc) {
                     out.Error("%s 에 PolygonCollider2D 가 없습니다", o->name.c_str());
                     return;
                 }
                 g_ctx->BeginChange("2D 다각형 점");
                 pc->points = a.Str("points");
                 pc->RebuildIfPlaying();
                 g_ctx->MarkDirty();
                 std::vector<std::vector<Vec2>> pieces;
                 const bool ok = pc->Pieces(pieces);
                 if (!ok) out.Error("점이 잘못됐습니다 (\"x y; x y; ...\" 3점 이상)");
                 else out.Print("%s: 볼록 조각 %zu개, 모양 %zu개", o->name.c_str(), pieces.size(), pc->ShapeCount());
             });
    Register("collider2d.fit", "<name:object> [tolerance:float] [maxPoints:int]",
             "2D 다각형 충돌체를 스프라이트 현재 칸의 불투명 외곽에 맞춘다 (실행 취소 가능). tolerance = 단순화 허용 픽셀(기본 1.5)",
             [](const Args& a, Output& out) {
                 GameObject* o = Need(a, out);
                 if (!o) return;
                 auto* pc = o->GetComponent<PolygonCollider2D>();
                 if (!pc) {
                     out.Error("%s 에 PolygonCollider2D 가 없습니다", o->name.c_str());
                     return;
                 }
                 const std::string before = pc->points;
                 if (!pc->FitToSprite(a.Float("tolerance", 1.5f), 8, a.Int("maxPoints", 32))) {
                     out.Error("맞추지 못했습니다 (SpriteRenderer·텍스처·불투명 픽셀 확인, 반복 타일 스프라이트는 안 됨)");
                     return;
                 }
                 const std::string after = pc->points;
                 pc->points = before; // 실행 취소 스냅샷은 바뀌기 전 값으로
                 g_ctx->BeginChange("2D 다각형 외곽 맞추기");
                 pc->points = after;
                 g_ctx->MarkDirty();
                 std::vector<std::vector<Vec2>> pieces;
                 std::vector<Vec2> pts;
                 pc->Points(pts);
                 pc->Pieces(pieces);
                 out.Print("%s: 꼭짓점 %zu개, 볼록 조각 %zu개", o->name.c_str(), pts.size(), pieces.size());
             });
    // ── 편집 ──
    Register("undo", "", "실행 취소", [](const Args&, Output& out) {
        g_ctx->Undo();
        out.Print("실행 취소");
    });
    Register("redo", "", "다시 실행", [](const Args&, Output& out) {
        g_ctx->Redo();
        out.Print("다시 실행");
    });
    // ── 핫 리로드 ──
    Register("hotreload", "", "C++ 모듈 컴파일 + 핫 리로드 (Ctrl+Alt+F11)", [](const Args&, Output& out) {
        if (HotReload::Compile("콘솔")) out.Print("컴파일 시작 — 결과는 HotReload 로그");
        else out.Error("핫 리로드를 쓸 수 없습니다 (C++ 프로젝트 에디터가 아님)");
    });
    Register("livecoding", "<enabled:bool>", "라이브 코딩 켜기/끄기 (Source/ 저장 시 자동 컴파일)", [](const Args& a, Output& out) {
        HotReload::SetLiveCoding(a.Bool("enabled"));
        out.Print("라이브 코딩 %s", a.Bool("enabled") ? "켬" : "끔");
    });
    Register("hotreload.verify", "", "모듈 클래스 CDO·컴포넌트 vtable 이 지금 DLL 을 가리키는지 점검", [](const Args&, Output& out) {
        const HotReload::VTableReport v = HotReload::CheckVTables(*g_ctx);
        out.Print("CDO %d개 (낡음 %d) · 컴포넌트 %d개 (낡음 %d) · 사라진 클래스 %d개", v.cdos, v.staleCdos, v.instances, v.stale, v.removedClass);
        for (const std::string& p : v.problems) out.Error("%s", p.c_str());
    });
    // ── GC 조사 (UE obj list · obj refs 대응) ──
    Register("gc.why", "<id:object> [component:objcomponent]", "오브젝트(또는 캐시 애셋 GUID·이름)가 왜 살아 있나 — 루트에서의 참조 경로", [](const Args& a, Output& out) {
        std::string error;
        Object* target = g_ctx->FindGcTarget(a.Str("id"), a.Str("component"), -1, &error);
        if (!target) {
            out.Line(error, true);
            return;
        }
        std::vector<GC::PathStep> path;
        if (GC::FindRootPath(target, path)) out.Line(GC::FormatPath(path)); // Print 는 버퍼 길이 제한이 있어 긴 경로가 잘린다
        else out.Print("%s: 루트에서 닿지 않음 — 다음 GC 에 정리된다", GC::Describe(*target).c_str());
    });
    Register("gc.leaks", "[run:bool]", "PIE 누수 검사 결과 (run = 지금 다시 검사)", [](const Args& a, Output& out) {
        if (a.Bool("run", false)) {
            std::string error;
            if (!g_ctx->RunPieLeakCheck(&error)) {
                out.Line(error, true);
                return;
            }
        }
        const auto& r = g_ctx->lastPieLeaks;
        if (!r.ran) {
            out.Print("아직 검사하지 않았습니다 (PIE 를 멈추면 자동 검사)");
            return;
        }
        out.Print("누수 의심 %zu개%s", r.count, r.truncated ? " (앞 50개만)" : "");
        for (const std::string& l : r.leaks) out.Line(l); // 결과 보고라 오류 줄로 찍지 않는다 (명령 연쇄를 끊지 않게)
    });
    // ── MCP 도구 전부 ──
    Register("mcp", "<tool:mcptool> [args:mcpargs...]", "MCP 도구 직접 호출 (args = JSON 객체, Tab 으로 필드 틀)", [](const Args& a, Output& out) {
        std::string result;
        const bool ok = CallMcpTool(*g_app, *g_ctx, a.Str("tool"), a.Str("args"), result);
        if (result.size() > 8000) result = result.substr(0, 8000) + "\n... (일부)";
        out.Line(result, !ok);
    });
}

} // namespace

void InstallEditorConsole(EditorApp& app, EditorContext& ctx)
{
    g_app = &app;
    g_ctx = &ctx;
    InstallCandidates();
    InstallCommands();
}

} // namespace ce::editor
