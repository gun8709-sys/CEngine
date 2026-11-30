#include "EditorApp.h"
#include "EditorStyle.h"
#include "ce/Log.h"

#include "imgui.h"
#include "imgui_internal.h" // DockBuilder API
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

namespace ce::editor {

bool EditorApp::Init(int argc, char** argv)
{
    bool resetLayoutArg = false;
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--frames") == 0 && i + 1 < argc) m_maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);
        if (SDL_strcmp(argv[i], "--reset-layout") == 0) resetLayoutArg = true;
    }

    ce::InitLog(false);
    SDL_SetAppMetadata("CustomEngine Editor", "0.1", "dev.customengine.editor");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        CE_LOG_ERROR("SDL_Init 실패: %s", SDL_GetError());
        return false;
    }

    const float dpi = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    const float scale = dpi > 0.0f ? dpi : 1.0f;
    m_window = SDL_CreateWindow("CustomEngine Editor", static_cast<int>(1600 * scale), static_cast<int>(900 * scale),
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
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
    if (!m_viewport.Init(m_gpu)) return false;
    const float origin[3] = { 0, 0, 0 };
    m_viewportClient.Camera().LookAt(origin);

    // --- ImGui ---
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_ViewportsEnable;
    io.ConfigDpiScaleFonts = true;
    io.ConfigDpiScaleViewports = true;
    io.ConfigWindowsMoveFromTitleBarOnly = true; // Viewport 안 드래그가 창 이동이 되지 않게

    // 레이아웃은 실행 파일 옆 editor_layout.ini 에 저장 (UE의 EditorLayout.ini 대응)
    m_iniPath = std::string(SDL_GetBasePath()) + "editor_layout.ini";
    if (resetLayoutArg) SDL_RemovePath(m_iniPath.c_str());
    io.IniFilename = m_iniPath.c_str();

    ApplyEditorStyle(scale);
    LoadEditorFonts();

    ImGui_ImplSDL3_InitForSDLGPU(m_window);
    ImGui_ImplSDLGPU3_InitInfo init{};
    init.Device = m_gpu.Device();
    init.ColorTargetFormat = m_gpu.SwapchainFormat();
    init.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    init.SwapchainComposition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    init.PresentMode = SDL_GPU_PRESENTMODE_VSYNC;
    ImGui_ImplSDLGPU3_Init(&init);

    m_startTicks = SDL_GetTicksNS();
    CE_LOG_INFO("에디터 초기화 완료 (백엔드 %s, 배율 %.2f)", m_gpu.BackendName(), static_cast<double>(scale));
    return true;
}

SDL_AppResult EditorApp::HandleEvent(const SDL_Event& event)
{
    ImGui_ImplSDL3_ProcessEvent(&event);
    m_viewportClient.OnSdlEvent(event);
    if (event.type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS;
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(m_window))
        return SDL_APP_SUCCESS;
    return SDL_APP_CONTINUE;
}

void EditorApp::DrawMainMenu()
{
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("파일")) {
        ImGui::MenuItem("새 레벨", "Ctrl+N", false, false);
        ImGui::MenuItem("레벨 열기...", "Ctrl+O", false, false);
        ImGui::MenuItem("저장", "Ctrl+S", false, false);
        ImGui::Separator();
        if (ImGui::MenuItem("종료", "Alt+F4")) m_quit = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("편집")) {
        ImGui::MenuItem("실행 취소", "Ctrl+Z", false, false);
        ImGui::MenuItem("다시 실행", "Ctrl+Y", false, false);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("창")) {
        ImGui::MenuItem(kViewportWindow, nullptr, &m_panels.viewport);
        ImGui::MenuItem(kOutlinerWindow, nullptr, &m_panels.outliner);
        ImGui::MenuItem(kDetailsWindow, nullptr, &m_panels.details);
        ImGui::Separator();
        if (ImGui::MenuItem("레이아웃 초기화")) m_resetLayout = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("도움말")) {
        ImGui::MenuItem("ImGui 데모 창 (스타일 편집기 포함)", nullptr, &m_showDemo);
        ImGui::EndMenu();
    }
    char fps[32];
    SDL_snprintf(fps, sizeof(fps), "%.0f FPS", static_cast<double>(ImGui::GetIO().Framerate));
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(fps).x - 16.0f);
    ImGui::TextDisabled("%s", fps);
    ImGui::EndMainMenuBar();
}

// UE 기본 배치 근사: 가운데 Viewport, 오른쪽 위 Outliner, 오른쪽 아래 Details
void EditorApp::BuildDefaultLayout(unsigned int dockspaceId)
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, vp->WorkSize);

    ImGuiID center = dockspaceId;
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.22f, nullptr, &center);
    ImGuiID rightBottom = 0;
    const ImGuiID rightTop = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.45f, nullptr, &rightBottom);

    ImGui::DockBuilderDockWindow(kViewportWindow, center);
    ImGui::DockBuilderDockWindow(kOutlinerWindow, rightTop);
    ImGui::DockBuilderDockWindow(kDetailsWindow, rightBottom);
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorApp::DrawDockSpace()
{
    const ImGuiID id = ImGui::GetID("EditorDockSpace");
    // 저장된 레이아웃이 없거나(첫 실행) 초기화 요청 시 기본 배치를 만든다
    ImGuiDockNode* node = ImGui::DockBuilderGetNode(id);
    if (m_resetLayout || node == nullptr) {
        BuildDefaultLayout(id);
        m_panels = PanelVisibility{};
        m_resetLayout = false;
    }
    ImGui::DockSpaceOverViewport(id, ImGui::GetMainViewport());
}

SDL_AppResult EditorApp::Tick()
{
    if (m_quit) return SDL_APP_SUCCESS;
    if (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) {
        SDL_Delay(10);
        return SDL_APP_CONTINUE;
    }

    // 지난 프레임에 Viewport 패널이 요청한 크기로 렌더 타깃 갱신 (UI 그리기 전에)
    if (m_wantViewportW && m_wantViewportH) m_viewport.Resize(m_wantViewportW, m_wantViewportH);

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    DrawMainMenu();
    DrawDockSpace();
    if (m_panels.viewport) DrawViewportPanel(&m_panels.viewport, m_viewport, m_viewportClient, m_mode, m_gpu.BackendName(), m_wantViewportW, m_wantViewportH);
    if (m_panels.outliner) DrawOutlinerPanel(&m_panels.outliner);
    if (m_panels.details)  DrawDetailsPanel(&m_panels.details);
    if (m_showDemo) ImGui::ShowDemoWindow(&m_showDemo);

    ImGui::Render();
    ImDrawData* drawData = ImGui::GetDrawData();
    const bool minimized = drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu.Device());
    if (!cmd) return SDL_APP_FAILURE;

    // 1) 씬 → Viewport 오프스크린 텍스처
    if (m_panels.viewport) {
        float viewProj[16];
        m_viewportClient.Camera().ViewProj(m_viewport.Aspect(), viewProj);
        m_viewport.Render(cmd, viewProj);
    } else {
        m_viewportClient.StopNavigation();
    }

    // 2) ImGui → 스왑체인
    SDL_GPUTexture* swapchain = nullptr;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, nullptr, nullptr)) {
        CE_LOG_ERROR("스왑체인 획득 실패: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return SDL_APP_FAILURE;
    }
    if (swapchain && !minimized) {
        ImGui_ImplSDLGPU3_PrepareDrawData(drawData, cmd); // 렌더 패스 전에 필수
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = { 0.08f, 0.08f, 0.08f, 1.0f };
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        ImGui_ImplSDLGPU3_RenderDrawData(drawData, cmd, pass);
        SDL_EndGPURenderPass(pass);
    }

    // 3) 메인 창 밖으로 뺀 패널(멀티 뷰포트)
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
    SDL_SubmitGPUCommandBuffer(cmd);

    ++m_frameCount;
    if (m_maxFrames && m_frameCount >= m_maxFrames) {
        CE_LOG_INFO("%llu 프레임 완료, 종료 (Viewport %ux%u)", static_cast<unsigned long long>(m_frameCount),
                    m_viewport.Width(), m_viewport.Height());
        return SDL_APP_SUCCESS;
    }
    return SDL_APP_CONTINUE;
}

void EditorApp::Shutdown()
{
    if (m_gpu.Device()) {
        SDL_WaitForGPUIdle(m_gpu.Device());
        if (ImGui::GetCurrentContext()) {
            m_viewportClient.StopNavigation();
            ImGui_ImplSDL3_Shutdown();
            ImGui_ImplSDLGPU3_Shutdown();
            ImGui::DestroyContext();
        }
        m_viewport.Shutdown();
    }
    m_gpu.Shutdown();
    if (m_window) SDL_DestroyWindow(m_window);
    m_window = nullptr;
}

} // namespace ce::editor
