#include "ProjectBrowser.h"
#include "EditorStyle.h"
#include "ProjectTools.h"

#include "ce/Log.h"
#include "ce/Project.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <exception>

namespace ce::editor {

namespace PT = ProjectTools;

namespace {
std::string FileName(const std::string& p)
{
    const size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

const char* kTemplateNames[] = { "빈 프로젝트", "C++ 프로젝트", "샘플 (BotShowcase)" };
const char* kTemplateDesc[] = {
    "Content 폴더와 프로젝트 파일만 만듭니다. 처음 열면 기본 씬(바닥·빛·카메라)이 생깁니다.\n엔진에 들어 있는 에디터(ce_editor)로 바로 엽니다.",
    "Source/<이름>/ 에 예시 C++ 컴포넌트(<이름>Spinner)를 넣고 Visual Studio 솔루션을 만듭니다.\n프로젝트 전용 에디터(<이름>Editor.exe)를 빌드한 뒤 엽니다. 처음 빌드는 엔진까지 컴파일해 몇 분 걸립니다.",
    "엔진 샘플 BotShowcase 의 Content(씬 5개·FBX 캐릭터·머티리얼·이펙트·앙상블)를 복사합니다.",
};
} // namespace

bool ProjectBrowserApp::Init(int argc, char** argv, const std::string& buildProject, const std::string& buildReason)
{
    for (int i = 1; i < argc; ++i) {
        if (SDL_strcmp(argv[i], "--frames") == 0 && i + 1 < argc) m_maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);
        if (SDL_strcmp(argv[i], "--browser-tab") == 0 && i + 1 < argc) m_forceTab = SDL_strcmp(argv[i + 1], "new") == 0 ? 1 : 0; // 시연·테스트용
        // 프로젝트 파일 말고 나머지 인자는 빌드 뒤 여는 에디터에 그대로 넘긴다 (자동 테스트 인자 등)
        const std::string a = argv[i];
        const bool isProject = a.size() > 10 && SDL_strcasecmp(a.c_str() + a.size() - 10, ".ceproject") == 0;
        if (a == "--project" && i + 1 < argc) {
            ++i;
            continue;
        }
        if (!isProject) m_extraArgs.push_back(a);
    }
    LogOptions lo;
    lo.appName = "project_browser";
    ParseLogArgs(argc, argv, lo);
    InitLog(lo);
    SDL_SetAppMetadata("CustomEngine Project Browser", "0.1", "dev.customengine.editor");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        CE_LOGE(Editor, "SDL_Init 실패: %s", SDL_GetError());
        return false;
    }
    const float dpi = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    const float scale = dpi > 0.0f ? dpi : 1.0f;
    m_window = SDL_CreateWindow("CustomEngine 프로젝트 브라우저", static_cast<int>(1100 * scale), static_cast<int>(700 * scale),
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!m_window) return false;
    SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(m_window);
#ifdef NDEBUG
    const bool gpuDebug = false;
#else
    const bool gpuDebug = true;
#endif
    if (!m_gpu.Init(m_window, gpuDebug)) return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigDpiScaleFonts = true;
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

    m_recent = PT::RecentProjects();
    // 샘플 프로젝트는 최근 목록이 비어 있어도 보이게
    const std::string sample = PT::SampleProjectFile();
    if (SDL_GetPathInfo(sample.c_str(), nullptr) &&
        std::none_of(m_recent.begin(), m_recent.end(), [&](const std::string& s) { return SDL_strcasecmp(s.c_str(), sample.c_str()) == 0; }))
        m_recent.push_back(sample);
    if (!m_recent.empty()) m_selected = 0;
    m_newDir = PT::DefaultProjectsDir();
    CE_LOGI(Editor, "프로젝트 브라우저 (최근 프로젝트 %d개)", static_cast<int>(m_recent.size()));
    if (!buildProject.empty()) StartBuild(buildProject, buildReason);
    return true;
}

SDL_AppResult ProjectBrowserApp::HandleEvent(const SDL_Event& event)
{
    ImGui_ImplSDL3_ProcessEvent(&event);
    if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        if (m_building) return SDL_APP_CONTINUE; // 빌드 중엔 닫지 않는다 (빌드 프로세스가 남지 않게)
        return SDL_APP_SUCCESS;
    }
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) {
        std::lock_guard<std::mutex> lock(m_dialogMutex);
        m_pendingOpen = event.drop.data;
    }
    return SDL_APP_CONTINUE;
}

void ProjectBrowserApp::Log(const std::string& line)
{
    std::lock_guard<std::mutex> lock(m_logMutex);
    m_buildLog.push_back(line);
    if (m_buildLog.size() > 4000) m_buildLog.erase(m_buildLog.begin(), m_buildLog.begin() + 1000);
    m_scrollLog = true;
}

void ProjectBrowserApp::StartBuild(const std::string& file, const std::string& reason, bool generateOnly)
{
    if (m_building) return;
    if (m_buildThread.joinable()) m_buildThread.join();
    m_buildProject = file;
    m_buildReason = reason;
    m_buildGenerateOnly = generateOnly;
    m_buildError.clear();
    {
        std::lock_guard<std::mutex> lock(m_logMutex);
        m_buildLog.clear();
    }
    m_buildView = true;
    m_building = true;
    m_buildDone = false;
    m_buildOk = false;
    m_buildStart = SDL_GetTicks();
    CE_LOGI(Editor, "%s: %s (%s)", generateOnly ? "솔루션 생성" : "모듈 빌드", file.c_str(), reason.c_str());
    m_buildThread = std::thread([this, file, generateOnly]() noexcept {
        bool ok = false;
        try { // 파일 시스템·할당 예외가 스레드 밖으로 새면 프로그램이 죽는다
            std::string err, sln;
            const auto log = [this](const std::string& l) { Log(l); };
            ok = generateOnly ? PT::GenerateSolution(file, sln, err, log) : PT::BuildProject(file, PT::RunningConfig(), err, log);
            m_buildError = err;
        } catch (const std::exception& e) {
            ok = false;
            try {
                m_buildError = e.what();
            } catch (...) {
            }
        } catch (...) {
            ok = false;
        }
        m_buildOk = ok;
        m_buildDone = true;
        m_building = false;
    });
}

void ProjectBrowserApp::OpenProject(const std::string& file)
{
    m_message.clear();
    if (!SDL_GetPathInfo(file.c_str(), nullptr)) {
        m_message = "프로젝트 파일이 없습니다: " + file;
        m_messageIsError = true;
        return;
    }
    if (PT::HasSource(file)) {
        std::string reason;
        if (PT::NeedsBuild(file, PT::RunningConfig(), &reason)) {
            StartBuild(file, reason);
            return;
        }
    }
    if (PT::LaunchEditorFor(file, m_extraArgs)) m_quit = true;
    else {
        m_message = "에디터를 띄우지 못했습니다 (Output 로그 참고)";
        m_messageIsError = true;
    }
}

SDL_AppResult ProjectBrowserApp::Tick()
{
    if (m_quit) return SDL_APP_SUCCESS;
    {
        std::string open, folder;
        {
            std::lock_guard<std::mutex> lock(m_dialogMutex);
            open.swap(m_pendingOpen);
            folder.swap(m_pendingFolder);
        }
        if (!folder.empty()) m_newDir = folder;
        if (!open.empty()) OpenProject(open);
    }
    if (m_buildDone.exchange(false)) {
        if (m_buildThread.joinable()) m_buildThread.join();
        if (m_buildOk && !m_buildGenerateOnly) {
            Log("빌드 성공 — 프로젝트 에디터를 엽니다");
            if (PT::LaunchEditorFor(m_buildProject, m_extraArgs)) m_quit = true;
        } else if (m_buildOk) {
            std::string err;
            PT::OpenSolution(m_buildProject, err);
            m_buildView = false;
            m_message = "솔루션을 만들었습니다: " + PT::SolutionPath(m_buildProject);
            m_messageIsError = false;
        }
    }

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    DrawUi();
    ImGui::Render();
    ImDrawData* drawData = ImGui::GetDrawData();

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu.Device());
    if (!cmd) return SDL_APP_CONTINUE;
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 w = 0, h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &w, &h)) {
        SDL_CancelGPUCommandBuffer(cmd);
        return SDL_APP_CONTINUE;
    }
    const bool fits = drawData->DisplaySize.x * drawData->FramebufferScale.x <= static_cast<float>(w) + 0.5f &&
                      drawData->DisplaySize.y * drawData->FramebufferScale.y <= static_cast<float>(h) + 0.5f;
    if (swapchain) {
        if (fits) ImGui_ImplSDLGPU3_PrepareDrawData(drawData, cmd);
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = { 0.08f, 0.08f, 0.08f, 1.0f };
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        if (fits) ImGui_ImplSDLGPU3_RenderDrawData(drawData, cmd, pass);
        SDL_EndGPURenderPass(pass);
    }
    SDL_SubmitGPUCommandBuffer(cmd);
    ++m_frames;
    if (m_maxFrames && m_frames >= m_maxFrames && !m_building) return SDL_APP_SUCCESS;
    return SDL_APP_CONTINUE;
}

void ProjectBrowserApp::DrawUi()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##browser", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetWindowFontScale(1.35f);
    ImGui::TextUnformatted("CustomEngine 프로젝트");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SameLine();
    ImGui::TextDisabled("  엔진 %s  (%s)", Project::EngineDir().c_str(), PT::RunningConfig());
    ImGui::Separator();

    if (m_buildView) {
        DrawBuild();
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##tabs")) {
        if (ImGui::BeginTabItem("최근 프로젝트", nullptr, m_forceTab == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
            DrawRecent();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("새 프로젝트", nullptr, m_forceTab == 1 ? ImGuiTabItemFlags_SetSelected : 0)) {
            DrawNewProject();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        m_forceTab = -1;
    }
    // 아래 줄: 찾아보기·파일 연결
    const float footer = ImGui::GetFrameHeightWithSpacing() * 2.2f;
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - footer);
    ImGui::Separator();
    if (!m_message.empty()) {
        ImGui::TextColored(m_messageIsError ? ImVec4(1.0f, 0.45f, 0.4f, 1) : ImVec4(0.5f, 0.9f, 0.55f, 1), "%s", m_message.c_str());
    } else {
        ImGui::TextDisabled(".ceproject 파일을 이 창에 끌어다 놓아도 열립니다");
    }
    if (ImGui::Button("다른 프로젝트 찾아보기...")) {
        static const SDL_DialogFileFilter filters[] = { { "CustomEngine 프로젝트 (*.ceproject)", "ceproject" } };
        SDL_ShowOpenFileDialog(
            [](void* ud, const char* const* files, int) {
                if (!files || !files[0]) return;
                auto* self = static_cast<ProjectBrowserApp*>(ud);
                std::lock_guard<std::mutex> lock(self->m_dialogMutex);
                self->m_pendingOpen = files[0];
            },
            this, m_window, filters, 1, PT::DefaultProjectsDir().c_str(), false);
    }
    ImGui::SameLine();
    bool assoc = PT::IsFileAssociationRegistered();
    if (ImGui::Checkbox(".ceproject 더블클릭으로 이 엔진 에디터 열기 (파일 연결)", &assoc)) {
        std::string err;
        if (!PT::RegisterFileAssociation(assoc, err)) {
            m_message = err;
            m_messageIsError = true;
        }
    }
    ImGui::End();
}

void ProjectBrowserApp::DrawRecent()
{
    const float footer = ImGui::GetFrameHeightWithSpacing() * 2.6f;
    const float detailsW = 330.0f * ImGui::GetStyle().FontScaleDpi;
    ImGui::BeginChild("##list", ImVec2(ImGui::GetContentRegionAvail().x - detailsW, -footer), ImGuiChildFlags_Borders);
    if (m_recent.empty()) ImGui::TextDisabled("최근 프로젝트가 없습니다. '새 프로젝트' 탭에서 만드세요.");
    for (int i = 0; i < static_cast<int>(m_recent.size()); ++i) {
        const std::string& f = m_recent[static_cast<size_t>(i)];
        ImGui::PushID(i);
        const bool code = PT::HasSource(f);
        const std::string label = PT::ProjectNameOf(f);
        if (ImGui::Selectable("##sel", m_selected == i, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, ImGui::GetTextLineHeight() * 2.4f))) {
            m_selected = i;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) OpenProject(f);
        }
        ImGui::SameLine(10.0f);
        ImGui::BeginGroup();
        ImGui::TextUnformatted(label.c_str());
        ImGui::SameLine();
        ImGui::TextColored(code ? ImVec4(0.45f, 0.7f, 1.0f, 1) : ImVec4(0.6f, 0.8f, 0.5f, 1), code ? "[C++]" : "[콘텐츠]");
        ImGui::TextDisabled("%s", PT::ProjectDirOf(f).c_str());
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##detail", ImVec2(0, -footer), ImGuiChildFlags_Borders);
    if (m_selected >= 0 && m_selected < static_cast<int>(m_recent.size())) {
        const std::string f = m_recent[static_cast<size_t>(m_selected)];
        const bool code = PT::HasSource(f);
        ImGui::TextUnformatted(PT::ProjectNameOf(f).c_str());
        ImGui::TextDisabled("%s", FileName(f).c_str());
        ImGui::Spacing();
        if (code) {
            std::string reason;
            const bool needs = PT::NeedsBuild(f, PT::RunningConfig(), &reason);
            ImGui::TextWrapped("C++ 모듈: %s", needs ? reason.c_str() : "빌드됨 (최신)");
        } else {
            ImGui::TextWrapped("콘텐츠 전용 — 엔진 에디터로 엽니다");
        }
        ImGui::Spacing();
        if (ImGui::Button("열기", ImVec2(-1, 0))) OpenProject(f);
        if (ImGui::Button("Visual Studio 솔루션 생성", ImVec2(-1, 0))) StartBuild(f, "솔루션 생성", true);
        if (ImGui::Button("탐색기에서 보기", ImVec2(-1, 0))) SDL_OpenURL(("file:///" + PT::ProjectDirOf(f)).c_str());
        if (ImGui::Button("목록에서 빼기", ImVec2(-1, 0))) {
            PT::RemoveRecentProject(f);
            m_recent.erase(m_recent.begin() + m_selected);
            m_selected = m_recent.empty() ? -1 : 0;
        }
    }
    ImGui::EndChild();
}

void ProjectBrowserApp::DrawNewProject()
{
    ImGui::Spacing();
    ImGui::TextUnformatted("템플릿");
    for (int i = 0; i < 3; ++i) {
        ImGui::PushID(i);
        if (ImGui::Selectable("##t", m_template == i, 0, ImVec2(0, ImGui::GetTextLineHeight() * 3.4f))) m_template = i;
        ImGui::SameLine(12.0f);
        ImGui::BeginGroup();
        ImGui::TextUnformatted(kTemplateNames[i]);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(kTemplateDesc[i]);
        ImGui::PopStyleColor();
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::SetNextItemWidth(-200.0f);
    ImGui::InputText("위치", &m_newDir);
    ImGui::SameLine();
    if (ImGui::Button("찾아보기...")) {
        SDL_ShowOpenFolderDialog(
            [](void* ud, const char* const* files, int) {
                if (!files || !files[0]) return;
                auto* self = static_cast<ProjectBrowserApp*>(ud);
                std::lock_guard<std::mutex> lock(self->m_dialogMutex);
                self->m_pendingFolder = files[0];
            },
            this, m_window, m_newDir.c_str(), false);
    }
    ImGui::SetNextItemWidth(320.0f);
    ImGui::InputText("이름", &m_newName);
    std::string why;
    const bool valid = PT::IsValidProjectName(m_newName, &why);
    if (!valid) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1), "%s", why.c_str());
    else ImGui::TextDisabled("만들 폴더: %s/%s", m_newDir.c_str(), m_newName.c_str());
    if (m_template == 1) ImGui::Checkbox("만든 뒤 Visual Studio 솔루션 열기", &m_openVsAfterCreate);
    ImGui::Spacing();
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button("프로젝트 만들기", ImVec2(200, 0))) {
        PT::NewProjectOptions o;
        o.parentDir = m_newDir;
        o.name = m_newName;
        o.templ = m_template == 1 ? PT::Template::Cpp : m_template == 2 ? PT::Template::Sample : PT::Template::Empty;
        std::string file, err;
        if (!PT::CreateProject(o, file, err)) {
            m_message = err;
            m_messageIsError = true;
        } else {
            PT::AddRecentProject(file);
            if (o.templ == PT::Template::Cpp) {
                if (m_openVsAfterCreate) {
                    std::string sln;
                    if (PT::GenerateSolution(file, sln, err)) PT::OpenSolution(file, err);
                }
                StartBuild(file, "새 C++ 프로젝트");
            } else {
                OpenProject(file);
            }
        }
    }
    ImGui::EndDisabled();
}

void ProjectBrowserApp::DrawBuild()
{
    const bool running = m_building;
    ImGui::Text("%s: %s", m_buildGenerateOnly ? "솔루션 생성" : "프로젝트 모듈 빌드", PT::ProjectNameOf(m_buildProject).c_str());
    ImGui::TextDisabled("%s", m_buildReason.c_str());
    if (running) {
        const float t = static_cast<float>(SDL_GetTicks() - m_buildStart) / 1000.0f;
        static const char spin[] = "|/-\\";
        ImGui::Text("%c 진행 중... %.0f초", spin[static_cast<int>(t * 8.0f) & 3], static_cast<double>(t));
    } else if (!m_buildOk) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "실패: %s", m_buildError.c_str());
    }
    ImGui::BeginChild("##log", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 1.4f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    {
        std::lock_guard<std::mutex> lock(m_logMutex);
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(m_buildLog.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                const std::string& l = m_buildLog[static_cast<size_t>(i)];
                const bool bad = l.find("error") != std::string::npos || l.find("오류") != std::string::npos;
                if (bad) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1), "%s", l.c_str());
                else ImGui::TextUnformatted(l.c_str());
            }
        if (m_scrollLog) {
            ImGui::SetScrollHereY(1.0f);
            m_scrollLog = false;
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(running);
    if (ImGui::Button("목록으로")) m_buildView = false;
    ImGui::SameLine();
    if (ImGui::Button("다시 시도")) StartBuild(m_buildProject, m_buildReason, m_buildGenerateOnly);
    ImGui::SameLine();
    if (ImGui::Button("솔루션 열기")) {
        std::string err;
        if (!PT::OpenSolution(m_buildProject, err)) Log(err);
    }
    ImGui::EndDisabled();
}

void ProjectBrowserApp::Shutdown()
{
    if (m_buildThread.joinable()) m_buildThread.join();
    if (m_gpu.Device()) {
        SDL_WaitForGPUIdle(m_gpu.Device());
        if (ImGui::GetCurrentContext()) {
            ImGui_ImplSDL3_Shutdown();
            ImGui_ImplSDLGPU3_Shutdown();
            ImGui::DestroyContext();
        }
    }
    m_gpu.Shutdown();
    if (m_window) SDL_DestroyWindow(m_window);
    m_window = nullptr;
    ShutdownLog();
}

} // namespace ce::editor
