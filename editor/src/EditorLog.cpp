#include "EditorLog.h"

#include <atomic>

namespace ce::editor {

namespace {
std::atomic<uint64_t> g_version{ 0 };
int                   g_listener = 0;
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

void EditorLog::Install()
{
    if (g_listener) return;
    g_listener = AddLogListener([](const LogEntry& le) {
        Read([&](std::vector<Entry>& entries) {
            if (entries.size() >= kMaxEntries) entries.erase(entries.begin(), entries.begin() + kMaxEntries / 5);
            entries.push_back({ le.priority, le.time, le.cat, le.text });
        });
        ++g_version;
    });
}

void EditorLog::Uninstall()
{
    if (g_listener) RemoveLogListener(g_listener);
    g_listener = 0;
}

void EditorLog::Clear()
{
    std::lock_guard<std::mutex> lock(Mutex());
    Entries().clear();
    ++g_version;
}

uint64_t EditorLog::Version() { return g_version.load(); }

} // namespace ce::editor
