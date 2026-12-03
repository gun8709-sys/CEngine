#include "ce/GlobalHotkeys.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>
#include <atomic>
#include <cctype>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace ce {

namespace {
struct Binding
{
    std::string           text;
    uint32_t              mods = 0; // MOD_*
    uint32_t              vk = 0;
    std::function<void()> callback;
    std::string           description;
    bool                  registered = false;
};

std::string Lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

#ifdef _WIN32
bool ParseKeys(const std::string& text, uint32_t& mods, uint32_t& vk)
{
    mods = 0;
    vk = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('+', start);
        if (end == std::string::npos) end = text.size();
        std::string tok = text.substr(start, end - start);
        while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
        while (!tok.empty() && tok.back() == ' ') tok.pop_back();
        const std::string t = Lower(tok);
        start = end + 1;
        if (t.empty()) continue;
        if (t == "ctrl" || t == "control") mods |= MOD_CONTROL;
        else if (t == "shift") mods |= MOD_SHIFT;
        else if (t == "alt") mods |= MOD_ALT;
        else if (t == "win") mods |= MOD_WIN;
        else if (t.size() == 1 && std::isalnum(static_cast<unsigned char>(t[0]))) vk = static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(t[0])));
        else if (t[0] == 'f' && t.size() <= 3 && std::isdigit(static_cast<unsigned char>(t[1]))) {
            const int n = std::atoi(t.c_str() + 1);
            if (n < 1 || n > 24) return false;
            vk = static_cast<uint32_t>(VK_F1 + n - 1);
        } else {
            static const struct { const char* name; uint32_t vk; } kNames[] = {
                { "space", VK_SPACE }, { "enter", VK_RETURN }, { "return", VK_RETURN }, { "tab", VK_TAB }, { "esc", VK_ESCAPE },
                { "escape", VK_ESCAPE }, { "insert", VK_INSERT }, { "delete", VK_DELETE }, { "home", VK_HOME }, { "end", VK_END },
                { "pageup", VK_PRIOR }, { "pagedown", VK_NEXT }, { "up", VK_UP }, { "down", VK_DOWN }, { "left", VK_LEFT },
                { "right", VK_RIGHT }, { "pause", VK_PAUSE }, { "printscreen", VK_SNAPSHOT },
            };
            bool found = false;
            for (const auto& k : kNames)
                if (t == k.name) {
                    vk = k.vk;
                    found = true;
                }
            if (!found) return false;
        }
    }
    return vk != 0;
}
#endif
} // namespace

bool GlobalHotkeys::ParseKeys(const std::string& keys, uint32_t& mods, uint32_t& vk)
{
#ifdef _WIN32
    return ce::ParseKeys(keys, mods, vk);
#else
    (void)keys; (void)mods; (void)vk;
    return false;
#endif
}

struct GlobalHotkeys::Impl
{
    std::vector<Binding> bindings;
    std::thread          thread;
    uint32_t             threadId = 0;
    std::atomic<bool>    running{ false };
    std::mutex           mutex;
    std::vector<int>     fired; // 눌린 바인딩 인덱스 (훅 스레드 → 메인)
    Uint32               wakeEvent = 0; // 눌렸을 때 메인 루프를 깨우는 SDL 이벤트 (이벤트 대기 중인 트레이 모드용)
    int                  registeredCount = 0;
};

GlobalHotkeys::GlobalHotkeys() : m(std::make_unique<Impl>()) {}
GlobalHotkeys::~GlobalHotkeys() { Stop(); }

bool GlobalHotkeys::Bind(const std::string& keys, std::function<void()> callback, const std::string& description)
{
#ifdef _WIN32
    if (m->running || m->thread.joinable()) { // 단축키 스레드가 bindings 를 읽는 중이라 실행 중엔 추가할 수 없다
        CE_LOGE(Input, "전역 단축키: Start() 이후에는 바인딩을 추가할 수 없습니다 ('%s')", keys.c_str());
        return false;
    }
    Binding b;
    if (!ParseKeys(keys, b.mods, b.vk)) {
        CE_LOGE(Input, "전역 단축키를 해석하지 못했습니다: '%s'", keys.c_str());
        return false;
    }
    b.text = keys;
    b.callback = std::move(callback);
    b.description = description;
    m->bindings.push_back(std::move(b));
    return true;
#else
    (void)keys; (void)callback; (void)description;
    return false;
#endif
}

bool GlobalHotkeys::IsRunning() const { return m->running; }
int GlobalHotkeys::RegisteredCount() const { return m->running ? m->registeredCount : 0; }

bool GlobalHotkeys::Start()
{
#ifdef _WIN32
    if (m->running) return m->registeredCount > 0;
    if (m->bindings.empty()) return true;
    if (!m->wakeEvent) m->wakeEvent = SDL_RegisterEvents(1); // 실패(0)면 깨우지 않고 Poll 만
    const Uint32 wakeEvent = m->wakeEvent;
    std::atomic<int> ready{ 0 };
    m->thread = std::thread([this, &ready, wakeEvent] {
        MSG msg;
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // 스레드 메시지 큐 생성
        m->threadId = GetCurrentThreadId();
        int count = 0;
        for (size_t i = 0; i < m->bindings.size(); ++i) {
            Binding& b = m->bindings[i];
            b.registered = RegisterHotKey(nullptr, static_cast<int>(i + 1), b.mods | MOD_NOREPEAT, b.vk) != FALSE;
            if (b.registered) {
                ++count;
                CE_LOGI(Input, "전역 단축키 등록: %s — %s", b.text.c_str(), b.description.c_str());
            } else {
                CE_LOGW(Input, "전역 단축키 등록 실패 (다른 프로그램이 사용 중?): %s — %s", b.text.c_str(), b.description.c_str());
            }
        }
        m->registeredCount = count;
        ready = 1;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_HOTKEY) {
                {
                    std::lock_guard<std::mutex> lock(m->mutex);
                    m->fired.push_back(static_cast<int>(msg.wParam) - 1);
                }
                // 메인 루프가 이벤트 대기(SDL_HINT_MAIN_CALLBACK_RATE "waitevent")로 잠들어 있어도 Poll 이 돌게 깨운다.
                // 받는 쪽은 이 이벤트를 무시하면 된다 (알 수 없는 사용자 이벤트)
                if (wakeEvent) {
                    SDL_Event ev{};
                    ev.type = wakeEvent;
                    SDL_PushEvent(&ev);
                }
            }
        }
        for (size_t i = 0; i < m->bindings.size(); ++i)
            if (m->bindings[i].registered) UnregisterHotKey(nullptr, static_cast<int>(i + 1));
    });
    while (!ready) SDL_Delay(1);
    // 하나도 등록하지 못해도 스레드는 유지한다 (IsRunning 을 보고 매 프레임 다시 Start 하는 호출부가 재시도 루프에 빠지지 않게)
    m->running = true;
    return m->registeredCount > 0;
#else
    return false;
#endif
}

void GlobalHotkeys::Stop()
{
#ifdef _WIN32
    if (!m->running) return;
    PostThreadMessageW(m->threadId, WM_QUIT, 0, 0);
    if (m->thread.joinable()) m->thread.join();
    m->running = false;
    std::lock_guard<std::mutex> lock(m->mutex);
    m->fired.clear();
#endif
}

void GlobalHotkeys::Poll()
{
    std::vector<int> fired;
    {
        std::lock_guard<std::mutex> lock(m->mutex);
        fired.swap(m->fired);
    }
    for (int i : fired)
        if (i >= 0 && i < static_cast<int>(m->bindings.size()) && m->bindings[static_cast<size_t>(i)].callback) {
            CE_LOGI(Input, "전역 단축키: %s", m->bindings[static_cast<size_t>(i)].text.c_str());
            m->bindings[static_cast<size_t>(i)].callback();
        }
}

std::string GlobalHotkeys::Describe() const
{
    std::string s;
    for (const Binding& b : m->bindings) s += b.text + " — " + b.description + "\n";
    return s;
}

} // namespace ce
