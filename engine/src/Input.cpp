#include "ce/Input.h"
#include <cstring>

namespace ce::Input {

namespace {
bool  g_enabled = true;
bool  g_pressed[SDL_SCANCODE_COUNT] = {};
float g_dx = 0.0f, g_dy = 0.0f;
} // namespace

void SetEnabled(bool enabled)
{
    g_enabled = enabled;
    if (!enabled) EndFrame();
}

bool IsEnabled() { return g_enabled; }

void ProcessEvent(const SDL_Event& e)
{
    if (!g_enabled) return;
    if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode < SDL_SCANCODE_COUNT) g_pressed[e.key.scancode] = true;
    if (e.type == SDL_EVENT_MOUSE_MOTION) {
        g_dx += e.motion.xrel;
        g_dy += e.motion.yrel;
    }
}

void EndFrame()
{
    std::memset(g_pressed, 0, sizeof(g_pressed));
    g_dx = g_dy = 0.0f;
}

bool KeyDown(SDL_Scancode key)
{
    if (!g_enabled) return false;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys && keys[key];
}

bool  KeyPressed(SDL_Scancode key) { return g_enabled && key < SDL_SCANCODE_COUNT && g_pressed[key]; }
float MouseDeltaX() { return g_enabled ? g_dx : 0.0f; }
float MouseDeltaY() { return g_enabled ? g_dy : 0.0f; }

} // namespace ce::Input
