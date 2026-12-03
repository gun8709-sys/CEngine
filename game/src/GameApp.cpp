#include "GameApp.h"
#include "ce/Asset.h"
#include "ce/Pak.h"
#include "ce/Audio.h"
#include "ce/Console.h"
#include "ce/DemoScene.h"
#include "ce/GC.h"
#include "ce/Project.h"
#include "ce/Steam.h"
#include "ce/Input.h"
#include "ce/InputSim.h"
#include "ce/Log.h"
#include "ce/Serialization.h"
#if CE_WITH_DEV_TOOLS
#include "ce/dev/Capture.h"
#endif

#include <algorithm>

namespace ce::game {

void LoadSceneFromArgs(World& world, int argc, char** argv, void (*fallback)(World&))
{
    std::string path;
    for (int i = 1; i + 1 < argc; ++i)
        if (SDL_strcmp(argv[i], "--scene") == 0) path = argv[i + 1];
    // 묶음 파일을 쓰는 패키지에서는 묶음 파일 안 씬만 (외부 씬 파일로 서명 검사를 우회하지 않게)
    if (!path.empty() && Vfs::IsMounted() && !Vfs::IsProtectedPath(path)) {
        CE_LOGW(Game, "--scene 무시: 묶음 파일 밖 경로 %s", path.c_str());
        path.clear();
    }
    if (path.empty()) {
        const std::string def = Project::StartScenePath(); // 패키지: game.json 의 시작 씬
        if (Vfs::Exists(def) && (!Vfs::IsMounted() || Vfs::IsProtectedPath(def))) path = def; // 묶음 파일 안일 수 있다
    }
    if (!path.empty() && Serialization::LoadWorld(world, path)) return;
    if (!path.empty()) CE_LOGW(Game, "씬을 읽지 못해 기본 씬으로 시작합니다: %s", path.c_str());
    fallback(world);
}

bool GameApp::Init(int argc, char** argv)
{
    Project::Initialize();
    const ProjectSettings& ps = Project::Settings();
    bool fullscreen = ps.fullscreen;
    int reqW = ps.windowWidth, reqH = ps.windowHeight;
    m_title = ps.gameName;
    bool startRecording = false;
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--frames") == 0 && i + 1 < argc) m_maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);
        if (SDL_strcmp(argv[i], "--fullscreen") == 0) fullscreen = true;
        if (SDL_strcmp(argv[i], "--res") == 0 && i + 1 < argc) SDL_sscanf(argv[i + 1], "%dx%d", &reqW, &reqH);
        if (SDL_strcmp(argv[i], "--title") == 0 && i + 1 < argc) m_title = argv[i + 1];
        if (SDL_strcmp(argv[i], "--record") == 0) {
            startRecording = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') m_recordOptions.path = argv[++i];
        }
        if (SDL_strcmp(argv[i], "--record-fps") == 0 && i + 1 < argc) m_recordOptions.fps = static_cast<uint32_t>(SDL_atoi(argv[i + 1]));
        if (SDL_strcmp(argv[i], "--record-seconds") == 0 && i + 1 < argc) m_recordOptions.maxSeconds = static_cast<float>(SDL_atof(argv[i + 1]));
    }

    SDL_SetAppMetadata(ps.gameName.c_str(), ps.version.c_str(), ps.identifier.c_str());
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1"); // 비활성 창의 UI 도 첫 클릭으로 누를 수 있게
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        CE_LOGE(Game, "SDL_Init 실패: %s", SDL_GetError());
        return false;
    }
    RegisterEngineTypes();
    if (!Vfs::MountPackagedOrReport(Project::ContentDir())) return false; // 콘텐츠 묶음 파일 (docs/PACKAGE_PROTECTION.md)
    AssetManager::Initialize(Project::ContentDir()); // 패키지면 실행 파일 옆 content/
    Audio::Init();

    // --res 는 논리 크기(DPI 배율 적용 전)
    const float dpi = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    const float scale = dpi > 0.0f ? dpi : 1.0f;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN; // 모드 미지정 = 테두리 없는 데스크톱 전체 화면
    m_window = SDL_CreateWindow(m_title.c_str(), static_cast<int>(reqW * scale), static_cast<int>(reqH * scale), flags);
    if (!m_window) {
        CE_LOGE(Game, "SDL_CreateWindow 실패: %s", SDL_GetError());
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
    if (!m_renderer.Init(m_gpu, m_gpu.SwapchainFormat())) return false;

    // Steam (App ID 가 있고 steam_api64.dll 이 있으면). 패키지는 steam_appid.txt 를 패키저가 넣는다
    Steam::SetSearchDir(Project::SteamDllDir());
    Steam::Init(static_cast<uint32_t>(ps.steamAppId), !Project::IsPackaged());

    LoadSceneFromArgs(m_world, argc, argv, BuildDemoWorld);
    m_world.BeginPlay();

    SetMouseCaptured(true);
    // 개발용 녹화 단축키 (배포 패키지에는 없음)
    if (!Project::IsPackaged()) {
        m_hotkeys.Bind("Ctrl+Alt+F9", [this] { ToggleRecording(); }, "동영상 녹화 시작/정지");
        m_hotkeys.Start();
    }
    if (startRecording) ToggleRecording();
    m_lastTicks = SDL_GetTicksNS();
    CE_LOGI(Game, "게임 초기화 완료 (씬 '%s', 백엔드 %s)", m_world.name.c_str(), m_gpu.BackendName());
    return true;
}

void GameApp::ToggleRecording()
{
    if (m_recorder.IsRecording()) {
        m_recorder.Stop();
        return;
    }
    VideoRecorder::Options o = m_recordOptions;
    if (o.path.empty()) o.path = VideoRecorder::DefaultPath("Game");
    m_recorder.Start(m_gpu.Device(), o);
}

void GameApp::SetMouseCaptured(bool captured)
{
    // 상대 마우스 모드: 커서를 숨기고 창 안에 가둔 채 이동량만 받는다 (FPS 시점)
    SDL_SetWindowRelativeMouseMode(m_window, captured);
    m_mouseCaptured = captured;
    Input::SetEnabled(captured);
}

SDL_AppResult GameApp::HandleEvent(const SDL_Event& e)
{
    Input::ProcessEvent(e);
    switch (e.type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.key == SDLK_ESCAPE) return SDL_APP_SUCCESS;
        if (!e.key.repeat && (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            const bool fs = (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(m_window, !fs);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        // 다른 창으로 갔다 돌아오면 클릭으로 다시 잡는다. UI 위 클릭이거나 메뉴 캔버스(커서 표시)면 UI 가 받는다
        if (!m_mouseCaptured && !m_world.UI().IsPointerOverUI() && !m_world.UI().WantsCursor()) {
            SetMouseCaptured(true);
            // 다시 잡는 클릭이 조준점(화면 가운데) 아래 UI 버튼을 누르지 않게, 이 버튼을 뗄 때까지 UI 누름을 막는다
            if (e.button.button == SDL_BUTTON_LEFT) m_suppressUIDown = true;
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        SetMouseCaptured(false);
        break;
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

// 게임 UI 포인터: 마우스를 잡았으면 화면 가운데(조준점), 아니면 커서 위치 (렌더 타깃 픽셀)
void GameApp::UpdateUIPointer()
{
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(m_window, &pw, &ph);
    float mx = 0, my = 0;
    const SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    const float density = SDL_GetWindowPixelDensity(m_window);
    const bool held = (buttons & SDL_BUTTON_LMASK) != 0;
    if (!held) m_suppressUIDown = false; // 다시 잡은 클릭을 뗐다
    const bool down = held && !m_suppressUIDown;
    UISystem& ui = m_world.UI();
    float simX = 0, simY = 0;
    bool simDown = false;
    if (InputSim::GetPointer(simX, simY, simDown)) { // 개발용 가상 포인터 (렌더 픽셀)
        ui.SetPointer(simX, simY, simDown, true, static_cast<float>(pw), static_cast<float>(ph));
        return;
    }
    if (m_mouseCaptured) ui.SetPointer(pw * 0.5f, ph * 0.5f, down, true, static_cast<float>(pw), static_cast<float>(ph));
    else ui.SetPointer(mx * density, my * density, down, (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MOUSE_FOCUS) != 0, static_cast<float>(pw), static_cast<float>(ph));
    if (m_mouseCaptured && ui.WantsCursor()) SetMouseCaptured(false); // 메뉴 화면이면 커서를 보인다
}

void GameApp::UpdateTitle(float dt)
{
    if (Project::IsPackaged()) return; // 배포판은 게임 이름만 (창 생성 시 설정)
    m_titleTimer += dt;
    ++m_titleFrames;
    if (m_titleTimer < 0.5f) return;
    char title[256];
    SDL_snprintf(title, sizeof(title), "%s%s - %s - %.0f FPS (%s)", m_recorder.IsRecording() ? "● 녹화 중 - " : "", m_title.c_str(), m_world.name.c_str(),
                 static_cast<double>(m_titleFrames / m_titleTimer), m_gpu.BackendName());
    SDL_SetWindowTitle(m_window, title);
    m_titleTimer = 0.0f;
    m_titleFrames = 0;
}

SDL_AppResult GameApp::Tick()
{
    Console::LimitFrameRate(m_lastTicks); // t.maxfps
    const Uint64 now = SDL_GetTicksNS();
    const float dt = std::min(static_cast<float>(now - m_lastTicks) * 1e-9f, 0.05f); // 끊김 시 순간이동 방지
    m_lastTicks = now;

    m_hotkeys.Poll();
    const bool minimized = (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0;
    if (minimized && !(m_recorder.IsRecording() && m_captureW)) { // 최소화 중에도 녹화 중이면 계속 그린다
        SDL_Delay(10);
        return SDL_APP_CONTINUE;
    }

    UpdateUIPointer();
    m_world.Tick(dt);
    GC::Tick(dt); // 증분 GC (기본 1분 주기, 프레임당 예산 안에서)
    Audio::Update();
    Steam::RunCallbacks();
    Input::EndFrame();
    UpdateTitle(dt);
    if (!m_world.GetActiveCamera(m_camera)) {
        // 카메라가 없으면 원점을 내려다보는 기본 시점
        const float origin[3] = { 0, 0, 0 };
        m_camera = Camera{};
        m_camera.LookAt(origin);
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu.Device());
    if (!cmd) return SDL_APP_FAILURE;
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 w = 0, h = 0;
    if (minimized) { // 최소화 중 녹화: 스왑체인 없이 마지막 크기로 오프스크린에만
        w = m_captureW;
        h = m_captureH;
    } else if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &w, &h)) {
        CE_LOGE(Render, "스왑체인 획득 실패: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return SDL_APP_FAILURE;
    }
    const bool recording = m_recorder.IsRecording() && w && h;
    if (recording && (!m_capture || w != m_captureW || h != m_captureH)) {
        if (m_capture) SDL_ReleaseGPUTexture(m_gpu.Device(), m_capture);
        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = m_gpu.SwapchainFormat();
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = w;
        ti.height = h;
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        m_capture = SDL_CreateGPUTexture(m_gpu.Device(), &ti);
        m_captureW = w;
        m_captureH = h;
    }
    SDL_GPUTexture* target = recording && m_capture ? m_capture : swapchain;
    if (target) {
        // 창 크기·전체 화면 전환 시 깊이 버퍼를 스왑체인 크기에 맞춘다
        if (!m_depth || w != m_depthW || h != m_depthH) {
            if (m_depth) SDL_ReleaseGPUTexture(m_gpu.Device(), m_depth);
            m_depth = m_renderer.CreateDepthTexture(w, h);
            m_depthW = w;
            m_depthH = h;
        }
        m_renderer.Render(cmd, target, m_depth, w, h, m_world, m_camera);
        if (target != swapchain && swapchain) { // 녹화 중: 오프스크린 → 스왑체인
            SDL_GPUBlitInfo blit{};
            blit.source.texture = m_capture;
            blit.source.w = w;
            blit.source.h = h;
            blit.destination.texture = swapchain;
            blit.destination.w = w;
            blit.destination.h = h;
            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
            blit.filter = SDL_GPU_FILTER_NEAREST;
            SDL_BlitGPUTexture(cmd, &blit);
        }
    }
    SDL_SubmitGPUCommandBuffer(cmd);
    if (recording && m_capture) m_recorder.Capture(m_capture, w, h, m_gpu.SwapchainFormat());

    ++m_frameCount;
    if (m_maxFrames && m_frameCount >= m_maxFrames) {
        CE_LOGI(Game, "%llu 프레임 완료, 종료 (%ux%u)", static_cast<unsigned long long>(m_frameCount), w, h);
        return SDL_APP_SUCCESS;
    }
    if (minimized) {
        // 스왑체인(VSync) 대기가 없으므로 그대로 두면 수천 FPS 로 돈다 — 약 60 FPS 로 맞춘다
        constexpr Uint64 kFrameNs = 16'666'667;
        const Uint64 spent = SDL_GetTicksNS() - now;
        if (spent < kFrameNs) SDL_DelayPrecise(kFrameNs - spent);
    }
    return SDL_APP_CONTINUE;
}

#if CE_WITH_DEV_TOOLS
// 개발 도구 game_capture: 지금 월드·카메라를 오프스크린에 한 번 더 그려 PNG 로 (스왑체인은 읽을 수 없는 백엔드가 있음)
bool GameApp::DevCapture(const std::string& pngPath)
{
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(m_window, &pw, &ph);
    if (pw <= 0 || ph <= 0 || !m_gpu.Device()) return false;
    const auto w = static_cast<uint32_t>(pw), h = static_cast<uint32_t>(ph);
    SDL_GPUDevice* device = m_gpu.Device();
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = m_gpu.SwapchainFormat();
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* color = SDL_CreateGPUTexture(device, &ti);
    SDL_GPUTexture* depth = color ? m_renderer.CreateDepthTexture(w, h) : nullptr;
    bool ok = false;
    if (color && depth) {
        if (SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device)) {
            m_renderer.Render(cmd, color, depth, w, h, m_world, m_camera);
            ok = SDL_SubmitGPUCommandBuffer(cmd) && dev::SaveTexturePng(device, color, w, h, ti.format, pngPath);
        }
    }
    if (depth) SDL_ReleaseGPUTexture(device, depth);
    if (color) SDL_ReleaseGPUTexture(device, color);
    if (ok) CE_LOGI(Game, "화면 캡처: %s (%ux%u)", pngPath.c_str(), w, h);
    return ok;
}
#endif

void GameApp::Shutdown()
{
    m_hotkeys.Stop();
    m_recorder.Stop();
    Steam::Shutdown();
    if (m_world.IsPlaying()) m_world.EndPlay();
    CE_LOGI(Game, "종료 시 카메라 위치 (%.2f, %.2f, %.2f)", static_cast<double>(m_camera.pos[0]),
                static_cast<double>(m_camera.pos[1]), static_cast<double>(m_camera.pos[2]));
    if (m_gpu.Device()) {
        SDL_WaitForGPUIdle(m_gpu.Device());
        if (m_depth) SDL_ReleaseGPUTexture(m_gpu.Device(), m_depth);
        if (m_capture) SDL_ReleaseGPUTexture(m_gpu.Device(), m_capture);
        m_depth = m_capture = nullptr;
        m_renderer.Shutdown();
    }
    m_gpu.Shutdown();
    if (m_window) SDL_DestroyWindow(m_window);
    m_window = nullptr;
}

} // namespace ce::game
