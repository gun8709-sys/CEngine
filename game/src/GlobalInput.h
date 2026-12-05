#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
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
// (Ctrl+클릭·Ctrl+끌기 같은 원래 동작은 유지된다). 버튼이 하나인 조합(예: Ctrl+우)은 누름을 보류했다가 커서가 kPendingMovePx 넘게 움직이면 시작하고, 그 전에 떼면 보통 클릭으로 돌려준다.
// 클릭 방식(fireOnPress)으로 등록한 조합은 조합이 완성되는 순간(누름) 바로 끝 콜백을 부른다 — 위치·시각 = 누른 순간, 뗌은 삼키기만 한다.
// 이때 버튼 하나짜리 조합은 보류 없이 누름을 바로 삼키므로 그 조합의 평소 클릭(Ctrl+클릭 등)은 다른 프로그램에 가지 않는다.
// 조합 키에 Alt·Win 이 있으면 제스처 시작 때 빈 키(0xE8)를 한 번 넣어 그 키를 뗄 때 메뉴·시작 메뉴가 열리지 않게 한다.
class GlobalInput
{
public:
    enum : uint32_t { kModCtrl = 1, kModShift = 2, kModAlt = 4, kModWin = 8 };
    enum : uint32_t { kMouseLeft = 1, kMouseRight = 2, kMouseMiddle = 4, kMouseX1 = 8, kMouseX2 = 16 };

    // 제스처 중 커서 궤적의 한 점 (WM_MOUSEMOVE 마다 기록, 시작점·뗀 지점 포함)
    struct PathPoint
    {
        int      x = 0, y = 0; // 화면 물리 px
        uint32_t tMs = 0;      // 제스처 시작 기준 경과 시간 (ms)
    };
    static constexpr size_t kMaxPathPoints = 2000; // 넘치면 한 칸 건너 솎아 낸다 (모양·마지막 구간은 유지)

    struct MouseChord
    {
        int startX = 0, startY = 0; // 제스처 시작 커서 (화면 물리 px)
        int endX = 0, endY = 0;     // 버튼을 뗀 순간의 커서
        uint64_t beginTicksNs = 0;   // 조합이 완성된 순간 (SDL_GetTicksNS 시계, 훅 스레드에서 잼)
        uint64_t releaseTicksNs = 0; // 버튼을 뗀 순간 (같은 시계). 0 이면 호출한 쪽이 지금 시각으로 채운다 (가짜 입력)
        std::vector<PathPoint> path; // 시작~끝 커서 궤적 (시간 순, 최대 kMaxPathPoints). 훅 스레드가 모아 이벤트와 함께 넘긴다
    };
    using ChordCallback = std::function<void(const MouseChord&)>;
    using BeginCallback = std::function<void(int x, int y)>; // 조합이 완성된 순간 (메인 스레드). 누른 채 조준·낚싯대 표시용
    using CancelCallback = std::function<void()>;              // 조합이 시작됐지만 뗌 없이 끝났다 (놓친 뗌으로 상태 초기화·Stop). 메인 스레드

    ~GlobalInput() { Stop(); }

    // Start() 전에 등록한다. mods = kMod* 조합, buttons = kMouse* 조합.
    // 버튼이 하나뿐이면 조합 키가 눌린 채 그 버튼을 누르고 움직이면 시작한다 (mods 가 0 이면 모든 클릭을 가로채므로 등록을 거부).
    // onBegin 이 있으면 조합이 시작될 때(버튼을 누르고 있는 동안) 한 번 불린다. fireOnPress = 클릭 방식 (위 설명)
    bool BindMouseChord(uint32_t mods, uint32_t buttons, ChordCallback callback, BeginCallback onBegin = nullptr, CancelCallback onCancel = nullptr,
                        bool fireOnPress = false);
    void ClearBindings(); // Stop() 뒤에만 (단축키 다시 걸기)

    bool Start();
    void Stop(); // 아직 처리 안 된 이벤트를 마저 처리하고, 끝나지 못한 제스처는 취소로 알린다 (메인 스레드)
    bool IsRunning() const { return m_thread.joinable(); }

    // 메인 스레드 이벤트 처리에서 호출. 이 클래스의 이벤트면 콜백을 부르고 true
    bool Dispatch(const SDL_Event& event);

private:
    struct Binding
    {
        uint32_t      mods = 0;
        uint32_t      buttons = 0;
        ChordCallback callback;
        BeginCallback onBegin;
        CancelCallback onCancel;
        bool          fireOnPress = false;
    };

public: // 훅 스레드(cpp 내부)에서 호출
    bool OnMouse(uint32_t message, uint32_t mouseData, int x, int y); // true = 입력 삼킴
    void FlushPending(bool withRelease);                              // 보류한 누름(+뗌)을 다시 보낸다
    void OnTimer();
    void AddPathPoint(int x, int y, uint64_t nowNs, bool last = false); // 제스처 궤적에 한 점 추가 (가득 차면 솎아 냄). last = 뗀 지점이라 반드시 남김. 이미 끝난(fired) 제스처에는 더하지 않는다

private:
    static constexpr int kBeginFlag = 0x10000; // 이벤트 code 에 이 비트가 있으면 "조합 시작" 알림
    static constexpr int kCancelFlag = 0x20000; // 이 비트가 있으면 "조합 취소" 알림
    void            EmitCancel();            // 시작한 채 끝나지 못한 제스처를 취소로 알린다 (훅 스레드)
    void            BeginGesture(size_t index, int x, int y, uint32_t swallowed); // 조합 완성: 제스처 시작 (훅 스레드)
    void            FireGesture(int x, int y, uint64_t nowNs); // 제스처 끝: 궤적을 넘기고 끝 이벤트 (훅 스레드)
    void            Reconcile(uint32_t bit); // 놓친 뗌으로 꼬인 상태를 실제 버튼 상태·경과 시간으로 바로잡는다 (누름 직전)
    static uint32_t PhysicalButtons();       // GetAsyncKeyState 로 읽은 논리 버튼(kMouse*) 상태

    std::vector<Binding> m_bindings;
    std::thread          m_thread;
    uint32_t             m_threadId = 0;
    Uint32               m_eventType = 0;

    // 훅 스레드 전용 상태
    uint32_t             m_down = 0;      // 지금 눌린 버튼
    int                  m_active = -1;   // 진행 중인 바인딩 인덱스
    uint64_t             m_activeTick = 0; // 제스처 시작 시각 (SDL_GetTicksNS)
    std::vector<PathPoint> m_path;        // 진행 중인 제스처의 커서 궤적
    bool                 m_fired = false;
    uint32_t             m_swallowed = 0; // 누름을 삼켜서 뗌도 삼켜야 하는 버튼
    int                  m_startX = 0, m_startY = 0;
    uint32_t             m_pending = 0;   // 보류 중인 첫 버튼 (0 = 없음)
    int                  m_pendingSingle = -1; // 보류 중인 것이 버튼 하나짜리 조합의 누름이면 그 바인딩 (움직이면 확정, 시간 제한 없음)
    uint64_t             m_pendingTick = 0;
    int                  m_pendingX = 0, m_pendingY = 0;
    uintptr_t            m_timer = 0;
    // 끝난 제스처의 궤적을 메인 스레드로 넘기는 대기열 (끝 이벤트 하나당 하나, 순서대로)
    std::mutex                          m_doneMutex;
    struct Done
    {
        std::vector<PathPoint> path;
        uint64_t               beginNs = 0, releaseNs = 0;
    };
    std::deque<Done>                    m_doneQueue;
    uint32_t             m_injectQueued = 0; // 다시 보낼 누름이 아직 훅 스레드 큐에 있는 버튼 (진짜 뗌이 앞지르지 않게)
};

} // namespace ce::game
