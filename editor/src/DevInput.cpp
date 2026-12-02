#include "DevInput.h"

#include "ce/Input.h"
#include "ce/InputSim.h"
#include "ce/dev/InputTools.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace ce::editor::DevInput {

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
uint32_t Ms(const json& a, const char* k, float def) { return static_cast<uint32_t>(std::clamp(Num(a, k, def), 0.0f, 600000.0f)); }
[[noreturn]] void Bad(const std::string& m) { throw std::runtime_error(m); }


// ── 에디터 UI 주입 ──
struct EditorJob
{
    Uint64   at;
    uint64_t minFrame;
    uint64_t seq;
    std::function<void()> fn;
};
struct EditorState
{
    std::vector<EditorJob> jobs;
    uint64_t frame = 0, seq = 0;
    bool     pointer = false;
    float    px = 0, py = 0;
    uint32_t buttons = 0; // ImGui 버튼 비트 (0 왼쪽 1 오른쪽 2 가운데 3 X1 4 X2)
    Uint64   lastActivity = 0;
    SDL_Window* window = nullptr;
};
EditorState& E()
{
    static EditorState s;
    return s;
}

void EditorAt(uint32_t atMs, int frames, std::function<void()> fn)
{
    EditorState& s = E();
    s.jobs.push_back({ SDL_GetTicks() + atMs, s.frame + static_cast<uint64_t>(std::max(0, frames)), s.seq++, std::move(fn) });
    s.lastActivity = SDL_GetTicks();
}

int ImGuiButton(const std::string& name)
{
    if (name.empty() || name == "left") return ImGuiMouseButton_Left;
    if (name == "right") return ImGuiMouseButton_Right;
    if (name == "middle") return ImGuiMouseButton_Middle;
    if (name == "x1") return 3;
    if (name == "x2") return 4;
    Bad("button 은 left·right·middle·x1·x2 중 하나입니다");
}

void EdMove(float x, float y)
{
    EditorState& s = E();
    s.pointer = true;
    s.px = x;
    s.py = y;
    s.lastActivity = SDL_GetTicks();
}
void EdButton(int b, bool down)
{
    EditorState& s = E();
    ImGui::GetIO().AddMouseButtonEvent(b, down);
    s.buttons = down ? (s.buttons | (1u << b)) : (s.buttons & ~(1u << b));
    s.lastActivity = SDL_GetTicks();
}

SDL_Keymod ParseMods(const std::string& mods)
{
    SDL_Keymod m = SDL_KMOD_NONE;
    std::string lower = mods;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.find("ctrl") != std::string::npos) m |= SDL_KMOD_LCTRL;
    if (lower.find("shift") != std::string::npos) m |= SDL_KMOD_LSHIFT;
    if (lower.find("alt") != std::string::npos) m |= SDL_KMOD_LALT;
    if (lower.find("gui") != std::string::npos || lower.find("win") != std::string::npos) m |= SDL_KMOD_LGUI;
    return m;
}

void PushKey(SDL_Scancode sc, SDL_Keymod mod, bool down)
{
    SDL_Event e{};
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.windowID = E().window ? SDL_GetWindowID(E().window) : 0;
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, mod, false);
    e.key.mod = mod;
    e.key.down = down;
    SDL_PushEvent(&e);
    E().lastActivity = SDL_GetTicks();
}

json EditorNoWindow(const json& a) { return Editor(a, E().window); }

// 게임 응답에 에디터 예약 수를 붙인다
json WithEditorPending(json r)
{
    r["pendingEditor"] = E().jobs.size();
    return r;
}

} // namespace

// ─── 게임 (ce_devtools InputTools — 개발 빌드 게임 exe 와 같은 구현) ─────────

json Key(const json& a) { return WithEditorPending(dev::InputTools::Key(a)); }
json Mouse(const json& a) { return WithEditorPending(dev::InputTools::Mouse(a)); }
json Touch(const json& a) { return WithEditorPending(dev::InputTools::Touch(a)); }
json Pad(const json& a) { return WithEditorPending(dev::InputTools::Pad(a)); }

void SetMainWindow(SDL_Window* w) { E().window = w; }

json Sequence(const json& a)
{
    return WithEditorPending(dev::InputTools::Sequence(a, [](const std::string& tool) -> dev::InputTools::Runner {
        if (tool == "editor_input") return &EditorNoWindow;
        return {};
    }));
}

json State()
{
    json r = dev::InputTools::State();
    r["editor"] = { { "pointer", E().pointer }, { "x", E().px }, { "y", E().py }, { "buttons", E().buttons } };
    return WithEditorPending(std::move(r));
}

json ReleaseAll()
{
    json r = dev::InputTools::ReleaseAll();
    EditorState& s = E();
    s.jobs.clear();
    for (int b = 0; b < 5; ++b)
        if (s.buttons & (1u << b)) EdButton(b, false);
    s.pointer = false;
    return WithEditorPending(std::move(r));
}

// ─── 에디터 UI ───────────────────────────────────────────────────────────────

json Editor(const json& a, SDL_Window* mainWindow)
{
    EditorState& s = E();
    if (mainWindow) s.window = mainWindow;
    const std::string action = Str(a, "action", "click");
    const uint32_t at = Ms(a, "atMs", 0);
    const bool hasPos = Has(a, "x") && Has(a, "y");
    const float x = Num(a, "x", s.px), y = Num(a, "y", s.py);
    if (action == "move") {
        if (!hasPos) Bad("move 는 x·y (데스크톱 픽셀, editor_ui_rect 의 center) 가 필요합니다");
        EditorAt(at, 0, [x, y] { EdMove(x, y); });
    } else if (action == "down" || action == "up") {
        const int b = ImGuiButton(Str(a, "button"));
        const bool down = action == "down";
        EditorAt(at, 0, [=] {
            if (hasPos) EdMove(x, y);
        });
        EditorAt(at, hasPos ? 1 : 0, [b, down] { EdButton(b, down); });
    } else if (action == "click" || action == "doubleclick") {
        if (!hasPos && !s.pointer) Bad("click 은 x·y (데스크톱 픽셀) 가 필요합니다");
        const int b = ImGuiButton(Str(a, "button"));
        const uint32_t hold = Ms(a, "holdMs", 0);
        // 이동 → 다음 프레임 누름 → 2 프레임 뒤 뗌 (ImGui 가 위치·누름·뗌을 각각 다른 프레임에서 보게)
        EditorAt(at, 0, [x, y] { EdMove(x, y); });
        EditorAt(at, 1, [b] { EdButton(b, true); });
        EditorAt(at + hold, 3, [b] { EdButton(b, false); });
        if (action == "doubleclick") {
            EditorAt(at + hold, 4, [b] { EdButton(b, true); });
            EditorAt(at + hold, 6, [b] { EdButton(b, false); });
        }
    } else if (action == "drag") {
        if (!hasPos || !Has(a, "toX") || !Has(a, "toY")) Bad("drag 는 x·y·toX·toY 가 필요합니다");
        const int b = ImGuiButton(Str(a, "button"));
        const float tx = Num(a, "toX", x), ty = Num(a, "toY", y);
        const uint32_t dur = std::max<uint32_t>(Ms(a, "durationMs", 300), 16);
        const int steps = std::clamp(static_cast<int>(dur / 16), 2, 120);
        EditorAt(at, 0, [x, y] { EdMove(x, y); });
        EditorAt(at, 1, [b] { EdButton(b, true); });
        for (int i = 1; i <= steps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            EditorAt(at + dur * i / steps, 1 + i, [=] { EdMove(x + (tx - x) * t, y + (ty - y) * t); });
        }
        EditorAt(at + dur + 16, steps + 3, [b] { EdButton(b, false); });
    } else if (action == "wheel") {
        const float w = Num(a, "wheel", 1), wx = Num(a, "wheelX", 0);
        if (hasPos) EditorAt(at, 0, [x, y] { EdMove(x, y); });
        EditorAt(at, hasPos ? 1 : 0, [w, wx] {
            ImGui::GetIO().AddMouseWheelEvent(wx, w);
            E().lastActivity = SDL_GetTicks();
        });
    } else if (action == "key") {
        const std::string name = Str(a, "key");
        const SDL_Scancode sc = InputSim::ScancodeFromName(name);
        if (sc == SDL_SCANCODE_UNKNOWN) Bad("알 수 없는 키: '" + name + "'");
        const SDL_Keymod mod = ParseMods(Str(a, "mods"));
        const std::string mode = Str(a, "mode", "tap");
        if (mode == "tap") {
            EditorAt(at, 0, [sc, mod] { PushKey(sc, mod, true); });
            EditorAt(at + Ms(a, "holdMs", 0), 2, [sc, mod] { PushKey(sc, mod, false); });
        } else if (mode == "down" || mode == "up") {
            const bool d = mode == "down";
            EditorAt(at, 0, [sc, mod, d] { PushKey(sc, mod, d); });
        } else {
            Bad("mode 는 tap·down·up 중 하나입니다");
        }
    } else if (action == "text") {
        const std::string text = Str(a, "text");
        if (text.empty()) Bad("text 가 비었습니다");
        EditorAt(at, 0, [text] { // NOLINT(bugprone-exception-escape) 던질 수 있는 것은 E() 의 첫 정적 초기화뿐 (이미 만들어진 뒤)
            ImGui::GetIO().AddInputCharactersUTF8(text.c_str());
            E().lastActivity = SDL_GetTicks();
        });
    } else if (action == "release") {
        EditorAt(at, 0, [] {
            EditorState& st = E();
            for (int b = 0; b < 5; ++b)
                if (st.buttons & (1u << b)) EdButton(b, false);
            st.pointer = false;
        });
    } else {
        Bad("action 은 move·down·up·click·doubleclick·drag·wheel·key·text·release 중 하나입니다");
    }
    json r = WithEditorPending(dev::InputTools::Pending());
    r["action"] = action;
    return r;
}

void BeforeImGuiNewFrame()
{
    EditorState& s = E();
    ++s.frame;
    const Uint64 now = SDL_GetTicks();
    if (!s.jobs.empty()) {
        std::vector<EditorJob> due;
        for (auto it = s.jobs.begin(); it != s.jobs.end();) {
            if (it->at <= now && it->minFrame <= s.frame) {
                due.push_back(std::move(*it));
                it = s.jobs.erase(it);
            } else {
                ++it;
            }
        }
        std::sort(due.begin(), due.end(), [](const EditorJob& a, const EditorJob& b) { return a.at != b.at ? a.at < b.at : a.seq < b.seq; });
        ImGuiIO& io = ImGui::GetIO();
        for (EditorJob& j : due) {
            j.fn();
            // 위치는 버튼 이벤트보다 먼저 들어가야 한다 (매 작업 뒤 현재 위치를 다시 넣음)
            if (s.pointer) io.AddMousePosEvent(s.px, s.py);
        }
    }
    // 덮어쓰는 동안은 백엔드가 넣은 실제 커서 위치보다 뒤에 넣어 이긴다. 마지막 동작 1초 뒤(버튼을 다 뗐으면) 실제 커서로 돌려준다
    if (s.pointer) {
        if (s.jobs.empty() && s.buttons == 0 && now - s.lastActivity > 1000) {
            s.pointer = false;
        } else {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMousePosEvent(s.px, s.py);
            io.AddMouseViewportEvent(0); // 떠 있는 창 판정은 ImGui 가 위치로 다시 찾는다
        }
    }
}

} // namespace ce::editor::DevInput
