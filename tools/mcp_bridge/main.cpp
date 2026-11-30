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

bool Post(const std::string& body, std::string& response, std::string& error)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        error = "socket 실패";
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(g_port));
    inet_pton(AF_INET, g_host.c_str(), &addr.sin_addr);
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
    return true;
}

std::string ExtractId(const std::string& msg)
{
    const size_t p = msg.find("\"id\"");
    if (p == std::string::npos) return "null";
    size_t s = msg.find(':', p) + 1;
    while (s < msg.size() && (msg[s] == ' ')) ++s;
    size_t e = s;
    if (msg[s] == '"') e = msg.find('"', s + 1) + 1;
    else while (e < msg.size() && msg[e] != ',' && msg[e] != '}') ++e;
    return msg.substr(s, e - s);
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
        std::string resp, err;
        if (!Post(line, resp, err)) {
            if (line.find("\"id\"") != std::string::npos) {
                std::string out = "{\"jsonrpc\":\"2.0\",\"id\":" + ExtractId(line) + ",\"error\":{\"code\":-32000,\"message\":\"" + err + "\"}}\n";
                std::fwrite(out.data(), 1, out.size(), stdout);
                std::fflush(stdout);
            }
            continue;
        }
        if (resp.empty()) continue; // 알림 → 응답 없음
        resp += "\n";
        std::fwrite(resp.data(), 1, resp.size(), stdout);
        std::fflush(stdout);
    }
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
