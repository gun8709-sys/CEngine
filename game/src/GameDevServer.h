#pragma once
#if CE_WITH_DEV_TOOLS
#include <nlohmann/json.hpp>

#include <functional>
#include <stdexcept>
#include <string>
#endif

// 개발 빌드(Debug·Development) 게임 내장 MCP 서버 (docs/DEV_TOOLS.md).
//   http://127.0.0.1:8766/mcp (사용 중이면 8767.. 8775 순서로) — 인자 --mcp-port N, --no-mcp
//   도구: input_* (에디터 PIE 와 같은 입력 재현), game_state, game_capture, scene_list_objects, object_get,
//         console_exec, log_get, game_quit  + 실행 모드·게임이 RegisterTool 로 더한 도구
// 출시용(Shipping) 빌드에서는 아무것도 하지 않는 빈 함수이고 ce_devtools 도 링크되지 않는다.
namespace ce::game {

class IApp;

namespace DevServer {
#if CE_WITH_DEV_TOOLS
// 도구 핸들러가 던지면 사용자에게 보이는 오류 결과(isError)가 된다 (그 밖의 std::exception 은 "잘못된 인자")
struct ToolError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

using ToolHandler = std::function<nlohmann::json(const nlohmann::json& args)>;

// 실행 모드·게임이 도구를 더한다. Start() 전·후 어느 때든 메인 스레드에서 부를 수 있고, 핸들러도 메인 스레드(Poll)에서 불린다.
// schema = 속성 목록 JSON 객체 글자 (예: R"({"x":{"type":"integer"}})", 기본 도구와 같은 형식). 이름이 기본 도구나 이미 등록한 도구와 겹치면 로그를 남기고 false (등록 안 함).
// 핸들러 안에서 다른 도구를 등록해도 된다. 서버 Stop() 때 모두 사라진다
bool RegisterTool(const std::string& name, const std::string& description, const std::string& schema, ToolHandler handler);

void Start(int argc, char** argv, IApp& app, const char* mode);
void Poll();           // 메인 스레드, 매 프레임 (Tick 전에 — 이번 프레임 입력이 바로 읽힌다)
void Stop();
bool QuitRequested();  // game_quit 을 받았다
#else
inline void Start(int, char**, IApp&, const char*) {}
inline void Poll() {}
inline void Stop() {}
inline bool QuitRequested() { return false; }
#endif
} // namespace DevServer

} // namespace ce::game
