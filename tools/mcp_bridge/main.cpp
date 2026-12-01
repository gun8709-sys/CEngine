// ce_mcp_bridge: stdio ↔ HTTP MCP 중계기.
// stdio 방식만 지원하는 MCP 클라이언트(일부 Codex 버전, Claude Desktop 등)가 에디터 내장 HTTP MCP 서버에 붙을 수 있게 한다.
//   ce_mcp_bridge [--port 8765] [--host 127.0.0.1]
// 표준 입력의 JSON-RPC 메시지(줄 단위)를 http://host:port/mcp 로 POST 하고 응답 본문을 표준 출력에 한 줄로 쓴다.
// 에디터가 아직 안 떠 있으면 에러 응답을 돌려준다 (클라이언트가 다시 시도).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <fcntl.h>
#include <io.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
using SOCKET = int;
#define INVALID_SOCKET (-1)
#endif

namespace {

std::string g_host = "127.0.0.1";
int         g_port = 8765;

// status: HTTP 상태 코드 (실패 시 0)
bool Post(const std::string& body, std::string& response, int& status, std::string& error)
{
    status = 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        error = "socket 실패";
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(g_port));
    const std::string host = g_host == "localhost" ? "127.0.0.1" : g_host;
    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        closesocket(s);
        error = "잘못된 --host 주소: " + g_host + " (IPv4 주소 또는 localhost)";
        return false;
    }
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        error = "CustomEngine 에디터에 연결할 수 없습니다 (에디터를 먼저 실행하세요, 포트 " + std::to_string(g_port) + ")";
        return false;
    }
    std::string req = "POST /mcp HTTP/1.1\r\nHost: " + g_host + "\r\nContent-Type: application/json\r\nAccept: application/json, text/event-stream\r\n";
    req += "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    size_t off = 0;
    while (off < req.size()) {
        const int n = send(s, req.data() + off, static_cast<int>(req.size() - off), 0);
        if (n <= 0) break;
        off += static_cast<size_t>(n);
    }
    std::string all;
    char buf[16384];
    for (;;) {
        const int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        all.append(buf, static_cast<size_t>(n));
        // Content-Length 만큼 받았으면 종료 (서버는 keep-alive)
        const size_t he = all.find("\r\n\r\n");
        if (he != std::string::npos) {
            std::string lower = all.substr(0, he);
            for (char& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            const size_t p = lower.find("content-length:");
            if (p != std::string::npos && all.size() >= he + 4 + std::strtoull(lower.c_str() + p + 15, nullptr, 10)) break;
        }
    }
    closesocket(s);
    const size_t he = all.find("\r\n\r\n");
    if (he == std::string::npos) {
        error = "잘못된 HTTP 응답";
        return false;
    }
    response = all.substr(he + 4);
    // 상태 줄 "HTTP/1.1 200 OK"
    const size_t sp = all.find(' ');
    if (sp != std::string::npos && sp < he) status = std::atoi(all.c_str() + sp + 1);
    return true;
}

// ─── 최상위 "id" 만 찾는 작은 JSON 스캐너 (arguments.id 같은 안쪽 키는 무시) ───

void SkipWs(const std::string& s, size_t& i)
{
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
}

// s[i] 가 '"' 일 때 문자열 끝 다음 위치로 (이스케이프 처리)
bool SkipString(const std::string& s, size_t& i)
{
    if (i >= s.size() || s[i] != '"') return false;
    for (++i; i < s.size(); ++i) {
        if (s[i] == '\\') ++i;
        else if (s[i] == '"') {
            ++i;
            return true;
        }
    }
    return false;
}

// 값 하나 건너뛰기 (객체·배열은 괄호 깊이로, 문자열 안 괄호는 무시)
bool SkipValue(const std::string& s, size_t& i)
{
    SkipWs(s, i);
    if (i >= s.size()) return false;
    if (s[i] == '"') return SkipString(s, i);
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0;
        while (i < s.size()) {
            if (s[i] == '"') {
                if (!SkipString(s, i)) return false;
                continue;
            }
            if (s[i] == '{' || s[i] == '[') ++depth;
            else if (s[i] == '}' || s[i] == ']') {
                if (--depth == 0) {
                    ++i;
                    return true;
                }
            }
            ++i;
        }
        return false;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') ++i;
    return true;
}

// 최상위 객체의 "id" 값(원문 그대로). 없거나 문자열·숫자·null 이 아니면 false
bool FindTopLevelId(const std::string& msg, std::string& id)
{
    size_t i = 0;
    SkipWs(msg, i);
    if (i >= msg.size() || msg[i] != '{') return false;
    ++i;
    for (;;) {
        SkipWs(msg, i);
        if (i >= msg.size() || msg[i] == '}') return false;
        const size_t keyStart = i;
        if (!SkipString(msg, i)) return false;
        const std::string key = msg.substr(keyStart, i - keyStart);
        SkipWs(msg, i);
        if (i >= msg.size() || msg[i] != ':') return false;
        ++i;
        SkipWs(msg, i);
        const size_t valStart = i;
        if (!SkipValue(msg, i)) return false;
        if (key == "\"id\"") {
            const char c = msg[valStart];
            if (c == '{' || c == '[') return false;
            id = msg.substr(valStart, i - valStart);
            return true;
        }
        SkipWs(msg, i);
        if (i < msg.size() && msg[i] == ',') ++i;
        else return false;
    }
}

std::string JsonEscape(const std::string& s)
{
    std::string o;
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') { o += '\\'; o += ch; }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof(b), "\\u%04x", c);
            o += b;
        } else o += ch;
    }
    return o;
}

void WriteError(const std::string& id, const std::string& message)
{
    const std::string out = "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"error\":{\"code\":-32000,\"message\":\"" + JsonEscape(message) + "\"}}\n";
    std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0) g_port = std::atoi(argv[i + 1]);
        if (std::strcmp(argv[i], "--host") == 0) g_host = argv[i + 1];
    }
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        // 응답이 필요한 요청인지: 최상위 id 가 있거나 일괄 요청(배열)
        std::string id = "null";
        const size_t first = line.find_first_not_of(" \t");
        const bool isBatch = first != std::string::npos && line[first] == '[';
        const bool expectsResponse = FindTopLevelId(line, id) || isBatch;
        if (isBatch) id = "null";
        std::string resp, err;
        int status = 0;
        if (!Post(line, resp, status, err)) {
            if (expectsResponse) WriteError(id, err);
            continue;
        }
        if (status < 200 || status >= 300) {
            if (expectsResponse) WriteError(id, "에디터 HTTP 오류 " + std::to_string(status) + (resp.empty() ? "" : ": " + resp));
            continue;
        }
        if (resp.empty()) {
            // 알림만 든 일괄 요청은 서버가 202 빈 응답을 준다 — 그건 정상
            if (expectsResponse && !(isBatch && status == 202)) WriteError(id, "에디터가 빈 응답을 돌려주었습니다");
            continue; // 알림 → 응답 없음
        }
        resp += "\n";
        std::fwrite(resp.data(), 1, resp.size(), stdout);
        std::fflush(stdout);
    }
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
