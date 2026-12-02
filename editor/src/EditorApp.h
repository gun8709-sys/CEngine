#pragma once
#include <SDL3/SDL.h>
#include <string>
#include <vector>

#include "ce/CrashReporter.h"
#include "ce/DebugDraw.h"
#include "ce/GpuContext.h"
#include "ce/GlobalHotkeys.h"
#include "ce/VideoRecorder.h"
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
    const ViewportFrame&  Frame() const { return m_frame; }
    bool CaptureViewport(const std::string& pngPath); // 마지막 뷰포트 렌더 결과를 PNG 로
    bool CaptureEditorWindow(const std::string& pngPath); // 에디터 창 전체 (UI 포함)
    SDL_Window* Window() const { return m_window; }
    Packager& GetPackager() { return m_packager; }
    // 저장 안 된 씬·프로젝트 설정을 저장한 뒤 패키징 시작 (UI·MCP 공용). 시작했으면 true
    bool StartPackage(const char* platform, PackageLevel level); // 패키징 시작 (저장 안 된 씬 먼저 저장)
    const RenderStats& ViewportStats() const { return m_viewport.Stats(); }
    uint32_t ViewportWidth() const { return m_viewport.Width(); }
    uint32_t ViewportHeight() const { return m_viewport.Height(); }

    // 개발용 동영상 녹화 (뷰포트 렌더 또는 에디터 창 전체). path 비우면 Saved/Recordings/<대상>_시각.mp4
    bool StartRecording(EditorContext::RecordTarget target, const std::string& path, int fps, float maxSeconds);
    void StopRecording();
    const VideoRecorder& Recorder() const { return m_recorder; }

private:
    enum class PendingAction { None, Quit, NewEmpty, NewDemo, Open, Relaunch };

    void DrawMainMenu();
    void DrawDockSpace();
    void BuildDefaultLayout(unsigned int dockspaceId);
    void HandleShortcuts();
    void DrawUnsavedChangesModal();
    void DrawCrashReports();
    bool HasUnsavedAssets() const;  // 저장 안 한 애셋(Details·앙상블·실행 취소로 바뀐 애셋)이 있는가
    bool SaveUnsavedAssets();       // 그 애셋들을 모두 저장. 하나라도 실패하면 false
    void DrawControlsHelp();
    void RequestAction(PendingAction a); // 저장 안 된 변경이 있으면 먼저 물어본다
    void RunAction(PendingAction a);
    void Save(bool saveAs);
    void FocusSelected();
    void BuildEditorLines();
    void UpdateTitle();
    void DrawProjectSettings();
    void DrawEngineSettings();
    void SaveEngineSettingsIfDirty();
    void DrawProjectMenu();                 // 파일 메뉴의 프로젝트 항목 (열기·솔루션·C++ 컴포넌트)
    void DrawNewCppComponent();
    void RememberRect(const char* name); // 직전 ImGui 항목 위치를 MCP editor_ui_rect 용으로 기록
    void RelaunchWith(std::vector<std::string> args); // 저장 확인 후 다른 에디터 프로세스를 띄우고 종료
    void DrawPackageWindow();
    void UpdateRecording(); // 녹화 요청·전역 단축키·상태를 EditorContext 와 맞춘다
    bool EnsureEditorCapture(uint32_t w, uint32_t h);

    SDL_Window*          m_window = nullptr;
    GpuContext           m_gpu;
    ViewportRenderer     m_viewport;
    EditorViewportClient m_viewportClient;
    EditorContext        m_ctx;
    ViewportFrame        m_frame;
    DebugLines           m_lines;
    McpServer            m_mcp;
    Packager             m_packager;
    VideoRecorder        m_recorder;
    EditorContext::RecordTarget m_recordTarget = EditorContext::RecordTarget::Viewport;
    GlobalHotkeys        m_hotkeys;
    SDL_GPUTexture*      m_editorCapture = nullptr; // 에디터 창 녹화 중 ImGui 를 여기에 그린 뒤 스왑체인으로 복사
    uint32_t             m_editorCaptureW = 0, m_editorCaptureH = 0;
    bool                 m_showProjectSettings = false;
    bool                 m_showEngineSettings = false;
    bool                 m_engineSettingsDirty = false;
    bool                 m_showPackageWindow = false;
    bool                 m_showNewCpp = false;
    std::string          m_newCppName = "MyComponent";
    std::string          m_projectMessage;
    std::vector<std::string> m_relaunchArgs;
    int                  m_mcpPort = 8765;
    PanelVisibility      m_panels;
    std::string          m_iniPath;
    std::string          m_lastTitle;
    PendingAction        m_pending = PendingAction::None;
    PendingAction        m_afterSaveAs = PendingAction::None; // "저장" 후 다른 이름으로 저장 대화상자가 끝나면 이어 할 동작
    bool                 m_openUnsavedModal = false;
    bool                 m_resetLayout = false;
    bool                 m_showDemo = false;
    bool                 m_showHelp = false;
    bool                 m_quit = false;
    bool                 m_autoPlay = false;
    bool                 m_noVsync = false;
    std::vector<Crash::ReportInfo> m_pendingCrashes; // 시작 때 발견한 확인 안 한 크래시 보고서
    std::vector<Crash::ReportInfo> m_crashList;      // 도움말 > 크래시 보고서 목록
    bool                           m_showCrashNotice = false;
    int                            m_testCrashDelay = 0;
    std::string          m_autoLaunch; // --autolaunch standalone|pip|tray (자동 테스트)
    Uint64               m_lastTicks = 0;
    Uint64               m_frameCount = 0;
    Uint64               m_maxFrames = 0; // --frames N : 자동 테스트용
};

} // namespace ce::editor
