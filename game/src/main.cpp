// CustomEngine 독립 실행 게임 진입점. 에디터 없이 씬만 띄운다 (SDL3 메인 콜백 방식).
//   ce_game.exe           : 일반 창 게임 (씬을 읽어 플레이)
//   공통: --scene <경로.scene> (에디터가 Standalone/PIP/트레이 실행 시 현재 씬을 임시 저장해 넘긴다)
//   ce_game.exe --pip     : 테두리 없는 투명 오버레이 창에 녹색 큐브만 (PIP 모드)
//   ce_game.exe --tray    : 트레이 아이콘으로 상주, Ctrl+좌+우 클릭 드래그 후 떼면 그 지점에 PIP
//   PIP 옵션: --lock-size (크기 잠금), --pip-buttons min,close|min|close|none (창 버튼), --pip-buttons-left (버튼 왼쪽 위)
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <string>

#include "GameApp.h"
#ifdef _WIN32
#include "PipApp.h"
#include "TrayApp.h"
#endif
#include "ce/Log.h"

using namespace ce::game;

namespace {
// 창 모드(WIN32) 실행 파일이라 콘솔이 없으므로 실행 파일 옆 로그 파일에도 남긴다
SDL_IOStream*         g_logFile = nullptr;
SDL_LogOutputFunction g_defaultLog = nullptr;
void*                 g_defaultLogData = nullptr;

void SDLCALL FileLog(void*, int category, SDL_LogPriority priority, const char* message)
{
    if (g_defaultLog) g_defaultLog(g_defaultLogData, category, priority, message);
    if (g_logFile) SDL_IOprintf(g_logFile, "%s\n", message);
}

void OpenLogFile(const char* name)
{
    const char* base = SDL_GetBasePath();
    if (!base) return;
    g_logFile = SDL_IOFromFile((std::string(base) + name).c_str(), "w");
    SDL_GetLogOutputFunction(&g_defaultLog, &g_defaultLogData);
    SDL_SetLogOutputFunction(FileLog, nullptr);
}

void CloseLogFile()
{
    if (!g_logFile) return;
    SDL_SetLogOutputFunction(g_defaultLog, g_defaultLogData);
    SDL_CloseIO(g_logFile);
    g_logFile = nullptr;
}
} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    bool pip = false, tray = false;
    for (int i = 1; i < argc; ++i)
        if (SDL_strcmp(argv[i], "--pip") == 0) pip = true;
        else if (SDL_strcmp(argv[i], "--tray") == 0) tray = true;

    ce::InitLog(false);
    OpenLogFile(tray ? "tray.log" : pip ? "pip.log" : "game.log");
#ifdef _WIN32
    IApp* app = tray ? static_cast<IApp*>(new TrayApp())
              : pip  ? static_cast<IApp*>(new PipApp())
                     : static_cast<IApp*>(new GameApp());
#else
    // PIP·트레이 모드는 Windows 전용 (레이어드 창·전역 입력 훅)
    IApp* app = new GameApp();
#endif
    *appstate = app;
    return app->Init(argc, argv) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
    return static_cast<IApp*>(appstate)->HandleEvent(*event);
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
    return static_cast<IApp*>(appstate)->Tick();
}

void SDL_AppQuit(void* appstate, SDL_AppResult)
{
    auto* app = static_cast<IApp*>(appstate);
    if (app) {
        app->Shutdown();
        delete app;
    }
    CloseLogFile();
}
