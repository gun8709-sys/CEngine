#pragma once
#include <SDL3/SDL.h>
#include <memory>
#include <string>
#include <vector>

#include "GlobalInput.h"
#include "ce/GlobalHotkeys.h"
#include "IApp.h"
#include "PipApp.h"

namespace ce::game {

// 트레이 모드: 창 없이 작업 표시줄 알림 영역에 아이콘으로만 상주하면서, 코드에서 등록한 전역 입력에 반응한다.
//   기본 바인딩 — Ctrl 을 누른 채 마우스 왼쪽+오른쪽 버튼을 함께 누르고 끈 뒤 떼면, 뗀 지점을 중심으로 PIP 창을 연다.
//                 (PIP 가 이미 떠 있으면 그 지점으로 옮긴다. 화면 밖으로 넘어가면 화면 안으로 밀어 넣는다)
//   트레이 아이콘 메뉴 — PIP 열기(화면 가운데) / PIP 닫기 / 종료
//   PIP 창에서 Esc·닫기(X) 버튼·Alt+F4 → PIP 만 닫고 트레이로 돌아간다 / 최소화(_) 버튼 → PIP 를 숨김 (다시 열면 그대로 복귀)
//   키보드 단축키(전역) — Ctrl+Alt+P: PIP 보이기/숨기기, Ctrl+Alt+F9: PIP 화면 녹화 시작/정지 (개발용)
// PIP 는 보일 때 키보드 포커스를 가져가지 않는다 (다른 앱에서 치던 키가 그대로 유지). 클릭하면 활성화되어 Esc 등을 받는다.
// 트레이에 숨어 있는 동안(PIP 가 안 보임)은 게임이 화면에 없으므로 아래에 등록한 전역 입력 외에는 어떤 조작도 받지 않는다
// (게임 키 입력·UI 클릭 없음, 월드도 멈춤). PIP 가 보이면 PIP 의 UI 는 클릭할 수 있다.
// PIP 가 안 보이는 동안은 메인 루프가 이벤트 대기로 잠든다 (전역 입력·단축키·트레이 메뉴가 깨움). 프로세스는 하나만 뜬다.
// 바인딩 추가는 Init() 안의 BindDefaultInputs() 에서 m_input.BindMouseChord(...)(마우스) /
// m_hotkeys.Bind("Ctrl+Alt+키", ...)(키보드) 로 한다.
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
    void TogglePipVisible();
    void TogglePipRecording();
    void Quit();

private:
    void BindDefaultInputs();
    bool CreateTrayIcon();
    void ReleaseTrayHooks(); // CreateTrayIcon 이 건 트레이 창 가로채기·크래시 필터 해제
    void StripRecordArgs();  // 처음 PIP 를 연 뒤 m_pipArgs 에서 --record 를 뺀다
    void Wake();           // 이벤트 대기 중인 메인 루프를 깨워 다음 Tick 을 돌린다 (트레이 메뉴 콜백용)
    bool PipVisible() const;
    void UpdateIdleWait(); // PIP 가 안 보이면 SDL_HINT_MAIN_CALLBACK_RATE=waitevent, 보이면 매 프레임

    GlobalInput              m_input;
    ce::GlobalHotkeys        m_hotkeys;
    SDL_Tray*                m_tray = nullptr;
    SDL_Surface*             m_icon = nullptr;
    SDL_Window*              m_wakeWindow = nullptr; // 이벤트 대기용 숨김 창 (SDL 창이 없으면 대기가 폴링이 됨)
    Uint32                   m_wakeEvent = 0;
    bool                     m_idleWaiting = false;
    void*                    m_instanceMutex = nullptr; // 중복 실행 방지 (HANDLE)
    std::unique_ptr<PipApp>  m_pip;
    std::vector<std::string> m_pipArgs; // PIP 에 넘길 실행 인자 (--lock-size 등)
    bool                     m_quit = false;
    bool                     m_closePip = false;
    bool                     m_hasOpenRequest = false;
    int                      m_openAt[2] = {};
};

} // namespace ce::game
