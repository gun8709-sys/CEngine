#include "ce/dev/McpServer.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>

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
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
using SOCKET = int;
#define INVALID_SOCKET (-1)
#define SD_BOTH SHUT_RDWR
#endif

#include <algorithm>
#include <chrono>
#include <map>

namespace ce::dev {

namespace {
constexpr const char* kProtocolVersion = "2025-06-18";
} // namespace

json ParseMcpRequest(const std::string& body)
{
    // 파싱은 반복식이지만 json 복사·dump 는 재귀라 깊은 입력이면 스택이 넘친다
    constexpr int kMaxDepth = 64;
    bool tooDeep = false;
    json j = json::parse(
        body,
        [&](int depth, json::parse_event_t, json&) {
            if (depth > kMaxDepth) tooDeep = true;
            return !tooDeep;
        },
        false);
    return tooDeep ? json(json::value_t::discarded) : j;
}

json McpSchema(const char* props, const char* required)
{
    json s = { { "type", "object" }, { "properties", json::parse(props) } };
    if (required) s["required"] = json::parse(required);
    return s;
}

json McpTextResult(const json& value, bool isError)
{
    const std::string text = value.is_string() ? value.get<std::string>() : value.dump(1, ' ', false, json::error_handler_t::replace);
    return json{ { "content", json::array({ { { "type", "text" }, { "text", text } } }) }, { "isError", isError } };
}

json McpErrorResult(const std::string& message) { return McpTextResult(json(message), true); }

namespace {
json HandleRpcImpl(const McpEndpoint& ep, const json& req, const json& id)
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
                        { "serverInfo", { { "name", ep.name }, { "version", ep.version } } },
                        { "instructions", ep.instructions } });
    }
    if (method == "ping") return result(json::object());
    if (method == "tools/list") return result({ { "tools", ep.listTools ? ep.listTools() : json::array() } });
    if (method == "tools/call") {
        const std::string name = params.value("name", "");
        const json args = params.value("arguments", json::object());
        if (!args.is_object()) return error(-32602, "arguments 가 객체여야 합니다");
        std::optional<json> r = ep.callTool ? ep.callTool(name, args) : std::nullopt;
        if (!r) return error(-32602, "알 수 없는 도구: " + name);
        return result(std::move(*r));
    }
    return error(-32601, "지원하지 않는 메서드: " + method);
}
} // namespace

// 잘못된 JSON-RPC(타입이 다른 필드 등)로 예외가 나도 프로그램이 죽지 않게 전부 JSON-RPC 오류로 바꾼다
json McpHandleRpc(const McpEndpoint& ep, const json& req)
{
    json id;
    if (req.is_object() && req.contains("id") && (req["id"].is_string() || req["id"].is_number())) id = req["id"];
    auto error = [&](int code, const std::string& m) { return json{ { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", m } } } }; };
    if (!req.is_object()) return error(-32600, "잘못된 요청: JSON-RPC 객체가 아닙니다");
    try {
        return HandleRpcImpl(ep, req, id);
    } catch (const std::exception& e) {
        return error(-32603, std::string("내부 오류: ") + e.what());
    } catch (...) {
        return error(-32603, "내부 오류");
    }
}

// ─── 네트워크 ───────────────────────────────────────────────────────────────

namespace {
constexpr size_t kMaxHeaderBytes = size_t(64) * 1024;       // 헤더 상한 (넘으면 431)
constexpr size_t kMaxBodyBytes = 64ull * 1024 * 1024; // 본문 상한 (넘으면 413)
constexpr size_t kMaxConnections = 16;               // 동시 연결 상한 (넘으면 503)
constexpr int    kSocketTimeoutMs = 120 * 1000;      // recv/send 시간 제한 (유휴 keep-alive 연결도 이 시간 뒤 끊는다)
} // namespace

McpHttpServer::~McpHttpServer()
{
    try {
        Stop();
    } catch (...) { // join/lock 의 system_error 가 소멸자 밖으로 나가 프로그램이 종료되지 않게
        CE_LOGE(MCP, "MCP 서버 정지 중 예외");
    }
}

bool McpHttpServer::Start(int port, const std::string& label)
{
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    // 상속 안 되게 만든다: 에디터가 띄운 자식(게임·다시 연 에디터)이 이 소켓을 물려받으면 종료 때 accept 가 안 깨어나 멈추고
    // 새 에디터는 포트가 사용 중이 된다. 받은 연결 소켓도 이 속성을 물려받는다
    SOCKET s = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
#else
    SOCKET s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#endif
    auto fail = [] {
#ifdef _WIN32
        WSACleanup(); // WSAStartup 과 짝을 맞춘다 (게임은 다음 포트로 다시 시도한다)
#endif
        return false;
    };
    if (s == INVALID_SOCKET) return fail();
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 로컬 전용
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 8) != 0) {
        CE_LOGW(MCP, "MCP 서버 시작 실패 (포트 %d 사용 중?)", port);
        closesocket(s);
        return fail();
    }
    m_listen = static_cast<uintptr_t>(s);
    m_port = port;
    m_label = label;
    m_running = true;
    m_thread = std::thread([this] { ServeLoop(); });
    CE_LOGI(MCP, "MCP 서버 (%s): http://127.0.0.1:%d/mcp", label.c_str(), port);
    return true;
}

void McpHttpServer::Stop()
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

void McpHttpServer::ServeLoop()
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

void McpHttpServer::HandleConnection(Connection* conn)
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

void McpHttpServer::ServeRequests(uintptr_t sockValue)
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
            // 메인 스레드가 처리할 때까지 대기 (메인 루프가 멈춰 있으면 60초 후 타임아웃)
            if (!m_cv.wait_for(lock, std::chrono::seconds(60), [&] { return job->done || !m_running; })) {
                m_jobs.erase(std::remove(m_jobs.begin(), m_jobs.end(), job), m_jobs.end());
                // 요청 id 를 그대로 넣어야 클라이언트가 응답 짝을 맞춘다 (id:null 이면 계속 기다린다)
                const json req = ParseMcpRequest(body);
                json err{ { "jsonrpc", "2.0" }, { "id", nullptr },
                          { "error", { { "code", -32000 }, { "message", "응답 시간 초과 (작업은 늦게라도 실행될 수 있으니 결과를 확인한 뒤 재시도)" } } } };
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
            SendHttp(s, 200, "OK", response, isInit ? "Mcp-Session-Id: customengine-" + m_label + "-" + std::to_string(m_port) + "\r\n" : "");
        }
    }
}

void McpHttpServer::Poll(const McpEndpoint& ep)
{
    std::deque<std::shared_ptr<Job>> jobs;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        jobs.swap(m_jobs);
    }
    for (const auto& job : jobs) {
        json req = ParseMcpRequest(job->request);
        std::string response;
        if (req.is_discarded()) {
            response = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"JSON 파싱 실패"}})";
        } else if (req.is_array()) { // 일괄 요청
            json arr = json::array();
            for (const json& r : req)
                if (!r.is_object() || r.contains("id")) arr.push_back(McpHandleRpc(ep, r));
            if (!arr.empty()) response = arr.dump(-1, ' ', false, json::error_handler_t::replace);
        } else if (!req.is_object() || req.contains("id")) {
            response = McpHandleRpc(ep, req).dump(-1, ' ', false, json::error_handler_t::replace); // 객체가 아니면 오류 응답
        } // 알림(notifications/*)은 응답 없음
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            job->response = std::move(response);
            job->done = true;
        }
    }
    if (!jobs.empty()) m_cv.notify_all();
}

} // namespace ce::dev
