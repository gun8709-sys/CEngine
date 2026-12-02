#include "ce/Input.h"
#include "ce/InputSim.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ce {

namespace {
// ── 실제 장치 (ProcessEvent) ──
bool  g_enabled = true;
bool  g_pressed[SDL_SCANCODE_COUNT] = {};
uint32_t g_mouseDown = 0, g_mousePressed = 0; // 1 << (button-1)
float g_dx = 0.0f, g_dy = 0.0f, g_wheel = 0.0f;
SDL_Gamepad* g_pad = nullptr;
uint32_t g_padPressed = 0; // 실제·가상 패드 공통 눌림 순간

// 터치 상태 (실제·가상 손가락 공통)
std::vector<Input::Touch> g_touches;
SDL_FingerID g_moveFinger = 0, g_lookFinger = 0;
bool  g_moveActive = false, g_lookActive = false;
float g_moveStartX = 0, g_moveStartY = 0, g_moveX = 0, g_moveY = 0;
float g_lookDownX = 0, g_lookDownY = 0;
Uint64 g_lookDownTime = 0;
constexpr float kStickRadius = 0.12f;   // 화면 비율
constexpr float kLookScale = 1200.0f;   // 정규화 이동량 → 마우스 픽셀 상당
constexpr float kStickDeadZone = 0.2f;

// ── 가상 장치 (InputSim) ──
struct Sim
{
    bool     keys[SDL_SCANCODE_COUNT] = {};
    uint32_t mouse = 0;
    float    dx = 0, dy = 0, wheel = 0;
    bool     pointer = false;
    float    px = 0, py = 0;
    bool     pad = false;
    uint32_t padButtons = 0;
    float    padAxes[SDL_GAMEPAD_AXIS_COUNT] = {};
    std::vector<SDL_FingerID> fingers;
    uint64_t frame = 0;
    struct Job
    {
        Uint64   at;
        uint64_t minFrame;
        uint64_t seq;
        std::function<void()> fn;
    };
    std::vector<Job> jobs;
    uint64_t seq = 0;
};
Sim& S()
{
    static Sim s;
    return s;
}

uint32_t MouseBit(int button) { return button >= 1 && button <= 32 ? 1u << (button - 1) : 0u; }

// sim = 가상 손가락 (시점 이동량을 Enabled 와 상관없는 가상 쪽에 더한다)
void HandleTouch(const SDL_Event& e, bool sim = false)
{
    if (e.type == SDL_EVENT_FINGER_DOWN) {
        g_touches.push_back({ e.tfinger.fingerID, e.tfinger.x, e.tfinger.y });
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
        for (Input::Touch& t : g_touches)
            if (t.id == e.tfinger.fingerID) { t.x = e.tfinger.x; t.y = e.tfinger.y; }
        if (g_moveActive && e.tfinger.fingerID == g_moveFinger) {
            float x = (e.tfinger.x - g_moveStartX) / kStickRadius, y = (e.tfinger.y - g_moveStartY) / kStickRadius;
            const float l = SDL_sqrtf(x * x + y * y);
            if (l > 1.0f) { x /= l; y /= l; }
            g_moveX = x;
            g_moveY = -y;
        } else if (g_lookActive && e.tfinger.fingerID == g_lookFinger) {
            (sim ? S().dx : g_dx) += e.tfinger.dx * kLookScale;
            (sim ? S().dy : g_dy) += e.tfinger.dy * kLookScale;
        }
    } else if (e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED) {
        std::erase_if(g_touches, [&](const Input::Touch& t) { return t.id == e.tfinger.fingerID; });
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

float DeadZone(float v)
{
    const float a = std::fabs(v);
    if (a < kStickDeadZone) return 0.0f;
    return std::copysign((a - kStickDeadZone) / (1.0f - kStickDeadZone), v);
}

void OpenFirstPad()
{
    if (g_pad) return;
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    if (ids && n > 0) g_pad = SDL_OpenGamepad(ids[0]);
    SDL_free(ids);
}
} // namespace

namespace Input {

void SetEnabled(bool enabled)
{
    g_enabled = enabled;
    if (!enabled) {
        // 실제 장치 쪽 눌림·이동량만 비운다 (가상 입력은 유지)
        std::memset(g_pressed, 0, sizeof(g_pressed));
        g_mouseDown = g_mousePressed = 0;
        g_dx = g_dy = g_wheel = 0.0f;
    }
}

bool IsEnabled() { return g_enabled; }

void ProcessEvent(const SDL_Event& e)
{
    // 게임패드 연결은 Enabled 와 상관없이 따라간다 (PIE 에서 마우스를 놓아도 패드는 열린 채)
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
        OpenFirstPad();
        return;
    }
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
        if (g_pad && SDL_GetGamepadID(g_pad) == e.gdevice.which) {
            SDL_CloseGamepad(g_pad);
            g_pad = nullptr;
            OpenFirstPad();
        }
        return;
    }
    if (!g_enabled) return;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
        if (!e.key.repeat && e.key.scancode < SDL_SCANCODE_COUNT) g_pressed[e.key.scancode] = true;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (e.motion.which != SDL_TOUCH_MOUSEID) {
            g_dx += e.motion.xrel;
            g_dy += e.motion.yrel;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e.button.which != SDL_TOUCH_MOUSEID) {
            g_mouseDown |= MouseBit(e.button.button);
            g_mousePressed |= MouseBit(e.button.button);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.which != SDL_TOUCH_MOUSEID) g_mouseDown &= ~MouseBit(e.button.button);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        g_wheel += e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (g_pad && SDL_GetGamepadID(g_pad) == e.gbutton.which && e.gbutton.button < 32) g_padPressed |= 1u << e.gbutton.button;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        g_mouseDown = 0;
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        HandleTouch(e);
        break;
    default: break;
    }
}

void EndFrame()
{
    std::memset(g_pressed, 0, sizeof(g_pressed));
    g_mousePressed = 0;
    g_padPressed = 0;
    g_dx = g_dy = g_wheel = 0.0f;
    Sim& s = S();
    s.dx = s.dy = s.wheel = 0.0f;
    ++s.frame;
    InputSim::detail::Update();
}

bool KeyDown(SDL_Scancode key)
{
    if (key < 0 || key >= SDL_SCANCODE_COUNT) return false;
    if (S().keys[key]) return true;
    if (!g_enabled) return false;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    return keys && keys[key];
}

bool KeyPressed(SDL_Scancode key) { return key >= 0 && key < SDL_SCANCODE_COUNT && g_pressed[key]; }

bool MouseButtonDown(int button)
{
    const uint32_t bit = MouseBit(button);
    return (S().mouse & bit) != 0 || (g_enabled && (g_mouseDown & bit) != 0);
}
bool  MouseButtonPressed(int button) { return (g_mousePressed & MouseBit(button)) != 0; }
float MouseDeltaX() { return (g_enabled ? g_dx : 0.0f) + S().dx; }
float MouseDeltaY() { return (g_enabled ? g_dy : 0.0f) + S().dy; }
float MouseWheel() { return (g_enabled ? g_wheel : 0.0f) + S().wheel; }

bool PadConnected() { return g_pad != nullptr || S().pad; }

bool PadButtonDown(SDL_GamepadButton b)
{
    if (b < 0 || b >= SDL_GAMEPAD_BUTTON_COUNT) return false;
    if (S().pad && (S().padButtons & (1u << b))) return true;
    return g_enabled && g_pad && SDL_GetGamepadButton(g_pad, b);
}
bool PadButtonPressed(SDL_GamepadButton b) { return b >= 0 && b < 32 && (g_padPressed & (1u << b)) != 0; }

float PadAxis(SDL_GamepadAxis a)
{
    if (a < 0 || a >= SDL_GAMEPAD_AXIS_COUNT) return 0.0f;
    const bool trigger = a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    float v = 0.0f;
    if (g_enabled && g_pad) v = static_cast<float>(SDL_GetGamepadAxis(g_pad, a)) / 32767.0f;
    if (S().pad && S().padAxes[a] != 0.0f) v = S().padAxes[a]; // 가상 축이 움직이면 그것을 쓴다
    v = std::clamp(v, trigger ? 0.0f : -1.0f, 1.0f);
    return trigger ? v : DeadZone(v);
}

const std::vector<Touch>& Touches() { return g_touches; }

float MoveX() { return std::clamp(g_moveX + PadAxis(SDL_GAMEPAD_AXIS_LEFTX), -1.0f, 1.0f); }
float MoveY() { return std::clamp(g_moveY - PadAxis(SDL_GAMEPAD_AXIS_LEFTY), -1.0f, 1.0f); }
float LookX() { return PadAxis(SDL_GAMEPAD_AXIS_RIGHTX); }
float LookY() { return PadAxis(SDL_GAMEPAD_AXIS_RIGHTY); }
bool  JumpPressed() { return KeyPressed(SDL_SCANCODE_SPACE) || PadButtonPressed(SDL_GAMEPAD_BUTTON_SOUTH); }
bool  JumpDown() { return KeyDown(SDL_SCANCODE_SPACE) || PadButtonDown(SDL_GAMEPAD_BUTTON_SOUTH); }

} // namespace Input

// ─── 가상 입력 ───────────────────────────────────────────────────────────────
namespace InputSim {

void Key(SDL_Scancode key, bool down)
{
    if (key <= SDL_SCANCODE_UNKNOWN || key >= SDL_SCANCODE_COUNT) return;
    Sim& s = S();
    if (down && !s.keys[key]) g_pressed[key] = true;
    s.keys[key] = down;
}

void MouseButton(int button, bool down)
{
    const uint32_t bit = MouseBit(button);
    if (!bit) return;
    Sim& s = S();
    if (down && !(s.mouse & bit)) g_mousePressed |= bit;
    s.mouse = down ? (s.mouse | bit) : (s.mouse & ~bit);
}

void MouseMove(float dx, float dy)
{
    S().dx += dx;
    S().dy += dy;
}

void MouseWheel(float dy) { S().wheel += dy; }

void SetPointer(bool active, float x, float y)
{
    Sim& s = S();
    s.pointer = active;
    s.px = x;
    s.py = y;
}

bool GetPointer(float& x, float& y, bool& leftDown)
{
    const Sim& s = S();
    if (!s.pointer) return false;
    x = s.px;
    y = s.py;
    leftDown = (s.mouse & MouseBit(SDL_BUTTON_LEFT)) != 0;
    return true;
}

void Touch(SDL_FingerID id, SDL_EventType phase, float x, float y)
{
    Sim& s = S();
    SDL_Event e{};
    e.type = phase;
    e.tfinger.fingerID = id;
    e.tfinger.x = std::clamp(x, 0.0f, 1.0f);
    e.tfinger.y = std::clamp(y, 0.0f, 1.0f);
    e.tfinger.pressure = phase == SDL_EVENT_FINGER_UP ? 0.0f : 1.0f;
    for (const Input::Touch& t : g_touches)
        if (t.id == id) {
            e.tfinger.dx = e.tfinger.x - t.x;
            e.tfinger.dy = e.tfinger.y - t.y;
        }
    const bool known = std::find(s.fingers.begin(), s.fingers.end(), id) != s.fingers.end();
    if (phase == SDL_EVENT_FINGER_DOWN) {
        if (known) return;
        s.fingers.push_back(id);
    } else {
        if (!known) return;
        if (phase == SDL_EVENT_FINGER_UP || phase == SDL_EVENT_FINGER_CANCELED) std::erase(s.fingers, id);
    }
    HandleTouch(e, true); // Enabled 와 상관없이
}

void PadConnect(bool connected)
{
    Sim& s = S();
    s.pad = connected;
    if (!connected) {
        s.padButtons = 0;
        std::fill(std::begin(s.padAxes), std::end(s.padAxes), 0.0f);
    }
}

void PadButton(SDL_GamepadButton b, bool down)
{
    if (b < 0 || b >= SDL_GAMEPAD_BUTTON_COUNT) return;
    Sim& s = S();
    s.pad = true;
    const uint32_t bit = 1u << b;
    if (down && !(s.padButtons & bit)) g_padPressed |= bit;
    s.padButtons = down ? (s.padButtons | bit) : (s.padButtons & ~bit);
}

void PadAxis(SDL_GamepadAxis a, float value)
{
    if (a < 0 || a >= SDL_GAMEPAD_AXIS_COUNT) return;
    S().pad = true;
    S().padAxes[a] = std::clamp(value, -1.0f, 1.0f);
}

void ReleaseAll()
{
    Sim& s = S();
    std::fill(std::begin(s.keys), std::end(s.keys), false);
    s.mouse = 0;
    s.dx = s.dy = s.wheel = 0.0f;
    s.pointer = false;
    const std::vector<SDL_FingerID> fingers = s.fingers;
    for (SDL_FingerID id : fingers) {
        float x = 0, y = 0;
        for (const Input::Touch& t : g_touches)
            if (t.id == id) { x = t.x; y = t.y; }
        Touch(id, SDL_EVENT_FINGER_UP, x, y);
    }
    PadConnect(false);
}

void Schedule(uint32_t atMs, std::function<void()> fn, int minFrames)
{
    Sim& s = S();
    s.jobs.push_back({ SDL_GetTicks() + atMs, s.frame + static_cast<uint64_t>(std::max(0, minFrames)), s.seq++, std::move(fn) });
}

size_t PendingCount() { return S().jobs.size(); }
void   CancelAll() { S().jobs.clear(); }

namespace detail {
void Update()
{
    Sim& s = S();
    if (s.jobs.empty()) return;
    const Uint64 now = SDL_GetTicks();
    // 실행할 것을 예약 순서대로 꺼낸다 (fn 이 새로 Schedule 해도 안전하게)
    std::vector<Sim::Job> due;
    for (auto it = s.jobs.begin(); it != s.jobs.end();) {
        if (it->at <= now && it->minFrame <= s.frame) {
            due.push_back(std::move(*it));
            it = s.jobs.erase(it);
        } else {
            ++it;
        }
    }
    std::sort(due.begin(), due.end(), [](const Sim::Job& a, const Sim::Job& b) { return a.at != b.at ? a.at < b.at : a.seq < b.seq; });
    for (Sim::Job& j : due) j.fn();
}
} // namespace detail

SDL_Scancode ScancodeFromName(const std::string& name)
{
    if (name.empty()) return SDL_SCANCODE_UNKNOWN;
    SDL_Scancode sc = SDL_GetScancodeFromName(name.c_str());
    if (sc != SDL_SCANCODE_UNKNOWN) return sc;
    // 자주 쓰는 별칭
    static const struct { const char* alias; SDL_Scancode sc; } kAliases[] = {
        { "shift", SDL_SCANCODE_LSHIFT }, { "lshift", SDL_SCANCODE_LSHIFT }, { "rshift", SDL_SCANCODE_RSHIFT },
        { "ctrl", SDL_SCANCODE_LCTRL },   { "lctrl", SDL_SCANCODE_LCTRL },   { "rctrl", SDL_SCANCODE_RCTRL },
        { "alt", SDL_SCANCODE_LALT },     { "lalt", SDL_SCANCODE_LALT },     { "ralt", SDL_SCANCODE_RALT },
        { "enter", SDL_SCANCODE_RETURN }, { "esc", SDL_SCANCODE_ESCAPE },    { "del", SDL_SCANCODE_DELETE },
        { "up", SDL_SCANCODE_UP },        { "down", SDL_SCANCODE_DOWN },     { "left", SDL_SCANCODE_LEFT },
        { "right", SDL_SCANCODE_RIGHT },  { "backquote", SDL_SCANCODE_GRAVE }, { "tilde", SDL_SCANCODE_GRAVE },
    };
    for (const auto& a : kAliases)
        if (SDL_strcasecmp(a.alias, name.c_str()) == 0) return a.sc;
    if (name.size() > 3 && SDL_strncasecmp(name.c_str(), "sc:", 3) == 0) { // "sc:44" = 스캔코드 번호
        const int n = SDL_atoi(name.c_str() + 3);
        if (n > 0 && n < SDL_SCANCODE_COUNT) return static_cast<SDL_Scancode>(n);
    }
    return SDL_SCANCODE_UNKNOWN;
}

int MouseButtonFromName(const std::string& name)
{
    static const struct { const char* n; int b; } k[] = {
        { "left", SDL_BUTTON_LEFT }, { "middle", SDL_BUTTON_MIDDLE }, { "right", SDL_BUTTON_RIGHT }, { "x1", SDL_BUTTON_X1 }, { "x2", SDL_BUTTON_X2 },
    };
    if (name.empty()) return SDL_BUTTON_LEFT;
    for (const auto& e : k)
        if (SDL_strcasecmp(e.n, name.c_str()) == 0) return e.b;
    return -1;
}

SDL_GamepadButton PadButtonFromName(const std::string& name)
{
    static const struct { const char* n; SDL_GamepadButton b; } k[] = {
        { "south", SDL_GAMEPAD_BUTTON_SOUTH }, { "east", SDL_GAMEPAD_BUTTON_EAST }, { "west", SDL_GAMEPAD_BUTTON_WEST }, { "north", SDL_GAMEPAD_BUTTON_NORTH },
        { "a", SDL_GAMEPAD_BUTTON_SOUTH }, { "b", SDL_GAMEPAD_BUTTON_EAST }, { "x", SDL_GAMEPAD_BUTTON_WEST }, { "y", SDL_GAMEPAD_BUTTON_NORTH },
        { "cross", SDL_GAMEPAD_BUTTON_SOUTH }, { "circle", SDL_GAMEPAD_BUTTON_EAST }, { "square", SDL_GAMEPAD_BUTTON_WEST },
        { "triangle", SDL_GAMEPAD_BUTTON_NORTH }, { "lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER }, { "rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER },
        { "l3", SDL_GAMEPAD_BUTTON_LEFT_STICK }, { "r3", SDL_GAMEPAD_BUTTON_RIGHT_STICK },
    };
    for (const auto& e : k)
        if (SDL_strcasecmp(e.n, name.c_str()) == 0) return e.b;
    // SDL 이름 (south, dpup, leftshoulder ...)
    const SDL_GamepadButton b = SDL_GetGamepadButtonFromString(name.c_str());
    return b;
}

SDL_GamepadAxis PadAxisFromName(const std::string& name)
{
    static const struct { const char* n; SDL_GamepadAxis a; } k[] = { { "lt", SDL_GAMEPAD_AXIS_LEFT_TRIGGER }, { "rt", SDL_GAMEPAD_AXIS_RIGHT_TRIGGER } };
    for (const auto& e : k)
        if (SDL_strcasecmp(e.n, name.c_str()) == 0) return e.a;
    return SDL_GetGamepadAxisFromString(name.c_str());
}

State GetState()
{
    const Sim& s = S();
    State st;
    for (int i = 0; i < SDL_SCANCODE_COUNT; ++i)
        if (s.keys[i]) st.keys.push_back(static_cast<SDL_Scancode>(i));
    st.mouseButtons = s.mouse;
    st.pointerActive = s.pointer;
    st.pointerX = s.px;
    st.pointerY = s.py;
    st.padConnected = s.pad;
    st.padButtons = s.padButtons;
    std::copy(std::begin(s.padAxes), std::end(s.padAxes), st.padAxes);
    st.touches = s.fingers;
    st.frame = s.frame;
    return st;
}

} // namespace InputSim
} // namespace ce
