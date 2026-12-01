#pragma once
#include <SDL3/SDL.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ce/GpuContext.h"

namespace ce::editor {

// 프로젝트 브라우저 (UE Project Browser 대응). 프로젝트 없이 에디터를 실행하면 뜬다.
//   최근 프로젝트 열기 · 새 프로젝트(빈/C++/샘플) · .ceproject 찾아보기 · 파일 연결 등록
//   C++ 프로젝트를 열 때 프로젝트 전용 에디터가 없거나 오래됐으면 여기서 빌드한 뒤 그 에디터를 띄운다
class ProjectBrowserApp
{
public:
    // buildProject 가 있으면 시작하자마자 그 프로젝트 모듈을 빌드하고 연다 (C++ 프로젝트를 엔진 에디터로 열었을 때)
    bool          Init(int argc, char** argv, const std::string& buildProject, const std::string& buildReason);
    SDL_AppResult HandleEvent(const SDL_Event& event);
    SDL_AppResult Tick();
    void          Shutdown();

private:
    void DrawUi();
    void DrawRecent();
    void DrawNewProject();
    void DrawBuild();
    void OpenProject(const std::string& file);
    void StartBuild(const std::string& file, const std::string& reason, bool generateOnly = false);
    void Log(const std::string& line);

    SDL_Window* m_window = nullptr;
    GpuContext  m_gpu;
    bool        m_quit = false;
    uint64_t    m_frames = 0;
    uint64_t    m_maxFrames = 0;
    std::vector<std::string> m_extraArgs; // 프로젝트 에디터에 넘길 인자 (--frames 등 테스트 인자)

    std::vector<std::string> m_recent;
    int         m_selected = -1;
    int         m_tab = 0;         // 0 최근, 1 새 프로젝트
    int         m_forceTab = -1;   // 다음 프레임에 고를 탭 (--browser-tab)
    int         m_template = 0;    // 0 빈, 1 C++, 2 샘플
    std::string m_newName = "MyGame";
    std::string m_newDir;
    bool        m_openVsAfterCreate = false;
    std::string m_message;
    bool        m_messageIsError = false;

    std::mutex  m_dialogMutex;
    std::string m_pendingOpen;     // 파일 대화상자 결과
    std::string m_pendingFolder;

    // 빌드
    std::thread m_buildThread;
    std::atomic<bool> m_building{ false };
    std::atomic<bool> m_buildDone{ false };
    std::atomic<bool> m_buildOk{ false };
    bool        m_buildView = false;
    bool        m_buildGenerateOnly = false;
    std::string m_buildProject;
    std::string m_buildReason;
    std::string m_buildError;
    std::mutex  m_logMutex;
    std::vector<std::string> m_buildLog;
    bool        m_scrollLog = false;
    Uint64      m_buildStart = 0;
};

} // namespace ce::editor
