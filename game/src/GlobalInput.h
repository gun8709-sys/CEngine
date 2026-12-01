#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace ce::game {

// 다른 프로그램이 포커스를 가진 상태에서도(트레이 상주 중) 받는 전역 입력.
// 저수준 마우스 훅(WH_MOUSE_LL)을 전용 스레드에서 돌려 시스템 전체 마우스가 메인 루프 속도에 묶이지 않게 하고,
// 인식한 제스처는 SDL 사용자 이벤트로 메인 스레드에 넘겨 Dispatch() 에서 콜백을 부른다. 현재 Windows 전용.
//
// 마우스 코드(chord): 지정한 조합 키를 누른 채 지정한 마우스 버튼들을 모두 누르면 시작,
// 그대로 끌다가 그 버튼 중 하나라도 떼면 끝나며 콜백이 불린다.
// 제스처에 쓰인 버튼 입력은 다른 프로그램에 하나도 전달하지 않는다 (바탕화면 선택 사각형·우클릭 메뉴 방지).
// 이를 위해 조합 키를 누른 채 첫 버튼을 누르면 그 입력을 잠깐 보류하고, 두 번째 버튼이 오지 않은 채
// kPendingMs 가 지나거나 커서가 kPendingMovePx 넘게 움직이거나 버튼을 떼면 보류한 입력을 그대로 다시 보낸다
// (Ctrl+클릭·Ctrl+끌기 같은 원래 동작은 유지된다).
class GlobalInput
{
public:
    enum : uint32_t { kModCtrl = 1, kModShift = 2, kModAlt = 4, kModWin = 8 };
    enum : uint32_t { kMouseLeft = 1, kMouseRight = 2, kMouseMiddle = 4, kMouseX1 = 8, kMouseX2 = 16 };

    struct MouseChord
    {
        int startX = 0, startY = 0; // 제스처 시작 커서 (화면 물리 px)
        int endX = 0, endY = 0;     // 버튼을 뗀 순간의 커서
    };
    using ChordCallback = std::function<void(const MouseChord&)>;

    ~GlobalInput() { Stop(); }

    // Start() 전에 등록한다. mods = kMod* 조합, buttons = kMouse* 조합(2개 이상 권장)
    void BindMouseChord(uint32_t mods, uint32_t buttons, ChordCallback callback);

    bool Start();
    void Stop();

    // 메인 스레드 이벤트 처리에서 호출. 이 클래스의 이벤트면 콜백을 부르고 true
    bool Dispatch(const SDL_Event& event);

private:
    struct Binding
    {
        uint32_t      mods = 0;
        uint32_t      buttons = 0;
        ChordCallback callback;
    };

public: // 훅 스레드(cpp 내부)에서 호출
    bool OnMouse(uint32_t message, uint32_t mouseData, int x, int y); // true = 입력 삼킴
    void FlushPending(bool withRelease);                              // 보류한 누름(+뗌)을 다시 보낸다
    void OnTimer();

private:
    void            Reconcile(uint32_t bit); // 놓친 뗌으로 꼬인 상태를 실제 버튼 상태·경과 시간으로 바로잡는다 (누름 직전)
    static uint32_t PhysicalButtons();       // GetAsyncKeyState 로 읽은 논리 버튼(kMouse*) 상태

    std::vector<Binding> m_bindings;
    std::thread          m_thread;
    uint32_t             m_threadId = 0;
    Uint32               m_eventType = 0;

    // 훅 스레드 전용 상태
    uint32_t             m_down = 0;      // 지금 눌린 버튼
    int                  m_active = -1;   // 진행 중인 바인딩 인덱스
    uint64_t             m_activeTick = 0; // 제스처 시작 시각 (GetTickCount64)
    bool                 m_fired = false;
    uint32_t             m_swallowed = 0; // 누름을 삼켜서 뗌도 삼켜야 하는 버튼
    int                  m_startX = 0, m_startY = 0;
    uint32_t             m_pending = 0;   // 보류 중인 첫 버튼 (0 = 없음)
    uint64_t             m_pendingTick = 0;
    int                  m_pendingX = 0, m_pendingY = 0;
    uintptr_t            m_timer = 0;
    uint32_t             m_injectQueued = 0; // 다시 보낼 누름이 아직 훅 스레드 큐에 있는 버튼 (진짜 뗌이 앞지르지 않게)
};

} // namespace ce::game
