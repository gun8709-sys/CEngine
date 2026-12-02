#pragma once
#include "ce/dev/McpServer.h"

#include <string>
#include <vector>

namespace ce::editor {

class EditorContext;
class EditorApp;

// 콘솔(EditorConsole)에서 MCP 도구를 직접 부른다 (메인 스레드). result = 결과 JSON 또는 오류 글
struct McpToolInfo
{
    const char* name;
    const char* description;
    const char* schema; // properties JSON
};
std::vector<McpToolInfo> McpToolList();
bool CallMcpTool(EditorApp& app, EditorContext& ctx, const std::string& name, const std::string& argsJson, std::string& result);

// 에디터 내장 MCP 서버 (Model Context Protocol, Streamable HTTP / JSON-RPC 2.0).
// Claude Code·Codex 등 MCP 클라이언트가 에디터의 모든 기능을 도구로 호출한다:
//   씬·오브젝트·컴포넌트·속성(리플렉션 범용), 애셋 가져오기·생성·편집, 앙상블 편집·미리보기,
//   플레이(PIE/외부 실행), 실행 취소, 뷰포트 카메라·화면 캡처, 로그 조회, 입력 재현
//
//   주소: http://127.0.0.1:<port>/mcp  (기본 8765, 에디터 인자 --mcp-port N, --no-mcp 로 끔)
//   Claude Code: claude mcp add --transport http customengine http://127.0.0.1:8765/mcp
//   Codex     : ~/.codex/config.toml →  [mcp_servers.customengine]  url = "http://127.0.0.1:8765/mcp"
//
// 통신(HTTP·JSON-RPC)은 ce_devtools 의 dev::McpHttpServer — 개발 빌드 게임 exe 의 MCP(8766, docs/DEV_TOOLS.md)와 같은 코드.
// 도구 실행은 에디터 메인 스레드(Poll)에서 — 에디터 상태는 스레드 안전하지 않으므로.
class McpServer
{
public:
    bool Start(int port) { return m_http.Start(port, "editor"); }
    void Stop() { m_http.Stop(); }
    bool IsRunning() const { return m_http.IsRunning(); }
    int  Port() const { return m_http.Port(); }
    int  RequestCount() const { return m_http.RequestCount(); }

    // 메인 스레드에서 매 프레임: 대기 중인 요청을 실행하고 응답을 돌려준다
    void Poll(EditorApp& app, EditorContext& ctx);

private:
    dev::McpHttpServer m_http;
};

} // namespace ce::editor
