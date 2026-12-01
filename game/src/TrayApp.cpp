#include "TrayApp.h"
#include "ce/CrashReporter.h"
#include "ce/Log.h"
#include <algorithm>
#include <cmath>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <cwchar>
#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")
#endif
#endif

namespace ce::game {

namespace {
constexpr int kIconSize = 32;

#ifdef _WIN32
// SDL 트레이의 숨김 창(클래스 "SDL_TRAY"). SDL_Tray 는 불투명 구조체라 창을 직접 찾아 둔다
HWND                         g_trayHwnd = nullptr;
WNDPROC                      g_trayPrevProc = nullptr;
TrayApp*                     g_trayApp = nullptr;

// SDL 을 거치지 않고 알림 영역 아이콘을 바로 지운다 (크래시·세션 종료처럼 Shutdown 이 못 도는 경우).
// SDL 은 트레이마다 1부터 매긴 uID 를 쓰고 이 프로세스엔 트레이가 하나뿐이라 앞쪽 몇 개만 지우면 된다
void RemoveTrayIconNow()
{
    if (!g_trayHwnd) return;
    for (UINT id = 1; id <= 8; ++id) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_trayHwnd;
        nid.uID = id;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
}

LRESULT CALLBACK TraySubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CLOSE:
        // /F 없는 taskkill·Restart Manager 의 종료 요청. 그대로 두면 이 창만 파괴되어 메뉴가 죽고 아이콘·프로세스는 남는다
        if (g_trayApp) g_trayApp->Quit();
        return 0;
    case WM_ENDSESSION:
        // 로그오프·종료: 이 메시지가 돌아가면 프로세스가 곧 끝나 Shutdown 이 못 돌 수 있으므로 아이콘부터 지운다
        if (wParam) {
            RemoveTrayIconNow();
            if (g_trayApp) g_trayApp->Quit();
        }
        break;
    default:
        break;
    }
    return CallWindowProcW(g_trayPrevProc, hwnd, msg, wParam, lParam);
}

BOOL CALLBACK FindTrayWindow(HWND hwnd, LPARAM out)
{
    wchar_t cls[32] = {};
    if (GetClassNameW(hwnd, cls, 32) && wcscmp(cls, L"SDL_TRAY") == 0) {
        *reinterpret_cast<HWND*>(out) = hwnd;
        return FALSE;
    }
    return TRUE;
}
#endif

// 점이 볼록 사각형(시계 방향 꼭짓점 4개) 안에 있는지
bool InQuad(const float (*q)[2], float x, float y)
{
    for (int i = 0; i < 4; ++i) {
        const float* a = q[i];
        const float* b = q[(i + 1) % 4];
        if ((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]) < 0.0f) return false;
    }
    return true;
}

// 트레이 아이콘: PIP 와 같은 녹색 큐브(등각 3면). 4x4 슈퍼샘플로 가장자리를 부드럽게
SDL_Surface* MakeCubeIcon()
{
    SDL_Surface* s = SDL_CreateSurface(kIconSize, kIconSize, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return nullptr;
    const float k = kIconSize / 32.0f;
    const float top[4][2] = { { 16, 2 }, { 29, 9 }, { 16, 16 }, { 3, 9 } };
    const float left[4][2] = { { 3, 9 }, { 16, 16 }, { 16, 30 }, { 3, 23 } };
    const float right[4][2] = { { 16, 16 }, { 29, 9 }, { 29, 23 }, { 16, 30 } };
    const float (*faces[3])[2] = { top, left, right };
    const float colors[3][3] = { { 0.55f, 0.92f, 0.55f }, { 0.36f, 0.72f, 0.36f }, { 0.22f, 0.50f, 0.24f } };
    auto* px = static_cast<uint32_t*>(s->pixels);
    for (int y = 0; y < kIconSize; ++y) {
        for (int x = 0; x < kIconSize; ++x) {
            float c[3] = {}, a = 0.0f;
            for (int sy = 0; sy < 4; ++sy) {
                for (int sx = 0; sx < 4; ++sx) {
                    const float fx = (x + (sx + 0.5f) / 4.0f) / k, fy = (y + (sy + 0.5f) / 4.0f) / k;
                    for (int f = 0; f < 3; ++f) {
                        if (!InQuad(faces[f], fx, fy)) continue;
                        for (int i = 0; i < 3; ++i) c[i] += colors[f][i];
                        a += 1.0f;
                        break;
                    }
                }
            }
            uint32_t argb = 0;
            if (a > 0.0f) {
                const auto ch = [&](float v) { return static_cast<uint32_t>(std::lround(std::min(v / a, 1.0f) * 255.0f)); };
                const uint32_t alpha = static_cast<uint32_t>(std::lround(a / 16.0f * 255.0f));
                argb = (alpha << 24) | (ch(c[0]) << 16) | (ch(c[1]) << 8) | ch(c[2]);
            }
            px[static_cast<size_t>(y) * (s->pitch / 4) + x] = argb;
        }
    }
    return s;
}
} // namespace

bool TrayApp::Init(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--tray") == 0) continue;
        m_pipArgs.emplace_back(argv[i]); // --lock-size 등은 PIP 창에 그대로 넘긴다
    }

#ifndef _WIN32
    CE_LOGE(Platform, "트레이 모드는 아직 Windows 전용입니다");
    return false;
#else
    // 하나만 상주 (두 번 실행하면 트레이 아이콘·전역 훅이 둘이 된다). 세션 단위 이름 있는 뮤텍스
    m_instanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\CustomEngine.Tray.SingleInstance");
    if (m_instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CE_LOGW(Platform, "트레이 모드가 이미 실행 중이라 종료합니다 (기존 트레이 아이콘을 사용하세요)");
        CloseHandle(static_cast<HANDLE>(m_instanceMutex));
        m_instanceMutex = nullptr;
        return false;
    }
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0"); // PIP 창을 닫아도 트레이는 남는다
    SDL_SetAppMetadata("CustomEngine", "0.1", "dev.customengine.tray");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        CE_LOGE(Platform, "SDL_Init 실패: %s", SDL_GetError());
        return false;
    }
    // SDL 이벤트 대기("waitevent")는 SDL 창이 하나라도 있어야 진짜로 잠든다 (없으면 1ms 마다 폴링).
    // PIP 가 없을 때도 쓰도록 보이지 않는 창을 하나 둔다
    m_wakeWindow = SDL_CreateWindow("CustomEngine Tray", 1, 1, SDL_WINDOW_HIDDEN | SDL_WINDOW_UTILITY);
    if (!m_wakeWindow) CE_LOGW(Platform, "대기용 숨김 창 생성 실패 (유휴 중 폴링): %s", SDL_GetError());
    m_wakeEvent = SDL_RegisterEvents(1);
    if (!CreateTrayIcon()) return false;
    BindDefaultInputs();
    if (!m_input.Start()) return false;
    if (m_hotkeys.Start()) CE_LOGI(Input, "전역 단축키 %d개 등록", m_hotkeys.RegisteredCount());
    else CE_LOGW(Input, "전역 단축키를 하나도 등록하지 못했습니다 (다른 프로그램이 사용 중?) — 마우스 제스처·트레이 메뉴만 동작");
    UpdateIdleWait();
    CE_LOGI(Platform, "트레이 모드 시작");
    ce::Crash::SetContext("tray", "상주");
    ce::Crash::SetContext("pip", "닫힘");
    return true;
#endif
}

void TrayApp::Wake()
{
    if (!m_wakeEvent) return;
    SDL_Event ev{};
    ev.type = m_wakeEvent;
    SDL_PushEvent(&ev);
}

bool TrayApp::PipVisible() const
{
    return m_pip && !(SDL_GetWindowFlags(m_pip->Window()) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED));
}

void TrayApp::UpdateIdleWait()
{
    // PIP 가 안 보이면 이벤트가 올 때까지 잠든다 (전역 입력·단축키·트레이 메뉴가 SDL 이벤트로 깨움).
    // PIP 가 보이면 매 프레임 돈다 (PipApp::Tick 이 60 FPS 로 직접 맞춤).
    // 숨긴 채 녹화 중이어도 매 프레임 돌아야 영상이 이어진다 (Iterate 끝에서 매번 호출되므로 녹화 시작·정지도 반영됨)
    const bool wait = !PipVisible() && !(m_pip && m_pip->IsRecording());
    if (wait == m_idleWaiting) return;
    m_idleWaiting = wait;
    SDL_SetHint(SDL_HINT_MAIN_CALLBACK_RATE, wait ? "waitevent" : "0");
}

void TrayApp::BindDefaultInputs()
{
    // Ctrl + 마우스 왼쪽 + 오른쪽 → 끌고 놓은 지점 중심으로 PIP
    m_input.BindMouseChord(GlobalInput::kModCtrl, GlobalInput::kMouseLeft | GlobalInput::kMouseRight,
                           [this](const GlobalInput::MouseChord& c) {
                               CE_LOGI(Input, "Ctrl+좌+우 드래그: (%d,%d) → (%d,%d)", c.startX, c.startY, c.endX, c.endY);
                               OpenPipAt(c.endX, c.endY);
                           });
    // 키보드 전역 단축키 (트레이에 숨어 있을 때도 동작)
    m_hotkeys.Bind("Ctrl+Alt+P", [this] { TogglePipVisible(); }, "PIP 보이기/숨기기");
    m_hotkeys.Bind("Ctrl+Alt+F9", [this] { TogglePipRecording(); }, "PIP 화면 녹화 시작/정지 (개발용)");
}

bool TrayApp::CreateTrayIcon()
{
    m_icon = MakeCubeIcon();
    m_tray = SDL_CreateTray(m_icon, "CustomEngine — Ctrl+좌+우 클릭 드래그로 PIP 열기");
    if (!m_tray) {
        CE_LOGE(Platform, "트레이 아이콘 생성 실패: %s", SDL_GetError());
        return false;
    }
    SDL_TrayMenu* menu = SDL_CreateTrayMenu(m_tray);
    auto add = [&](const char* label, SDL_TrayCallback cb) {
        SDL_TrayEntry* e = SDL_InsertTrayEntryAt(menu, -1, label, SDL_TRAYENTRY_BUTTON);
        if (e) SDL_SetTrayEntryCallback(e, cb, this);
    };
    add("PIP 열기 (화면 가운데)", [](void* self, SDL_TrayEntry*) { static_cast<TrayApp*>(self)->OpenPipAtScreenCenter(); });
    add("PIP 닫기", [](void* self, SDL_TrayEntry*) { static_cast<TrayApp*>(self)->ClosePip(); });
    SDL_InsertTrayEntryAt(menu, -1, nullptr, SDL_TRAYENTRY_BUTTON); // 구분선
    add("종료", [](void* self, SDL_TrayEntry*) { static_cast<TrayApp*>(self)->Quit(); });
#ifdef _WIN32
    // 트레이 숨김 창을 가로채 바깥 종료 요청·세션 종료를 정상 종료로 돌리고, 크래시 때 아이콘을 지운다
    HWND trayHwnd = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), FindTrayWindow, reinterpret_cast<LPARAM>(&trayHwnd));
    if (trayHwnd) {
        g_trayHwnd = trayHwnd;
        g_trayApp = this;
        g_trayPrevProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(trayHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TraySubclassProc)));
        if (!g_trayPrevProc) {
            g_trayApp = nullptr;
            CE_LOGW(Platform, "트레이 창 가로채기 실패 (%lu) — 바깥 종료 요청 시 아이콘이 남을 수 있음", GetLastError());
        }
        ce::Crash::AddCrashCallback(RemoveTrayIconNow); // 크래시 보고서를 쓴 뒤 유령 아이콘이 남지 않게 지운다
    } else {
        CE_LOGW(Platform, "트레이 숨김 창을 찾지 못했습니다 — 크래시·바깥 종료 시 아이콘이 남을 수 있음");
    }
#endif
    return true;
}

void TrayApp::ReleaseTrayHooks()
{
#ifdef _WIN32
    if (!g_trayHwnd) return;
    ce::Crash::RemoveCrashCallback(RemoveTrayIconNow);
    if (g_trayPrevProc && IsWindow(g_trayHwnd))
        SetWindowLongPtrW(g_trayHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_trayPrevProc));
    g_trayPrevProc = nullptr;
    g_trayApp = nullptr;
    g_trayHwnd = nullptr;
#endif
}

void TrayApp::OpenPipAt(int screenX, int screenY)
{
    m_hasOpenRequest = true;
    m_openAt[0] = screenX;
    m_openAt[1] = screenY;
    Wake(); // 트레이 메뉴에서 불리면 SDL 이벤트가 없어 Tick 이 안 돌므로 깨운다
}

void TrayApp::OpenPipAtScreenCenter()
{
#ifdef _WIN32
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    OpenPipAt((mi.rcWork.left + mi.rcWork.right) / 2, (mi.rcWork.top + mi.rcWork.bottom) / 2);
#endif
}

void TrayApp::ClosePip()
{
    m_closePip = true;
    Wake();
}

void TrayApp::Quit()
{
    m_quit = true;
    Wake();
}

void TrayApp::TogglePipVisible()
{
    if (!m_pip) {
        OpenPipAtScreenCenter();
        return;
    }
    if (SDL_GetWindowFlags(m_pip->Window()) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) {
        m_pip->Show();
        CE_LOGI(Platform, "PIP 다시 보이기");
        ce::Crash::SetContext("pip", "보임");
    } else {
        m_pip->Minimize(); // 트레이로 숨김
        CE_LOGD(Platform, "PIP 숨김 (단축키)");
    }
}

void TrayApp::TogglePipRecording()
{
    if (!m_pip || (SDL_GetWindowFlags(m_pip->Window()) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))) {
        if (m_pip && m_pip->IsRecording()) m_pip->ToggleRecording(); // 숨긴 채 녹화 중이었으면 정지만
        else CE_LOGW(Platform, "PIP 가 보이지 않아 녹화할 화면이 없습니다 (Ctrl+Alt+P 로 PIP 를 먼저 여세요)");
        return;
    }
    m_pip->ToggleRecording();
}

void TrayApp::StripRecordArgs()
{
    std::vector<std::string> kept;
    kept.reserve(m_pipArgs.size());
    for (size_t i = 0; i < m_pipArgs.size(); ++i) {
        const std::string& a = m_pipArgs[i];
        if (a == "--record") {
            if (i + 1 < m_pipArgs.size() && !m_pipArgs[i + 1].empty() && m_pipArgs[i + 1][0] != '-') ++i; // 경로 인자도 뺀다
            continue;
        }
        kept.push_back(a); // --record-fps 등 녹화 옵션은 단축키 녹화에도 쓰이므로 남긴다
    }
    m_pipArgs = std::move(kept);
}

SDL_AppResult TrayApp::HandleEvent(const SDL_Event& e)
{
    if (m_input.Dispatch(e)) return SDL_APP_CONTINUE;
    if (e.type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS; // SDL 이 보내는 진짜 종료
    // 대기용 숨김 창에 온 닫기 요청 = 바깥에서 온 정상 종료 요청 (/F 없는 taskkill 등은 최상위 창마다 WM_CLOSE 를 보낸다)
    if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && m_wakeWindow && e.window.windowID == SDL_GetWindowID(m_wakeWindow)) {
        CE_LOGI(Platform, "종료 요청을 받아 트레이 모드를 끝냅니다");
        return SDL_APP_SUCCESS;
    }
    if (m_pip && m_pip->HandleEvent(e) != SDL_APP_CONTINUE) ClosePip(); // Esc → PIP 만 닫기
    return SDL_APP_CONTINUE;
}

SDL_AppResult TrayApp::Tick()
{
    if (m_quit) return SDL_APP_SUCCESS;
    m_hotkeys.Poll();

    if (m_closePip) {
        m_closePip = false;
        if (m_pip) {
            m_pip->Shutdown();
            m_pip.reset();
            CE_LOGI(Platform, "PIP 닫음 (트레이 상주)");
            ce::Crash::SetContext("pip", "닫힘");
            ce::Crash::Breadcrumb("Tray", "PIP 닫음");
        }
    }

    if (m_hasOpenRequest) {
        m_hasOpenRequest = false;
        if (m_pip) {
            m_pip->MoveCenterTo(m_openAt[0], m_openAt[1]);
            m_pip->Show(); // 최소화(숨김) 상태였으면 다시 보인다
            CE_LOGD(Platform, "PIP 이동·보이기 요청 (%d,%d)", m_openAt[0], m_openAt[1]);
            ce::Crash::SetContext("pip", "보임");
        } else {
            auto pip = std::make_unique<PipApp>();
            pip->SetOwnHotkeys(false); // 녹화 단축키는 트레이가 등록 (PIP 를 닫았다 열어도 유지)
            pip->SetActivateOnShow(false); // 제스처·단축키로 띄워도 쓰던 앱의 키보드 포커스를 뺏지 않는다 (클릭하면 활성화)
            pip->SetSpawnCenter(m_openAt[0], m_openAt[1]);
            // 최소화 버튼 → 작업 표시줄이 아니라 트레이로 숨김 (제스처·트레이 메뉴로 다시 열림)
            pip->SetMinimizeHandler([this] {
                if (m_pip) SDL_HideWindow(m_pip->Window());
                CE_LOGI(Platform, "PIP 최소화 → 트레이로 숨김");
                ce::Crash::SetContext("pip", "숨김");
            });
            std::vector<char*> args = { const_cast<char*>("ce_game") };
            for (std::string& a : m_pipArgs) args.push_back(a.data());
            if (pip->Init(static_cast<int>(args.size()), args.data())) {
                m_pip = std::move(pip);
                ce::Crash::SetContext("pip", "보임");
                ce::Crash::Breadcrumb("Tray", "PIP 열기 (" + std::to_string(m_openAt[0]) + "," + std::to_string(m_openAt[1]) + ")");
                // --record 는 처음 연 PIP 에만 적용한다 (다시 열 때마다 새 녹화가 생기고, 숨겨도 녹화 때문에 대기로 못 들어감).
                // 이후 녹화는 Ctrl+Alt+F9 로
                StripRecordArgs();
            } else {
                CE_LOGE(Platform, "PIP 열기 실패");
                pip->Shutdown();
            }
        }
    }

    if (m_pip) {
        const SDL_AppResult r = m_pip->Tick(); // 60 FPS 맞춤 대기 포함
        if (r == SDL_APP_FAILURE) CE_LOGE(Platform, "PIP 프레임 실패, PIP 를 닫습니다");
        if (r != SDL_APP_CONTINUE) ClosePip();
    } else if (!m_wakeWindow) {
        SDL_Delay(15); // 대기용 창이 없어 이벤트 대기가 폴링으로 떨어질 때만 직접 쉰다
    }
    UpdateIdleWait();
    return SDL_APP_CONTINUE;
}

void TrayApp::Shutdown()
{
    SDL_SetHint(SDL_HINT_MAIN_CALLBACK_RATE, nullptr);
    m_hotkeys.Stop();
    m_input.Stop();
    if (m_pip) {
        m_pip->Shutdown();
        m_pip.reset();
    }
    ReleaseTrayHooks();
    if (m_tray) SDL_DestroyTray(m_tray);
    m_tray = nullptr;
    if (m_icon) SDL_DestroySurface(m_icon);
    m_icon = nullptr;
    if (m_wakeWindow) SDL_DestroyWindow(m_wakeWindow);
    m_wakeWindow = nullptr;
#ifdef _WIN32
    if (m_instanceMutex) CloseHandle(static_cast<HANDLE>(m_instanceMutex));
#endif
    m_instanceMutex = nullptr;
}

} // namespace ce::game
