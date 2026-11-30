#include "GameApp.h"
#include "ce/Log.h"
#include <algorithm>
#include <cmath>

namespace ce::game {

namespace {

constexpr float kEyeHeight = 1.7f;
constexpr float kPlayerHeight = 1.8f;
constexpr float kPlayerRadius = 0.3f;  // 충돌용 반 폭 (XZ 정사각형으로 근사)
constexpr float kWalkSpeed = 4.5f;     // m/s
constexpr float kRunMultiplier = 2.0f;
constexpr float kJumpSpeed = 6.5f;     // 약 1.2m 점프
constexpr float kGravity = 18.0f;      // m/s², 게임 감각용으로 실제보다 크게
constexpr float kLookSensitivity = 0.0025f; // 라디안/픽셀
constexpr float kMaxPitch = 1.5533f;   // 89도
constexpr float kSkin = 0.001f;
} // namespace

bool GameApp::Init(int argc, char** argv)
{
    bool fullscreen = false;
    int reqW = 1280, reqH = 720;
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--frames") == 0 && i + 1 < argc) m_maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);
        if (SDL_strcmp(argv[i], "--fullscreen") == 0) fullscreen = true;
        if (SDL_strcmp(argv[i], "--res") == 0 && i + 1 < argc) SDL_sscanf(argv[i + 1], "%dx%d", &reqW, &reqH);
    }

    SDL_SetAppMetadata("CustomEngine Game", "0.1", "dev.customengine.game");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        CE_LOG_ERROR("SDL_Init 실패: %s", SDL_GetError());
        return false;
    }

    // --res 는 논리 크기(DPI 배율 적용 전)
    const float dpi = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    const float scale = dpi > 0.0f ? dpi : 1.0f;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN; // 모드 미지정 = 테두리 없는 데스크톱 전체 화면
    m_window = SDL_CreateWindow("CustomEngine Game", static_cast<int>(reqW * scale), static_cast<int>(reqH * scale), flags);
    if (!m_window) {
        CE_LOG_ERROR("SDL_CreateWindow 실패: %s", SDL_GetError());
        return false;
    }
    SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(m_window);

#ifdef NDEBUG
    const bool gpuDebug = false;
#else
    const bool gpuDebug = true;
#endif
    if (!m_gpu.Init(m_window, gpuDebug)) return false;
    SDL_SetGPUSwapchainParameters(m_gpu.Device(), m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);

    m_scene = MakeDemoScene();
    if (!m_renderer.Init(m_gpu, m_gpu.SwapchainFormat(), m_scene)) return false;

    SetMouseCaptured(true);
    m_lastTicks = SDL_GetTicksNS();
    CE_LOG_INFO("게임 초기화 완료 (백엔드 %s)", m_gpu.BackendName());
    return true;
}

void GameApp::SetMouseCaptured(bool captured)
{
    // 상대 마우스 모드: 커서를 숨기고 창 안에 가둔 채 이동량만 받는다 (FPS 시점)
    SDL_SetWindowRelativeMouseMode(m_window, captured);
    m_mouseCaptured = captured;
    m_mouseDX = m_mouseDY = 0.0f;
}

SDL_AppResult GameApp::HandleEvent(const SDL_Event& e)
{
    switch (e.type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.key == SDLK_ESCAPE) return SDL_APP_SUCCESS;
        if (!e.key.repeat && (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            const bool fs = (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(m_window, !fs);
        }
        if (!e.key.repeat && e.key.key == SDLK_SPACE && m_player.onGround) {
            m_player.velY = kJumpSpeed;
            m_player.onGround = false;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (m_mouseCaptured) {
            m_mouseDX += e.motion.xrel;
            m_mouseDY += e.motion.yrel;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (!m_mouseCaptured) SetMouseCaptured(true); // 다른 창으로 갔다 돌아오면 클릭으로 다시 잡는다
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        SetMouseCaptured(false);
        break;
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

bool GameApp::Overlaps(const SceneBox& b) const
{
    const float* p = m_player.pos;
    return p[0] + kPlayerRadius > b.center[0] - b.half[0] && p[0] - kPlayerRadius < b.center[0] + b.half[0] &&
           p[1] + kPlayerHeight > b.center[1] - b.half[1] && p[1] < b.center[1] + b.half[1] &&
           p[2] + kPlayerRadius > b.center[2] - b.half[2] && p[2] - kPlayerRadius < b.center[2] + b.half[2];
}

// 축 하나씩 움직이고 겹친 상자 면에 붙인다 (축 분리 AABB 충돌)
void GameApp::MoveAxis(int axis, float delta)
{
    if (delta == 0.0f) return;
    float& p = m_player.pos[axis];
    p += delta;
    const float extentMin = axis == 1 ? 0.0f : kPlayerRadius;          // 위치 → 플레이어 AABB 최솟값까지
    const float extentMax = axis == 1 ? kPlayerHeight : kPlayerRadius; // 위치 → 최댓값까지
    for (const SceneBox& b : m_scene.boxes) {
        if (!Overlaps(b)) continue;
        if (delta > 0.0f) {
            p = b.center[axis] - b.half[axis] - extentMax - kSkin;
            if (axis == 1) m_player.velY = 0.0f; // 머리 부딪힘
        } else {
            p = b.center[axis] + b.half[axis] + extentMin + kSkin;
            if (axis == 1) { m_player.velY = 0.0f; m_player.onGround = true; } // 상자 위에 착지
        }
    }
}

void GameApp::UpdatePlayer(float dt)
{
    Player& pl = m_player;
    pl.yaw += m_mouseDX * kLookSensitivity;
    pl.pitch = std::clamp(pl.pitch - m_mouseDY * kLookSensitivity, -kMaxPitch, kMaxPitch);
    m_mouseDX = m_mouseDY = 0.0f;

    const bool* keys = SDL_GetKeyboardState(nullptr);
    const float fw = (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f);
    const float rt = (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f);
    float mx = std::sin(pl.yaw) * fw + std::cos(pl.yaw) * rt; // 수평 이동만 (위를 봐도 날지 않음)
    float mz = -std::cos(pl.yaw) * fw + std::sin(pl.yaw) * rt;
    const float len = std::sqrt(mx * mx + mz * mz);
    if (len > 1.0f) { mx /= len; mz /= len; }
    const bool run = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
    const float speed = kWalkSpeed * (run ? kRunMultiplier : 1.0f);

    MoveAxis(0, mx * speed * dt);
    MoveAxis(2, mz * speed * dt);

    pl.velY -= kGravity * dt;
    pl.onGround = false;
    MoveAxis(1, pl.velY * dt);
    if (pl.pos[1] <= 0.0f) { // 바닥면
        pl.pos[1] = 0.0f;
        pl.velY = 0.0f;
        pl.onGround = true;
    }

    // 격자 밖으로 나가지 않게
    const float lim = static_cast<float>(m_scene.gridHalfExtent) - kPlayerRadius;
    pl.pos[0] = std::clamp(pl.pos[0], -lim, lim);
    pl.pos[2] = std::clamp(pl.pos[2], -lim, lim);

    m_camera.pos[0] = pl.pos[0];
    m_camera.pos[1] = pl.pos[1] + kEyeHeight;
    m_camera.pos[2] = pl.pos[2];
    m_camera.yaw = pl.yaw;
    m_camera.pitch = pl.pitch;
}

void GameApp::UpdateTitle(float dt)
{
    m_titleTimer += dt;
    ++m_titleFrames;
    if (m_titleTimer < 0.5f) return;
    char title[128];
    SDL_snprintf(title, sizeof(title), "CustomEngine Game - %.0f FPS (%s)",
                 static_cast<double>(m_titleFrames / m_titleTimer), m_gpu.BackendName());
    SDL_SetWindowTitle(m_window, title);
    m_titleTimer = 0.0f;
    m_titleFrames = 0;
}

SDL_AppResult GameApp::Tick()
{
    const Uint64 now = SDL_GetTicksNS();
    const float dt = std::min(static_cast<float>(now - m_lastTicks) * 1e-9f, 0.05f); // 끊김 시 순간이동 방지
    m_lastTicks = now;

    if (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) {
        SDL_Delay(10);
        return SDL_APP_CONTINUE;
    }

    UpdatePlayer(dt);
    UpdateTitle(dt);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu.Device());
    if (!cmd) return SDL_APP_FAILURE;
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 w = 0, h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &w, &h)) {
        CE_LOG_ERROR("스왑체인 획득 실패: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return SDL_APP_FAILURE;
    }
    if (swapchain) {
        // 창 크기·전체 화면 전환 시 깊이 버퍼를 스왑체인 크기에 맞춘다
        if (!m_depth || w != m_depthW || h != m_depthH) {
            if (m_depth) SDL_ReleaseGPUTexture(m_gpu.Device(), m_depth);
            m_depth = m_renderer.CreateDepthTexture(w, h);
            m_depthW = w;
            m_depthH = h;
        }
        float viewProj[16];
        m_camera.ViewProj(h ? static_cast<float>(w) / static_cast<float>(h) : 1.0f, viewProj);
        m_renderer.Render(cmd, swapchain, m_depth, viewProj);
    }
    SDL_SubmitGPUCommandBuffer(cmd);

    ++m_frameCount;
    if (m_maxFrames && m_frameCount >= m_maxFrames) {
        CE_LOG_INFO("%llu 프레임 완료, 종료 (%ux%u)", static_cast<unsigned long long>(m_frameCount), w, h);
        return SDL_APP_SUCCESS;
    }
    return SDL_APP_CONTINUE;
}

void GameApp::Shutdown()
{
    CE_LOG_INFO("종료 시 플레이어 위치 (%.2f, %.2f, %.2f), yaw %.2f",
                static_cast<double>(m_player.pos[0]), static_cast<double>(m_player.pos[1]),
                static_cast<double>(m_player.pos[2]), static_cast<double>(m_player.yaw));
    if (m_gpu.Device()) {
        SDL_WaitForGPUIdle(m_gpu.Device());
        if (m_depth) SDL_ReleaseGPUTexture(m_gpu.Device(), m_depth);
        m_depth = nullptr;
        m_renderer.Shutdown();
    }
    m_gpu.Shutdown();
    if (m_window) SDL_DestroyWindow(m_window);
    m_window = nullptr;
}

} // namespace ce::game
