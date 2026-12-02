#include "GameDevServer.h"

#if CE_WITH_DEV_TOOLS
#include "IApp.h"

#include "ce/Console.h"
#include "ce/GameObject.h"
#include "ce/Log.h"
#include "ce/Project.h"
#include "ce/World.h"
#include "ce/dev/Capture.h"
#include "ce/dev/InputTools.h"
#include "ce/dev/McpServer.h"
#include "ce/dev/SceneTools.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace ce::game::DevServer {

namespace {

using nlohmann::json;

constexpr int kDefaultPort = 8766; // 에디터는 8765
constexpr int kPortTries = 10;     // 여러 게임(일반·PIP·트레이)을 함께 띄우면 다음 포트로

#ifdef NDEBUG
constexpr const char* kBuildLevel = "Development";
#else
constexpr const char* kBuildLevel = "Debug";
#endif

struct ToolError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

struct GameTool
{
    const char* name;
    const char* description;
    const char* schema;
    std::function<json(const json& args, json& extraContent)> run;
};

struct State
{
    dev::McpHttpServer server;
    IApp*              app = nullptr;
    std::string        mode;
    bool               quit = false;
    std::vector<GameTool> tools;
    dev::McpEndpoint   endpoint;
};
State* g = nullptr;

World& NeedWorld()
{
    World* w = g->app->DevWorld();
    if (!w) throw ToolError("이 실행 모드(" + g->mode + ")에는 씬 월드가 없습니다");
    return *w;
}

GameObject& NeedObject(const json& a)
{
    const std::string s = a.value("id", "");
    if (s.empty()) throw ToolError("'id' 가 필요합니다 (오브젝트 ID 또는 이름)");
    GameObject* o = dev::FindObjectByIdOrName(NeedWorld(), s);
    if (!o) throw ToolError("오브젝트를 찾지 못했습니다: " + s);
    return *o;
}

json WindowSize()
{
    int w = 0, h = 0;
    if (SDL_Window* win = g->app->DevWindow()) SDL_GetWindowSizeInPixels(win, &w, &h);
    return json::array({ w, h });
}

std::string CapturePath(const json& a)
{
    std::string path = a.value("path", "");
    if (path.empty()) return SavedDir() + "mcp_game_capture.png";
    if (path.size() < 4 || SDL_strcasecmp(path.c_str() + path.size() - 4, ".png") != 0) throw ToolError("path 는 .png 파일이어야 합니다");
    return path;
}

std::vector<GameTool> MakeTools()
{
    std::vector<GameTool> t;
    // 입력 재현: 에디터 PIE 와 같은 정의·구현 (input_state 만 게임 창 크기를 덧붙인다)
    for (const dev::InputTools::ToolDef& d : dev::InputTools::Defs()) {
        const char* name = d.name; // Defs 는 정적 표 (포인터가 프로그램 끝까지 유효)
        t.push_back({ d.name, d.description, d.schema, [name](const json& a, json&) {
                         json r = dev::InputTools::Run(name, a);
                         if (SDL_strcmp(name, "input_state") == 0) r["viewport"] = WindowSize();
                         return r;
                     } });
    }
    t.push_back({ "game_state", "게임 실행 상태: 빌드 단계(Debug|Development)·실행 모드·씬·오브젝트 수·창 크기·포커스·패키지 여부·MCP 포트", "{}",
                  [](const json&, json&) {
                      json j = { { "buildLevel", kBuildLevel }, { "mode", g->mode }, { "packaged", Project::IsPackaged() },
                                 { "project", Project::ProjectName() }, { "window", WindowSize() }, { "port", g->server.Port() },
                                 { "ticks", SDL_GetTicks() } };
                      if (SDL_Window* win = g->app->DevWindow()) {
                          const SDL_WindowFlags f = SDL_GetWindowFlags(win);
                          j["focused"] = (f & SDL_WINDOW_INPUT_FOCUS) != 0;
                          j["minimized"] = (f & SDL_WINDOW_MINIMIZED) != 0;
                          j["fullscreen"] = (f & SDL_WINDOW_FULLSCREEN) != 0;
                      }
                      if (World* w = g->app->DevWorld()) {
                          size_t n = 0;
                          w->ForEach([&n](GameObject&) {
                              ++n;
                              return true;
                          });
                          j["scene"] = w->name;
                          j["playing"] = w->IsPlaying();
                          j["objects"] = n;
                      }
                      return j;
                  } });
    t.push_back({ "game_capture", "게임 화면(렌더 결과)을 PNG 로 캡처해 이미지로 돌려준다. path 를 주면 그 파일로 (기본 Saved/mcp_game_capture.png)",
                  R"({"path":{"type":"string"}})",
                  [](const json& a, json& extra) {
                      const std::string path = CapturePath(a);
                      if (!g->app->DevCapture(path)) throw ToolError("캡처 실패 (창이 최소화됐거나 이 모드는 캡처를 지원하지 않음)");
                      if (json img = dev::McpImageContent(path); !img.is_null()) extra.push_back(std::move(img));
                      return json{ { "path", path } };
                  } });
    t.push_back({ "scene_list_objects", "씬 오브젝트 목록 (id·이름·활성·부모·컴포넌트 타입). filter = 이름에 포함된 글자", R"({"filter":{"type":"string"}})",
                  [](const json& a, json&) {
                      const std::string filter = a.value("filter", "");
                      json list = json::array();
                      NeedWorld().ForEach([&](GameObject& o) {
                          if (filter.empty() || o.name.find(filter) != std::string::npos) list.push_back(dev::ObjectSummary(o));
                          return true;
                      });
                      return json{ { "objects", list } };
                  } });
    t.push_back({ "object_get", "오브젝트의 트랜스폼·월드 위치·모든 컴포넌트 속성 (id = 16진수 ID 또는 이름)", R"({"id":{"type":"string"}})",
                  [](const json& a, json&) {
                      GameObject& o = NeedObject(a);
                      json j = dev::ObjectFull(o);
                      const Vec3 wp = o.WorldPosition();
                      j["worldPosition"] = { wp.x, wp.y, wp.z };
                      return j;
                  } });
    t.push_back({ "console_exec", "게임 콘솔 명령 실행 (';' 로 여러 개). 결과 글과 성공 여부", R"({"command":{"type":"string"}})",
                  [](const json& a, json&) {
                      const std::string cmd = a.value("command", "");
                      if (cmd.empty()) throw ToolError("command 가 필요합니다");
                      const Console::Result r = Console::Execute(cmd, false);
                      return json{ { "ok", r.ok }, { "output", r.text } };
                  } });
    t.push_back({ "log_get", "게임 로그 최근 항목 (count 기본 100, filter = 포함 글자, level = 최소 수준 verbose|debug|info|warn|error)",
                  R"({"count":{"type":"integer"},"filter":{"type":"string"},"level":{"type":"string"}})",
                  [](const json& a, json&) {
                      const size_t count = static_cast<size_t>(std::max(1, a.value("count", 100)));
                      const std::string filter = a.value("filter", "");
                      SDL_LogPriority minLevel = SDL_LOG_PRIORITY_VERBOSE;
                      if (a.contains("level") && !ParsePriority(a.value("level", "").c_str(), minLevel)) throw ToolError("level 은 verbose|debug|info|warn|error 중 하나");
                      json lines = json::array();
                      for (const LogEntry& e : RecentLogs(2000)) {
                          if (e.priority < minLevel || (!filter.empty() && e.text.find(filter) == std::string::npos)) continue;
                          char head[96];
                          SDL_snprintf(head, sizeof(head), "[%.3f] %s %s: ", e.time, LogPriorityName(e.priority), LogCatName(e.cat));
                          lines.push_back(head + e.text);
                      }
                      if (lines.size() > count) lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(count));
                      return json{ { "lines", lines } };
                  } });
    t.push_back({ "game_quit", "게임을 정상 종료한다 (응답을 보낸 뒤 다음 프레임에)", "{}",
                  [](const json&, json&) {
                      g->quit = true;
                      return json{ { "quitting", true } };
                  } });
    return t;
}

std::optional<json> CallTool(const std::string& name, const json& args)
{
    for (const GameTool& t : g->tools) {
        if (name != t.name) continue;
        json extra = json::array();
        try {
            json r = dev::McpTextResult(t.run(args, extra));
            for (auto& c : extra) r["content"].push_back(std::move(c));
            CE_LOGD(MCP, "%s", t.name);
            return r;
        } catch (const ToolError& e) {
            CE_LOGW(MCP, "%s 실패: %s", t.name, e.what());
            return dev::McpErrorResult(e.what());
        } catch (const std::exception& e) {
            CE_LOGW(MCP, "%s 잘못된 인자: %s", t.name, e.what());
            return dev::McpErrorResult(std::string("잘못된 인자: ") + e.what());
        }
    }
    return std::nullopt;
}

} // namespace

void Start(int argc, char** argv, IApp& app, const char* mode)
{
    int port = kDefaultPort;
    bool fixedPort = false;
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--no-mcp") == 0) return;
        if (SDL_strcmp(argv[i], "--mcp-port") == 0 && i + 1 < argc) {
            port = SDL_atoi(argv[i + 1]);
            fixedPort = true;
        }
    }
    if (port <= 0) return;
    g = new State();
    g->app = &app;
    g->mode = mode;
    g->tools = MakeTools();
    g->endpoint.name = "CustomEngine Game";
    g->endpoint.version = "0.1";
    g->endpoint.instructions = std::string("CustomEngine 개발 빌드 게임(") + kBuildLevel + ", " + mode +
                               ") 조작 도구. input_* 로 키보드·마우스·터치·패드 입력을 넣고, game_capture 로 화면을, object_get 으로 상태를 확인한다. "
                               "출시용(Shipping) 빌드에는 이 서버가 없다.";
    g->endpoint.listTools = [] {
        json list = json::array();
        for (const GameTool& t : g->tools) list.push_back({ { "name", t.name }, { "description", t.description }, { "inputSchema", dev::McpSchema(t.schema) } });
        return list;
    };
    g->endpoint.callTool = &CallTool;
    const int tries = fixedPort ? 1 : kPortTries;
    for (int i = 0; i < tries; ++i)
        if (g->server.Start(port + i, "game")) {
            CE_LOGI(MCP, "게임 MCP (개발 도구, %s): http://127.0.0.1:%d/mcp", kBuildLevel, port + i);
            return;
        }
    CE_LOGW(MCP, "게임 MCP 서버를 열지 못했습니다 (포트 %d~%d)", port, port + tries - 1);
}

void Poll()
{
    if (g && g->server.IsRunning()) g->server.Poll(g->endpoint);
}

void Stop()
{
    if (!g) return;
    g->server.Stop();
    delete g;
    g = nullptr;
}

bool QuitRequested() { return g && g->quit; }

} // namespace ce::game::DevServer
#endif // CE_WITH_DEV_TOOLS
