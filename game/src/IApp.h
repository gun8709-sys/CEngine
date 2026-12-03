#pragma once
#include <SDL3/SDL.h>
#if CE_WITH_DEV_TOOLS
#include <string>
#endif

namespace ce {
class World;
}

namespace ce::game {

// 게임 실행 파일 안의 실행 모드 공통 인터페이스 (일반 창 게임 / PIP 오버레이)
class IApp
{
public:
    virtual ~IApp() = default;
    virtual bool Init(int argc, char** argv) = 0;
    virtual SDL_AppResult HandleEvent(const SDL_Event& event) = 0;
    virtual SDL_AppResult Tick() = 0;
    virtual void Shutdown() = 0;

#if CE_WITH_DEV_TOOLS
    // 개발 도구(게임 MCP, GameDevServer)용 — Shipping 빌드에는 없다
    virtual World*      DevWorld() { return nullptr; }       // 씬 조회 (없는 모드면 nullptr)
    virtual SDL_Window* DevWindow() { return nullptr; }
    virtual bool        DevCapture(const std::string&) { return false; } // 지금 화면을 PNG 로
    // composite=true 면 같은 순간의 바탕화면 캡처 위에 오버레이를 겹쳐 담는다 (바탕화면이 비치는 오버레이 모드용). 기본은 DevCapture
    virtual bool        DevCaptureEx(const std::string& pngPath, bool /*composite*/) { return DevCapture(pngPath); }
#endif
};

} // namespace ce::game
