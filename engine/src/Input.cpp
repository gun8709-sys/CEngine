#include "ce/Input.h"
#include <cstring>

namespace ce::Input {

namespace {
bool  g_enabled = true;
bool  g_pressed[SDL_SCANCODE_COUNT] = {};
float g_dx = 0.0f, g_dy = 0.0f;

// 터치 상태
SDL_FingerID g_moveFinger = 0, g_lookFinger = 0;
bool  g_moveActive = false, g_lookActive = false;
float g_moveStartX = 0, g_moveStartY = 0, g_moveX = 0, g_moveY = 0;
float g_lookDownX = 0, g_lookDownY = 0;
Uint64 g_lookDownTime = 0;
constexpr float kStickRadius = 0.12f;   // 화면 비율
constexpr float kLookScale = 1200.0f;   // 정규화 이동량 → 마우스 픽셀 상당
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
    if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which != SDL_TOUCH_MOUSEID) {
        g_dx += e.motion.xrel;
        g_dy += e.motion.yrel;
    }
    if (e.type == SDL_EVENT_FINGER_DOWN) {
        if (e.tfinger.x < 0.5f && !g_moveActive) {
            g_moveActive = true;
            g_moveFinger = e.tfinger.fingerID;
            g_moveStartX = e.tfinger.x;
            g_moveStartY = e.tfinger.y;
            g_moveX = g_moveY = 0;
        } else if (e.tfinger.x >= 0.5f && !g_lookActive) {
            g_lookActive = true;
            g_lookFinger = e.tfinger.fingerID;
            g_lookDownX = e.tfinger.x;
            g_lookDownY = e.tfinger.y;
            g_lookDownTime = SDL_GetTicks();
        }
    } else if (e.type == SDL_EVENT_FINGER_MOTION) {
        if (g_moveActive && e.tfinger.fingerID == g_moveFinger) {
            float x = (e.tfinger.x - g_moveStartX) / kStickRadius, y = (e.tfinger.y - g_moveStartY) / kStickRadius;
            const float l = SDL_sqrtf(x * x + y * y);
            if (l > 1.0f) { x /= l; y /= l; }
            g_moveX = x;
            g_moveY = -y;
        } else if (g_lookActive && e.tfinger.fingerID == g_lookFinger) {
            g_dx += e.tfinger.dx * kLookScale;
            g_dy += e.tfinger.dy * kLookScale;
        }
    } else if (e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED) {
        if (g_moveActive && e.tfinger.fingerID == g_moveFinger) {
            g_moveActive = false;
            g_moveX = g_moveY = 0;
        } else if (g_lookActive && e.tfinger.fingerID == g_lookFinger) {
            g_lookActive = false;
            const float mx = e.tfinger.x - g_lookDownX, my = e.tfinger.y - g_lookDownY;
            if (SDL_GetTicks() - g_lookDownTime < 250 && mx * mx + my * my < 0.0004f) g_pressed[SDL_SCANCODE_SPACE] = true; // 탭 = 점프
        }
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
float MoveX() { return g_enabled ? g_moveX : 0.0f; }
float MoveY() { return g_enabled ? g_moveY : 0.0f; }

} // namespace ce::Input
