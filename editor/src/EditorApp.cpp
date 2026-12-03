#include "EditorApp.h"
#include "EditorGc.h"
#include "EditorConsole.h"
#include "DevInput.h"
#include "HotReload.h"
#include "EditorLog.h"
#include "EditorStyle.h"
#include "ProjectTools.h"
#include "EngineSettings.h"
#include "ce/Asset.h"
#include "ce/Project.h"
#include "ce/Steam.h"
#include "ce/Profiler.h"
#include "ce/dev/Capture.h"
#include "ce/Audio.h"
#include "ce/Components.h"
#include "ce/MediaComponents.h"
#include "ce/Input.h"
#include "ce/Log.h"
#include "ce/Serialization.h"
#include "ce/Console.h"
#include "ce/Physics2D.h"

#include "imgui.h"
#include "imgui_internal.h" // DockBuilder API
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include "imgui_stdlib.h"
#include "ImGuizmo.h"

#include <algorithm>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace {
// Alt+문자 단축키(Alt+P 등)를 누르면 Windows 가 창 메뉴 니모닉 검색(SC_KEYMENU)으로 경고음을 내는 것을 막는다.
// (Alt+Space 시스템 메뉴는 그대로 둔다)
WNDPROC g_prevWndProc = nullptr;
LRESULT CALLBACK EditorWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_KEYMENU && lp != ' ') return 0;
    return CallWindowProcW(g_prevWndProc, hwnd, msg, wp, lp);
}
void DisableAltMenuMode(SDL_Window* window)
{
    HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) return;
    g_prevWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditorWndProc)));
}
} // namespace
#endif

namespace ce::editor {

bool EditorApp::Init(int argc, char** argv)
{
    bool resetLayoutArg = false;
    std::string sceneArg;
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--frames") == 0 && i + 1 < argc) m_maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);
        if (SDL_strcmp(argv[i], "--reset-layout") == 0) resetLayoutArg = true;
        if (SDL_strcmp(argv[i], "--scene") == 0 && i + 1 < argc) sceneArg = argv[i + 1];
        if (SDL_strcmp(argv[i], "--autoplay") == 0) m_autoPlay = true;
        if (SDL_strcmp(argv[i], "--mcp-port") == 0 && i + 1 < argc) m_mcpPort = SDL_atoi(argv[i + 1]);
        if (SDL_strcmp(argv[i], "--no-mcp") == 0) m_mcpPort = 0;
        if (SDL_strcmp(argv[i], "--no-vsync") == 0) m_noVsync = true; // 성능 측정용
        if (SDL_strcmp(argv[i], "--autolaunch") == 0 && i + 1 < argc) m_autoLaunch = argv[i + 1]; // standalone|pip|tray
    }

    EditorLog::Install(); // 시작 로그부터 Output Log 에 보이게 먼저 리스너를 건다
#ifdef CE_SHIPPING
    // 에디터는 Shipping 으로 쓰지 않는다 (엔진이 출시판으로 빌드돼 콘솔·시험용 크래시가 없다). VS 솔루션 빌드에서는 빠진다
    CE_LOGW(Editor, "Shipping 구성 에디터입니다 — 콘솔 명령·시험용 크래시가 없습니다. Debug·Release 에디터를 쓰세요");
#endif
    {
        LogOptions lo;
        lo.appName = "editor";
        Project::Locate(argc, argv); // main 에서 이미 찾았다 (다시 불러도 같은 값)
        const std::string saved = Project::SavedDir();
        lo.savedDir = saved.c_str(); // 로그·크래시는 <프로젝트>/Saved
        ParseLogArgs(argc, argv, lo);
        ce::InitLog(lo);
    }
    Crash::Install("editor");
    m_pendingCrashes = Crash::PendingReports();
    m_showCrashNotice = !m_pendingCrashes.empty();
    SDL_SetAppMetadata("CustomEngine Editor", "0.1", "dev.customengine.editor");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1"); // 다른 창에서 돌아올 때 첫 클릭도 에디터가 받는다
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        CE_LOGE(Editor, "SDL_Init 실패: %s", SDL_GetError());
        return false;
    }
    RegisterEngineTypes();
    Project::Initialize();                     // <프로젝트>.ceproject
    EngineSettings::Get().Load();              // 엔진(에디터) 설정 — 사용자 폴더
    HotReload::Initialize();                  // C++ 프로젝트: 모듈 DLL 로드 (시작 씬보다 먼저 — 프로젝트 컴포넌트 타입 등록)
    AssetManager::Initialize(Project::ContentDir()); // content/ 애셋 목록 (GUID)
    // Steam: App ID 가 있으면 에디터에서도 연결 (PIE 에서 업적 시험)
    Steam::SetSearchDir(Project::SteamDllDir());
    Steam::Init(static_cast<uint32_t>(Project::Settings().steamAppId), true);
    InstallSourceControlHook();
    Audio::Init();

    const float dpi = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    const float scale = dpi > 0.0f ? dpi : 1.0f;
    m_window = SDL_CreateWindow("CustomEngine Editor", static_cast<int>(1600 * scale), static_cast<int>(900 * scale),
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!m_window) {
        CE_LOGE(Editor, "SDL_CreateWindow 실패: %s", SDL_GetError());
        return false;
    }
    SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(m_window);
#ifdef _WIN32
    DisableAltMenuMode(m_window);
#endif

#ifdef NDEBUG
    const bool gpuDebug = false;
#else
    const bool gpuDebug = true;
#endif
    if (!m_gpu.Init(m_window, gpuDebug)) return false;
    if (!m_viewport.Init(m_gpu)) return false;
    // 실행 취소로 애셋이 바뀌면 그 애셋을 들고 있는 편집기(앙상블 미리보기 등)에 알린다
    m_ctx.onAssetRestore = [this](const std::string& guid, bool after) { EnsembleEditorOnAssetRestore(m_ctx, guid, after); };

    // --- 시작 씬: --scene > content/scenes/Main.scene > 데모 씬(Main.scene 으로 저장) ---
    const std::string mainScene = m_ctx.DefaultSceneDir() + "/Main.scene";
    const std::string startScene = !sceneArg.empty() ? sceneArg : mainScene;
    if (!SDL_GetPathInfo(startScene.c_str(), nullptr) || !m_ctx.OpenScene(startScene)) {
        m_ctx.NewScene(true);
        SDL_CreateDirectory(m_ctx.DefaultSceneDir().c_str());
        m_ctx.SaveSceneAs(sceneArg.empty() ? mainScene : sceneArg);
    }
    EditorCamera& cam = m_viewportClient.Camera();
    cam.pos[0] = 9.0f;
    cam.pos[1] = 7.0f;
    cam.pos[2] = 12.0f;
    const float origin[3] = { 0, 0.5f, 0 };
    cam.LookAt(origin);

    // --- ImGui ---
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_ViewportsEnable;
    io.ConfigDpiScaleFonts = true;
    io.ConfigDpiScaleViewports = true;
    io.ConfigWindowsMoveFromTitleBarOnly = true; // Viewport 안 드래그가 창 이동이 되지 않게

    // 레이아웃은 실행 파일 옆에 저장 (UE의 EditorLayout.ini 대응). 패널 구성이 바뀌면 파일 이름의 버전을 올린다
    // 프로젝트별 레이아웃 (UE Saved/Config/EditorLayout.ini 대응)
    SDL_CreateDirectory((SavedDir() + "Config").c_str());
    m_iniPath = SavedDir() + "Config/editor_layout_v3.ini";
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
    // 측정용 --no-vsync: 지원하면 MAILBOX(티어링 없음) → IMMEDIATE
    SDL_GPUPresentMode present = SDL_GPU_PRESENTMODE_VSYNC;
    if (m_noVsync) {
        if (SDL_WindowSupportsGPUPresentMode(m_gpu.Device(), m_window, SDL_GPU_PRESENTMODE_IMMEDIATE)) present = SDL_GPU_PRESENTMODE_IMMEDIATE;
        else if (SDL_WindowSupportsGPUPresentMode(m_gpu.Device(), m_window, SDL_GPU_PRESENTMODE_MAILBOX)) present = SDL_GPU_PRESENTMODE_MAILBOX;
        SDL_SetGPUSwapchainParameters(m_gpu.Device(), m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, present);
    }
    init.PresentMode = present;
    if (m_noVsync) CE_LOGI(Editor, "표시 모드: %s", present == SDL_GPU_PRESENTMODE_MAILBOX ? "MAILBOX" : present == SDL_GPU_PRESENTMODE_IMMEDIATE ? "IMMEDIATE" : "VSYNC (다른 모드 미지원)");
    ImGui_ImplSDLGPU3_Init(&init);

    m_frame.renderer = &m_viewport;
    m_frame.client = &m_viewportClient;
    m_frame.backendName = m_gpu.BackendName();
    Input::SetEnabled(false);
    if (m_mcpPort > 0) m_mcp.Start(m_mcpPort); // Claude·Codex 조작용 MCP 서버
    InstallEditorConsole(*this, m_ctx); // 개발용 콘솔 명령 (Output Log 아래 입력 줄, ` 키)
    // 개발용 녹화 전역 단축키 (에디터에 포커스가 없어도 동작)
    m_hotkeys.Bind("Ctrl+Alt+F9", [this] { m_ctx.record.toggleRequested = true; }, "동영상 녹화 시작/정지");
    m_hotkeys.Start();
    m_lastTicks = SDL_GetTicksNS();
    CE_LOGI(Editor, "에디터 초기화 완료 (백엔드 %s, 배율 %.2f, 씬 '%s')", m_gpu.BackendName(), static_cast<double>(scale),
                m_ctx.EditorWorld().name.c_str());
    return true;
}

SDL_AppResult EditorApp::HandleEvent(const SDL_Event& event)
{
    ImGui_ImplSDL3_ProcessEvent(&event);
    m_viewportClient.OnSdlEvent(event);
    // 게임패드 연결은 PIE·마우스 잡기와 상관없이 따라간다 (PIE 를 시작하기 전에 꽂은 패드도 열리게)
    if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED) Input::ProcessEvent(event);

    if (m_ctx.IsPlayingInEditor()) {
        if (m_ctx.IsPieMouseCaptured()) Input::ProcessEvent(event);
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
            // UE PIE 단축키: Esc 정지, Shift+F1 마우스 놓기
            if (event.key.key == SDLK_ESCAPE) m_ctx.StopPIE();
            else if (event.key.key == SDLK_F1 && (event.key.mod & SDL_KMOD_SHIFT)) m_ctx.ReleasePieMouse();
        }
        if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) m_ctx.ReleasePieMouse();
    }

    // 탐색기에서 파일을 에디터로 끌어다 놓기 → 가져오기
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) m_ctx.pendingDroppedFiles.push_back(event.drop.data);

    if (event.type == SDL_EVENT_QUIT ||
        (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(m_window)))
        RequestAction(PendingAction::Quit);
    return SDL_APP_CONTINUE;
}

// ─── 파일 동작 ──────────────────────────────────────────────────────────────

void EditorApp::RequestAction(PendingAction a)
{
    if ((m_ctx.IsDirty() || HasUnsavedAssets()) && m_maxFrames == 0) {
        m_pending = a;
        m_openUnsavedModal = true;
        return;
    }
    RunAction(a);
}

bool EditorApp::HasUnsavedAssets() const
{
    return !m_ctx.dirtyAssets.empty() || EnsembleEditorDirty();
}

bool EditorApp::SaveUnsavedAssets()
{
    bool ok = true;
    if (EnsembleEditorDirty()) ok = EnsembleEditorSave() && ok;
    const std::set<std::string> guids = m_ctx.dirtyAssets; // 저장하면서 지우므로 복사본으로 돈다
    for (const std::string& guid : guids) {
        auto asset = AssetManager::Load(guid);
        if (asset && AssetManager::Save(*asset)) m_ctx.dirtyAssets.erase(guid);
        else {
            CE_LOGW(Editor, "애셋 저장 실패: %s", guid.c_str());
            ok = false;
        }
    }
    return ok;
}

void EditorApp::RunAction(PendingAction a)
{
    switch (a) {
    case PendingAction::Quit: m_quit = true; break;
    case PendingAction::NewEmpty: m_ctx.NewScene(false); break;
    case PendingAction::NewDemo: m_ctx.NewScene(true); break;
    case PendingAction::Open: m_ctx.ShowOpenDialog(m_window); break;
    case PendingAction::Relaunch:
        if (ProjectTools::LaunchDetached(m_relaunchArgs)) m_quit = true;
        break;
    case PendingAction::None: break;
    }
}

void EditorApp::Save(bool saveAs)
{
    if (m_ctx.IsPlayingInEditor()) {
        CE_LOGW(Editor, "플레이 중에는 저장할 수 없습니다 (정지 후 저장)");
        return;
    }
    if (saveAs || !m_ctx.SaveScene()) m_ctx.ShowSaveAsDialog(m_window);
}

// 지난 실행(에디터·게임)이 비정상 종료됐으면 시작할 때 보고서를 알려 준다. 도움말 > 크래시 보고서 로 다시 열 수 있다
void EditorApp::DrawCrashReports()
{
    for (auto it = m_ctx.uiRects.begin(); it != m_ctx.uiRects.end();) // 이번 프레임에 보이는 버튼만 (MCP editor_ui_rect)
        it = it->first.rfind("crash_", 0) == 0 ? m_ctx.uiRects.erase(it) : std::next(it);
    auto storeRect = [&](const std::string& name) {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        m_ctx.uiRects[name] = { mn.x, mn.y, mx.x - mn.x, mx.y - mn.y };
    };
    if (!m_showCrashNotice) return;
    ImGui::SetNextWindowSize(ImVec2(760, 420), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("크래시 보고서", &m_showCrashNotice)) {
        const bool any = !m_pendingCrashes.empty();
        if (any) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1), "지난 실행이 비정상 종료됐습니다. 보고서를 확인하세요.");
        else ImGui::TextDisabled("보고서 목록 (최신순)");
        ImGui::TextDisabled("%s", Crash::CrashesDir().c_str());
        ImGui::Separator();
        const std::vector<Crash::ReportInfo>& list = any ? m_pendingCrashes : m_crashList;
        if (list.empty()) ImGui::TextDisabled("보고서가 없습니다");
        ImGui::BeginChild("##crashlist", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 1.4f));
        for (size_t i = 0; i < list.size(); ++i) {
            const Crash::ReportInfo& r = list[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("%s  [%s]%s", r.time.c_str(), r.app.c_str(), r.isNew ? "  (새 보고서)" : "");
            ImGui::TextWrapped("%s", r.summary.c_str());
            if (ImGui::SmallButton("보고서 열기")) SDL_OpenURL(("file:///" + r.dir + "report.txt").c_str());
            storeRect("crash_open_" + std::to_string(i));
            ImGui::SameLine();
            if (ImGui::SmallButton("폴더 열기")) SDL_OpenURL(("file:///" + r.dir).c_str());
            storeRect("crash_folder_" + std::to_string(i));
            ImGui::SameLine();
            if (ImGui::SmallButton("경로 복사")) SDL_SetClipboardText(r.dir.c_str());
            ImGui::Separator();
            ImGui::PopID();
        }
        ImGui::EndChild();
        const bool okClicked = ImGui::Button(any ? "확인함" : "닫기", ImVec2(120, 0));
        storeRect("crash_ok");
        if (okClicked) m_showCrashNotice = false;
    }
    ImGui::End();
    if (!m_showCrashNotice && !m_pendingCrashes.empty()) { // 닫으면 확인한 것으로
        Crash::MarkReportsSeen();
        m_pendingCrashes.clear();
    }
}

void EditorApp::DrawUnsavedChangesModal()
{
    if (m_openUnsavedModal) {
        ImGui::OpenPopup("저장하지 않은 변경 사항");
        m_openUnsavedModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("저장하지 않은 변경 사항", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const bool sceneDirty = m_ctx.IsDirty();
        if (sceneDirty) ImGui::Text("'%s' 씬에 저장하지 않은 변경 사항이 있습니다. 저장할까요?", m_ctx.EditorWorld().name.c_str());
        if (HasUnsavedAssets())
            ImGui::Text("저장하지 않은 애셋이 %d개 있습니다.%s", static_cast<int>(m_ctx.dirtyAssets.size() + (EnsembleEditorDirty() ? 1 : 0)),
                        sceneDirty ? "" : " 저장할까요?");
        ImGui::Spacing();
        if (ImGui::Button("저장", ImVec2(120, 0))) {
            m_ctx.StopPIE(false);
            const bool assetsOk = SaveUnsavedAssets();
            if (!assetsOk) CE_LOGW(Editor, "일부 애셋을 저장하지 못해 동작을 멈췄습니다");
            else if (!sceneDirty || m_ctx.SaveScene()) RunAction(m_pending);
            else { // 경로가 없으면 대화상자 — 저장이 끝난 뒤 원래 동작(종료·열기 등)을 이어서 한다
                m_afterSaveAs = m_pending;
                m_ctx.ShowSaveAsDialog(m_window);
            }
            m_pending = PendingAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("저장 안 함", ImVec2(120, 0))) {
            RunAction(m_pending);
            m_pending = PendingAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("취소", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_pending = PendingAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ─── 메뉴·단축키 ────────────────────────────────────────────────────────────

void EditorApp::DrawMainMenu()
{
    if (!ImGui::BeginMainMenuBar()) return;
    const bool pie = m_ctx.IsPlayingInEditor();
    const bool fileMenu = ImGui::BeginMenu("파일");
    m_ctx.uiRects["menu_file"] = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y };
    if (fileMenu) {
        if (ImGui::MenuItem("새 씬", "Ctrl+N")) RequestAction(PendingAction::NewEmpty);
        if (ImGui::MenuItem("새 씬 (데모 내용)")) RequestAction(PendingAction::NewDemo);
        if (ImGui::MenuItem("씬 열기...", "Ctrl+O")) RequestAction(PendingAction::Open);
        ImGui::Separator();
        if (ImGui::MenuItem("저장", "Ctrl+S", false, !pie)) Save(false);
        if (ImGui::MenuItem("다른 이름으로 저장...", "Ctrl+Shift+S", false, !pie)) Save(true);
        ImGui::Separator();
        if (ImGui::MenuItem("프로젝트 설정...")) m_showProjectSettings = true;
        if (ImGui::MenuItem("엔진 설정...")) m_showEngineSettings = true;
        DrawProjectMenu();
        if (ImGui::BeginMenu("다른 엔진에서 가져오기")) {
            if (ImGui::MenuItem("Unity 프로젝트...")) OpenPortWindow(0);
            if (ImGui::MenuItem("Unreal 내보내기 폴더...")) OpenPortWindow(1);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("프로젝트 패키징", !m_packager.IsRunning())) {
            // 단계 (UE Build Configuration): 고른 값은 프로젝트 설정 packageLevel 에 저장된다
            ProjectSettings& ps = Project::Settings();
            ImGui::TextDisabled("패키징 단계");
            static const struct { PackageLevel level; const char* label; const char* hint; } kLevels[] = {
                { PackageLevel::Debug, "디버그 (Debug)", "최적화 없음 + 개발 도구 (게임 MCP·입력 재현)" },
                { PackageLevel::Development, "개발 (Development)", "최적화 + 개발 도구 (게임 MCP·입력 재현)" },
                { PackageLevel::Shipping, "출시 (Shipping)", "최종 출시용 — 개발 도구 제외" },
            };
            ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false); // 단계를 고르고 이어서 플랫폼을 누를 수 있게
            for (const auto& l : kLevels) {
                if (ImGui::MenuItem(l.label, nullptr, ps.packageLevel == l.level, true) && ps.packageLevel != l.level) {
                    ps.packageLevel = l.level;
                    Project::Save();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", l.hint);
            }
            ImGui::PopItemFlag();
            ImGui::Separator();
            if (ImGui::MenuItem("Windows")) StartPackage("windows", ps.packageLevel);
            if (ImGui::MenuItem("Android (APK)")) StartPackage("android", ps.packageLevel);
            if (ImGui::MenuItem("iOS (Xcode 프로젝트 준비)")) StartPackage("ios", ps.packageLevel);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("종료", "Alt+F4")) RequestAction(PendingAction::Quit);
        ImGui::EndMenu();
    }
    const bool editMenu = ImGui::BeginMenu("편집");
    m_ctx.uiRects["menu_edit"] = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y };
    if (editMenu) {
        // 무엇을 되돌리는지 이름을 보여 준다 (UE "Undo: 이동")
        const std::string undoText = m_ctx.CanUndo() ? std::string("실행 취소: ") + m_ctx.UndoLabel() : std::string("실행 취소");
        const std::string redoText = m_ctx.CanRedo() ? std::string("다시 실행: ") + m_ctx.RedoLabel() : std::string("다시 실행");
        if (ImGui::MenuItem(undoText.c_str(), "Ctrl+Z", false, m_ctx.CanUndo())) m_ctx.Undo();
        if (ImGui::MenuItem(redoText.c_str(), "Ctrl+Y", false, m_ctx.CanRedo())) m_ctx.Redo();
        ImGui::MenuItem("실행 취소 기록...", nullptr, &m_panels.undoHistory);
        ImGui::Separator();
        const bool sel = m_ctx.Selected() != nullptr;
        if (ImGui::MenuItem("복사", "Ctrl+C", false, sel)) m_ctx.CopySelected();
        if (ImGui::MenuItem("붙여넣기", "Ctrl+V", false, m_ctx.HasClipboard())) m_ctx.Paste();
        if (ImGui::MenuItem("복제", "Ctrl+D", false, sel)) m_ctx.DuplicateSelected();
        if (ImGui::MenuItem("삭제", "Delete", false, sel)) m_ctx.DeleteSelected();
        if (ImGui::MenuItem("이름 바꾸기", "F2", false, sel)) m_ctx.renameRequestId = m_ctx.SelectedId();
        ImGui::Separator();
        if (ImGui::MenuItem("선택에 초점", "F", false, sel)) m_ctx.focusRequested = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("게임 오브젝트")) {
        DrawCreateObjectMenuItems(m_ctx, nullptr);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("플레이")) {
        if (!pie && ImGui::MenuItem("플레이", "Alt+P")) m_ctx.Play();
        if (pie && ImGui::MenuItem(m_ctx.IsPaused() ? "계속" : "일시정지", "Pause")) m_ctx.SetPaused(!m_ctx.IsPaused());
        if (ImGui::MenuItem("정지", "Esc", false, pie || m_ctx.ExternalProcessCount() > 0)) m_ctx.StopAll();
        ImGui::Separator();
        ImGui::TextDisabled("플레이 방식");
        for (int m = 0; m < 4; ++m) {
            const PlayMode pm = static_cast<PlayMode>(m);
            if (ImGui::MenuItem(PlayModeName(pm), nullptr, m_ctx.play.mode == pm)) m_ctx.play.mode = pm;
        }
        ImGui::Separator();
        for (int m = 1; m < 4; ++m) {
            const PlayMode pm = static_cast<PlayMode>(m);
            char label[64];
            SDL_snprintf(label, sizeof(label), "지금 %s 로 실행", PlayModeName(pm));
            if (ImGui::MenuItem(label)) m_ctx.LaunchExternal(pm);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("창")) {
        ImGui::MenuItem(kViewportWindow, nullptr, &m_panels.viewport);
        ImGui::MenuItem(kHierarchyWindow, nullptr, &m_panels.hierarchy);
        ImGui::MenuItem(kDetailsWindow, nullptr, &m_panels.details);
        ImGui::MenuItem(kOutputLogWindow, nullptr, &m_panels.outputLog);
        ImGui::MenuItem(kContentBrowserWindow, nullptr, &m_panels.contentBrowser);
        ImGui::MenuItem(kEnsembleWindow, nullptr, &m_ctx.showEnsembleEditor);
        ImGui::MenuItem(kTilePaletteWindow, nullptr, &m_panels.tilePalette);
        ImGui::MenuItem(kSpriteEditorWindow, nullptr, &m_panels.spriteEditor);
        ImGui::MenuItem(kUndoHistoryWindow, nullptr, &m_panels.undoHistory);
        ImGui::Separator();
        if (ImGui::MenuItem("레이아웃 초기화")) m_resetLayout = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("도움말")) {
        ImGui::MenuItem("조작법", "F1", &m_showHelp);
        if (ImGui::MenuItem("크래시 보고서...")) {
            m_crashList = Crash::ListReports(30);
            m_showCrashNotice = true;
        }
        if (ImGui::MenuItem("로그 폴더 열기")) SDL_OpenURL(("file:///" + SavedDir() + "Logs/").c_str());
        ImGui::MenuItem("ImGui 데모 창 (스타일 편집기 포함)", nullptr, &m_showDemo);
        ImGui::EndMenu();
    }

    // 오른쪽: 씬 경로 · FPS
    char right[256];
    SDL_snprintf(right, sizeof(right), "%s%s   %.0f FPS", m_ctx.ScenePath().empty() ? "(저장 안 된 씬)" : m_ctx.ScenePath().c_str(),
                 m_ctx.IsDirty() ? " *" : "", static_cast<double>(ImGui::GetIO().Framerate));
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 20.0f, ImGui::GetWindowWidth() - ImGui::CalcTextSize(right).x - 16.0f));
    ImGui::TextDisabled("%s", right);
    ImGui::EndMainMenuBar();
}

void EditorApp::HandleShortcuts()
{
    ImGuiIO& io = ImGui::GetIO();
    const bool pieCaptured = m_ctx.IsPieMouseCaptured();
    // ` : 콘솔 입력으로 (PIE 중 마우스를 잡고 있어도 놓고 연다 — UE 콘솔 키 대응)
    if (ImGui::IsKeyPressed(ImGuiKey_GraveAccent, false) && !io.KeyCtrl && !io.KeyAlt && (!io.WantTextInput || IsConsoleInputActive())) {
        if (pieCaptured) m_ctx.ReleasePieMouse();
        m_panels.outputLog = true;
        m_ctx.focusWindowRequest = kOutputLogWindow;
        RequestConsoleFocus();
        return;
    }
    if (pieCaptured) return; // 게임이 키보드를 쓰는 중
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;

    // 텍스트 입력 중에도 동작하는 것
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) Save(false);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S)) Save(true);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) RequestAction(PendingAction::Open);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_N)) RequestAction(PendingAction::NewEmpty);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_P) && !m_ctx.IsPlayingInEditor()) m_ctx.Play();
    if (ImGui::IsKeyPressed(ImGuiKey_Pause) && m_ctx.IsPlayingInEditor()) m_ctx.SetPaused(!m_ctx.IsPaused());
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false) && !io.KeyShift) m_showHelp = !m_showHelp;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_F11)) HotReload::Compile("Ctrl+Alt+F11");
    if (io.WantTextInput) return;

    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) m_ctx.Undo();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z))
        m_ctx.Redo();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) m_ctx.DuplicateSelected();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) m_ctx.CopySelected();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) m_ctx.Paste();
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) m_ctx.DeleteSelected();
    if (ImGui::IsKeyPressed(ImGuiKey_F2, false) && m_ctx.Selected()) m_ctx.renameRequestId = m_ctx.SelectedId();

    // 뷰포트 조작 키 (우클릭 비행 중에는 WASD/QE 가 카메라 이동이므로 제외)
    if (m_viewportClient.IsBusy() || io.KeyCtrl || io.KeyAlt) return;
    if (ImGui::IsKeyPressed(ImGuiKey_F, false) && m_ctx.Selected()) m_ctx.focusRequested = true;
    if (ImGui::IsKeyPressed(ImGuiKey_W, false)) m_ctx.gizmoOp = GizmoOp::Translate;
    if (ImGui::IsKeyPressed(ImGuiKey_E, false)) m_ctx.gizmoOp = GizmoOp::Rotate;
    if (ImGui::IsKeyPressed(ImGuiKey_R, false)) m_ctx.gizmoOp = GizmoOp::Scale;
}

void EditorApp::DrawControlsHelp()
{
    if (!m_showHelp) return;
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("조작법", &m_showHelp, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::SeparatorText("Viewport (편집)");
        ImGui::BulletText("왼쪽 클릭: 선택 · 더블클릭/F: 초점");
        ImGui::BulletText("우클릭 유지 + WASD/QE: 비행 · 우클릭 중 휠: 속도 · Shift: 가속");
        ImGui::BulletText("휠: 앞뒤 이동 · 가운데 버튼 끌기: 팬 · Alt+왼쪽 끌기: 궤도 회전");
        ImGui::BulletText("W/E/R: 이동/회전/스케일 기즈모 · Ctrl 누른 채 끌기: 스냅 반전");
        ImGui::SeparatorText("편집");
        ImGui::BulletText("Ctrl+Z/Y: 실행 취소/다시 · Ctrl+D 복제 · Ctrl+C/V 복사/붙여넣기 · Delete 삭제 · F2 이름");
        ImGui::BulletText("Hierarchy 드래그: 가운데에 놓으면 자식, 위/아래 가장자리에 놓으면 순서 변경");
        ImGui::BulletText("Ctrl+S 저장 · Ctrl+Shift+S 다른 이름 · Ctrl+O 열기 · Ctrl+N 새 씬");
        ImGui::SeparatorText("플레이");
        ImGui::BulletText("Alt+P 또는 ▶: 선택한 플레이 방식으로 실행 (뷰포트/독립 창/PIP/트레이)");
        ImGui::BulletText("PIE: 뷰포트 클릭 → 조작 시작 · Shift+F1 마우스 놓기 · Esc 정지 · Pause 일시정지");
        ImGui::BulletText("PIE 중 Details 수정은 정지하면 사라짐 ('값을 에디터에 유지' 버튼으로 반영 가능)");
    }
    ImGui::End();
}

// ─── 레이아웃 ───────────────────────────────────────────────────────────────

// Unity 배치 근사: 왼쪽 Hierarchy, 가운데 Viewport, 오른쪽 Details, 아래 Output Log
void EditorApp::BuildDefaultLayout(unsigned int dockspaceId)
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, vp->WorkSize);

    ImGuiID center = dockspaceId;
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.25f, nullptr, &center);
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.22f, nullptr, &center);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.32f, nullptr, &center);

    ImGui::DockBuilderDockWindow(kViewportWindow, center);
    ImGui::DockBuilderDockWindow(kHierarchyWindow, left);
    ImGui::DockBuilderDockWindow(kUndoHistoryWindow, right); // Details 보다 먼저 넣어 Details 탭이 앞에 오게
    ImGui::DockBuilderDockWindow(kDetailsWindow, right);
    ImGui::DockBuilderDockWindow(kContentBrowserWindow, bottom);
    ImGui::DockBuilderDockWindow(kOutputLogWindow, bottom);
    ImGui::DockBuilderDockWindow(kEnsembleWindow, bottom);
    ImGui::DockBuilderDockWindow(kTilePaletteWindow, bottom);
    ImGui::DockBuilderDockWindow(kSpriteEditorWindow, bottom);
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

// ─── 뷰포트 보조 ────────────────────────────────────────────────────────────

namespace {
// 오브젝트가 그리는 것의 로컬 경계 (메시·모델·스프라이트 등). 없으면 false
bool DrawableLocalBounds(const GameObject& o, Vec3& mn, Vec3& mx)
{
    if (auto* mr = o.GetComponent<MeshRenderer>()) {
        mr->LocalBounds(mn, mx);
        return true;
    }
    if (auto* md = o.GetComponent<ModelRenderer>(); md && md->mesh.IsSet()) {
        md->LocalBounds(mn, mx);
        return true;
    }
    for (const auto& c : o.Components())
        if (c->GetLocalBounds(mn, mx)) return true;
    return false;
}
} // namespace

void EditorApp::FocusSelected()
{
    GameObject* o = m_ctx.Selected();
    if (!o) return;
    Vec3 mn, mx;
    if (DrawableLocalBounds(*o, mn, mx)) {
        const Mat4 m = o->WorldMatrix();
        Vec3 wmn{ 1e30f, 1e30f, 1e30f }, wmx{ -1e30f, -1e30f, -1e30f };
        for (int i = 0; i < 8; ++i) {
            const Vec3 p = m.TransformPoint({ (i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z });
            for (int k = 0; k < 3; ++k) {
                wmn[k] = std::min(wmn[k], p[k]);
                wmx[k] = std::max(wmx[k], p[k]);
            }
        }
        m_viewportClient.Focus((wmn + wmx) * 0.5f, Length(wmx - wmn) * 0.5f);
    } else {
        m_viewportClient.Focus(o->WorldPosition(), 1.0f);
    }
}

// UE "show collision" 대응: PIE 게임 카메라 화면에도 2D 충돌체 외곽을 그린다 (시연·디버그)
CE_CONSOLE_VAR(bool, g_showCollision, "show.collision", false, "PIE 게임 화면에 충돌체(2D·3D) 외곽선 표시");

void EditorApp::BuildEditorLines()
{
    m_lines.Clear();
    m_lines.collisionWidth = EngineSettings::Get().collisionLineWidth * m_frame.pixelScale; // 설정은 화면(논리) 픽셀, 그리기는 렌더 픽셀
    m_lines.showMeshColliders = EngineSettings::Get().showMeshColliders;
    if (m_ctx.IsPlayingInEditor() && m_frame.usingGameCamera) { // 게임 화면에는 에디터 보조선 없음 (show.collision 이면 충돌체만)
        if (g_showCollision) {
            m_lines.showMeshColliders = true; // 충돌 보기는 모든 충돌체
            const uint64_t sel = m_ctx.SelectedId();
            const Vec3 camPos = m_frame.camera.Position();
            m_ctx.ActiveWorld().ForEach([&](GameObject& o) {
                if (!o.active) return false;
                for (const auto& c : o.Components()) {
                    if (!c->enabled || !c->IsCollisionGizmo()) continue;
                    // 1인칭: 카메라가 들어 있는 자기 캡슐은 화면을 가로질러 가리므로 뺀다
                    if (const auto* fpc = dynamic_cast<const FirstPersonController*>(c.get())) {
                        const Vec3 p = o.WorldPosition();
                        const float dx = camPos.x - p.x, dz = camPos.z - p.z;
                        if (dx * dx + dz * dz <= (fpc->radius + 0.1f) * (fpc->radius + 0.1f) && camPos.y >= p.y - 0.1f &&
                            camPos.y <= p.y + fpc->height + 0.1f)
                            continue;
                    }
                    c->DrawGizmos(m_lines, o.Id() == sel);
                }
                return true;
            });
        }
        return;
    }
    World& world = m_ctx.ActiveWorld();
    const uint64_t selId = m_ctx.SelectedId();
    if (m_viewportClient.Is2D() && m_ctx.showGrid) m_viewportClient.Draw2DGrid(m_lines);
    if (m_ctx.showGizmoIcons) {
        world.ForEach([&](GameObject& o) {
            if (!o.active) return false;
            const bool selected = o.Id() == selId;
            for (const auto& c : o.Components())
                if (c->enabled) c->DrawGizmos(m_lines, selected);
            return true;
        });
    }
    // 선택 외곽선 (항상 위에, UE 주황색)
    if (GameObject* sel = m_ctx.Selected()) {
        const Color orange{ 1.0f, 0.6f, 0.1f, 1.0f };
        Vec3 mn, mx;
        if (DrawableLocalBounds(*sel, mn, mx)) {
            m_lines.Box(sel->WorldMatrix(), mn, mx, orange, true, 2.0f * m_frame.pixelScale); // 2px: 같은 자리 굵은 충돌선 위에서도 주황 심이 보이게 (굵은 위 선 중 마지막)
        } else {
            const Vec3 p = sel->WorldPosition();
            m_lines.Box(Mat4::Identity(), p - Vec3{ 0.2f, 0.2f, 0.2f }, p + Vec3{ 0.2f, 0.2f, 0.2f }, orange, true, 2.0f * m_frame.pixelScale);
        }
        // 자식들은 옅게
        const Color childCol{ 1.0f, 0.6f, 0.1f, 0.35f };
        std::function<void(const GameObject&)> drawChildren = [&](const GameObject& g) {
            for (const auto& ch : g.Children()) {
                if (!ch->active) continue;
                if (Vec3 cmn, cmx; DrawableLocalBounds(*ch, cmn, cmx)) {
                    m_lines.Box(ch->WorldMatrix(), cmn, cmx, childCol, true);
                }
                drawChildren(*ch);
            }
        };
        drawChildren(*sel);
    }
}

void EditorApp::UpdateTitle()
{
    const bool pie = m_ctx.IsPlayingInEditor();
    std::string t = Project::ProjectName() + " - CustomEngine Editor - " + m_ctx.EditorWorld().name + (m_ctx.IsDirty() ? "*" : "");
    if (pie) t += m_ctx.IsPaused() ? "  [일시정지]" : "  [플레이 중]";
    if (t != m_lastTitle) {
        SDL_SetWindowTitle(m_window, t.c_str());
        m_lastTitle = t;
    }
}

// ─── 프레임 ─────────────────────────────────────────────────────────────────

SDL_AppResult EditorApp::Tick()
{
    if (m_quit) return SDL_APP_SUCCESS;
    Console::LimitFrameRate(m_lastTicks); // t.maxfps
    const Uint64 now = SDL_GetTicksNS();
    const float dt = std::min(static_cast<float>(now - m_lastTicks) * 1e-9f, 0.1f);
    Profiler::BeginFrame();
    m_lastTicks = now;

    const EditorContext::DialogOutcome dlg = m_ctx.PollDialogResult();
    if (dlg.action == EditorContext::DialogAction::SaveAs && dlg.ok && m_afterSaveAs != PendingAction::None) RunAction(m_afterSaveAs);
    if (dlg.action != EditorContext::DialogAction::None) m_afterSaveAs = PendingAction::None;
    m_mcp.Poll(*this, m_ctx);
    if (!m_ctx.pendingTestCrash.empty() && ++m_testCrashDelay > 20) { // MCP debug_crash: 도구 응답이 나간 뒤(20프레임 뒤), 예외 처리 밖에서 일으킨다
        const std::string kind = m_ctx.pendingTestCrash;
        m_ctx.pendingTestCrash.clear();
        Crash::TriggerTestCrash(kind.c_str());
    }
    Crash::SetContext("scene", m_ctx.EditorWorld().name);
    Crash::SetContext("mode", m_ctx.IsPlayingInEditor() ? "PIE" : "편집");
    if (!m_ctx.pendingDroppedFiles.empty()) {
        ImportFiles(m_ctx, m_ctx.pendingDroppedFiles, true);
        m_ctx.pendingDroppedFiles.clear();
    }
    m_ctx.PollExternalProcesses();
    HotReload::Tick(m_ctx); // 컴파일 완료 → 모듈 교체 (게임 Tick 밖), 라이브 코딩 감시
    UpdateRecording();
    if (m_autoPlay && m_frameCount == 2) m_ctx.StartPIE();
    if (!m_autoLaunch.empty() && m_frameCount == 2)
        m_ctx.LaunchExternal(m_autoLaunch == "pip" ? PlayMode::Pip : m_autoLaunch == "tray" ? PlayMode::Tray : PlayMode::Standalone);

    // 게임 진행 (PIE). UI 보다 먼저 돌려 이번 프레임 Details 가 최신 값을 보이게
    { CE_PROFILE_SCOPE("게임 Tick"); m_ctx.TickPlay(dt); }
    // 에디터 미리보기 (애니메이터·파티클 previewInEditor, 앙상블 편집기 이펙트)
    { CE_PROFILE_SCOPE("에디터 미리보기"); if (!m_ctx.IsPlayingInEditor()) m_ctx.EditorWorld().TickEditor(dt); }
    TickEditorGc(m_ctx, dt); // 증분 GC (기본 1분 주기)
    Audio::Update();
    Steam::RunCallbacks();

    if (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) {
        // 최소화 중에도 뷰포트 녹화는 계속 (마지막 카메라·크기로 오프스크린 렌더)
        if (m_recorder.IsRecording() && m_recordTarget == EditorContext::RecordTarget::Viewport && m_viewport.Texture()) {
            if (SDL_GPUCommandBuffer* rc = SDL_AcquireGPUCommandBuffer(m_gpu.Device())) {
                RenderOptions ro;
                ro.drawGrid = m_ctx.showGrid && !m_viewportClient.Is2D() && !(m_ctx.IsPlayingInEditor() && m_frame.usingGameCamera);
                m_viewport.Render(rc, m_ctx.ActiveWorld(), m_frame.camera, ro);
                SDL_SubmitGPUCommandBuffer(rc);
                m_recorder.Capture(m_viewport.Texture(), m_viewport.Width(), m_viewport.Height(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
            }
        }
        SDL_Delay(10);
        return SDL_APP_CONTINUE;
    }

    // 지난 프레임에 Viewport 패널이 요청한 크기로 렌더 타깃 갱신 (UI 그리기 전에)
    if (m_frame.wantW && m_frame.wantH) m_viewport.Resize(m_frame.wantW, m_frame.wantH);

    const Uint64 uiStart = SDL_GetPerformanceCounter();
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    DevInput::BeforeImGuiNewFrame(); // MCP editor_input: 예약 실행 + 포인터 덮어쓰기 (백엔드가 넣은 실제 커서보다 뒤)
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();

    HandleShortcuts();
    if (m_ctx.focusRequested) {
        FocusSelected();
        m_ctx.focusRequested = false;
    }
    DrawMainMenu();
    DrawDockSpace();
    if (m_panels.viewport) DrawViewportPanel(&m_panels.viewport, m_ctx, m_frame);
    else m_frame.visible = false;
    if (m_panels.hierarchy) DrawHierarchyPanel(&m_panels.hierarchy, m_ctx);
    if (m_panels.details) DrawDetailsPanel(&m_panels.details, m_ctx);
    if (m_panels.outputLog) DrawOutputLogPanel(m_ctx, &m_panels.outputLog);
    if (m_panels.contentBrowser) DrawContentBrowserPanel(&m_panels.contentBrowser, m_ctx, m_window);
    if (m_panels.tilePalette) DrawTilePalettePanel(&m_panels.tilePalette, m_ctx, m_gpu);
    if (m_panels.spriteEditor) DrawSpriteEditorPanel(&m_panels.spriteEditor, m_ctx, m_gpu);
    if (m_panels.undoHistory) DrawUndoHistoryPanel(&m_panels.undoHistory, m_ctx);
    else
        for (auto it = m_ctx.uiRects.begin(); it != m_ctx.uiRects.end();) // 닫힌 창의 옛 좌표는 지운다
            it = it->first.rfind("undo_", 0) == 0 ? m_ctx.uiRects.erase(it) : std::next(it);
    if (!m_ctx.focusWindowRequest.empty()) {
        if (m_ctx.focusWindowRequest == kUndoHistoryWindow) m_panels.undoHistory = true;
        ImGui::SetWindowFocus(m_ctx.focusWindowRequest.c_str());
        m_ctx.focusWindowRequest.clear();
    }
    DrawEnsembleEditor(&m_ctx.showEnsembleEditor, m_ctx);
    DrawControlsHelp();
    DrawProjectSettings();
    DrawEngineSettings();
    DrawNewCppComponent();
    DrawPackageWindow();
    DrawUnsavedChangesModal();
    DrawCrashReports();
    DrawPortWindow(m_ctx, m_window);
    // 이번 프레임 편집 마무리: 아무것도 안 바뀐 실행 취소 항목 지우기, 끝난 애셋 편집 기록
    {
        const ImGuiIO& io = ImGui::GetIO();
        bool input = io.MouseWheel != 0.0f || !io.InputQueueCharacters.empty();
        for (int b = 0; b < ImGuiMouseButton_COUNT && !input; ++b) input = ImGui::IsMouseClicked(b) || ImGui::IsMouseReleased(b);
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END && !input; ++k) input = ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), false) || ImGui::IsKeyReleased(static_cast<ImGuiKey>(k));
        m_ctx.EndFrame(ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left), input);
    }
    if (m_showDemo) ImGui::ShowDemoWindow(&m_showDemo);
    UpdateTitle();

    ImGui::Render();
    Profiler::Add("에디터 UI", static_cast<double>(SDL_GetPerformanceCounter() - uiStart) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()));
    ImDrawData* drawData = ImGui::GetDrawData();
    const bool minimized = drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu.Device());
    if (!cmd) return SDL_APP_FAILURE;

    // 1) 월드 → Viewport 오프스크린 텍스처
    if (m_frame.visible) {
        BuildEditorLines();
        RenderOptions ro;
        ro.drawGrid = m_ctx.showGrid && !m_viewportClient.Is2D() && !(m_ctx.IsPlayingInEditor() && m_frame.usingGameCamera);
        ro.lines = &m_lines;
        if (!m_ctx.IsPlayingInEditor())
            if (GameObject* sel = m_ctx.Selected()) ro.uiHighlightId = sel->Id(); // UI 요소면 영역 외곽선
        CE_PROFILE_SCOPE("렌더 기록");
        m_viewport.Render(cmd, m_ctx.ActiveWorld(), m_frame.camera, ro);
    } else {
        m_viewportClient.StopNavigation();
    }

    // 2) ImGui → 스왑체인
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 swapchainW = 0, swapchainH = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &swapchainW, &swapchainH)) {
        CE_LOGE(Render, "스왑체인 획득 실패: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return SDL_APP_FAILURE;
    }
    // 창 크기가 바뀌는 순간(최대화 등)엔 스왑체인이 한 프레임 늦게 커져 ImGui 뷰포트가 대상보다 클 수 있다 → 이번 프레임은 지우기만
    const bool sizeMatches = drawData->DisplaySize.x * drawData->FramebufferScale.x <= static_cast<float>(swapchainW) + 0.5f &&
                             drawData->DisplaySize.y * drawData->FramebufferScale.y <= static_cast<float>(swapchainH) + 0.5f;
    if (swapchain && !minimized && !sizeMatches) {
        CE_LOGD(Render, "스왑체인(%ux%u)이 UI 크기보다 작아 이번 프레임 UI 를 건너뜀", swapchainW, swapchainH);
        SDL_GPUColorTargetInfo clear{};
        clear.texture = swapchain;
        clear.clear_color = { 0.08f, 0.08f, 0.08f, 1.0f };
        clear.load_op = SDL_GPU_LOADOP_CLEAR;
        clear.store_op = SDL_GPU_STOREOP_STORE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &clear, 1, nullptr));
    }
    // 에디터 창 녹화 중이면 ImGui 를 오프스크린에 그리고 스왑체인으로 복사 (스왑체인은 읽을 수 없는 백엔드가 있음)
    const bool recordEditor = swapchain && !minimized && sizeMatches && m_recorder.IsRecording() && m_recordTarget == EditorContext::RecordTarget::Editor &&
                              EnsureEditorCapture(swapchainW, swapchainH);
    if (swapchain && !minimized && sizeMatches) {
        ImGui_ImplSDLGPU3_PrepareDrawData(drawData, cmd); // 렌더 패스 전에 필수
        SDL_GPUColorTargetInfo target{};
        target.texture = recordEditor ? m_editorCapture : swapchain;
        target.clear_color = { 0.08f, 0.08f, 0.08f, 1.0f };
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        ImGui_ImplSDLGPU3_RenderDrawData(drawData, cmd, pass);
        SDL_EndGPURenderPass(pass);
        if (recordEditor) {
            SDL_GPUBlitInfo blit{};
            blit.source.texture = m_editorCapture;
            blit.source.w = swapchainW;
            blit.source.h = swapchainH;
            blit.destination.texture = swapchain;
            blit.destination.w = swapchainW;
            blit.destination.h = swapchainH;
            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
            blit.filter = SDL_GPU_FILTER_NEAREST;
            SDL_BlitGPUTexture(cmd, &blit);
        }
    }

    // 3) 메인 창 밖으로 뺀 패널(멀티 뷰포트)
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
    { CE_PROFILE_SCOPE("GPU 제출"); SDL_SubmitGPUCommandBuffer(cmd); }
    if (m_recorder.IsRecording()) {
        if (recordEditor) m_recorder.Capture(m_editorCapture, swapchainW, swapchainH, m_gpu.SwapchainFormat());
        else if (m_recordTarget == EditorContext::RecordTarget::Viewport && m_frame.visible)
            m_recorder.Capture(m_viewport.Texture(), m_viewport.Width(), m_viewport.Height(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    }

    Profiler::EndFrame();
    ++m_frameCount;
    if (m_maxFrames && m_frameCount >= m_maxFrames) {
        CE_LOGI(Editor, "%llu 프레임 완료, 종료 (Viewport %ux%u, PIE %s)", static_cast<unsigned long long>(m_frameCount),
                    m_viewport.Width(), m_viewport.Height(), m_ctx.IsPlayingInEditor() ? "진행 중" : "아님");
        return SDL_APP_SUCCESS;
    }
    return SDL_APP_CONTINUE;
}

bool EditorApp::StartRecording(EditorContext::RecordTarget target, const std::string& path, int fps, float maxSeconds)
{
    if (m_recorder.IsRecording()) m_recorder.Stop();
    VideoRecorder::Options o;
    o.path = path.empty() ? VideoRecorder::DefaultPath(target == EditorContext::RecordTarget::Editor ? "Editor" : "Viewport") : path;
    o.fps = static_cast<uint32_t>(std::clamp(fps, 1, 120));
    o.maxSeconds = maxSeconds;
    m_recordTarget = target;
    m_ctx.record.target = target;
    m_ctx.record.fps = static_cast<int>(o.fps);
    if (!m_recorder.Start(m_gpu.Device(), o)) return false;
    m_ctx.record.active = true;
    m_ctx.record.path = m_recorder.Path();
    return true;
}

void EditorApp::StopRecording()
{
    m_recorder.Stop();
    m_ctx.record.active = false;
}

bool EditorApp::EnsureEditorCapture(uint32_t w, uint32_t h)
{
    if (!w || !h) return false;
    if (m_editorCapture && w == m_editorCaptureW && h == m_editorCaptureH) return true;
    if (m_editorCapture) SDL_ReleaseGPUTexture(m_gpu.Device(), m_editorCapture);
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = m_gpu.SwapchainFormat();
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    // 매 프레임 지우는 색과 같게 (다르면 D3D12 가 느린 클리어 경고를 낸다)
    ti.props = SDL_CreateProperties();
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT, 0.08f);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT, 0.08f);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT, 0.08f);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT, 1.0f);
    m_editorCapture = SDL_CreateGPUTexture(m_gpu.Device(), &ti);
    SDL_DestroyProperties(ti.props);
    m_editorCaptureW = m_editorCapture ? w : 0;
    m_editorCaptureH = m_editorCapture ? h : 0;
    return m_editorCapture != nullptr;
}

void EditorApp::UpdateRecording()
{
    m_hotkeys.Poll();
    if (m_ctx.record.toggleRequested) {
        m_ctx.record.toggleRequested = false;
        if (m_recorder.IsRecording()) StopRecording();
        else StartRecording(m_ctx.record.target, {}, m_ctx.record.fps, 0.0f);
    }
    // 외부 실행 게임이 같은 녹화 단축키(Ctrl+Alt+F9)를 쓰도록, 실행 중에는 에디터 쪽 등록을 내려 둔다
    const bool external = m_ctx.ExternalProcessCount() > 0;
    if (external && m_hotkeys.IsRunning()) m_hotkeys.Stop();
    else if (!external && !m_hotkeys.IsRunning()) m_hotkeys.Start();
    m_ctx.record.active = m_recorder.IsRecording(); // 시간 제한 자동 정지 반영
    m_ctx.record.seconds = m_recorder.Seconds();
}

void EditorApp::Shutdown()
{
    SaveEngineSettingsIfDirty();
    HotReload::Shutdown();
    m_hotkeys.Stop();
    m_recorder.Stop();
    m_mcp.Stop();
    Steam::Shutdown();
    m_ctx.StopAll(false);
    if (m_gpu.Device()) {
        SDL_WaitForGPUIdle(m_gpu.Device());
        if (ImGui::GetCurrentContext()) {
            m_viewportClient.StopNavigation();
            ImGui_ImplSDL3_Shutdown();
            ImGui_ImplSDLGPU3_Shutdown();
            ImGui::DestroyContext();
        }
        ShutdownTilePalette(m_gpu);
        m_viewport.Shutdown();
        if (m_editorCapture) SDL_ReleaseGPUTexture(m_gpu.Device(), m_editorCapture);
        m_editorCapture = nullptr;
    }
    m_gpu.Shutdown();
    if (m_window) SDL_DestroyWindow(m_window);
    m_window = nullptr;
    EditorLog::Uninstall();
    Crash::Uninstall();
    ShutdownLog();
}

} // namespace ce::editor

namespace ce::editor {

bool EditorApp::CaptureViewport(const std::string& pngPath)
{
    const uint32_t w = m_viewport.Width(), h = m_viewport.Height();
    // 뷰포트 렌더 대상은 RGBA8 (ViewportRenderer)
    const bool ok = dev::SaveTexturePng(m_gpu.Device(), m_viewport.Texture(), w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, pngPath);
    if (ok) CE_LOGI(Editor, "뷰포트 캡처: %s (%ux%u)", pngPath.c_str(), w, h);
    return ok;
}

} // namespace ce::editor

// ─── 소스 컨트롤(P4) 체크아웃 · 에디터 창 캡처 ───────────────────────────────

#include "JsonUtil.h"

namespace ce::editor {

namespace {
// 저장하려는 파일이 읽기 전용이면 p4 edit 로 체크아웃 (UE 소스 컨트롤 연동 대응).
// p4 가 없거나 실패하면 읽기 전용 속성만 풀고 경고 (나중에 p4 reconcile 로 정리)
bool P4Checkout(const std::string& path)
{
    std::string native = path;
    for (char& c : native)
        if (c == '/') c = '\\';
    const char* args[] = { "p4", "edit", native.c_str(), nullptr };
    if (SDL_Process* p = SDL_CreateProcess(args, true)) {
        int code = -1;
        SDL_WaitProcess(p, true, &code);
        SDL_DestroyProcess(p);
        if (SDL_IOStream* probe = SDL_IOFromFile(path.c_str(), "r+b")) {
            SDL_CloseIO(probe);
            CE_LOGI(Editor, "p4 edit: %s", path.c_str());
            return true;
        }
    }
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, native.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, native.c_str(), -1, w.data(), n);
    const DWORD attr = GetFileAttributesW(w.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && SetFileAttributesW(w.c_str(), attr & ~FILE_ATTRIBUTE_READONLY)) {
        CE_LOGW(Editor, "p4 체크아웃 실패 → 읽기 전용만 해제했습니다 (나중에 p4 reconcile): %s", path.c_str());
        return true;
    }
#endif
    return false;
}
} // namespace

void InstallSourceControlHook() { ce::detail::SetCheckoutHook(P4Checkout); }

bool EditorApp::CaptureEditorWindow(const std::string& pngPath)
{
#ifdef _WIN32
    HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) return false;
    RECT r{};
    GetWindowRect(hwnd, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return false;
    // 화면 DC 에서 복사 (D3D12 플립 모델 스왑체인은 창 DC 로는 검게 나오므로) — 창이 가려져 있으면 가린 창이 찍힌다
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, dib);
    BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY);
    bool ok = false;
    if (SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_XRGB8888, bits, w * 4)) {
        const std::string dir = pngPath.substr(0, pngPath.find_last_of("/\\"));
        if (!dir.empty()) SDL_CreateDirectory(dir.c_str());
        ok = SDL_SavePNG(s, pngPath.c_str());
        SDL_DestroySurface(s);
    }
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
#else
    (void)pngPath;
    return false;
#endif
}

} // namespace ce::editor

// ─── 프로젝트 설정 · 패키징 ─────────────────────────────────────────────────

#include "AssetWidgets.h"
#include "ce/Project.h"

namespace ce::editor {

void EditorApp::SaveEngineSettingsIfDirty()
{
    if (!m_engineSettingsDirty) return;
    m_engineSettingsDirty = false;
    if (!EngineSettings::Get().Save()) CE_LOGW(Editor, "엔진 설정 저장 실패: %s", EngineSettings::Path().c_str());
}

void EditorApp::DrawEngineSettings()
{
    // 끌기가 끝났거나 창을 닫았으면 한 번 저장 (끌기 중 매 프레임 쓰지 않게)
    if (m_engineSettingsDirty && (!m_showEngineSettings || !ImGui::IsAnyItemActive())) SaveEngineSettingsIfDirty();
    if (!m_showEngineSettings) return;
    ImGui::SetNextWindowSize(ImVec2(460, 220), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("엔진 설정", &m_showEngineSettings)) {
        EngineSettings& es = EngineSettings::Get();
        ImGui::TextDisabled("%s", EngineSettings::Path().c_str());
        ImGui::TextDisabled("이 PC 의 모든 프로젝트에 적용 (바꾸면 바로 저장)");
        if (DrawReflectedProperties(m_ctx, es, true)) {
            es.Sanitize();
            m_engineSettingsDirty = true;
        }
    }
    ImGui::End();
}

void EditorApp::DrawProjectSettings()
{
    if (!m_showProjectSettings) return;
    ImGui::SetNextWindowSize(ImVec2(520, 460), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("프로젝트 설정", &m_showProjectSettings)) {
        static bool s_dirty = false;
        ImGui::TextDisabled("%s", Project::SettingsPath().c_str());
        if (DrawReflectedProperties(m_ctx, Project::Settings(), true)) s_dirty = true;
        ImGui::Spacing();
        ImGui::BeginDisabled(!s_dirty);
        if (ImGui::Button("저장")) {
            if (Project::Save()) s_dirty = false;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("패키징 시 game.json 으로 함께 배포됩니다");
        ImGui::SeparatorText("Steam 상태");
        ImGui::TextWrapped("%s", Steam::Status().c_str());
        ImGui::TextDisabled("DLL 검색 위치: 실행 파일 옆 → %s", Project::SteamDllDir().c_str());
        if (ImGui::Button("Steam 다시 연결")) {
            Steam::Shutdown();
            Steam::SetSearchDir(Project::SteamDllDir());
            Steam::Init(static_cast<uint32_t>(Project::Settings().steamAppId), true);
        }
    }
    ImGui::End();
}

bool EditorApp::StartPackage(const char* platform, PackageLevel level)
{
    if (m_packager.IsRunning()) {
        CE_LOGW(Package, "이미 패키징 중입니다");
        return false;
    }
    Crash::Breadcrumb("Editor", std::string("패키징 시작 ") + platform + " " + PackageLevelName(level));
    if (m_ctx.IsDirty() && !m_ctx.ScenePath().empty()) m_ctx.SaveScene(); // 저장 안 된 씬도 반영
    Project::Save();
    if (!m_packager.Start(platform, level)) {
        CE_LOGW(Package, "패키징을 시작하지 못했습니다 (%s)", platform);
        return false;
    }
    m_showPackageWindow = true;
    return true;
}

void EditorApp::DrawPackageWindow()
{
    if (!m_showPackageWindow) return;
    ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_Appearing);
    if (ImGui::Begin("패키징", &m_showPackageWindow, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s", m_packager.Status().c_str());
        ImGui::ProgressBar(m_packager.Progress(), ImVec2(520, 0), m_packager.IsRunning() ? "진행 중..." : (m_packager.LastSucceeded() ? "완료" : "끝"));
        if (!m_packager.IsRunning() && m_packager.LastSucceeded() && !m_packager.OutputDir().empty()) {
            if (ImGui::Button("출력 폴더 열기")) SDL_OpenURL(("file:///" + m_packager.OutputDir()).c_str());
            ImGui::SameLine();
            if (ImGui::Button("패키지 실행해 보기")) {
                const std::string exe = m_packager.OutputDir() + "/" + SafePackageName(Project::Settings().gameName) + ".exe"; // 패키저와 같은 이름 규칙
                const char* args[] = { exe.c_str(), nullptr };
                if (SDL_Process* p = SDL_CreateProcess(args, false)) SDL_DestroyProcess(p);
            }
        }
        ImGui::TextDisabled("자세한 경과는 Output Log 에 남습니다");
    }
    ImGui::End();
}

// ─── 프로젝트 (UE: 파일 > 새 프로젝트 / 프로젝트 열기 / Visual Studio 프로젝트 생성 / 새 C++ 클래스) ───

void EditorApp::RelaunchWith(std::vector<std::string> args)
{
    m_relaunchArgs = std::move(args);
    RequestAction(PendingAction::Relaunch);
}

void EditorApp::RememberRect(const char* name)
{
    m_ctx.uiRects[name] = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y };
}

void EditorApp::DrawProjectMenu()
{
    namespace PT = ProjectTools;
    const std::string& file = Project::ProjectFile();
    const bool projectMenu = ImGui::BeginMenu("프로젝트");
    RememberRect("menu_project");
    if (projectMenu) {
        ImGui::TextDisabled("%s", file.c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("새 프로젝트 / 프로젝트 열기...")) RelaunchWith({ PT::EngineEditorExe(), "--project-browser" });
        if (ImGui::BeginMenu("최근 프로젝트")) {
            for (const std::string& f : PT::RecentProjects()) {
                if (SDL_strcasecmp(f.c_str(), file.c_str()) == 0) continue;
                if (ImGui::MenuItem(PT::ProjectNameOf(f).c_str(), f.c_str())) {
                    // C++ 프로젝트면 그 프로젝트 에디터, 아니면 엔진 에디터 (빌드가 필요하면 엔진 에디터가 빌드 화면을 띄운다)
                    const bool code = PT::HasSource(f) && !PT::NeedsBuild(f, PT::RunningConfig());
                    RelaunchWith({ code ? PT::ProjectEditorExe(f, PT::RunningConfig()) : PT::EngineEditorExe(), f });
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("프로젝트 폴더 열기")) SDL_OpenURL(("file:///" + Project::ProjectDir()).c_str());
        ImGui::Separator();
        // 핫 리로드 빌드 중에는 같은 빌드 폴더에 CMake 를 따로 돌리지 않는다
        if (ImGui::MenuItem("Visual Studio 솔루션 생성", nullptr, false, !HotReload::IsCompiling())) {
            std::string sln, err;
            m_projectMessage = PT::GenerateSolution(file, sln, err) ? "솔루션 생성: " + sln : "솔루션 생성 실패: " + err;
            CE_LOGI(Editor, "%s", m_projectMessage.c_str());
        }
        if (ImGui::MenuItem("Visual Studio 솔루션 열기")) {
            std::string err;
            if (!PT::OpenSolution(file, err)) CE_LOGE(Editor, "%s", err.c_str());
        }
        const bool newCpp = ImGui::MenuItem("새 C++ 컴포넌트...");
        RememberRect("menu_new_cpp");
        if (newCpp) m_showNewCpp = true;
        if (Project::HasCodeModule()) {
            const HotReload::Status& hr = HotReload::GetStatus();
            if (hr.state != HotReload::State::Unavailable) {
                if (ImGui::MenuItem("C++ 모듈 컴파일 (핫 리로드)", "Ctrl+Alt+F11", false, hr.state != HotReload::State::Compiling))
                    HotReload::Compile("메뉴");
                bool live = hr.liveCoding;
                if (ImGui::MenuItem("라이브 코딩 (소스 저장 시 자동 적용)", nullptr, &live)) HotReload::SetLiveCoding(live);
            }
            std::string reason;
            const bool needs = PT::NeedsBuild(file, PT::RunningConfig(), &reason);
            if (ImGui::MenuItem("C++ 모듈 다시 빌드하고 에디터 다시 열기", nullptr, false, !HotReload::IsCompiling()))
                RelaunchWith({ PT::EngineEditorExe(), file });
            if (needs) ImGui::TextDisabled("  %s", reason.c_str());
        }
        ImGui::Separator();
        const bool assoc = PT::IsFileAssociationRegistered();
        if (ImGui::MenuItem(".ceproject 파일 연결 (더블클릭으로 열기)", nullptr, assoc)) {
            std::string err;
            if (!PT::RegisterFileAssociation(!assoc, err)) CE_LOGE(Editor, "%s", err.c_str());
        }
        ImGui::EndMenu();
    }
}

void EditorApp::DrawNewCppComponent()
{
    namespace PT = ProjectTools;
    if (m_showNewCpp) {
        ImGui::OpenPopup("새 C++ 컴포넌트");
        m_showNewCpp = false;
        m_projectMessage.clear();
    }
    if (!ImGui::BeginPopupModal("새 C++ 컴포넌트", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("프로젝트 Source 폴더에 컴포넌트 클래스(.h/.cpp)를 만들고 솔루션을 다시 생성합니다.");
    ImGui::TextDisabled("%s/Source/%s/", Project::ProjectDir().c_str(), Project::ProjectName().c_str());
    ImGui::SetNextItemWidth(300.0f);
    ImGui::InputText("클래스 이름", &m_newCppName);
    RememberRect("cpp_name");
    std::string why;
    const bool valid = PT::IsValidProjectName(m_newCppName, &why);
    if (!valid) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1), "%s", why.c_str());
    if (!m_projectMessage.empty()) ImGui::TextWrapped("%s", m_projectMessage.c_str());
    ImGui::BeginDisabled(!valid);
    const bool create = ImGui::Button("만들기", ImVec2(120, 0));
    RememberRect("cpp_create");
    if (create) {
        std::string header, err, sln;
        if (!PT::AddCppComponent(Project::ProjectFile(), m_newCppName, header, err)) {
            m_projectMessage = err;
        } else {
            // 컴파일 중이면 솔루션 생성은 건너뛴다 — 대기 중인 컴파일이 파일 목록 변화를 보고 CMake 구성부터 한다
            if (!HotReload::IsCompiling()) PT::GenerateSolution(Project::ProjectFile(), sln, err);
            // C++ 프로젝트 에디터면 바로 컴파일해 핫 리로드 (몇 초 뒤 컴포넌트 추가 메뉴에 나타난다)
            const bool hot = HotReload::Compile("새 C++ 컴포넌트");
            m_projectMessage = "만들었습니다: " + header +
                               (hot ? "\n컴파일 중 — 끝나면 컴포넌트 추가 메뉴에 나타납니다 (핫 리로드)." : "\n빌드하면 컴포넌트 추가 메뉴에 나타납니다.");
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(HotReload::IsCompiling());
    const bool rebuild = ImGui::Button("빌드하고 다시 열기", ImVec2(160, 0));
    ImGui::EndDisabled();
    RememberRect("cpp_build_reopen");
    if (rebuild) {
        ImGui::CloseCurrentPopup();
        RelaunchWith({ PT::EngineEditorExe(), Project::ProjectFile() });
    }
    ImGui::SameLine();
    if (ImGui::Button("닫기", ImVec2(80, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace ce::editor
