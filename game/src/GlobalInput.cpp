#include "GlobalInput.h"
#include "ce/Log.h"
#include <algorithm>
#include <cstdlib>
#include <future>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace ce::game {

namespace {
#ifdef _WIN32
GlobalInput* g_instance = nullptr; // 훅 프로시저는 사용자 데이터를 받지 못하므로 하나만 허용

constexpr UINT      kPendingMs = 250;      // 첫 버튼 뒤 두 번째 버튼을 기다리는 시간
constexpr uint64_t  kGestureStaleMs = 15000; // 제스처가 이보다 오래 이어진 채 새 누름이 오면 뗌을 놓친 것으로 본다
constexpr int       kPendingMovePx = 8;    // 기다리는 동안 이만큼 넘게 움직이면 보통 끌기로 본다
constexpr ULONG_PTR kReplayTag = 0xCE1A7E; // 다시 보낸 입력 표시 (훅이 자기 입력을 다시 잡지 않게)

LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && g_instance) {
        const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (m->dwExtraInfo != kReplayTag &&
            g_instance->OnMouse(static_cast<uint32_t>(wParam), m->mouseData, m->pt.x, m->pt.y))
            return 1;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

constexpr UINT kInjectMsg = WM_APP + 1;
constexpr UINT kMaskMsg = WM_APP + 2; // 메뉴 가림 키 입력 요청

// Alt·Win 을 누른 채 한 클릭을 삼키면, 그 키를 뗄 때 앱은 사이에 아무 입력도 못 본 채 Alt(Win) 단독 누름으로 여겨
// 메뉴 표시줄(시작 메뉴)을 연다. 할당 안 된 가상 키(0xE8)를 한 번 눌렀다 떼어 단독 누름이 아니게 만든다
void SendMaskKey()
{
    INPUT in[2]{};
    for (int i = 0; i < 2; ++i) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = 0xE8;
        in[i].ki.dwExtraInfo = kReplayTag;
    }
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

// 보류했던 버튼 입력을 다시 보낸다. at 이 있으면 그 지점에서 누른 것으로 보내고 커서는 지금 위치로 되돌린다
// (Ctrl+끌기 등이 처음 누른 곳에서 시작하도록)
void InjectButton(uint32_t bit, bool down, const POINT* at)
{
    INPUT in[3]{};
    for (INPUT& i : in) {
        i.type = INPUT_MOUSE;
        i.mi.dwExtraInfo = kReplayTag;
    }
    INPUT& btn = in[at ? 1 : 0];
    switch (bit) {
    case GlobalInput::kMouseLeft: btn.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    case GlobalInput::kMouseRight: btn.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
    case GlobalInput::kMouseMiddle: btn.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
    default:
        btn.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        btn.mi.mouseData = bit == GlobalInput::kMouseX1 ? XBUTTON1 : XBUTTON2;
        break;
    }
    if (!at) {
        SendInput(1, in, sizeof(INPUT));
        return;
    }
    POINT now{};
    GetCursorPos(&now);
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = std::max(GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1, 1), vh = std::max(GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1, 1);
    auto moveTo = [&](INPUT& i, POINT p) {
        i.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        i.mi.dx = static_cast<LONG>((static_cast<int64_t>(p.x - vx) * 65535 + vw / 2) / vw);
        i.mi.dy = static_cast<LONG>((static_cast<int64_t>(p.y - vy) * 65535 + vh / 2) / vh);
    };
    moveTo(in[0], *at);
    moveTo(in[2], now);
    SendInput(3, in, sizeof(INPUT));
}

// 훅 콜백 안에서 SendInput 을 부르면 입력이 사라지거나 순서가 꼬이므로, 훅 스레드 메시지 루프에서 보내도록 미룬다
// (훅 스레드에서만 호출. 같은 큐라 넣은 순서대로 나간다). lParam: bit0 누름, bit1 좌표 있음, x·y 는 16비트씩
void QueueInject(uint32_t bit, bool down, const POINT* at = nullptr)
{
    uint64_t l = (down ? 1u : 0u) | (at ? 2u : 0u);
    if (at) l |= (static_cast<uint64_t>(static_cast<uint16_t>(at->x)) << 16) | (static_cast<uint64_t>(static_cast<uint16_t>(at->y)) << 32);
    PostThreadMessageW(GetCurrentThreadId(), kInjectMsg, bit, static_cast<LPARAM>(l));
}

void HandleInjectMessage(const MSG& msg)
{
    const auto l = static_cast<uint64_t>(msg.lParam);
    POINT at{ static_cast<int16_t>(static_cast<uint16_t>(l >> 16)), static_cast<int16_t>(static_cast<uint16_t>(l >> 32)) };
    InjectButton(static_cast<uint32_t>(msg.wParam), (l & 1) != 0, (l & 2) ? &at : nullptr);
}

bool ModsHeld(uint32_t mods)
{
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    if ((mods & GlobalInput::kModCtrl) && !held(VK_CONTROL)) return false;
    if ((mods & GlobalInput::kModShift) && !held(VK_SHIFT)) return false;
    if ((mods & GlobalInput::kModAlt) && !held(VK_MENU)) return false;
    if ((mods & GlobalInput::kModWin) && !held(VK_LWIN) && !held(VK_RWIN)) return false;
    return true;
}

// 좌표 두 개를 SDL 사용자 이벤트 포인터 칸에 담는다 (힙 할당 없이)
void* PackPoint(int x, int y)
{
    const uint64_t v = (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(v));
}
void UnpackPoint(const void* p, int& x, int& y)
{
    const uint64_t v = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p));
    x = static_cast<int32_t>(static_cast<uint32_t>(v >> 32));
    y = static_cast<int32_t>(static_cast<uint32_t>(v));
}
#endif
} // namespace

bool GlobalInput::BindMouseChord(uint32_t mods, uint32_t buttons, ChordCallback callback, BeginCallback onBegin, CancelCallback onCancel, bool fireOnPress)
{
    if (m_thread.joinable()) {
        CE_LOGE(Input, "GlobalInput: Start() 이후에는 바인딩을 추가할 수 없습니다");
        return false;
    }
    const bool single = buttons && (buttons & (buttons - 1)) == 0;
    if (!buttons || (single && !mods)) {
        CE_LOGE(Input, "GlobalInput: 버튼이 없거나, 조합 키 없이 버튼 하나만 지정했습니다 (mods=%u buttons=%u)", mods, buttons);
        return false;
    }
    m_bindings.push_back({ mods, buttons, std::move(callback), std::move(onBegin), std::move(onCancel), fireOnPress });
    return true;
}

void GlobalInput::ClearBindings()
{
    if (m_thread.joinable()) {
        CE_LOGE(Input, "GlobalInput: 실행 중에는 바인딩을 지울 수 없습니다 (Stop 먼저)");
        return;
    }
    m_bindings.clear();
}

void GlobalInput::FireGesture(int x, int y, uint64_t nowNs)
{
#ifdef _WIN32
    AddPathPoint(x, y, nowNs, true); // 끝 지점을 마지막 점으로
    m_fired = true;                  // 이후 움직임은 궤적에 더하지 않는다
    {
        std::lock_guard<std::mutex> lock(m_doneMutex);
        m_doneQueue.push_back({ std::move(m_path), m_activeTick, nowNs });
    }
    m_path = {};
    SDL_Event ev{};
    ev.type = m_eventType;
    ev.user.code = m_active;
    ev.user.data1 = PackPoint(m_startX, m_startY);
    ev.user.data2 = PackPoint(x, y);
    if (!SDL_PushEvent(&ev)) { // 이벤트를 못 넣었으면 대기열에도 남기지 않는다 (끝 이벤트와 1:1)
        std::lock_guard<std::mutex> lock(m_doneMutex);
        m_doneQueue.pop_back();
    }
#else
    (void)x; (void)y; (void)nowNs;
#endif
}

void GlobalInput::BeginGesture(size_t i, int x, int y, uint32_t swallowed)
{
#ifdef _WIN32
    m_active = static_cast<int>(i);
    m_activeTick = SDL_GetTicksNS();
    m_fired = false;
    m_swallowed = swallowed;
    m_startX = x;
    m_startY = y;
    m_path.clear();
    m_path.push_back({ m_startX, m_startY, 0 });
    m_pending = 0;
    m_pendingSingle = -1;
    if (m_timer) KillTimer(nullptr, m_timer);
    m_timer = 0;
    if (m_bindings[i].mods & (kModAlt | kModWin)) PostThreadMessageW(GetCurrentThreadId(), kMaskMsg, 0, 0); // Alt·Win 뗌이 메뉴·시작 메뉴를 열지 않게
    if (m_bindings[i].onBegin) { // 시작 알림: 메인 스레드에서 콜백 (code 의 kBeginFlag 로 구분)
        SDL_Event ev{};
        ev.type = m_eventType;
        ev.user.code = static_cast<Sint32>(i) | kBeginFlag;
        ev.user.data1 = PackPoint(m_startX, m_startY);
        SDL_PushEvent(&ev);
    }
#else
    (void)i; (void)x; (void)y; (void)swallowed;
#endif
}

void GlobalInput::EmitCancel()
{
#ifdef _WIN32
    // 시작 알림을 보냈고(onBegin 이 있으면) 아직 끝 이벤트를 보내지 않은 제스처만 취소로 알린다
    if (m_active < 0 || m_fired) return;
    const Binding& b = m_bindings[static_cast<size_t>(m_active)];
    if (!b.onCancel) return;
    SDL_Event ev{};
    ev.type = m_eventType;
    ev.user.code = m_active | kCancelFlag;
    SDL_PushEvent(&ev);
#endif
}

bool GlobalInput::Start()
{
#ifdef _WIN32
    if (m_thread.joinable()) return true;
    if (g_instance) {
        CE_LOGE(Input, "GlobalInput 은 프로세스에 하나만 둘 수 있습니다");
        return false;
    }
    m_eventType = SDL_RegisterEvents(1);
    if (!m_eventType) {
        CE_LOGE(Input, "SDL_RegisterEvents 실패: %s", SDL_GetError());
        return false;
    }
    g_instance = this;
    // 이전 실행(Stop 후 재시작)에서 남은 훅 상태를 모두 지운다 (훅 스레드가 아직 없으므로 경합 없음)
    m_injectQueued = 0;
    m_down = 0;
    m_active = -1;
    m_fired = false;
    m_swallowed = 0;
    m_pending = 0;
    m_pendingTick = 0;
    m_pendingSingle = -1;
    m_timer = 0; // 죽은 스레드의 타이머 ID 는 의미 없다
    m_activeTick = 0;
    m_path.clear();
    {
        std::lock_guard<std::mutex> lock(m_doneMutex);
        m_doneQueue.clear();
    }
    std::promise<bool> ready;
    std::future<bool> result = ready.get_future();
    DWORD hookError = 0; // 훅 스레드의 GetLastError (promise 가 넘겨주는 순간 이전에 쓰므로 메인에서 읽어도 안전)
    m_thread = std::thread([this, ready = std::move(ready), &hookError]() mutable { // promise 는 스레드가 소유 (set_value 도중 Start 가 끝나며 파괴되는 경합 방지)
        m_threadId = GetCurrentThreadId();
        HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, GetModuleHandleW(nullptr), 0);
        if (!hook) hookError = GetLastError();
        ready.set_value(hook != nullptr);
        if (!hook) return;
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) { // 저수준 훅은 이 스레드의 메시지 대기 중에 불린다
            if (msg.message == WM_TIMER && !msg.hwnd) {
                OnTimer();
                continue;
            }
            if (msg.message == kMaskMsg && !msg.hwnd) {
                SendMaskKey();
                continue;
            }
            if (msg.message == kInjectMsg && !msg.hwnd) {
                HandleInjectMessage(msg);
                if (static_cast<uint64_t>(msg.lParam) & 1) m_injectQueued &= ~static_cast<uint32_t>(msg.wParam); // 누름을 실제로 보냄
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // 훅을 먼저 내린다. 메시지 펌프가 멈춘 채 훅이 남아 있으면 아래 SendInput 이 그 훅을 거치느라
        // 시스템 입력이 훅 시간 제한만큼 멈춘다
        UnhookWindowsHookEx(hook);
        // WM_QUIT 뒤에 남은 재전송(특히 삼킨 진짜 뗌 대신 보낼 뗌)을 마저 보낸다 — 안 그러면 대상 앱에 버튼이 눌린 채 남는다
        while (PeekMessageW(&msg, nullptr, kInjectMsg, kInjectMsg, PM_REMOVE))
            if (!msg.hwnd) HandleInjectMessage(msg);
        if (m_pending) { // 보류 중에 끝나면 눌린 버튼을 처음 누른 위치로 돌려준다 (FlushPending 과 같게)
            const POINT at{ m_pendingX, m_pendingY };
            InjectButton(m_pending, true, &at);
        }
    });
    if (!result.get()) {
        m_thread.join();
        g_instance = nullptr;
        CE_LOGE(Input, "전역 마우스 훅 설치 실패 (%lu)", hookError);
        return false;
    }
    CE_LOGI(Input, "전역 입력 시작 (마우스 코드 %zu개)", m_bindings.size());
    return true;
#else
    CE_LOGE(Input, "전역 입력은 아직 Windows 전용입니다");
    return false;
#endif
}

void GlobalInput::Stop()
{
#ifdef _WIN32
    if (!m_thread.joinable()) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
    g_instance = nullptr;
    // 훅 스레드가 넣었지만 메인이 아직 처리하지 못한 이벤트(시작·끝·취소)를 지금 처리한다. 다시 Start 하면 새 이벤트 타입을 받아
    // 옛 이벤트는 무시되므로, 여기서 처리하지 않으면 "시작은 받았는데 끝·취소를 못 받은" 제스처가 앱에 남는다
    if (m_eventType) {
        SDL_Event ev;
        while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, m_eventType, m_eventType) > 0) Dispatch(ev);
    }
    // 시작만 하고 끝나지 못한 제스처는 취소로 알린다 (스레드가 끝났으니 경합 없음. 이벤트 큐는 더 안 돌 수 있어 직접 부른다)
    if (m_active >= 0 && !m_fired) {
        const size_t index = static_cast<size_t>(m_active);
        m_active = -1;
        if (index < m_bindings.size() && m_bindings[index].onCancel) m_bindings[index].onCancel();
    }
#endif
}

bool GlobalInput::OnMouse(uint32_t message, uint32_t mouseData, int x, int y)
{
#ifdef _WIN32
    uint32_t bit = 0;
    bool down = false;
    switch (message) {
    case WM_LBUTTONDOWN: bit = kMouseLeft; down = true; break;
    case WM_LBUTTONUP: bit = kMouseLeft; break;
    case WM_RBUTTONDOWN: bit = kMouseRight; down = true; break;
    case WM_RBUTTONUP: bit = kMouseRight; break;
    case WM_MBUTTONDOWN: bit = kMouseMiddle; down = true; break;
    case WM_MBUTTONUP: bit = kMouseMiddle; break;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP:
        bit = HIWORD(mouseData) == XBUTTON1 ? kMouseX1 : kMouseX2;
        down = message == WM_XBUTTONDOWN;
        break;
    default:
        break; // 이동·휠
    }

    if (!bit) { // 이동·휠은 그대로 통과 (이동을 막으면 커서가 멈춘다)
        if (message == WM_MOUSEMOVE && m_active >= 0 && !m_fired) AddPathPoint(x, y, SDL_GetTicksNS()); // 제스처 중(뗌 전)이면 궤적에 기록
        if (m_pending && (std::abs(x - m_pendingX) > kPendingMovePx || std::abs(y - m_pendingY) > kPendingMovePx)) {
            if (m_pendingSingle >= 0) { // 버튼 하나짜리 조합: 움직이기 시작하면 제스처로 확정 (누른 자리부터)
                BeginGesture(static_cast<size_t>(m_pendingSingle), m_pendingX, m_pendingY, m_pending);
                AddPathPoint(x, y, SDL_GetTicksNS());
            } else {
                FlushPending(false); // 한 버튼으로 끄는 중 → 원래 동작(Ctrl+끌기 등)으로 돌려준다
            }
        }
        return false;
    }

    if (down) {
        Reconcile(bit);
        m_down |= bit;
        if (m_active >= 0) { // 제스처 중 추가로 누른 버튼도 삼킨다
            m_swallowed |= bit;
            return true;
        }
        if (m_pending) {
            for (size_t i = 0; i < m_bindings.size(); ++i) {
                const Binding& b = m_bindings[i];
                if ((b.buttons & bit) && (b.buttons & m_pending) && (m_down & b.buttons) == b.buttons && ModsHeld(b.mods)) {
                    // 조합 완성: 보류분과 이 입력 모두 삼킨 채 시작 (클릭 방식이면 이 순간 바로 끝낸다 — 누른 순간의 위치·시각)
                    BeginGesture(i, m_pendingX, m_pendingY, m_pending | bit);
                    if (b.fireOnPress) FireGesture(m_pendingX, m_pendingY, m_activeTick);
                    return true;
                }
            }
            // 다른 조합이면 보류분을 먼저, 이 입력을 이어서 보내 순서를 지킨다
            FlushPending(false);
            QueueInject(bit, true);
            m_injectQueued |= bit;
            return true;
        }
        for (size_t i = 0; i < m_bindings.size(); ++i) {
            const Binding& b = m_bindings[i];
            // 클릭 방식 + 버튼 하나짜리 조합: 누르는 순간 삼키고 바로 끝낸다 (뗌도 삼킨다). 그 조합의 평소 클릭은 전달되지 않는다
            if (b.fireOnPress && b.buttons == bit && ModsHeld(b.mods)) {
                BeginGesture(i, x, y, bit);
                FireGesture(x, y, m_activeTick);
                return true;
            }
            // 버튼 하나짜리 조합 + 조합 키 → 보류. 움직이면(kPendingMovePx) 제스처로 확정, 그 전에 떼면 보통 클릭으로 돌려준다
            // (휘두르기는 어차피 크게 움직이므로 손실이 없고, Ctrl+클릭 같은 평소 동작은 살아 있다). 시간 제한은 두지 않는다 (조준하며 멈춰 있을 수 있음)
            if (b.buttons == bit && ModsHeld(b.mods)) {
                m_pending = bit;
                m_pendingSingle = static_cast<int>(i);
                m_pendingTick = GetTickCount64();
                m_pendingX = x;
                m_pendingY = y;
                return true;
            }
        }
        for (const Binding& b : m_bindings) {
            // 조합의 첫 버튼 (이 버튼 말고는 조합 버튼이 안 눌림) + 조합 키 → 보류
            if ((b.buttons & bit) && (b.buttons & ~bit) && (m_down & b.buttons) == bit && ModsHeld(b.mods)) {
                m_pending = bit;
                m_pendingTick = GetTickCount64();
                m_pendingX = x;
                m_pendingY = y;
                m_timer = SetTimer(nullptr, 0, kPendingMs, nullptr);
                return true;
            }
        }
        return false;
    }

    m_down &= ~bit;
    if (m_pending == bit) { // 두 번째 버튼 없이 뗌 → 보통 클릭으로 돌려준다
        FlushPending(true);
        return true;
    }
    // 이 버튼의 다시 보낼 누름이 아직 큐에 있는데 진짜 뗌이 먼저 지나가면 뗌→누름 순서로 뒤바뀐다.
    // 그럴 땐 진짜 뗌을 삼키고 같은 큐 뒤에 뗌을 붙여 순서를 지킨다
    const auto passUp = [&] {
        if (!(m_injectQueued & bit)) return false;
        QueueInject(bit, false);
        return true;
    };
    if (m_active < 0) {
        // 제스처 중 추가로 눌러 삼킨 버튼은 코드 버튼을 먼저 뗀 뒤라도 뗌도 삼킨다 (짝 없는 뗌 → 브라우저 '뒤로' 등 방지)
        if (m_swallowed & bit) {
            m_swallowed &= ~bit;
            return true;
        }
        return passUp();
    }
    const Binding& b = m_bindings[static_cast<size_t>(m_active)];
    if (!m_fired && (b.buttons & bit)) FireGesture(x, y, SDL_GetTicksNS()); // 뗀 순간 (훅에서 직접 — 메인 루프 지연과 무관)
    const bool swallow = (m_swallowed & bit) != 0;
    m_swallowed &= ~bit;
    if ((m_down & b.buttons) == 0) m_active = -1;
    return swallow || passUp();
#else
    (void)message; (void)mouseData; (void)x; (void)y;
    return false;
#endif
}

void GlobalInput::FlushPending(bool withRelease)
{
#ifdef _WIN32
    if (m_timer) KillTimer(nullptr, m_timer);
    m_timer = 0;
    const uint32_t bit = m_pending;
    m_pending = 0;
    m_pendingSingle = -1;
    if (!bit) return;
    const POINT at{ m_pendingX, m_pendingY };
    QueueInject(bit, true, &at); // 처음 누른 자리에서
    m_injectQueued |= bit;
    if (withRelease) QueueInject(bit, false);
#else
    (void)withRelease;
#endif
}

void GlobalInput::OnTimer()
{
#ifdef _WIN32
    if (m_pending && m_pendingSingle < 0 && GetTickCount64() - m_pendingTick >= kPendingMs) FlushPending(false); // 길게 누름 → 원래 동작
#endif
}

void GlobalInput::Reconcile(uint32_t bit)
{
#ifdef _WIN32
    // 보안 데스크톱 전환(Ctrl+Alt+Del·UAC)이나 권한 높은 창 위에서 뗀 입력은 저수준 훅에 안 올 수 있다.
    // 1) 삼키지 않은 버튼(시스템에 그대로 전달된 것)은 GetAsyncKeyState 가 실제 상태를 알므로 그걸로 맞춘다.
    //    삼킨·보류·재전송 대기 버튼은 시스템이 모르므로 기록을 믿는다. 지금 누른 bit 는 아직 반영 전이라 제외
    const uint32_t trusted = m_swallowed | m_pending | m_injectQueued | bit;
    m_down = (m_down & trusted) | (PhysicalButtons() & ~trusted);
    // 2) 제스처가 비정상적으로 오래 이어지면 뗌을 놓친 것으로 보고 푼다 (안 그러면 이후 모든 클릭을 삼킨다)
    if (m_active >= 0 && (SDL_GetTicksNS() - m_activeTick) / 1'000'000u > kGestureStaleMs) {
        CE_LOGW(Input, "전역 입력: 제스처의 뗌을 놓친 것으로 보고 상태를 초기화합니다");
        EmitCancel(); // 아직 끝나지 못한 제스처면 게임에 취소를 알린다 (m_active 를 지우기 전에)
        m_down &= ~m_swallowed;
        m_swallowed = 0;
        m_active = -1;
        m_fired = false;
    }
#else
    (void)bit;
#endif
}

uint32_t GlobalInput::PhysicalButtons()
{
#ifdef _WIN32
    // GetAsyncKeyState 는 물리 버튼 기준이라, 왼손잡이 설정(좌우 바꿈)이면 논리 좌우와 반대로 읽는다
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    uint32_t b = 0;
    if (held(swapped ? VK_RBUTTON : VK_LBUTTON)) b |= kMouseLeft;
    if (held(swapped ? VK_LBUTTON : VK_RBUTTON)) b |= kMouseRight;
    if (held(VK_MBUTTON)) b |= kMouseMiddle;
    if (held(VK_XBUTTON1)) b |= kMouseX1;
    if (held(VK_XBUTTON2)) b |= kMouseX2;
    return b;
#else
    return 0;
#endif
}

bool GlobalInput::Dispatch(const SDL_Event& event)
{
#ifdef _WIN32
    if (!m_eventType || event.type != m_eventType) return false;
    const bool begin = (event.user.code & kBeginFlag) != 0;
    const bool cancel = (event.user.code & kCancelFlag) != 0;
    const auto index = static_cast<size_t>(event.user.code & ~(kBeginFlag | kCancelFlag));
    if (cancel) {
        if (index < m_bindings.size() && m_bindings[index].onCancel) m_bindings[index].onCancel();
        return true;
    }
    if (begin) {
        int x = 0, y = 0;
        UnpackPoint(event.user.data1, x, y);
        if (index < m_bindings.size() && m_bindings[index].onBegin) m_bindings[index].onBegin(x, y);
        return true;
    }
    MouseChord c;
    {
        std::lock_guard<std::mutex> lock(m_doneMutex); // 끝 이벤트마다 궤적이 하나씩 대기열에 있다
        if (!m_doneQueue.empty()) {
            Done& d = m_doneQueue.front();
            c.path = std::move(d.path);
            c.beginTicksNs = d.beginNs;
            c.releaseTicksNs = d.releaseNs;
            m_doneQueue.pop_front();
        }
    }
    if (index < m_bindings.size() && m_bindings[index].callback) {
        UnpackPoint(event.user.data1, c.startX, c.startY);
        UnpackPoint(event.user.data2, c.endX, c.endY);
        m_bindings[index].callback(c);
    }
    return true;
#else
    (void)event;
    return false;
#endif
}

void GlobalInput::AddPathPoint(int x, int y, uint64_t nowNs, bool last)
{
#ifdef _WIN32
    if (m_fired) return; // 이미 끝난 제스처
    const uint64_t dt = nowNs > m_activeTick ? (nowNs - m_activeTick) / 1'000'000u : 0u; // ms (SDL_GetTicksNS 는 단조·스레드 안전)
    const auto t = static_cast<uint32_t>(std::min<uint64_t>(dt, 0xFFFFFFFFu));
    if (m_path.size() >= kMaxPathPoints) {
        // 가득 참: 한 칸 건너 솎아 절반으로 줄인다 (처음·마지막 점은 유지). 이후 점은 계속 쌓인다
        size_t w = 1;
        for (size_t r = 2; r < m_path.size(); r += 2) m_path[w++] = m_path[r];
        if ((m_path.size() - 1) % 2 != 0) m_path[w++] = m_path.back(); // 남긴 것은 짝수 번째 — 마지막이 홀수 번째면 따로 유지
        m_path.resize(w);
    }
    if (!last && !m_path.empty() && m_path.back().x == x && m_path.back().y == y) return; // 제자리 중복은 건너뜀
    m_path.push_back({ x, y, t });
#else
    (void)x; (void)y; (void)nowNs; (void)last;
#endif
}

} // namespace ce::game
