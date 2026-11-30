// CustomEngine Editor 진입점. SDL3 메인 콜백 방식(샌드박스와 동일 구조).
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "EditorApp.h"

using ce::editor::EditorApp;

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    auto* app = new EditorApp();
    *appstate = app;
    return app->Init(argc, argv) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
    return static_cast<EditorApp*>(appstate)->HandleEvent(*event);
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
    return static_cast<EditorApp*>(appstate)->Tick();
}

void SDL_AppQuit(void* appstate, SDL_AppResult)
{
    auto* app = static_cast<EditorApp*>(appstate);
    if (!app) return;
    app->Shutdown();
    delete app;
}
