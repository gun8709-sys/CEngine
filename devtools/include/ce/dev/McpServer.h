#pragma once
#include <nlohmann/json.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

// 개발용 MCP 서버 공용부 (Model Context Protocol, Streamable HTTP / JSON-RPC 2.0) — docs/DEV_TOOLS.md
//   에디터(ce_editor, 포트 8765)와 개발 빌드 게임(ce_game Debug·Development, 포트 8766)이 함께 쓴다.
//   출시용(Shipping) 게임에는 이 라이브러리(ce_devtools)가 링크되지 않는다.
// 네트워크는 별도 스레드, 요청 실행은 메인 스레드(Poll) — 게임·에디터 상태는 스레드 안전하지 않으므로.
namespace ce::dev {

using nlohmann::json;

// 요청 JSON 파싱 (중첩 깊이 제한). 실패하면 discarded
json ParseMcpRequest(const std::string& body);

// 서버 정보 + 도구 목록·호출 (JSON-RPC 봉투는 McpHandleRpc 가 만든다)
struct McpEndpoint
{
    std::string name;         // serverInfo.name
    std::string version;
    std::string instructions; // initialize 응답의 사용 안내
    std::function<json()> listTools; // [{name, description, inputSchema}]
    // tools/call 결과 {content, isError}. 모르는 도구면 nullopt
    std::function<std::optional<json>(const std::string& name, const json& args)> callTool;
};

// JSON-RPC 요청 하나 처리 (initialize·ping·tools/list·tools/call). 예외는 모두 JSON-RPC 오류로 바꾼다
json McpHandleRpc(const McpEndpoint& ep, const json& req);

// 도구 입력 스키마: properties JSON 문자열 → {type: object, properties, required}
json McpSchema(const char* props, const char* required = nullptr);
// tools/call 결과 만들기
json McpTextResult(const json& value, bool isError = false);
json McpErrorResult(const std::string& message);

class McpHttpServer
{
public:
    ~McpHttpServer();
    // 127.0.0.1:port 에서 대기. label = 로그·세션 ID 이름 (예: "editor", "game")
    bool Start(int port, const std::string& label);
    void Stop();
    bool IsRunning() const { return m_running; }
    int  Port() const { return m_port; }
    int  RequestCount() const { return m_requests; }

    // 메인 스레드에서 매 프레임: 대기 중인 요청을 실행하고 응답을 돌려준다 (일괄 요청·알림 처리 포함)
    void Poll(const McpEndpoint& ep);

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
    std::string             m_label;
    std::atomic<int>        m_requests{ 0 };
    std::mutex              m_mutex;
    std::condition_variable m_cv;
    std::deque<std::shared_ptr<Job>> m_jobs; // 공유 소유: 연결 스레드가 시간 초과로 떠나도 Poll 이 안전하게 쓴다
    std::mutex              m_connMutex;
    std::list<std::unique_ptr<Connection>> m_conns;
};

} // namespace ce::dev
