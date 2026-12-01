#pragma once
#include <SDL3/SDL.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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
//   플레이(PIE/외부 실행), 실행 취소, 뷰포트 카메라·화면 캡처, 로그 조회
//
//   주소: http://127.0.0.1:<port>/mcp  (기본 8765, 에디터 인자 --mcp-port N, --no-mcp 로 끔)
//   Claude Code: claude mcp add --transport http customengine http://127.0.0.1:8765/mcp
//   Codex     : ~/.codex/config.toml →  [mcp_servers.customengine]  url = "http://127.0.0.1:8765/mcp"
//
// 네트워크는 별도 스레드, 도구 실행은 에디터 메인 스레드(Poll)에서 — 에디터 상태는 스레드 안전하지 않으므로.
class McpServer
{
public:
    ~McpServer();
    bool Start(int port);
    void Stop();
    bool IsRunning() const { return m_running; }
    int  Port() const { return m_port; }
    int  RequestCount() const { return m_requests; }

    // 메인 스레드에서 매 프레임: 대기 중인 요청을 실행하고 응답을 돌려준다
    void Poll(EditorApp& app, EditorContext& ctx);

private:
    struct Job
    {
        std::string request;  // JSON-RPC 본문
        std::string response; // 결과 JSON (빈 문자열 = 알림, 본문 없음)
        bool        done = false;
    };
    // 클라이언트 연결 하나 (스레드는 Stop 이 join — 분리하지 않으므로 소멸 뒤 this 를 건드리지 않는다)
    struct Connection
    {
        std::thread thread;
        uintptr_t   sock = ~uintptr_t(0); // m_connMutex 보호 (닫으면 ~0)
        bool        finished = false;     // m_connMutex 보호
    };

    void ServeLoop();
    void HandleConnection(Connection* conn);
    void ServeRequests(uintptr_t sock);

    std::thread             m_thread;
    std::atomic<bool>       m_running{ false };
    uintptr_t               m_listen = ~uintptr_t(0);
    int                     m_port = 0;
    std::atomic<int>        m_requests{ 0 };
    std::mutex              m_mutex;
    std::condition_variable m_cv;
    std::deque<std::shared_ptr<Job>> m_jobs; // 공유 소유: 연결 스레드가 시간 초과로 떠나도 Poll 이 안전하게 쓴다
    std::mutex              m_connMutex;
    std::list<std::unique_ptr<Connection>> m_conns;
};

} // namespace ce::editor
