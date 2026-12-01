// CustomEngine Editor 진입점. SDL3 메인 콜백 방식(샌드박스와 동일 구조).
//   ce_editor.exe <프로젝트.ceproject>          프로젝트 열기 (UE 의 UnrealEditor.exe <.uproject>)
//   ce_editor.exe                                프로젝트 브라우저
//   ce_editor.exe --new-project <부모 폴더> --name <이름> [--template empty|cpp|sample] [--open]
//   ce_editor.exe --generate-solution <프로젝트>  Visual Studio 솔루션 생성 (<프로젝트>/<이름>.slnx)
//   ce_editor.exe --build-project <프로젝트> [--config Debug|Release]
//   ce_editor.exe --register-file-association | --unregister-file-association
// C++ 모듈이 있는 프로젝트는 프로젝트 전용 에디터(<프로젝트>/Binaries/<구성>/<이름>Editor.exe)로 다시 띄운다.
// 그것이 없거나 오래됐으면 프로젝트 브라우저가 빌드부터 한다.
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "EditorApp.h"
#include "ProjectBrowser.h"
#include "ProjectTools.h"
#include "ce/Project.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using ce::editor::EditorApp;
using ce::editor::ProjectBrowserApp;
namespace PT = ce::editor::ProjectTools;

namespace {
struct AppHolder
{
    EditorApp*         editor = nullptr;
    ProjectBrowserApp* browser = nullptr;
};
} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    *appstate = nullptr;
    int exitCode = 0;
    if (PT::HandleCommandLine(argc, argv, exitCode)) return exitCode == 0 ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
#ifdef _WIN32
    // 탐색기·파일 연결·다른 프로그램이 띄우면 콘솔 창이 따로 생긴다 (콘솔 서브시스템). 콘솔을 이 프로세스 혼자 쓰면 떼어 낸다.
    // 터미널에서 실행했으면(다른 프로세스와 공유) 로그를 보도록 그대로 둔다
    {
        DWORD pids[2];
        if (GetConsoleProcessList(pids, 2) == 1) FreeConsole();
    }
#endif

    std::string buildProject, buildReason;
    bool forceBrowser = false;
    for (int i = 1; i < argc; ++i)
        if (SDL_strcmp(argv[i], "--project-browser") == 0) forceBrowser = true;
    const bool hasProject = !forceBrowser && ce::Project::Locate(argc, argv);
    if (hasProject && !ce::Project::IsPackaged() && ce::Project::HasCodeModule() &&
        ce::Project::CompiledProjectName() != ce::Project::ProjectName()) {
        // C++ 프로젝트를 엔진 에디터로 열었다 → 프로젝트 전용 에디터로 넘긴다
        const std::string& file = ce::Project::ProjectFile();
        std::string reason;
        if (!PT::NeedsBuild(file, PT::RunningConfig(), &reason)) {
            std::vector<std::string> args = { PT::ProjectEditorExe(file, PT::RunningConfig()) };
            for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
            bool hasFileArg = false;
            for (const std::string& a : args) hasFileArg = hasFileArg || a == file || a.find(".ceproject") != std::string::npos;
            if (!hasFileArg) args.push_back(file);
            PT::AddRecentProject(file);
            if (PT::LaunchDetached(args)) return SDL_APP_SUCCESS;
        }
        buildProject = file;
        buildReason = reason.empty() ? std::string("프로젝트 에디터 실행 실패 — 다시 빌드") : reason;
    }

    auto* holder = new AppHolder();
    *appstate = holder;
    if (hasProject && buildProject.empty()) {
        PT::AddRecentProject(ce::Project::ProjectFile());
        holder->editor = new EditorApp();
        return holder->editor->Init(argc, argv) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
    }
    holder->browser = new ProjectBrowserApp();
    return holder->browser->Init(argc, argv, buildProject, buildReason) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
    auto* h = static_cast<AppHolder*>(appstate);
    if (h->editor) return h->editor->HandleEvent(*event);
    return h->browser->HandleEvent(*event);
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
    auto* h = static_cast<AppHolder*>(appstate);
    if (h->editor) return h->editor->Tick();
    return h->browser->Tick();
}

void SDL_AppQuit(void* appstate, SDL_AppResult)
{
    auto* h = static_cast<AppHolder*>(appstate);
    if (!h) return;
    if (h->editor) {
        h->editor->Shutdown();
        delete h->editor;
    }
    if (h->browser) {
        h->browser->Shutdown();
        delete h->browser;
    }
    delete h;
}
