#pragma once
#include <SDL3/SDL.h>
#include <string>

#include "ce/GpuContext.h"
#include "Panels.h"
#include "ViewportRenderer.h"
#include "EditorViewportClient.h"

namespace ce::editor {

// 에디터 최상위 객체 (UE의 UEditorEngine + 메인 프레임 대응)
class EditorApp
{
public:
    bool Init(int argc, char** argv);
    SDL_AppResult HandleEvent(const SDL_Event& event);
    SDL_AppResult Tick();
    void Shutdown();

private:
    void DrawMainMenu();
    void DrawDockSpace();
    void BuildDefaultLayout(unsigned int dockspaceId);

    SDL_Window*      m_window = nullptr;
    GpuContext       m_gpu;
    ViewportRenderer m_viewport;
    EditorViewportClient m_viewportClient;
    EditorMode       m_mode = EditorMode::Edit; // 플레이(PIE) 도입 시 전환
    PanelVisibility  m_panels;
    std::string      m_iniPath;
    bool             m_resetLayout = false;
    bool             m_showDemo = false;
    bool             m_quit = false;
    uint32_t         m_wantViewportW = 0;
    uint32_t         m_wantViewportH = 0;
    Uint64           m_startTicks = 0;
    Uint64           m_frameCount = 0;
    Uint64           m_maxFrames = 0; // --frames N : 자동 테스트용
};

} // namespace ce::editor
