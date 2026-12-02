#pragma once

// 개발 빌드(Debug·Development) 게임 내장 MCP 서버 (docs/DEV_TOOLS.md).
//   http://127.0.0.1:8766/mcp (사용 중이면 8767.. 8775 순서로) — 인자 --mcp-port N, --no-mcp
//   도구: input_* (에디터 PIE 와 같은 입력 재현), game_state, game_capture, scene_list_objects, object_get,
//         console_exec, log_get, game_quit
// 출시용(Shipping) 빌드에서는 아무것도 하지 않는 빈 함수이고 ce_devtools 도 링크되지 않는다.
namespace ce::game {

class IApp;

namespace DevServer {
#if CE_WITH_DEV_TOOLS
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
