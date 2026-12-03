// CustomEngine 독립 실행 게임 진입점. 에디터 없이 씬만 띄운다 (SDL3 메인 콜백 방식).
//   ce_game.exe           : 일반 창 게임 (씬을 읽어 플레이)
//   공통: --scene <경로.scene> (에디터가 Standalone/PIP/트레이 실행 시 현재 씬을 임시 저장해 넘긴다)
//   ce_game.exe --pip     : 테두리 없는 투명 오버레이 창에 녹색 큐브만 (PIP 모드)
//   ce_game.exe --tray    : 트레이 아이콘으로 상주, Ctrl+좌+우 클릭 드래그 후 떼면 그 지점에 PIP
//   프로젝트별 전용 실행 파일(cmake/ProjectGame.cmake 의 ce_add_project_game)은 CE_GAME_FIXED_MODE 로 시작 모드가 고정돼 인자 없이 그 앱을 띄운다.
//                           --pip·--tray 인자는 그대로 받는다 (고정 모드와 같은 뜻이면 무해). 나머지 개발 인자(--mcp-port)도 같다
//   PIP 옵션: --lock-size (크기 잠금), --pip-buttons min,close|min|close|none (창 버튼), --pip-buttons-left (버튼 왼쪽 위)
//   개발 빌드(Debug·Development)만: 게임 MCP 127.0.0.1:8766 (--mcp-port N, --no-mcp) — docs/DEV_TOOLS.md
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <string>

#include "GameApp.h"
#include "GameDevServer.h"
#ifdef _WIN32
#include "PipApp.h"
#include "TrayApp.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cwchar>
#endif
#include "ce/CrashReporter.h"
#include "ce/Log.h"
#include "ce/Project.h"

using namespace ce::game;

// 전용 실행 파일의 고정 시작 모드: 0 = 없음(인자로 고른다), 1 = pip, 2 = tray
#ifndef CE_GAME_FIXED_MODE
#define CE_GAME_FIXED_MODE 0
#endif

namespace {
#ifdef _WIN32
// 에디터(실행 중지 버튼)가 보내는 정상 종료 요청. 이름 있는 이벤트 "Local\CE_GameQuit_<pid>" 가 켜지면
// 사용자 이벤트로 메인 루프를 깨워 SDL_APP_SUCCESS 로 끝낸다 → Shutdown 이 돌아 트레이 아이콘 제거·녹화 마무리.
// (강제 종료 TerminateProcess 는 Shutdown 을 건너뛴다. 에디터는 2초 안에 안 끝날 때만 강제 종료)
HANDLE      g_quitSignal = nullptr;
HANDLE      g_quitStop = nullptr;
SDL_Thread* g_quitThread = nullptr;
Uint32      g_quitEvent = 0;

int SDLCALL QuitWatch(void*)
{
    HANDLE handles[2] = { g_quitSignal, g_quitStop };
    if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0) {
        SDL_Event ev{};
        ev.type = g_quitEvent;
        SDL_PushEvent(&ev);
    }
    return 0;
}

void CloseQuitHandles()
{
    if (g_quitSignal) CloseHandle(g_quitSignal);
    if (g_quitStop) CloseHandle(g_quitStop);
    g_quitSignal = g_quitStop = nullptr;
}

void StartQuitWatch()
{
    wchar_t name[64];
    swprintf(name, 64, L"Local\\CE_GameQuit_%lu", static_cast<unsigned long>(GetCurrentProcessId()));
    g_quitSignal = CreateEventW(nullptr, TRUE, FALSE, name); // 에디터가 먼저 만들었으면 같은 이벤트가 열린다
    g_quitStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_quitEvent = SDL_RegisterEvents(1);
    if (!g_quitSignal || !g_quitStop || !g_quitEvent) {
        CloseQuitHandles();
        return;
    }
    g_quitThread = SDL_CreateThread(QuitWatch, "QuitWatch", nullptr);
    if (!g_quitThread) CloseQuitHandles();
}

void StopQuitWatch()
{
    if (g_quitThread) {
        SetEvent(g_quitStop);
        SDL_WaitThread(g_quitThread, nullptr);
        g_quitThread = nullptr;
    }
    CloseQuitHandles();
}
#endif
} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    bool pip = CE_GAME_FIXED_MODE == 1, tray = CE_GAME_FIXED_MODE == 2;
    for (int i = 1; i < argc; ++i)
        if (SDL_strcmp(argv[i], "--pip") == 0) pip = true;
        else if (SDL_strcmp(argv[i], "--tray") == 0) tray = true;

    // 창 모드(WIN32) 실행 파일이라 콘솔이 없으므로 실행 파일 옆 <모드>.log 에 남긴다 (이전 실행은 Saved/Logs)
    const char* appName = tray ? "tray" : pip ? "pip" : "game";
    ce::LogOptions lo;
    lo.appName = appName;
    ce::Project::Locate(argc, argv); // 패키지 game.json / --project <파일> / 프로젝트 빌드 기본값
    const std::string saved = ce::Project::SavedDir();
    lo.savedDir = saved.c_str(); // 개발 실행이면 <프로젝트>/Saved/Logs, 패키지면 실행 파일 옆
    ce::ParseLogArgs(argc, argv, lo);
    ce::InitLog(lo);
    ce::Crash::Install(appName);
    ce::Crash::SetContext("mode", appName);
#ifdef _WIN32
    IApp* app = tray ? static_cast<IApp*>(new TrayApp())
              : pip  ? static_cast<IApp*>(new PipApp())
                     : static_cast<IApp*>(new GameApp());
#else
    // PIP·트레이 모드는 Windows 전용 (레이어드 창·전역 입력 훅)
    IApp* app = new GameApp();
#endif
    *appstate = app;
    if (!app->Init(argc, argv)) return SDL_APP_FAILURE;
#ifndef CE_SHIPPING // 출시판에는 시험용 크래시 인자가 없다
    // 크래시 보고 시험: --crash-test <access|divzero|abort|terminate|purecall|stack|invalidparam|throw>
    for (int i = 1; i + 1 < argc; ++i)
        if (SDL_strcmp(argv[i], "--crash-test") == 0 && !ce::Crash::TriggerTestCrash(argv[i + 1]))
            CE_LOGW(Game, "모르는 --crash-test 종류: %s", argv[i + 1]);
#endif
#ifdef _WIN32
    StartQuitWatch();
#endif
    // 개발 빌드만: 게임 MCP 서버 (입력 재현·상태·캡처, docs/DEV_TOOLS.md). Shipping 빌드에서는 빈 함수
    DevServer::Start(argc, argv, *app, appName);
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
#ifdef _WIN32
    if (g_quitEvent && event->type == g_quitEvent) {
        CE_LOGI(Game, "에디터의 종료 요청을 받아 정상 종료합니다");
        return SDL_APP_SUCCESS;
    }
#endif
    return static_cast<IApp*>(appstate)->HandleEvent(*event);
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
    DevServer::Poll(); // Tick 전에: MCP 로 넣은 입력을 이번 프레임에 바로 읽는다
    if (DevServer::QuitRequested()) {
        CE_LOGI(Game, "MCP game_quit 요청으로 정상 종료합니다");
        return SDL_APP_SUCCESS;
    }
    return static_cast<IApp*>(appstate)->Tick();
}

void SDL_AppQuit(void* appstate, SDL_AppResult)
{
    DevServer::Stop();
#ifdef _WIN32
    StopQuitWatch();
#endif
    auto* app = static_cast<IApp*>(appstate);
    if (app) {
        app->Shutdown();
        delete app;
    }
    ce::Crash::Uninstall();
    ce::ShutdownLog();
}
