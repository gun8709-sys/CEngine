#include "ce/dev/InputTools.h"

#include "ce/Input.h"
#include "ce/InputSim.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ce::dev::InputTools {

namespace {

// ── 인자 읽기 (없거나 형식이 다르면 기본값) ──
float Num(const json& a, const char* k, float def)
{
    auto it = a.find(k);
    return it != a.end() && it->is_number() ? it->get<float>() : def;
}
bool Has(const json& a, const char* k)
{
    auto it = a.find(k);
    return it != a.end() && it->is_number();
}
std::string Str(const json& a, const char* k, const std::string& def = std::string())
{
    auto it = a.find(k);
    return it != a.end() && it->is_string() ? it->get<std::string>() : def;
}
bool Bool(const json& a, const char* k, bool def)
{
    auto it = a.find(k);
    return it != a.end() && it->is_boolean() ? it->get<bool>() : def;
}
uint32_t Ms(const json& a, const char* k, float def) { return static_cast<uint32_t>(std::clamp(Num(a, k, def), 0.0f, 600000.0f)); }
[[noreturn]] void Bad(const std::string& m) { throw std::runtime_error(m); }

// 게임 쪽: atMs 뒤 실행 (0 이면 바로)
void GameAt(uint32_t atMs, std::function<void()> fn)
{
    if (atMs == 0) fn();
    else InputSim::Schedule(atMs, std::move(fn));
}

// down → hold 뒤 up. 최소 1 게임 프레임은 눌린 채 (Tick 이 눌림 순간을 읽도록)
void GameTap(uint32_t atMs, uint32_t holdMs, const std::function<void(bool)>& press)
{
    GameAt(atMs, [holdMs, press] {
        press(true);
        InputSim::Schedule(holdMs, [press] { press(false); }, 1);
    });
}

const char* KeyName(SDL_Scancode sc) { return SDL_GetScancodeName(sc); }

} // namespace

json Pending() { return json{ { "pendingGame", InputSim::PendingCount() } }; }

json Key(const json& a)
{
    const std::string name = Str(a, "key");
    const SDL_Scancode sc = InputSim::ScancodeFromName(name);
    if (sc == SDL_SCANCODE_UNKNOWN) Bad("알 수 없는 키: '" + name + "' (SDL 키 이름 예: W, Space, Left Shift, Up, F1, sc:44)");
    const std::string action = Str(a, "action", "tap");
    const uint32_t at = Ms(a, "atMs", 0), hold = Ms(a, "holdMs", 50);
    auto press = [sc](bool d) { InputSim::Key(sc, d); };
    if (action == "tap") GameTap(at, hold, press);
    else if (action == "down") GameAt(at, [press] { press(true); });
    else if (action == "up") GameAt(at, [press] { press(false); });
    else Bad("action 은 tap·down·up 중 하나입니다");
    json r = Pending();
    r["key"] = KeyName(sc);
    r["action"] = action;
    return r;
}

json Mouse(const json& a)
{
    const std::string action = Str(a, "action", "click");
    const uint32_t at = Ms(a, "atMs", 0), hold = Ms(a, "holdMs", 80);
    const int button = InputSim::MouseButtonFromName(Str(a, "button", "left"));
    if (button < 0) Bad("button 은 left·right·middle·x1·x2 중 하나입니다");
    const bool hasPos = Has(a, "x") && Has(a, "y");
    const float x = Num(a, "x", 0), y = Num(a, "y", 0);
    auto setPos = [hasPos, x, y] {
        if (hasPos) InputSim::SetPointer(true, x, y);
    };
    if (action == "move") {
        const float dx = Num(a, "dx", 0), dy = Num(a, "dy", 0);
        GameAt(at, [=] {
            setPos();
            InputSim::MouseMove(dx, dy);
        });
    } else if (action == "down" || action == "up") {
        const bool down = action == "down";
        GameAt(at, [=] {
            setPos();
            InputSim::MouseButton(button, down);
        });
    } else if (action == "click") {
        GameAt(at, setPos);
        GameTap(at, hold, [button](bool d) { InputSim::MouseButton(button, d); });
    } else if (action == "wheel") {
        const float w = Num(a, "wheel", 1);
        GameAt(at, [w] { InputSim::MouseWheel(w); });
    } else if (action == "pointer") {
        if (!hasPos) Bad("pointer 는 x·y (게임 렌더 픽셀) 가 필요합니다");
        GameAt(at, setPos);
    } else if (action == "pointer_off") {
        GameAt(at, [] { InputSim::SetPointer(false); });
    } else {
        Bad("action 은 move·down·up·click·wheel·pointer·pointer_off 중 하나입니다");
    }
    json r = Pending();
    r["action"] = action;
    return r;
}

json Touch(const json& a)
{
    const std::string action = Str(a, "action", "tap");
    const auto id = static_cast<SDL_FingerID>(std::max(1.0f, Num(a, "id", 1)));
    const uint32_t at = Ms(a, "atMs", 0);
    const float x = Num(a, "x", 0.5f), y = Num(a, "y", 0.5f);
    if (action == "down" || action == "move" || action == "up") {
        const SDL_EventType ph = action == "down" ? SDL_EVENT_FINGER_DOWN : action == "move" ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_UP;
        GameAt(at, [=] { InputSim::Touch(id, ph, x, y); });
    } else if (action == "tap") {
        const uint32_t hold = Ms(a, "holdMs", 60);
        GameAt(at, [=] {
            InputSim::Touch(id, SDL_EVENT_FINGER_DOWN, x, y);
            InputSim::Schedule(hold, [=] { InputSim::Touch(id, SDL_EVENT_FINGER_UP, x, y); }, 1);
        });
    } else if (action == "swipe" || action == "hold") {
        // 끌기: down → durationMs 동안 toX·toY 로 나눠 이동 → (hold 면 끝 위치에서 holdMs 더 머문 뒤) up
        const float tx = Num(a, "toX", x), ty = Num(a, "toY", y);
        const uint32_t dur = std::max<uint32_t>(Ms(a, "durationMs", 300), 16), holdEnd = Ms(a, "holdMs", 0);
        const int steps = std::clamp(static_cast<int>(dur / 16), 2, 120);
        GameAt(at, [=] {
            InputSim::Touch(id, SDL_EVENT_FINGER_DOWN, x, y);
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                InputSim::Schedule(dur * i / steps, [=] { InputSim::Touch(id, SDL_EVENT_FINGER_MOTION, x + (tx - x) * t, y + (ty - y) * t); }, i);
            }
            InputSim::Schedule(dur + holdEnd + 16, [=] { InputSim::Touch(id, SDL_EVENT_FINGER_UP, tx, ty); }, steps + 1);
        });
    } else {
        Bad("action 은 down·move·up·tap·swipe·hold 중 하나입니다");
    }
    json r = Pending();
    r["action"] = action;
    r["id"] = static_cast<int64_t>(id);
    return r;
}

json Pad(const json& a)
{
    const std::string action = Str(a, "action", "button");
    const uint32_t at = Ms(a, "atMs", 0);
    if (action == "connect" || action == "disconnect") {
        const bool c = action == "connect";
        GameAt(at, [c] { InputSim::PadConnect(c); });
    } else if (action == "button") {
        const std::string name = Str(a, "button", "south");
        const SDL_GamepadButton b = InputSim::PadButtonFromName(name);
        if (b == SDL_GAMEPAD_BUTTON_INVALID) Bad("알 수 없는 패드 버튼: '" + name + "' (south·east·west·north·a·b·x·y·start·back·dpup·leftshoulder·lb·rb·l3·r3 ...)");
        auto press = [b](bool d) { InputSim::PadButton(b, d); };
        const std::string mode = Str(a, "mode", a.contains("down") ? (Bool(a, "down", true) ? "down" : "up") : "tap");
        if (mode == "tap") GameTap(at, Ms(a, "holdMs", 60), press);
        else {
            const bool down = mode == "down";
            GameAt(at, [press, down] { press(down); });
        }
    } else if (action == "axis" || action == "stick") {
        std::vector<std::pair<SDL_GamepadAxis, float>> axes;
        if (action == "axis") {
            const std::string name = Str(a, "axis");
            const SDL_GamepadAxis ax = InputSim::PadAxisFromName(name);
            if (ax == SDL_GAMEPAD_AXIS_INVALID) Bad("알 수 없는 축: '" + name + "' (leftx·lefty·rightx·righty·lefttrigger·righttrigger·lt·rt)");
            axes.emplace_back(ax, Num(a, "value", 0));
        } else {
            const bool right = Str(a, "stick", "left") == "right";
            axes.emplace_back(right ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX, Num(a, "x", 0));
            axes.emplace_back(right ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY, Num(a, "y", 0));
        }
        const uint32_t hold = Ms(a, "holdMs", 0); // 0 = 그대로 둠
        GameAt(at, [axes, hold] {
            for (const auto& [ax, v] : axes) InputSim::PadAxis(ax, v);
            if (hold)
                InputSim::Schedule(hold, [axes] {
                    for (const auto& [ax, v] : axes) InputSim::PadAxis(ax, 0.0f);
                }, 1);
        });
    } else {
        Bad("action 은 connect·disconnect·button·axis·stick 중 하나입니다");
    }
    json r = Pending();
    r["action"] = action;
    return r;
}


json Sequence(const json& a, const std::function<Runner(const std::string&)>& extra)
{
    auto it = a.find("steps");
    if (it == a.end() || !it->is_array() || it->empty()) Bad("steps 배열이 필요합니다: [{atMs, tool, args}]");
    auto runnerFor = [&extra](const std::string& tool) -> Runner {
        if (tool == "input_key") return &Key;
        if (tool == "input_mouse") return &Mouse;
        if (tool == "input_touch") return &Touch;
        if (tool == "input_pad") return &Pad;
        return extra ? extra(tool) : Runner();
    };
    // 먼저 모두 검사 (중간에 실패해 반만 예약되지 않게)
    std::vector<Runner> runners;
    for (const json& s : *it) {
        Runner r = s.is_object() ? runnerFor(Str(s, "tool")) : Runner();
        if (!r) Bad(std::string("steps 의 tool 은 input_key·input_mouse·input_touch·input_pad") + (extra ? "·editor_input" : "") + " 중 하나입니다");
        runners.push_back(std::move(r));
    }
    for (size_t i = 0; i < runners.size(); ++i) {
        const json& s = (*it)[i];
        json args = s.contains("args") && s["args"].is_object() ? s["args"] : json::object();
        args["atMs"] = Num(s, "atMs", 0) + Num(args, "atMs", 0);
        runners[i](args);
    }
    json r = Pending();
    r["scheduled"] = runners.size();
    return r;
}

json State()
{
    json keys = json::array();
    for (int i = SDL_SCANCODE_A; i < SDL_SCANCODE_COUNT; ++i)
        if (Input::KeyDown(static_cast<SDL_Scancode>(i))) keys.push_back(KeyName(static_cast<SDL_Scancode>(i)));
    json mouse = json::array();
    static const char* kBtn[] = { "left", "middle", "right", "x1", "x2" };
    for (int b = 1; b <= 5; ++b)
        if (Input::MouseButtonDown(b)) mouse.push_back(kBtn[b - 1]);
    json padButtons = json::array();
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
        if (Input::PadButtonDown(static_cast<SDL_GamepadButton>(b))) padButtons.push_back(SDL_GetGamepadStringForButton(static_cast<SDL_GamepadButton>(b)));
    json axes = json::object();
    for (int x = 0; x < SDL_GAMEPAD_AXIS_COUNT; ++x)
        axes[SDL_GetGamepadStringForAxis(static_cast<SDL_GamepadAxis>(x))] = Input::PadAxis(static_cast<SDL_GamepadAxis>(x));
    json touches = json::array();
    for (const Input::Touch& t : Input::Touches()) touches.push_back({ { "id", static_cast<int64_t>(t.id) }, { "x", t.x }, { "y", t.y } });
    const InputSim::State s = InputSim::GetState();
    json simKeys = json::array();
    for (SDL_Scancode k : s.keys) simKeys.push_back(KeyName(k));
    json r = {
        { "enabled", Input::IsEnabled() },
        { "keysDown", keys },
        { "mouseButtonsDown", mouse },
        { "padConnected", Input::PadConnected() },
        { "padButtonsDown", padButtons },
        { "padAxes", axes },
        { "touches", touches },
        { "moveX", Input::MoveX() }, { "moveY", Input::MoveY() }, { "lookX", Input::LookX() }, { "lookY", Input::LookY() },
        { "sim", { { "keys", simKeys }, { "mouseButtons", s.mouseButtons }, { "pointer", s.pointerActive },
                   { "pointerX", s.pointerX }, { "pointerY", s.pointerY }, { "pad", s.padConnected }, { "padButtons", s.padButtons },
                   { "touches", s.touches.size() }, { "frame", s.frame } } },
    };
    r.update(Pending());
    return r;
}

json ReleaseAll()
{
    InputSim::CancelAll();
    InputSim::ReleaseAll();
    return Pending();
}

const std::vector<ToolDef>& Defs()
{
    static const std::vector<ToolDef> defs = {
        { "input_key",
          "게임 키보드 입력 재현 (게임이 ce::Input 으로 읽음, 창 포커스·마우스 잡기 불필요). key = SDL 키 이름(W·Space·Left Shift·Up·F1·sc:44), "
          "action tap(기본, holdMs 뒤 뗌)|down|up, atMs = 지연",
          R"({"key":{"type":"string"},"action":{"type":"string","enum":["tap","down","up"]},"holdMs":{"type":"number"},"atMs":{"type":"number"}})" },
        { "input_mouse",
          "게임 마우스 입력 재현. action move(dx·dy 상대 이동 = 시점)|down|up|click(holdMs)|wheel(wheel)|pointer(x·y 게임 UI 포인터, 게임 렌더 픽셀 — "
          "input_state 의 viewport 크기)|pointer_off. button left|right|middle|x1|x2. down·up·click 에 x·y 를 주면 포인터도 옮김",
          R"({"action":{"type":"string","enum":["move","down","up","click","wheel","pointer","pointer_off"]},"button":{"type":"string"},"dx":{"type":"number"},"dy":{"type":"number"},"x":{"type":"number"},"y":{"type":"number"},"wheel":{"type":"number"},"holdMs":{"type":"number"},"atMs":{"type":"number"}})" },
        { "input_touch",
          "게임 터치 입력 재현 (x·y 는 화면 0..1, 왼쪽 절반 끌기 = 이동 스틱, 오른쪽 절반 끌기 = 시점, 오른쪽 탭 = 점프). "
          "action tap|down|move|up|swipe(x·y → toX·toY 를 durationMs 동안)|hold(swipe 뒤 holdMs 머묾). id = 손가락 번호(여러 손가락)",
          R"({"action":{"type":"string","enum":["tap","down","move","up","swipe","hold"]},"id":{"type":"integer"},"x":{"type":"number"},"y":{"type":"number"},"toX":{"type":"number"},"toY":{"type":"number"},"durationMs":{"type":"number"},"holdMs":{"type":"number"},"atMs":{"type":"number"}})" },
        { "input_pad",
          "게임패드 입력 재현 (가상 패드, 실제 패드와 함께 읽힘). action button(button = south·east·west·north·a·b·x·y·start·dpup·lb·rb ..., "
          "mode tap(기본)|down|up)|stick(stick left|right, x·y -1..1, holdMs 뒤 0 으로)|axis(axis leftx·lefty·rightx·righty·lt·rt, value)|connect|disconnect",
          R"({"action":{"type":"string","enum":["button","stick","axis","connect","disconnect"]},"button":{"type":"string"},"mode":{"type":"string","enum":["tap","down","up"]},"stick":{"type":"string","enum":["left","right"]},"x":{"type":"number"},"y":{"type":"number"},"axis":{"type":"string"},"value":{"type":"number"},"holdMs":{"type":"number"},"atMs":{"type":"number"}})" },
        { "input_sequence",
          "입력 여러 개를 시간표로 예약 (프레임 단위로 정확히 재생). steps = [{atMs, tool: input_key|input_mouse|input_touch|input_pad, args}]",
          R"({"steps":{"type":"array","items":{"type":"object"}}})" },
        { "input_state", "ce::Input 이 지금 보는 입력(누른 키·마우스 버튼·패드 버튼·축·터치·이동/시점 축) + 가상 장치 상태 + 남은 예약 + 게임 렌더 크기", "{}" },
        { "input_release_all", "가상 입력을 모두 뗌 (키·버튼·축·손가락·포인터 덮어쓰기) + 예약 취소", "{}" },
    };
    return defs;
}

const ToolDef* FindDef(const std::string& name)
{
    for (const ToolDef& d : Defs())
        if (name == d.name) return &d;
    return nullptr;
}

json Run(const std::string& name, const json& args)
{
    if (name == "input_key") return Key(args);
    if (name == "input_mouse") return Mouse(args);
    if (name == "input_touch") return Touch(args);
    if (name == "input_pad") return Pad(args);
    if (name == "input_sequence") return Sequence(args);
    if (name == "input_state") return State();
    if (name == "input_release_all") return ReleaseAll();
    throw std::runtime_error("알 수 없는 입력 도구: " + name);
}

} // namespace ce::dev::InputTools
