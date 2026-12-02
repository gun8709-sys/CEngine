#include "PipApp.h"
#include "GameApp.h" // LoadSceneFromArgs
#include "ce/Asset.h"
#include "ce/Pak.h"
#include "ce/Audio.h"
#include "ce/DemoScene.h"
#include "ce/GC.h"
#include "ce/Project.h"
#include "ce/Input.h"
#include "ce/Log.h"
#include <algorithm>
#include <cmath>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace ce::game {

namespace {

// 논리 기본 버튼(좌우 바꾼 왼손잡이 설정 반영)이 눌려 있는가. GetAsyncKeyState(VK_LBUTTON) 는 물리 왼쪽 버튼이라 쓰지 않는다
bool PrimaryButtonHeld() { return (SDL_GetGlobalMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0; }
// 2x2 슈퍼샘플링으로 가장자리 계단 완화. 창이 이 픽셀 수보다 크면 1배로 낮춰
// CPU 다운샘플·읽기 비용을 제한한다 (큰 창은 픽셀이 커서 계단이 덜 보임)
constexpr uint64_t kSuperSampleMaxPixels = 1600ull * 1000ull;
constexpr float    kDefaultSize = 320.0f; // 논리 크기(DPI 배율 전)
constexpr uint32_t kMinSize = 96;         // 최대 크기는 따로 없음: 창이 놓인 모니터 전체까지

#ifdef _WIN32
// 창이 놓인 모니터 전체 영역 (화면 px). 둥근 모서리가 화면 밖으로 잘려 각져 보이지 않도록
// 크기 조절은 이 안에서만 한다
RECT MonitorRectOf(HWND hwnd)
{
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

// (cx,cy) 중심으로 w×h 창을 둘 왼쪽 위. 그 지점이 있는 모니터의 작업 영역 밖으로 나가면 안으로 밀어 넣는다
// (작업 영역보다 큰 창은 왼쪽·위를 맞춘다)
POINT PlaceCentered(int cx, int cy, int w, int h)
{
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(POINT{ cx, cy }, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    POINT p{ cx - w / 2, cy - h / 2 };
    p.x = std::max(std::min(p.x, wa.right - w), wa.left);
    p.y = std::max(std::min(p.y, wa.bottom - h), wa.top);
    return p;
}
#endif
constexpr float    kOrbitSpeed = 0.6f;    // rad/s
constexpr float    kOrbitDistance = 2.9f;
constexpr float    kOrbitElevation = 0.45f; // rad, 위에서 내려다보는 각
constexpr SDL_FColor kTransparent = { 0.0f, 0.0f, 0.0f, 0.0f };

// 마우스 오버 테두리 (논리 px, DPI 배율 적용 전)
constexpr float kFrameRadius = 18.0f; // 모서리 둥글기
constexpr float kFrameBorder = 1.5f;  // 테두리 선 두께
constexpr float kFrameInset = 1.0f;   // 창 가장자리에서 띄우는 거리
constexpr float kFrameFillA = 0.22f;  // 안쪽 반투명 바탕 알파
constexpr float kFrameLineA = 0.55f;  // 테두리 선 알파
constexpr float kFrameFill[3] = { 0.10f, 0.11f, 0.14f };
constexpr float kFrameLine[3] = { 0.85f, 0.90f, 1.00f };
constexpr float kFadeInSec = 0.12f;
constexpr float kFadeOutSec = 0.25f;

// 둥근 사각형 부호 거리 (중심 원점, 반쪽 크기 hx,hy, 반지름 r). 음수 = 안쪽
float RoundRectSdf(float px, float py, float hx, float hy, float r)
{
    const float qx = std::fabs(px) - hx + r, qy = std::fabs(py) - hy + r;
    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

// 선분 (ax,ay)-(bx,by) 까지 거리
float SegmentDist(float px, float py, float ax, float ay, float bx, float by)
{
    const float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    const float t = std::clamp((wx * vx + wy * vy) / (vx * vx + vy * vy), 0.0f, 1.0f);
    const float dx = wx - vx * t, dy = wy - vy * t;
    return std::sqrt(dx * dx + dy * dy);
}

// 알파 곱셈 색 (r,g,b,a) 을 dst(BGRA float) 위에 over 합성
void BlendOver(float* dst, float r, float g, float b, float a)
{
    dst[0] = b * a + dst[0] * (1.0f - a);
    dst[1] = g * a + dst[1] * (1.0f - a);
    dst[2] = r * a + dst[2] * (1.0f - a);
    dst[3] = a + dst[3] * (1.0f - a);
}

// 창 버튼 (논리 px)
constexpr float kButtonSize = 28.0f;   // 버튼 한 변
constexpr float kButtonGap = 4.0f;     // 버튼 사이
constexpr float kButtonMargin = 10.0f; // 창 위·옆 가장자리에서 (가장자리 크기 조절 띠 8px 바깥)
constexpr float kButtonRadius = 7.0f;  // 버튼 바탕 모서리 둥글기
constexpr float kButtonGlyph = 5.0f;   // 아이콘 반쪽 크기
constexpr float kButtonStroke = 1.6f;  // 아이콘 선 두께
constexpr float kButtonBaseA = 0.30f;  // 평소 버튼 바탕 (어두운 반투명) — 밝은 배경 위에서도 아이콘이 보이게
constexpr float kButtonHotA = 0.22f;   // 최소화 버튼 위에 올렸을 때 밝은 바탕
constexpr float kCloseHot[3] = { 0.86f, 0.16f, 0.16f }; // 닫기 버튼 위에 올렸을 때 빨간 바탕

// 가장자리 크기 조절 영역 (논리 px)
constexpr float kEdgeBand = 8.0f;    // 변에서 이 거리 안이면 크기 조절
constexpr float kCornerBand = 20.0f; // 모서리는 둥근 만큼 넓게 잡는다

// 가장자리는 앱이 직접 크기 조절(NORMAL → 마우스 이벤트 수신), 나머지는 끌어서 창 이동.
// (투명 픽셀은 레이어드 창이 애초에 클릭을 받지 않음)
SDL_HitTestResult SDLCALL PipHitTest(SDL_Window*, const SDL_Point* area, void* data)
{
#ifdef _WIN32
    // SDL 이 넘긴 점(WM_NCHITTEST 가 가리킨 클라이언트 좌표, 물리 px)으로 판정한다.
    // GetCursorPos 는 메시지 처리가 늦어지면 클릭한 곳이 아니라 지금 커서 위치라 끌기·크기 조절·버튼이 뒤바뀐다
    const auto* pip = static_cast<const PipApp*>(data);
    POINT pt{ area ? area->x : 0, area ? area->y : 0 };
    if (area && ClientToScreen(static_cast<HWND>(pip->NativeWindow()), &pt) &&
        (pip->EdgeAt(pt.x, pt.y) || pip->ButtonAt(pt.x, pt.y) || pip->UIBlocksAt(pt.x, pt.y)))
        return SDL_HITTEST_NORMAL; // 가장자리·창 버튼·게임 UI 는 앱이 직접 처리
#else
    (void)area;
    (void)data;
#endif
    return SDL_HITTEST_DRAGGABLE;
}
} // namespace

uint32_t PipApp::EdgeAt(int sx, int sy) const
{
#ifdef _WIN32
    if (m_resizeLocked) return 0; // 잠금 중엔 가장자리도 끌어서 이동하는 영역
    RECT wr{};
    if (!m_hwnd ||!GetWindowRect(static_cast<HWND>(m_hwnd), &wr)) return 0;
    if (sx < wr.left || sx >= wr.right || sy < wr.top || sy >= wr.bottom) return 0;
    const int band = static_cast<int>(kEdgeBand * m_dpiScale);
    const int corner = static_cast<int>(kCornerBand * m_dpiScale);
    const int dl = sx - wr.left, dr = wr.right - 1 - sx, dt = sy - wr.top, db = wr.bottom - 1 - sy;
    uint32_t e = 0;
    if (dl < band) e |= kEdgeLeft;
    if (dr < band) e |= kEdgeRight;
    if (dt < band) e |= kEdgeTop;
    if (db < band) e |= kEdgeBottom;
    // 둥근 모서리 근처면 대각선 조절로 확장
    if (e && std::min(dl, dr) < corner && std::min(dt, db) < corner) {
        e |= dl < dr ? kEdgeLeft : kEdgeRight;
        e |= dt < db ? kEdgeTop : kEdgeBottom;
    }
    return e;
#else
    (void)sx; (void)sy;
    return 0;
#endif
}

bool PipApp::UIBlocksAt(int sx, int sy) const
{
#ifdef _WIN32
    if (!m_hwnd || !IsShown()) return false;
    RECT wr{};
    if (!GetWindowRect(static_cast<HWND>(m_hwnd), &wr)) return false;
    if (sx < wr.left || sx >= wr.right || sy < wr.top || sy >= wr.bottom) return false;
    const float ss = static_cast<float>(m_superSample);
    return m_world.UI().BlocksPointerAt((static_cast<float>(sx - wr.left) + 0.5f) * ss, (static_cast<float>(sy - wr.top) + 0.5f) * ss);
#else
    (void)sx; (void)sy;
    return false;
#endif
}

void PipApp::UpdateUIPointer()
{
    UISystem& ui = m_world.UI();
    const float rw = static_cast<float>(m_width * m_superSample), rh = static_cast<float>(m_height * m_superSample);
#ifdef _WIN32
    POINT pt{};
    RECT wr{};
    const HWND hwnd = static_cast<HWND>(m_hwnd);
    if (m_uiDown && !PrimaryButtonHeld()) m_uiDown = false; // 놓침 이벤트 대비
    // 보이는 PIP 창 위에 커서가 있고(다른 창에 가려지지 않음), 가장자리·창 버튼이 아닐 때만 UI 포인터
    const bool valid = IsShown() && !m_resizeEdge && !m_pressedButton && GetCursorPos(&pt) && GetWindowRect(hwnd, &wr) &&
                       PtInRect(&wr, pt) && !EdgeAt(pt.x, pt.y) && !ButtonAt(pt.x, pt.y) && GetAncestor(WindowFromPoint(pt), GA_ROOT) == hwnd;
    const bool down = m_uiDown || m_uiReleasePending;
    m_uiReleasePending = false;
    if (valid) {
        const float ss = static_cast<float>(m_superSample);
        ui.SetPointer((static_cast<float>(pt.x - wr.left) + 0.5f) * ss, (static_cast<float>(pt.y - wr.top) + 0.5f) * ss, down, true, rw, rh);
        return;
    }
#endif
    ui.SetPointer(0, 0, false, false, rw, rh);
}

void PipApp::ToggleRecording()
{
    if (m_recorder.IsRecording()) {
        m_recorder.Stop();
        return;
    }
    VideoRecorder::Options o = m_recordOptions;
    if (o.path.empty()) o.path = VideoRecorder::DefaultPath("Pip");
    m_recorder.Start(m_gpu.Device(), o);
}

void PipApp::SetResizeLocked(bool locked)
{
    m_resizeLocked = locked;
    if (!locked) return;
    m_pendingW = m_pendingH = 0; // 아직 적용 안 된 크기 변경도 버린다
    m_hasPendingPos = false;
    if (m_resizeEdge) {
        m_resizeEdge = 0;
        SDL_CaptureMouse(false);
    }
}

void PipApp::SetCaptionButtons(uint32_t buttons, bool leftSide)
{
    m_buttons = buttons & (kButtonMinimize | kButtonClose);
    m_buttonsLeft = leftSide;
    m_hotButton = m_pressedButton = 0;
    if (m_width) LayoutButtons();
}

uint32_t PipApp::ButtonAt(int sx, int sy) const
{
#ifdef _WIN32
    // 페이드 중이어도 판정한다 — 커서가 막 들어와 m_hover 가 0 인 첫 클릭이 창 끌기로 새지 않게
    // (커서가 창 위에 있으면 버튼은 곧 보이기 시작한다)
    if (!m_hwnd) return 0;
    RECT wr{};
    if (!GetWindowRect(static_cast<HWND>(m_hwnd), &wr)) return 0;
    const int x = sx - wr.left, y = sy - wr.top;
    for (int i = 0; i < m_buttonCount; ++i) {
        const CaptionButton& b = m_buttonSlots[i];
        if (x >= b.x && x < b.x + b.size && y >= b.y && y < b.y + b.size) return b.kind;
    }
#else
    (void)sx; (void)sy;
#endif
    return 0;
}

void PipApp::LayoutButtons()
{
    const float s = m_dpiScale;
    const int32_t size = static_cast<int32_t>(std::lround(kButtonSize * s));
    const int32_t gap = static_cast<int32_t>(std::lround(kButtonGap * s));
    const int32_t margin = static_cast<int32_t>(std::lround(kButtonMargin * s));
    // 바깥쪽 구석부터: 닫기, 최소화 (오른쪽이면 [_][X], 왼쪽이면 [X][_])
    m_buttonCount = 0;
    for (uint32_t kind : { static_cast<uint32_t>(kButtonClose), static_cast<uint32_t>(kButtonMinimize) }) {
        if (!(m_buttons & kind)) continue;
        const int32_t offset = margin + m_buttonCount * (size + gap);
        const int32_t x = m_buttonsLeft ? offset : static_cast<int32_t>(m_width) - offset - size;
        m_buttonSlots[m_buttonCount++] = { kind, x, margin, size };
    }
    if (m_buttonCount) {
        const int32_t w = m_buttonCount * size + (m_buttonCount - 1) * gap;
        m_buttonRect[0] = m_buttonsLeft ? margin : static_cast<int32_t>(m_width) - margin - w;
        m_buttonRect[1] = margin;
        m_buttonRect[2] = w;
        m_buttonRect[3] = size;
        // 창이 버튼보다 작으면 창 안으로 자른다
        m_buttonRect[0] = std::max(m_buttonRect[0], 0);
        m_buttonRect[2] = std::min(m_buttonRect[2], static_cast<int32_t>(m_width) - m_buttonRect[0]);
        m_buttonRect[3] = std::min(m_buttonRect[3], static_cast<int32_t>(m_height) - m_buttonRect[1]);
        if (m_buttonRect[2] <= 0 || m_buttonRect[3] <= 0) m_buttonCount = 0;
    }
    m_buttonsDirty = true;
}

void PipApp::BuildButtons()
{
    m_buttonsDirty = false;
    if (!m_buttonCount) {
        m_buttonLayer.clear();
        return;
    }
    const int32_t rx = m_buttonRect[0], ry = m_buttonRect[1], rw = m_buttonRect[2], rh = m_buttonRect[3];
    m_buttonLayer.assign(static_cast<size_t>(rw) * rh * 4, 0);
    const float s = m_dpiScale;
    const float stroke = std::max(kButtonStroke * s, 1.0f);
    const float g = kButtonGlyph * s;
    for (int i = 0; i < m_buttonCount; ++i) {
        const CaptionButton& b = m_buttonSlots[i];
        const bool hot = m_hotButton == b.kind && (!m_pressedButton || m_pressedButton == b.kind);
        const bool pressed = hot && m_pressedButton == b.kind;
        const float half = b.size * 0.5f, cx = b.x + half, cy = b.y + half;
        const float radius = std::min(kButtonRadius * s, half);
        for (int32_t y = std::max(b.y, ry); y < std::min(b.y + b.size, ry + rh); ++y) {
            for (int32_t x = std::max(b.x, rx); x < std::min(b.x + b.size, rx + rw); ++x) {
                const float px = x + 0.5f - cx, py = y + 0.5f - cy;
                float c[4] = {}; // BGRA, 알파 곱셈
                // 바탕: 평소엔 어두운 반투명, 올리면 밝게(닫기는 빨갛게), 누르면 조금 더 진하게
                const float shape = std::clamp(0.5f - RoundRectSdf(px, py, half - 0.5f, half - 0.5f, radius), 0.0f, 1.0f);
                BlendOver(c, 0.0f, 0.0f, 0.0f, shape * kButtonBaseA);
                if (hot) {
                    const float k = pressed ? 1.0f : 0.85f;
                    if (b.kind == kButtonClose) BlendOver(c, kCloseHot[0] * k, kCloseHot[1] * k, kCloseHot[2] * k, shape * 0.92f);
                    else BlendOver(c, k, k, k, shape * (pressed ? kButtonHotA * 1.6f : kButtonHotA));
                }
                // 아이콘: 최소화는 가로선, 닫기는 X. 어두운 그림자 위에 흰 선
                float d;
                if (b.kind == kButtonClose) d = std::min(SegmentDist(px, py, -g, -g, g, g), SegmentDist(px, py, -g, g, g, -g));
                else d = SegmentDist(px, py, -g, g * 0.15f, g, g * 0.15f);
                const float shadow = std::clamp(stroke * 0.5f + 1.5f * s - d, 0.0f, 1.0f) * 0.35f;
                const float glyph = std::clamp(stroke * 0.5f + 0.5f - d, 0.0f, 1.0f);
                if (!hot) BlendOver(c, 0.0f, 0.0f, 0.0f, shadow);
                BlendOver(c, 0.97f, 0.97f, 0.97f, glyph);
                uint8_t* out = m_buttonLayer.data() + (static_cast<size_t>(y - ry) * rw + (x - rx)) * 4;
                for (int k = 0; k < 4; ++k) out[k] = static_cast<uint8_t>(std::lround(std::clamp(c[k], 0.0f, 1.0f) * 255.0f));
            }
        }
    }
}

bool PipApp::IsShown() const
{
#ifdef _WIN32
    const HWND hwnd = static_cast<HWND>(m_hwnd);
    return hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd);
#else
    return true;
#endif
}

void PipApp::Minimize()
{
    m_hotButton = m_pressedButton = 0;
    m_buttonsDirty = true;
    m_hover = 0.0f; // 다시 보일 때 테두리·버튼 없이 시작
    if (m_onMinimize) m_onMinimize();
    else if (m_window) SDL_MinimizeWindow(m_window);
}

void PipApp::Show()
{
    if (!m_window) return;
#ifdef _WIN32
    // 숨긴 채 옮겨 달라는 요청(MoveCenterTo)이 있으면 보이기 전에 먼저 옮긴다.
    // 안 그러면 숨길 때의 마지막 프레임이 예전 위치에 한 프레임 보였다가 다음 Present 에서 이동한다
    if (m_hasPendingPos && m_hwnd) {
        const HWND h = static_cast<HWND>(m_hwnd);
        if (!IsWindowVisible(h) && !IsIconic(h))
            SetWindowPos(h, nullptr, m_pendingX, m_pendingY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
#endif
    if (m_activateOnShow) {
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "1");
        SDL_ShowWindow(m_window);
        SDL_RestoreWindow(m_window);
        return;
    }
    // 포커스를 뺏지 않고 보인다 (다른 앱에서 치던 키가 PIP 로 넘어오지 않게)
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    SDL_ShowWindow(m_window);
#ifdef _WIN32
    // SDL_RestoreWindow 는 SW_RESTORE 라 창을 활성화하므로, 최소화 상태일 때만 활성화 없이 복원
    const HWND hwnd = static_cast<HWND>(m_hwnd);
    if (hwnd && IsIconic(hwnd)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
#else
    SDL_RestoreWindow(m_window);
#endif
}

void PipApp::SetSpawnCenter(int screenX, int screenY)
{
    m_hasSpawnCenter = true;
    m_spawnCenter[0] = screenX;
    m_spawnCenter[1] = screenY;
}

void PipApp::MoveCenterTo(int screenX, int screenY)
{
#ifdef _WIN32
    if (!m_hwnd) return;
    if (m_resizeEdge) { // 크기 조절 중이었으면 끊는다
        m_resizeEdge = 0;
        SDL_CaptureMouse(false);
    }
    // 이번 프레임에 반영 대기 중인 크기 변경(휠 등)이 있으면 그 크기 기준
    const bool pendingSize = m_hasPendingPos && m_pendingW && m_pendingH;
    const uint32_t w = pendingSize ? m_pendingW : m_width, h = pendingSize ? m_pendingH : m_height;
    const POINT p = PlaceCentered(screenX, screenY, static_cast<int>(w), static_cast<int>(h));
    m_pendingX = p.x;
    m_pendingY = p.y;
    m_pendingW = w;
    m_pendingH = h;
    m_hasPendingPos = true;
    CE_LOGI(Platform, "PIP 이동: 중심 (%d,%d) → 창 (%ld,%ld) %ux%u", screenX, screenY, p.x, p.y, w, h);
#else
    (void)screenX; (void)screenY;
#endif
}

bool PipApp::Init(int argc, char** argv)
{
    bool startRecording = false;
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--lock-size") == 0) m_resizeLocked = true;
        if (i + 1 < argc && SDL_strcmp(argv[i], "--frames") == 0) m_maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);
        if (SDL_strcmp(argv[i], "--pip-buttons-left") == 0) m_buttonsLeft = true;
        if (SDL_strcmp(argv[i], "--pip-orbit") == 0) m_orbit = true;
        if (i + 1 < argc && SDL_strcmp(argv[i], "--pip-size") == 0) { // 처음 창 크기 (논리 px, 예: 640x400)
            int w = 0, h = 0;
            if (SDL_sscanf(argv[i + 1], "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
                m_initialW = static_cast<float>(w);
                m_initialH = static_cast<float>(h);
            }
        }
        if (SDL_strcmp(argv[i], "--record") == 0) {
            startRecording = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') m_recordOptions.path = argv[++i];
        }
        if (SDL_strcmp(argv[i], "--record-fps") == 0 && i + 1 < argc) m_recordOptions.fps = static_cast<uint32_t>(SDL_atoi(argv[i + 1]));
        if (SDL_strcmp(argv[i], "--record-seconds") == 0 && i + 1 < argc) m_recordOptions.maxSeconds = static_cast<float>(SDL_atof(argv[i + 1]));
        if (i + 1 < argc && SDL_strcmp(argv[i], "--pip-buttons") == 0) {
            const char* v = argv[i + 1];
            m_buttons = 0;
            if (SDL_strstr(v, "min")) m_buttons |= kButtonMinimize;
            if (SDL_strstr(v, "close")) m_buttons |= kButtonClose;
        }
    }

#ifndef _WIN32
    CE_LOGE(Platform, "PIP 모드는 아직 Windows 전용입니다");
    return false;
#else
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1"); // 창을 활성화하는 첫 클릭도 받는다 (가장자리 끌기)
    SDL_SetAppMetadata("CustomEngine PIP", "0.1", "dev.customengine.pip");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        CE_LOGE(Platform, "SDL_Init 실패: %s", SDL_GetError());
        return false;
    }

    // SDL 창 크기·좌표는 Windows 에서 물리 px (논리 단위가 아님, SDL docs/README-highdpi.md).
    // 그래서 기본 크기도 띄울 모니터의 콘텐츠 배율만큼 키운다 (GameApp 과 같은 방식)
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    if (m_hasSpawnCenter) {
        const SDL_Point at{ m_spawnCenter[0], m_spawnCenter[1] };
        if (const SDL_DisplayID d = SDL_GetDisplayForPoint(&at)) display = d;
    }
    const float dpi = SDL_GetDisplayContentScale(display);
    const float scale = dpi > 0.0f ? dpi : 1.0f;
    m_dpiScale = scale;
    const int initialSize = static_cast<int>(std::lround(kDefaultSize * scale));
    const int initialW = m_initialW > 0.0f ? static_cast<int>(std::lround(m_initialW * scale)) : initialSize;
    const int initialH = m_initialH > 0.0f ? static_cast<int>(std::lround(m_initialH * scale)) : initialSize;
    m_window = SDL_CreateWindow("CustomEngine PIP", initialW, initialH,
                                SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!m_window) {
        CE_LOGE(Platform, "SDL_CreateWindow 실패: %s", SDL_GetError());
        return false;
    }
    m_hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    if (!m_hwnd) {
        CE_LOGE(Platform, "HWND 를 얻지 못했습니다");
        return false;
    }
    HWND hwnd = static_cast<HWND>(m_hwnd);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    SDL_SetWindowHitTest(m_window, PipHitTest, this);
    m_cursors[0] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    m_cursors[1] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
    m_cursors[2] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    m_cursors[3] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NWSE_RESIZE);
    m_cursors[4] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NESW_RESIZE);

    // 일반 PIP 처럼 작업 영역 오른쪽 아래에 둔다
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(m_window, &pw, &ph);
    if (pw <= 0 || ph <= 0) {
        pw = initialW;
        ph = initialH;
    }
    SDL_Rect usable{};
    SDL_GetDisplayUsableBounds(display, &usable);
    const int margin = static_cast<int>(24 * scale);
    // SDL 창 좌표는 Windows 에서 물리 px 라 Win32 화면 좌표와 같다
    if (m_hasSpawnCenter) {
        // 지정 지점 중심 (Win32 물리 px 로 직접 배치)
        const POINT p = PlaceCentered(m_spawnCenter[0], m_spawnCenter[1], pw, ph);
        SetWindowPos(hwnd, nullptr, p.x, p.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        CE_LOGI(Platform, "PIP 생성: 중심 (%d,%d) → 창 (%ld,%ld) %dx%d", m_spawnCenter[0], m_spawnCenter[1], p.x, p.y, pw, ph);
    } else {
        SDL_SetWindowPosition(m_window, usable.x + usable.w - pw - margin, usable.y + usable.h - ph - margin);
    }
    {
        RECT wr{};
        GetWindowRect(hwnd, &wr);
        m_posX = wr.left;
        m_posY = wr.top;
    }
    // 실제로 놓인 모니터 배율 (테두리·창 버튼·가장자리 띠 크기). 이후 바뀌면 DISPLAY_SCALE_CHANGED 에서 다시 맞춘다
    if (const float ws = SDL_GetWindowDisplayScale(m_window); ws > 0.0f) m_dpiScale = ws;

    // 스왑체인 없이 오프스크린 전용 GPU 디바이스
#ifdef NDEBUG
    const bool gpuDebug = false;
#else
    const bool gpuDebug = true;
#endif
    if (!m_gpu.Init(nullptr, gpuDebug)) return false;

    if (!m_renderer.Init(m_gpu, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)) return false;
    // --scene 이 있으면 그 씬(에디터에서 PIP 로 플레이), 없으면 회전하는 녹색 큐브 데모
    RegisterEngineTypes();
    Project::Initialize();
    if (!Vfs::MountPackagedOrReport(Project::ContentDir())) return false; // 콘텐츠 묶음 파일 (docs/PACKAGE_PROTECTION.md)
    AssetManager::Initialize(Project::ContentDir());
    Audio::Init();
    LoadSceneFromArgs(m_world, argc, argv, BuildPipDemoWorld);
    Input::SetEnabled(false);
    m_world.BeginPlay();
    if (!CreateTargets(static_cast<uint32_t>(pw), static_cast<uint32_t>(ph))) return false;

    // 트레이에서 띄울 땐 포커스를 뺏지 않는다 (SetActivateOnShow). 클릭하면 평소대로 활성화된다
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, m_activateOnShow ? "1" : "0");
    SDL_ShowWindow(m_window);
    if (m_ownHotkeys && !Project::IsPackaged()) {
        m_hotkeys.Bind("Ctrl+Alt+F9", [this] { ToggleRecording(); }, "동영상 녹화 시작/정지");
        m_hotkeys.Start();
    }
    if (startRecording) ToggleRecording();
    m_startTicks = m_lastTicks = SDL_GetTicksNS();
    CE_LOGI(Platform, "PIP 초기화 완료 (백엔드 %s, %ux%u px)", m_gpu.BackendName(), m_width, m_height);
    return true;
#endif
}

bool PipApp::CreateTargets(uint32_t width, uint32_t height)
{
    ReleaseTargets();
    m_width = width;
    m_height = height;
    m_superSample = static_cast<uint64_t>(width) * height <= kSuperSampleMaxPixels ? 2u : 1u;
    const uint32_t rw = width * m_superSample, rh = height * m_superSample;

    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = rw;
    ti.height = rh;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    ti.props = SDL_CreateProperties(); // D3D12 최적 클리어 값 = 완전 투명
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT, 0.0f);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT, 0.0f);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT, 0.0f);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT, 0.0f);
    m_color = SDL_CreateGPUTexture(m_gpu.Device(), &ti);
    SDL_DestroyProperties(ti.props);
    m_depth = m_renderer.CreateDepthTexture(rw, rh);

    SDL_GPUTransferBufferCreateInfo tb{};
    tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tb.size = rw * rh * 4;
    m_readback = SDL_CreateGPUTransferBuffer(m_gpu.Device(), &tb);
    if (!m_color || !m_depth || !m_readback) {
        CE_LOGE(Platform, "PIP 렌더 타깃 생성 실패: %s", SDL_GetError());
        return false;
    }

    BuildFrame();
    LayoutButtons();

#ifdef _WIN32
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = static_cast<LONG>(width);
    bi.bmiHeader.biHeight = -static_cast<LONG>(height); // 위에서 아래로
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(mem);
        CE_LOGE(Platform, "DIB 생성 실패");
        return false;
    }
    m_oldBitmap = SelectObject(mem, dib);
    m_memDC = mem;
    m_dib = dib;
    m_dibBits = static_cast<uint8_t*>(bits);
#endif
    return true;
}

void PipApp::ReleaseTargets()
{
    SDL_GPUDevice* d = m_gpu.Device();
    if (d) {
        if (m_color) SDL_ReleaseGPUTexture(d, m_color);
        if (m_depth) SDL_ReleaseGPUTexture(d, m_depth);
        if (m_readback) SDL_ReleaseGPUTransferBuffer(d, m_readback);
    }
    m_color = m_depth = nullptr;
    m_readback = nullptr;
#ifdef _WIN32
    if (m_memDC) {
        SelectObject(static_cast<HDC>(m_memDC), static_cast<HGDIOBJ>(m_oldBitmap));
        DeleteObject(static_cast<HBITMAP>(m_dib));
        DeleteDC(static_cast<HDC>(m_memDC));
    }
#endif
    m_memDC = m_dib = m_oldBitmap = nullptr;
    m_dibBits = nullptr;
}

SDL_AppResult PipApp::HandleEvent(const SDL_Event& e)
{
    // 게임 키보드 입력: PIP 창에 키보드 포커스가 있을 때만 (마우스는 창 이동·크기·UI 클릭 몫이라 넘기지 않는다)
    if (m_window && (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED || e.type == SDL_EVENT_WINDOW_FOCUS_LOST) &&
        e.window.windowID == SDL_GetWindowID(m_window))
        Input::SetEnabled(e.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
    if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && Input::IsEnabled()) Input::ProcessEvent(e);
    switch (e.type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.key == SDLK_ESCAPE) return SDL_APP_SUCCESS;
        break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        // Alt+F4 등 창 관리자의 닫기 요청 → 닫기(X) 버튼과 같은 경로 (트레이 모드면 PIP 만 닫고 트레이 상주)
        if (m_window && e.window.windowID == SDL_GetWindowID(m_window)) {
            CE_LOGI(Platform, "PIP 닫기 요청 (Alt+F4 등)");
            return SDL_APP_SUCCESS;
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        // 배율이 다른 모니터로 옮겼거나 배율 설정이 바뀜 → 테두리·창 버튼·가장자리 띠를 새 배율로.
        // 창 픽셀 크기는 그대로 (테두리 없는 고정 크기 창이라 SDL 이 WM_DPICHANGED 에서도 크기를 유지)
        if (m_window && e.window.windowID == SDL_GetWindowID(m_window)) {
            const float s = SDL_GetWindowDisplayScale(m_window);
            if (s > 0.0f && s != m_dpiScale) {
                m_dpiScale = s;
                if (m_width) {
                    BuildFrame();
                    LayoutButtons();
                }
                CE_LOGI(Platform, "PIP 배율 변경: %.2f", s);
            }
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        if (m_resizeEdge || m_resizeLocked) break;
#ifdef _WIN32
        // 중심을 유지한 채 가로·세로를 같은 배율로. 모니터보다 커지면 비율 유지한 채 모니터에 맞춘다
        const RECT mon = MonitorRectOf(static_cast<HWND>(m_hwnd));
        const float monW = static_cast<float>(mon.right - mon.left), monH = static_cast<float>(mon.bottom - mon.top);
        float f = std::pow(1.15f, e.wheel.y);
        f = std::min({ f, monW / static_cast<float>(m_width), monH / static_cast<float>(m_height) });
        const float lo = static_cast<float>(kMinSize);
        const int32_t w = static_cast<int32_t>(std::clamp(static_cast<float>(m_width) * f, std::min(lo, monW), monW));
        const int32_t h = static_cast<int32_t>(std::clamp(static_cast<float>(m_height) * f, std::min(lo, monH), monH));
        int32_t x = m_posX + (static_cast<int32_t>(m_width) - w) / 2;
        int32_t y = m_posY + (static_cast<int32_t>(m_height) - h) / 2;
        x = std::clamp(x, static_cast<int32_t>(mon.left), static_cast<int32_t>(mon.right) - w); // 화면 밖으로 밀려나지 않게
        y = std::clamp(y, static_cast<int32_t>(mon.top), static_cast<int32_t>(mon.bottom) - h);
        m_pendingX = x;
        m_pendingY = y;
        m_pendingW = static_cast<uint32_t>(w);
        m_pendingH = static_cast<uint32_t>(h);
        m_hasPendingPos = true;
#endif
        break;
    }
#ifdef _WIN32
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        if (e.button.button != SDL_BUTTON_LEFT) break;
        // 지금 커서가 아니라 이벤트가 난 지점으로 판정 (프레임 대기 중 커서가 움직여도 누른 곳 기준)
        POINT pt{ static_cast<LONG>(std::lround(e.button.x)), static_cast<LONG>(std::lround(e.button.y)) };
        RECT wr{};
        if (!ClientToScreen(static_cast<HWND>(m_hwnd), &pt) || !GetWindowRect(static_cast<HWND>(m_hwnd), &wr)) break;
        if (const uint32_t btn = ButtonAt(pt.x, pt.y)) { // 창 버튼: 뗄 때 같은 버튼 위면 실행
            m_pressedButton = m_hotButton = btn;
            m_buttonsDirty = true;
            SDL_CaptureMouse(true);
            break;
        }
        m_resizeEdge = EdgeAt(pt.x, pt.y);
        if (!m_resizeEdge) {
            m_uiDown = UIBlocksAt(pt.x, pt.y); // 게임 UI 위 누름 (뗄 때 UISystem 이 클릭 판정)
            break;
        }
        m_resizeStartCursor[0] = pt.x;
        m_resizeStartCursor[1] = pt.y;
        m_resizeStartRect[0] = wr.left;
        m_resizeStartRect[1] = wr.top;
        m_resizeStartRect[2] = wr.right;
        m_resizeStartRect[3] = wr.bottom;
        SDL_CaptureMouse(true); // 창 밖으로 끌어도 놓는 순간을 받는다
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.button == SDL_BUTTON_LEFT && m_uiDown) {
            m_uiDown = false;
            m_uiReleasePending = true; // 한 프레임 안에 눌렀다 뗀 클릭도 UISystem 이 누름을 보게 한 프레임 유지
        }
        if (e.button.button == SDL_BUTTON_LEFT && m_pressedButton) {
            POINT pt{ static_cast<LONG>(std::lround(e.button.x)), static_cast<LONG>(std::lround(e.button.y)) };
            const uint32_t pressed = m_pressedButton;
            const uint32_t under = ClientToScreen(static_cast<HWND>(m_hwnd), &pt) ? ButtonAt(pt.x, pt.y) : 0;
            m_pressedButton = 0;
            m_buttonsDirty = true;
            SDL_CaptureMouse(false);
            if (under == pressed) {
                if (pressed == kButtonClose) {
                    CE_LOGI(Platform, "PIP 닫기 버튼");
                    return SDL_APP_SUCCESS; // Esc 와 같은 경로 (트레이 모드면 PIP 만 닫힘)
                }
                CE_LOGI(Platform, "PIP 최소화 버튼");
                Minimize();
            }
            break;
        }
        if (e.button.button == SDL_BUTTON_LEFT && m_resizeEdge) {
            UpdateResize(); // 마지막 위치 반영
            m_resizeEdge = 0;
            SDL_CaptureMouse(false);
        }
        break;
#endif
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

void PipApp::BuildFrame()
{
    // 둥근 사각형: 안쪽은 옅은 반투명 바탕, 가장자리는 반투명 선. SDF 로 1px 안티에일리어싱
    m_frame.assign(static_cast<size_t>(m_width) * m_height * 4, 0);
    const float s = m_dpiScale;
    const float hx = m_width * 0.5f - kFrameInset * s, hy = m_height * 0.5f - kFrameInset * s;
    const float r = std::min(kFrameRadius * s, std::min(hx, hy));
    const float border = std::max(kFrameBorder * s, 1.0f);
    for (uint32_t y = 0; y < m_height; ++y) {
        uint8_t* out = m_frame.data() + static_cast<size_t>(y) * m_width * 4;
        const float py = static_cast<float>(y) + 0.5f - m_height * 0.5f;
        for (uint32_t x = 0; x < m_width; ++x, out += 4) {
            const float px = static_cast<float>(x) + 0.5f - m_width * 0.5f;
            const float d = RoundRectSdf(px, py, hx, hy, r);
            const float inside = std::clamp(0.5f - d, 0.0f, 1.0f);                // 도형 커버리지
            const float line = inside * std::clamp(d + border + 0.5f, 0.0f, 1.0f); // 가장자리 띠
            const float fa = (inside - line) * kFrameFillA;
            const float la = line * kFrameLineA;
            float c[3];
            for (int i = 0; i < 3; ++i) c[i] = kFrameLine[i] * la + kFrameFill[i] * fa; // 알파 곱셈
            out[0] = static_cast<uint8_t>(std::lround(c[2] * 255.0f));
            out[1] = static_cast<uint8_t>(std::lround(c[1] * 255.0f));
            out[2] = static_cast<uint8_t>(std::lround(c[0] * 255.0f));
            out[3] = static_cast<uint8_t>(std::lround(std::min(la + fa, 1.0f) * 255.0f));
        }
    }
}

void PipApp::UpdateHover(float dt)
{
    bool over = false;
#ifdef _WIN32
    // 투명 픽셀은 마우스 메시지를 받지 않으므로 커서 위치를 직접 확인한다
    POINT pt{};
    RECT wr{};
    if (GetCursorPos(&pt) && GetWindowRect(static_cast<HWND>(m_hwnd), &wr)) over = PtInRect(&wr, pt) != FALSE;
    // 버튼 위 강조 (누르고 있는 동안 버튼 밖으로 나가면 강조를 끈다)
    uint32_t hot = over ? ButtonAt(pt.x, pt.y) : 0;
    if (m_pressedButton && hot != m_pressedButton) hot = 0;
    if (m_pressedButton && !PrimaryButtonHeld()) { // 놓침 이벤트 대비
        m_pressedButton = 0;
        SDL_CaptureMouse(false);
        m_buttonsDirty = true;
    }
    if (hot != m_hotButton) {
        m_hotButton = hot;
        m_buttonsDirty = true;
    }
#endif
    if (m_resizeEdge) over = true; // 줄이다가 커서가 창 밖에 있어도 테두리 유지
    const float rate = over ? dt / kFadeInSec : -dt / kFadeOutSec;
    m_hover = std::clamp(m_hover + rate, 0.0f, 1.0f);
}

void PipApp::UpdateResize()
{
#ifdef _WIN32
    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    if (m_resizeEdge && !PrimaryButtonHeld()) { // 놓침 이벤트 대비
        m_resizeEdge = 0;
        SDL_CaptureMouse(false);
    }

    if (m_resizeEdge) {
        // 잡은 변만 움직이고 반대쪽 변은 고정. 최소 크기에서 멈추고, 키울 때는 모니터 가장자리까지
        // (이미 화면 밖에 걸쳐 있던 변은 그 위치까지 허용)
        const int dx = pt.x - m_resizeStartCursor[0], dy = pt.y - m_resizeStartCursor[1];
        const int sl = m_resizeStartRect[0], st = m_resizeStartRect[1], sr = m_resizeStartRect[2], sb = m_resizeStartRect[3];
        int l = sl, t = st, r = sr, b = sb;
        const RECT mon = MonitorRectOf(static_cast<HWND>(m_hwnd));
        const int mn = static_cast<int>(kMinSize);
        if (m_resizeEdge & kEdgeLeft) l = std::min(std::max(l + dx, std::min<int>(mon.left, sl)), r - mn);
        if (m_resizeEdge & kEdgeRight) r = std::max(std::min(r + dx, std::max<int>(mon.right, sr)), l + mn);
        if (m_resizeEdge & kEdgeTop) t = std::min(std::max(t + dy, std::min<int>(mon.top, st)), b - mn);
        if (m_resizeEdge & kEdgeBottom) b = std::max(std::min(b + dy, std::max<int>(mon.bottom, sb)), t + mn);
        if (static_cast<uint32_t>(r - l) != m_width || static_cast<uint32_t>(b - t) != m_height || l != m_posX || t != m_posY) {
            m_pendingX = l;
            m_pendingY = t;
            m_pendingW = static_cast<uint32_t>(r - l);
            m_pendingH = static_cast<uint32_t>(b - t);
            m_hasPendingPos = true;
        }
    }

    // 커서 모양: 조절 중이면 잡은 방향, 아니면 가장자리 위일 때만 조절 커서
    const uint32_t e = m_resizeEdge ? m_resizeEdge : EdgeAt(pt.x, pt.y);
    const bool horiz = (e & (kEdgeLeft | kEdgeRight)) != 0, vert = (e & (kEdgeTop | kEdgeBottom)) != 0;
    int idx = 0;
    if (horiz && vert) idx = ((e & kEdgeLeft) != 0) == ((e & kEdgeTop) != 0) ? 3 : 4;
    else if (horiz) idx = 1;
    else if (vert) idx = 2;
    if (idx != m_cursorIndex && m_cursors[idx]) {
        SDL_SetCursor(m_cursors[idx]);
        m_cursorIndex = idx;
    }
#endif
}

bool PipApp::Present(const uint8_t* rgba)
{
#ifdef _WIN32
    // 2x2 평균 → BGRA. 배경이 (0,0,0,0) 이라 평균값이 그대로 알파 곱셈된 색이 된다.
    // 마우스 오버 중이면 큐브 아래에 테두리를 깐다: out = cube + frame * fade * (1 - cubeA)
    const float h = m_hover * m_hover * (3.0f - 2.0f * m_hover); // smoothstep
    const uint32_t fade = static_cast<uint32_t>(std::lround(h * 256.0f));
    constexpr uint32_t kDiv = 256 * 255;
    const uint32_t ss = m_superSample;
    const uint32_t srcW = m_width * ss;
    for (uint32_t y = 0; y < m_height; ++y) {
        const uint8_t* r0 = rgba + static_cast<size_t>(y * ss) * srcW * 4;
        const uint8_t* r1 = r0 + static_cast<size_t>(srcW) * 4 * (ss - 1); // 1배면 같은 줄
        const uint8_t* fr = m_frame.data() + static_cast<size_t>(y) * m_width * 4;
        uint8_t* out = m_dibBits + static_cast<size_t>(y) * m_width * 4;
        const uint32_t step = ss * 4, o = (ss - 1) * 4; // 1배면 같은 픽셀을 네 번 더함
        for (uint32_t x = 0; x < m_width; ++x, r0 += step, r1 += step, out += 4, fr += 4) {
            uint32_t b = (r0[2] + r0[o + 2] + r1[2] + r1[o + 2] + 2) >> 2;
            uint32_t g = (r0[1] + r0[o + 1] + r1[1] + r1[o + 1] + 2) >> 2;
            uint32_t r = (r0[0] + r0[o + 0] + r1[0] + r1[o + 0] + 2) >> 2;
            uint32_t a = (r0[3] + r0[o + 3] + r1[3] + r1[o + 3] + 2) >> 2;
            if (fade && fr[3]) {
                const uint32_t k = fade * (255 - std::min(a, 255u));
                b += fr[0] * k / kDiv;
                g += fr[1] * k / kDiv;
                r += fr[2] * k / kDiv;
                a += fr[3] * k / kDiv;
            }
            // 테두리가 보이는 동안은 둥근 모서리 바깥까지 알파 1(사실상 투명)로 채워
            // 창 가장자리·모서리 전체가 클릭(크기 조절)을 받게 한다
            if (fade && a == 0) a = 1;
            out[0] = static_cast<uint8_t>(std::min(b, 255u));
            out[1] = static_cast<uint8_t>(std::min(g, 255u));
            out[2] = static_cast<uint8_t>(std::min(r, 255u));
            out[3] = static_cast<uint8_t>(std::min(a, 255u));
        }
    }

    // 창 버튼은 큐브 위에 그린다: out = btn * fade + out * (1 - btnA * fade)
    if (fade && !m_buttonLayer.empty()) {
        const int32_t bx = m_buttonRect[0], by = m_buttonRect[1], bw = m_buttonRect[2], bh = m_buttonRect[3];
        for (int32_t y = 0; y < bh; ++y) {
            const uint8_t* src = m_buttonLayer.data() + static_cast<size_t>(y) * bw * 4;
            uint8_t* out = m_dibBits + (static_cast<size_t>(by + y) * m_width + bx) * 4;
            for (int32_t x = 0; x < bw; ++x, src += 4, out += 4) {
                if (!src[3]) continue;
                const uint32_t ba = src[3] * fade; // 0..255*256
                for (int k = 0; k < 4; ++k)
                    out[k] = static_cast<uint8_t>(std::min<uint32_t>((src[k] * fade + out[k] * (kDiv - ba) / 255) >> 8, 255u));
            }
        }
    }

    HWND hwnd = static_cast<HWND>(m_hwnd);
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    // 크기 조절 요청이 없으면 현재 위치 그대로 (끌어서 옮긴 위치 반영)
    if (!m_hasPendingPos) {
        m_posX = wr.left;
        m_posY = wr.top;
    }
    m_hasPendingPos = false;
    // UpdateLayeredWindow 만으로는 SDL 이 바뀐 위치·크기를 모른다. 그러면 SDL 이 예전 위치로
    // 되돌리거나 예전 크기 밖의 클릭을 버리므로, 바뀔 때는 SetWindowPos 로 먼저 알려 준다
    if (wr.left != m_posX || wr.top != m_posY || wr.right - wr.left != static_cast<LONG>(m_width) ||
        wr.bottom - wr.top != static_cast<LONG>(m_height))
        SetWindowPos(hwnd, nullptr, m_posX, m_posY, static_cast<int>(m_width), static_cast<int>(m_height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    POINT dst{ m_posX, m_posY };
    SIZE size{ static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
    POINT src{ 0, 0 };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    HDC screen = GetDC(nullptr);
    const BOOL ok = UpdateLayeredWindow(hwnd, screen, &dst, &size, static_cast<HDC>(m_memDC), &src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (!ok) CE_LOGE(Platform, "UpdateLayeredWindow 실패 (%lu)", GetLastError());
    return ok != FALSE;
#else
    (void)rgba;
    return false;
#endif
}

SDL_AppResult PipApp::Tick()
{
    const Uint64 frameStart = SDL_GetTicksNS();
    m_hotkeys.Poll();
    // 최소화·숨김 중엔 그리지 않는다 (위치 계산도 -32000 좌표가 되므로 건너뜀).
    // 단 녹화 중이면 영상이 멈추거나 --record-seconds 가 끝나지 않으므로 화면 표시만 빼고 계속 그린다
    const bool shown = IsShown();
    const bool idle = !shown && !m_recorder.IsRecording();
    if (idle != m_audioPaused) { // 숨기면 월드와 함께 소리도 멈춘다
        Audio::SetPaused(idle);
        m_audioPaused = idle;
    }
    if (idle) {
        m_lastTicks = frameStart;
        SDL_Delay(15);
        return SDL_APP_CONTINUE;
    }
    if (shown) UpdateResize();
    if (shown && m_hasPendingPos) {
        m_posX = m_pendingX;
        m_posY = m_pendingY;
        if (m_pendingW != m_width || m_pendingH != m_height) {
            SDL_WaitForGPUIdle(m_gpu.Device());
            if (!CreateTargets(m_pendingW, m_pendingH)) return SDL_APP_FAILURE;
        }
    }
    if (shown) UpdateHover(static_cast<float>(frameStart - m_lastTicks) * 1e-9f);
    if (m_buttonsDirty) BuildButtons();
    const float dt = std::min(static_cast<float>(frameStart - m_lastTicks) * 1e-9f, 0.05f);
    m_lastTicks = frameStart;

    // 게임 로직 진행 (PIP 창은 마우스를 창 이동·크기 조절에 쓰므로 게임 입력은 꺼 둔다)
    if (shown) UpdateUIPointer();
    m_world.Tick(dt);
    GC::Tick(dt); // 증분 GC (트레이 모드도 이 PIP Tick 을 쓴다)
    Input::EndFrame(); // 이번 프레임 눌림 순간 초기화
    Audio::Update();

    if (m_orbit || !m_world.GetActiveCamera(m_camera)) {
        // 원점 주위를 천천히 도는 카메라
        const float t = static_cast<float>(frameStart - m_startTicks) * 1e-9f;
        const float a = t * kOrbitSpeed;
        m_camera = Camera{};
        m_camera.pos[0] = std::sin(a) * std::cos(kOrbitElevation) * kOrbitDistance;
        m_camera.pos[1] = std::sin(kOrbitElevation) * kOrbitDistance;
        m_camera.pos[2] = std::cos(a) * std::cos(kOrbitElevation) * kOrbitDistance;
        const float origin[3] = { 0, 0, 0 };
        m_camera.LookAt(origin);
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu.Device());
    if (!cmd) return SDL_APP_FAILURE;
    RenderOptions ro;
    ro.useWorldBackground = false; // 하늘은 투명 → 바탕화면이 비친다
    ro.clearColor = kTransparent;
    m_renderer.Render(cmd, m_color, m_depth, m_width * m_superSample, m_height * m_superSample, m_world, m_camera, ro);

    const uint32_t rw = m_width * m_superSample, rh = m_height * m_superSample;
    if (!shown) { // 숨김 + 녹화: 화면 표시(읽어 오기·UpdateLayeredWindow)는 건너뛰고 녹화만
        SDL_SubmitGPUCommandBuffer(cmd);
        m_recorder.Capture(m_color, rw, rh, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
        constexpr Uint64 kHiddenFrameNs = 16'666'667;
        const Uint64 spent = SDL_GetTicksNS() - frameStart;
        if (spent < kHiddenFrameNs) SDL_DelayPrecise(kHiddenFrameNs - spent);
        return SDL_APP_CONTINUE;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region{};
    region.texture = m_color;
    region.w = rw;
    region.h = rh;
    region.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = m_readback;
    dst.pixels_per_row = rw;
    dst.rows_per_layer = rh;
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence) return SDL_APP_FAILURE;
    SDL_WaitForGPUFences(m_gpu.Device(), true, &fence, 1);
    SDL_ReleaseGPUFence(m_gpu.Device(), fence);

    const auto* pixels = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(m_gpu.Device(), m_readback, false));
    if (pixels) {
        Present(pixels);
        SDL_UnmapGPUTransferBuffer(m_gpu.Device(), m_readback);
    }
    if (m_recorder.IsRecording()) m_recorder.Capture(m_color, rw, rh, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);

    ++m_frameCount;
    if (m_maxFrames && m_frameCount >= m_maxFrames) {
        CE_LOGI(Platform, "%llu 프레임 완료, 종료 (%ux%u px)", static_cast<unsigned long long>(m_frameCount), m_width, m_height);
        return SDL_APP_SUCCESS;
    }

    // 스왑체인 VSync 가 없으므로 약 60 FPS 로 직접 맞춘다
    constexpr Uint64 kFrameNs = 16'666'667;
    const Uint64 elapsed = SDL_GetTicksNS() - frameStart;
    if (elapsed < kFrameNs) SDL_DelayPrecise(kFrameNs - elapsed);
    return SDL_APP_CONTINUE;
}

void PipApp::Shutdown()
{
    m_hotkeys.Stop();
    m_recorder.Stop();
    if (m_gpu.Device()) {
        SDL_WaitForGPUIdle(m_gpu.Device());
        ReleaseTargets();
        m_renderer.Shutdown();
    }
    m_gpu.Shutdown();
    for (SDL_Cursor*& c : m_cursors) {
        if (c) SDL_DestroyCursor(c);
        c = nullptr;
    }
    if (m_window) SDL_DestroyWindow(m_window);
    m_window = nullptr;
}

} // namespace ce::game
