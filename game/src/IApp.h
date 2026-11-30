#pragma once
#include <SDL3/SDL.h>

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
};

} // namespace ce::game
