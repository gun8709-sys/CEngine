#pragma once
#include <SDL3/SDL.h>
#include <string>

#include "ce/DebugDraw.h"
#include "ce/GpuContext.h"
#include "EditorContext.h"
#include "EditorViewportClient.h"
#include "McpServer.h"
#include "Packager.h"
#include "Panels.h"
#include "ViewportRenderer.h"

namespace ce::editor {

// 에디터 최상위 객체 (UE 의 메인 프레임 + 에디터 엔진 루프 대응). 창·GPU·ImGui·메뉴·단축키·레이아웃 담당,
// 월드/선택/PIE 같은 편집 상태는 EditorContext 가 가진다.
//   실행 인자: --scene <경로> (열 씬) / --reset-layout / --frames N (자동 종료) / --autoplay (시작 직후 PIE)
void InstallSourceControlHook(); // 저장 시 읽기 전용이면 p4 edit

class EditorApp
{
public:
    bool Init(int argc, char** argv);
    SDL_AppResult HandleEvent(const SDL_Event& event);
    SDL_AppResult Tick();
    void Shutdown();

    // MCP·자동화용
    EditorViewportClient& ViewportClient() { return m_viewportClient; }
    bool CaptureViewport(const std::string& pngPath); // 마지막 뷰포트 렌더 결과를 PNG 로
    bool CaptureEditorWindow(const std::string& pngPath); // 에디터 창 전체 (UI 포함)
    SDL_Window* Window() const { return m_window; }
    Packager& GetPackager() { return m_packager; }
    const RenderStats& ViewportStats() const { return m_viewport.Stats(); }
    uint32_t ViewportWidth() const { return m_viewport.Width(); }
    uint32_t ViewportHeight() const { return m_viewport.Height(); }

private:
    enum class PendingAction { None, Quit, NewEmpty, NewDemo, Open };

    void DrawMainMenu();
    void DrawDockSpace();
    void BuildDefaultLayout(unsigned int dockspaceId);
    void HandleShortcuts();
    void DrawUnsavedChangesModal();
    void DrawControlsHelp();
    void RequestAction(PendingAction a); // 저장 안 된 변경이 있으면 먼저 물어본다
    void RunAction(PendingAction a);
    void Save(bool saveAs);
    void FocusSelected();
    void BuildEditorLines();
    void UpdateTitle();
    void DrawProjectSettings();
    void DrawPackageWindow();
    void StartPackage(const char* platform);

    SDL_Window*          m_window = nullptr;
    GpuContext           m_gpu;
    ViewportRenderer     m_viewport;
    EditorViewportClient m_viewportClient;
    EditorContext        m_ctx;
    ViewportFrame        m_frame;
    DebugLines           m_lines;
    McpServer            m_mcp;
    Packager             m_packager;
    bool                 m_showProjectSettings = false;
    bool                 m_showPackageWindow = false;
    int                  m_mcpPort = 8765;
    PanelVisibility      m_panels;
    std::string          m_iniPath;
    std::string          m_lastTitle;
    PendingAction        m_pending = PendingAction::None;
    bool                 m_openUnsavedModal = false;
    bool                 m_resetLayout = false;
    bool                 m_showDemo = false;
    bool                 m_showHelp = false;
    bool                 m_quit = false;
    bool                 m_autoPlay = false;
    bool                 m_noVsync = false;
    std::string          m_autoLaunch; // --autolaunch standalone|pip|tray (자동 테스트)
    Uint64               m_lastTicks = 0;
    Uint64               m_frameCount = 0;
    Uint64               m_maxFrames = 0; // --frames N : 자동 테스트용
};

} // namespace ce::editor
