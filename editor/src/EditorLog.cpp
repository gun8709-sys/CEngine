#include "EditorLog.h"

namespace ce::editor {

namespace {
SDL_LogOutputFunction g_prevFn = nullptr;
void*                 g_prevData = nullptr;
SDL_IOStream*         g_file = nullptr;
uint64_t              g_version = 0;
Uint64                g_start = 0;
constexpr size_t      kMaxEntries = 5000;

} // namespace

std::mutex& EditorLog::Mutex()
{
    static std::mutex m;
    return m;
}

std::vector<EditorLog::Entry>& EditorLog::Entries()
{
    static std::vector<Entry> e;
    return e;
}

static void SDLCALL Hook(void* userdata, int category, SDL_LogPriority priority, const char* message)
{
    (void)userdata;
    if (g_prevFn) g_prevFn(g_prevData, category, priority, message);
    const double t = static_cast<double>(SDL_GetTicksNS() - g_start) * 1e-9;
    EditorLog::Read([&](std::vector<EditorLog::Entry>& entries) {
        if (entries.size() >= kMaxEntries) entries.erase(entries.begin(), entries.begin() + kMaxEntries / 5);
        entries.push_back({ priority, t, message ? message : "" });
        ++g_version;
        if (g_file) SDL_IOprintf(g_file, "[%8.3f] %s\n", t, message ? message : "");
    });
}

void EditorLog::Install()
{
    g_start = SDL_GetTicksNS();
    SDL_GetLogOutputFunction(&g_prevFn, &g_prevData);
    if (const char* base = SDL_GetBasePath()) g_file = SDL_IOFromFile((std::string(base) + "editor.log").c_str(), "w");
    SDL_SetLogOutputFunction(Hook, nullptr);
}

void EditorLog::Uninstall()
{
    SDL_SetLogOutputFunction(g_prevFn, g_prevData);
    std::lock_guard<std::mutex> lock(Mutex());
    if (g_file) SDL_CloseIO(g_file);
    g_file = nullptr;
}

void EditorLog::Clear()
{
    std::lock_guard<std::mutex> lock(Mutex());
    Entries().clear();
    ++g_version;
}

uint64_t EditorLog::Version() { return g_version; }

} // namespace ce::editor
