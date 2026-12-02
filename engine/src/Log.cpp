#include "ce/Log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <share.h>
#endif

namespace ce {

namespace {

constexpr const char* kCatNames[] = { "General", "Core",  "Asset",  "Render",   "Physics", "Audio",  "Ensemble",
                                      "Event",   "Input", "UI",     "Scene",    "Video",   "Steam",  "Platform",
                                      "Editor",  "MCP",   "Import", "Package",  "Game",     "GC",
                                      "HotReload", "Console", "Body" };
static_assert(sizeof(kCatNames) / sizeof(kCatNames[0]) == static_cast<size_t>(LogCat::Count), "카테고리 이름 수");

constexpr size_t kRingSize = 2000;
constexpr int    kKeepOldLogs = 10;

struct State
{
    std::mutex                                   mutex;
    std::vector<LogEntry>                        ring;    // 원형 버퍼
    size_t                                       head = 0; // 다음에 쓸 자리
    size_t                                       count = 0;
    std::FILE*                                   file = nullptr; // 공유 모드로 연다 (실행 중에도 다른 프로그램·크래시 처리기가 읽을 수 있게)
    std::string                                  filePath;
    std::string                                  savedDir;
    std::string                                  appName = "app";
    std::vector<std::pair<int, LogListener>>     listeners;
    int                                          nextListener = 1;
    SDL_LogOutputFunction                        prevFn = nullptr;
    void*                                        prevData = nullptr;
    bool                                         installed = false;
    Uint64                                       start = 0;
};

State& S()
{
    static State* s = new State(); // 종료 순서 문제(정적 소멸 뒤 로그)를 피하려고 해제하지 않는다
    return *s;
}

char PriorityChar(SDL_LogPriority p)
{
    switch (p) {
    case SDL_LOG_PRIORITY_TRACE:
    case SDL_LOG_PRIORITY_VERBOSE: return 'V';
    case SDL_LOG_PRIORITY_DEBUG: return 'D';
    case SDL_LOG_PRIORITY_INFO: return 'I';
    case SDL_LOG_PRIORITY_WARN: return 'W';
    case SDL_LOG_PRIORITY_ERROR: return 'E';
    case SDL_LOG_PRIORITY_CRITICAL: return 'C';
    default: return '?';
    }
}

std::string NowStamp(bool forFile)
{
    SDL_Time t = 0;
    SDL_DateTime d{};
    if (!SDL_GetCurrentTime(&t) || !SDL_TimeToDateTime(t, &d, true)) return forFile ? "unknown" : "?";
    char buf[64];
    if (forFile)
        SDL_snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d", d.year, d.month, d.day, d.hour, d.minute, d.second);
    else
        SDL_snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", d.year, d.month, d.day, d.hour, d.minute, d.second);
    return buf;
}

// 로그 파일을 다른 프로세스·크래시 처리기와 공유해 연다 (SDL_IOFromFile 의 쓰기 모드는 공유를 막는다)
std::FILE* OpenShared(const std::string& path)
{
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    std::FILE* f = _wfsopen(w.c_str(), L"wb", _SH_DENYNO);
#else
    std::FILE* f = std::fopen(path.c_str(), "wb");
#endif
    if (f) std::setvbuf(f, nullptr, _IOFBF, size_t{ 64 } * 1024);
    return f;
}

bool DirWritable(const std::string& dir)
{
    const std::string probe = dir + ".ce_write_probe";
    SDL_IOStream* io = SDL_IOFromFile(probe.c_str(), "w");
    if (!io) return false;
    SDL_CloseIO(io);
    SDL_RemovePath(probe.c_str());
    return true;
}

// 이전 실행 로그를 Saved/Logs/<앱>-<시각>.log 로 옮기고 오래된 것은 지운다
void RotateOldLog(State& s)
{
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(s.filePath.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) return;
    const std::string logDir = s.savedDir + "Logs/";
    SDL_CreateDirectory(logDir.c_str());
    std::string stamp = "unknown";
    SDL_DateTime d{};
    if (SDL_TimeToDateTime(info.modify_time, &d, true)) {
        char buf[32];
        SDL_snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d", d.year, d.month, d.day, d.hour, d.minute, d.second);
        stamp = buf;
    }
    const std::string dst = logDir + s.appName + "-" + stamp + ".log";
    SDL_RemovePath(dst.c_str());
    if (!SDL_RenamePath(s.filePath.c_str(), dst.c_str())) SDL_CopyFile(s.filePath.c_str(), dst.c_str());

    int n = 0;
    const std::string pattern = s.appName + "-*.log";
    if (char** list = SDL_GlobDirectory(logDir.c_str(), pattern.c_str(), 0, &n)) {
        std::vector<std::string> names(list, list + n);
        SDL_free(static_cast<void*>(list));
        std::sort(names.begin(), names.end()); // 이름에 시각이 들어 있어 사전순 = 시간순
        for (int i = 0; i + kKeepOldLogs < static_cast<int>(names.size()); ++i) SDL_RemovePath((logDir + names[static_cast<size_t>(i)]).c_str());
    }
}

void SDLCALL Hook(void* userdata, int category, SDL_LogPriority priority, const char* message)
{
    (void)userdata;
    State& s = S();
    if (s.prevFn) s.prevFn(s.prevData, category, priority, message); // 디버거 출력·콘솔은 그대로

    LogEntry e;
    e.time = static_cast<double>(SDL_GetTicksNS() - s.start) * 1e-9;
    e.cat = LogCatFromSdl(category);
    e.priority = priority;
    e.text = message ? message : "";

    std::vector<std::pair<int, LogListener>> listeners;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.ring.size() < kRingSize) s.ring.resize(kRingSize);
        s.ring[s.head] = e;
        s.head = (s.head + 1) % kRingSize;
        s.count = std::min(s.count + 1, kRingSize);
        if (s.file) {
            std::fprintf(s.file, "[%9.3f][%c][%s] %s\n", e.time, PriorityChar(priority), LogCatName(e.cat), e.text.c_str());
            std::fflush(s.file); // 크래시·외부 도구가 바로 읽을 수 있게 줄마다 (로그 양이 적어 비용 작음)
        }
        listeners = s.listeners;
    }
    for (auto& l : listeners) l.second(e);
}

void InstallHook(State& s)
{
    if (s.installed) return;
    s.start = SDL_GetTicksNS();
    SDL_GetLogOutputFunction(&s.prevFn, &s.prevData);
    SDL_SetLogOutputFunction(Hook, nullptr);
    s.installed = true;
}

} // namespace

const char* LogCatName(LogCat c)
{
    const int i = static_cast<int>(c);
    return i >= 0 && i < static_cast<int>(LogCat::Count) ? kCatNames[i] : "?";
}

bool LogCatFromName(const char* name, LogCat& out)
{
    if (!name) return false;
    for (int i = 0; i < static_cast<int>(LogCat::Count); ++i)
        if (SDL_strcasecmp(name, kCatNames[i]) == 0) {
            out = static_cast<LogCat>(i);
            return true;
        }
    return false;
}

LogCat LogCatFromSdl(int c)
{
    if (c >= SDL_LOG_CATEGORY_CUSTOM && c < SDL_LOG_CATEGORY_CUSTOM + static_cast<int>(LogCat::Count))
        return static_cast<LogCat>(c - SDL_LOG_CATEGORY_CUSTOM);
    switch (c) {
    case SDL_LOG_CATEGORY_GPU:
    case SDL_LOG_CATEGORY_RENDER:
    case SDL_LOG_CATEGORY_VIDEO: return LogCat::Render;
    case SDL_LOG_CATEGORY_AUDIO: return LogCat::Audio;
    case SDL_LOG_CATEGORY_INPUT: return LogCat::Input;
    case SDL_LOG_CATEGORY_SYSTEM: return LogCat::Platform;
    default: return LogCat::General;
    }
}

const char* LogPriorityName(SDL_LogPriority p)
{
    switch (p) {
    case SDL_LOG_PRIORITY_TRACE: return "trace";
    case SDL_LOG_PRIORITY_VERBOSE: return "verbose";
    case SDL_LOG_PRIORITY_DEBUG: return "debug";
    case SDL_LOG_PRIORITY_INFO: return "info";
    case SDL_LOG_PRIORITY_WARN: return "warn";
    case SDL_LOG_PRIORITY_ERROR: return "error";
    case SDL_LOG_PRIORITY_CRITICAL: return "critical";
    default: return "?";
    }
}

bool ParsePriority(const char* name, SDL_LogPriority& out)
{
    if (!name) return false;
    struct { const char* n; SDL_LogPriority p; } const table[] = {
        { "trace", SDL_LOG_PRIORITY_TRACE }, { "verbose", SDL_LOG_PRIORITY_VERBOSE }, { "v", SDL_LOG_PRIORITY_VERBOSE },
        { "debug", SDL_LOG_PRIORITY_DEBUG }, { "d", SDL_LOG_PRIORITY_DEBUG },         { "info", SDL_LOG_PRIORITY_INFO },
        { "i", SDL_LOG_PRIORITY_INFO },      { "warn", SDL_LOG_PRIORITY_WARN },       { "warning", SDL_LOG_PRIORITY_WARN },
        { "w", SDL_LOG_PRIORITY_WARN },      { "error", SDL_LOG_PRIORITY_ERROR },     { "e", SDL_LOG_PRIORITY_ERROR },
        { "critical", SDL_LOG_PRIORITY_CRITICAL }, { "off", SDL_LOG_PRIORITY_CRITICAL },
    };
    for (const auto& t : table)
        if (SDL_strcasecmp(name, t.n) == 0) {
            out = t.p;
            return true;
        }
    return false;
}

void SetLogLevel(LogCat c, SDL_LogPriority p)
{
    SDL_SetLogPriority(LogCatToSdl(c), p);
    // SDL 기본 카테고리도 함께 (GPU 드라이버 로그는 Render, 옛 APPLICATION 은 General)
    switch (c) {
    case LogCat::General: SDL_SetLogPriority(SDL_LOG_CATEGORY_APPLICATION, p); break;
    case LogCat::Render:
        SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, p);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_RENDER, p);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_VIDEO, p);
        break;
    case LogCat::Audio: SDL_SetLogPriority(SDL_LOG_CATEGORY_AUDIO, p); break;
    case LogCat::Input: SDL_SetLogPriority(SDL_LOG_CATEGORY_INPUT, p); break;
    case LogCat::Platform: SDL_SetLogPriority(SDL_LOG_CATEGORY_SYSTEM, p); break;
    default: break;
    }
}

SDL_LogPriority GetLogLevel(LogCat c) { return SDL_GetLogPriority(LogCatToSdl(c)); }

bool ApplyLogSpec(const char* spec)
{
    if (!spec) return true;
    bool ok = true;
    std::string all(spec);
    size_t pos = 0;
    while (pos <= all.size()) {
        size_t end = all.find_first_of(",;", pos);
        if (end == std::string::npos) end = all.size();
        std::string item = all.substr(pos, end - pos);
        pos = end + 1;
        item.erase(0, item.find_first_not_of(" \t"));
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) item.pop_back();
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        std::string name = eq == std::string::npos ? "*" : item.substr(0, eq);
        const std::string level = eq == std::string::npos ? item : item.substr(eq + 1);
        SDL_LogPriority p{};
        if (!ParsePriority(level.c_str(), p)) {
            ok = false;
            continue;
        }
        if (name == "*" || SDL_strcasecmp(name.c_str(), "all") == 0) {
            for (int i = 0; i < static_cast<int>(LogCat::Count); ++i) SetLogLevel(static_cast<LogCat>(i), p);
            continue;
        }
        LogCat c{};
        if (LogCatFromName(name.c_str(), c)) SetLogLevel(c, p);
        else ok = false;
    }
    return ok;
}

void ParseLogArgs(int argc, char** argv, LogOptions& opt)
{
    for (int i = 1; i < argc; ++i) {
        if (SDL_strncmp(argv[i], "--log=", 6) == 0) opt.spec = argv[i] + 6;
        else if (SDL_strcmp(argv[i], "--log") == 0 && i + 1 < argc) opt.spec = argv[++i];
        else if (SDL_strcmp(argv[i], "--log-verbose") == 0) opt.verbose = true;
    }
}

void InitLog(bool verbose)
{
    for (int i = 0; i < static_cast<int>(LogCat::Count); ++i)
        SetLogLevel(static_cast<LogCat>(i), verbose ? SDL_LOG_PRIORITY_VERBOSE : SDL_LOG_PRIORITY_INFO);
    if (!verbose) SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_WARN); // 드라이버 정보 로그는 너무 많다
    InstallHook(S());
}

void InitLog(const LogOptions& opt)
{
    State& s = S();
    InitLog(opt.verbose);
    if (const char* env = SDL_getenv("CE_LOG")) {
        if (!ApplyLogSpec(env)) CE_LOGW(Core, "환경 변수 CE_LOG 일부 항목을 이해하지 못함: %s", env);
    }
    if (opt.spec && !ApplyLogSpec(opt.spec)) CE_LOGW(Core, "--log 일부 항목을 이해하지 못함: %s", opt.spec);

    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.appName = opt.appName ? opt.appName : "app";
        std::string base = SDL_GetBasePath() ? SDL_GetBasePath() : "";
        if (base.empty() || !DirWritable(base)) { // 설치 폴더가 읽기 전용이면 사용자 폴더로
            if (char* pref = SDL_GetPrefPath("CustomEngine", s.appName.c_str())) {
                base = pref;
                SDL_free(pref);
            }
        }
        if (opt.savedDir && *opt.savedDir) {
            // 프로젝트 실행: <프로젝트>/Saved/ 아래에 모은다 (UE 처럼 지금 로그도 Saved/Logs/<앱>.log)
            s.savedDir = opt.savedDir;
            if (s.savedDir.back() != '/' && s.savedDir.back() != '\\') s.savedDir += '/';
            SDL_CreateDirectory(s.savedDir.c_str());
            SDL_CreateDirectory((s.savedDir + "Logs/").c_str());
            if (opt.writeFile && !s.file) {
                s.filePath = s.savedDir + "Logs/" + s.appName + ".log";
                RotateOldLog(s);
                s.file = OpenShared(s.filePath);
                if (!s.file) s.filePath.clear();
            }
        } else {
        s.savedDir = base + "Saved/";
        SDL_CreateDirectory(s.savedDir.c_str());
        if (opt.writeFile && !s.file && !base.empty()) {
            s.filePath = base + s.appName + ".log";
            RotateOldLog(s);
            s.file = OpenShared(s.filePath);
            if (!s.file) s.filePath.clear();
        }
        }
    }
    const char* cfg =
#ifdef NDEBUG
        "Release";
#else
        "Debug";
#endif
    CE_LOGI(Core, "=== %s 시작 %s | 빌드 %s %s (%s) | 로그 %s ===", s.appName.c_str(), NowStamp(false).c_str(), __DATE__, __TIME__, cfg,
            s.filePath.empty() ? "(파일 없음)" : s.filePath.c_str());
}

void ShutdownLog()
{
    State& s = S();
    CE_LOGI(Core, "=== %s 정상 종료 ===", s.appName.c_str());
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.installed) {
        SDL_SetLogOutputFunction(s.prevFn, s.prevData);
        s.installed = false;
    }
    if (s.file) std::fclose(s.file);
    s.file = nullptr;
}

std::vector<LogEntry> RecentLogs(size_t maxCount)
{
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    const size_t n = std::min(maxCount, s.count);
    std::vector<LogEntry> out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) out.push_back(s.ring[(s.head + kRingSize - n + i) % kRingSize]);
    return out;
}

void DumpRecentLogsUnsafe(const std::function<void(const LogEntry&)>& fn, size_t maxCount)
{
    State& s = S();
    const size_t n = std::min(maxCount, s.count);
    if (s.ring.size() < kRingSize) return;
    for (size_t i = 0; i < n; ++i) fn(s.ring[(s.head + kRingSize - n + i) % kRingSize]);
}

void FlushLogFile()
{
    State& s = S();
    if (s.file) std::fflush(s.file);
}

std::string LogFilePath()
{
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.filePath;
}

std::string SavedDir()
{
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.savedDir.empty()) {
        const char* base = SDL_GetBasePath();
        s.savedDir = std::string(base ? base : "") + "Saved/";
    }
    return s.savedDir;
}

const char* LogAppName() { return S().appName.c_str(); }

int AddLogListener(LogListener fn)
{
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    const int id = s.nextListener++;
    s.listeners.emplace_back(id, std::move(fn));
    return id;
}

void RemoveLogListener(int id)
{
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.listeners.erase(std::remove_if(s.listeners.begin(), s.listeners.end(), [id](const auto& l) { return l.first == id; }),
                      s.listeners.end());
}

void LogEnsureFailed(LogCat c, const char* expr, const char* file, int line, const char* func)
{
    const char* slash = file ? std::max(std::strrchr(file, '/'), std::strrchr(file, '\\')) : nullptr;
    SDL_LogMessage(LogCatToSdl(c), SDL_LOG_PRIORITY_ERROR, "ENSURE 실패: %s (%s:%d, %s)", expr, slash ? slash + 1 : file, line, func);
}

} // namespace ce
