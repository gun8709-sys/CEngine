#pragma once
#include <SDL3/SDL.h>
#include <memory>
#include <string>
#include <vector>

#include "GlobalInput.h"
#include "IApp.h"
#include "PipApp.h"

namespace ce::game {

// 트레이 모드: 창 없이 작업 표시줄 알림 영역에 아이콘으로만 상주하면서, 코드에서 등록한 전역 입력에 반응한다.
//   기본 바인딩 — Ctrl 을 누른 채 마우스 왼쪽+오른쪽 버튼을 함께 누르고 끈 뒤 떼면, 뗀 지점을 중심으로 PIP 창을 연다.
//                 (PIP 가 이미 떠 있으면 그 지점으로 옮긴다. 화면 밖으로 넘어가면 화면 안으로 밀어 넣는다)
//   트레이 아이콘 메뉴 — PIP 열기(화면 가운데) / PIP 닫기 / 종료
//   PIP 창에서 Esc·닫기(X) 버튼 → PIP 만 닫고 트레이로 돌아간다 / 최소화(_) 버튼 → PIP 를 숨김 (다시 열면 그대로 복귀)
// 바인딩 추가는 Init() 안의 BindDefaultInputs() 에서 m_input.BindMouseChord(...) 로 한다.
class TrayApp final : public IApp
{
public:
    bool Init(int argc, char** argv) override;
    SDL_AppResult HandleEvent(const SDL_Event& event) override;
    SDL_AppResult Tick() override;
    void Shutdown() override;

    void OpenPipAt(int screenX, int screenY); // 다음 Tick 에서 실행 (이벤트 처리 도중 창·GPU 생성을 피함)
    void OpenPipAtScreenCenter();
    void ClosePip();
    void Quit() { m_quit = true; }

private:
    void BindDefaultInputs();
    bool CreateTrayIcon();

    GlobalInput              m_input;
    SDL_Tray*                m_tray = nullptr;
    SDL_Surface*             m_icon = nullptr;
    std::unique_ptr<PipApp>  m_pip;
    std::vector<std::string> m_pipArgs; // PIP 에 넘길 실행 인자 (--lock-size 등)
    bool                     m_quit = false;
    bool                     m_closePip = false;
    bool                     m_hasOpenRequest = false;
    int                      m_openAt[2] = {};
};

} // namespace ce::game
