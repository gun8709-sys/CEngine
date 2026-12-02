#include "HotReload.h"

#include "EditorContext.h"
#include "ProjectTools.h"

#include "ce/GC.h"
#include "ce/Log.h"
#include "ce/Project.h"
#include "ce/Reflection.h"
#include "ce/World.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace ce::editor::HotReload {

namespace fs = std::filesystem;
namespace PT = ProjectTools;

namespace {

fs::path P(const std::string& s) { return fs::path(reinterpret_cast<const char8_t*>(s.c_str())); }
std::string S(const fs::path& p)
{
    const std::u8string u = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

// Source/ 상태 요약: 파일 목록(추가·삭제 → CMake 다시 구성)과 수정 시각
struct SourceSnapshot
{
    std::set<std::string> files;
    fs::file_time_type    newest{};
    bool operator==(const SourceSnapshot& o) const { return files == o.files && newest == o.newest; }
};

SourceSnapshot ScanSources()
{
    SourceSnapshot s;
    std::error_code ec;
    const fs::path src = P(Project::ProjectDir()) / "Source";
    for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = S(it->path().extension());
        for (char& c : ext) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".inl") continue;
        std::string key = S(it->path());
        for (char& c : key) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c))); // vcxproj 목록과 비교 (대소문자 무시)
        s.files.insert(std::move(key));
        const auto t = it->last_write_time(ec);
        if (!ec && t > s.newest) s.newest = t;
    }
    return s;
}

// 빌드 트리의 <이름>Module.vcxproj 에 들어 있는 소스 목록 (CMake 가 마지막으로 구성한 것). 못 읽으면 false
bool ReadConfiguredFiles(std::set<std::string>& out)
{
    const std::string vcx = PT::ProjectDirOf(Project::ProjectFile()) + "/Intermediate/Build/Engine/" + Project::ProjectName() + "Module.vcxproj";
    std::string text;
    if (SDL_IOStream* io = SDL_IOFromFile(vcx.c_str(), "rb")) {
        const Sint64 n = SDL_GetIOSize(io);
        text.resize(static_cast<size_t>(n > 0 ? n : 0));
        if (n > 0) SDL_ReadIO(io, text.data(), text.size());
        SDL_CloseIO(io);
    }
    if (text.empty()) return false;
    out.clear();
    for (const char* tag : { "<ClCompile Include=\"", "<ClInclude Include=\"" }) {
        for (size_t p = text.find(tag); p != std::string::npos; p = text.find(tag, p + 1)) {
            const size_t b = p + std::strlen(tag), e = text.find('"', b);
            if (e == std::string::npos) break;
            std::string f = text.substr(b, e - b);
            for (char& c : f) c = c == '\\' ? '/' : static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
            out.insert(std::move(f));
        }
    }
    return true;
}

struct Global
{
    Status status;
    std::string projectFile;
    std::string dllPath;    // 빌드 결과 (Binaries/<구성>/<이름>Module.dll)
    fs::file_time_type loadedDllTime{};
    int  loadSerial = 0;
    // 지금 등록된 모듈 타입 (이름 → TypeInfo) · 지금까지 모듈이 등록한 모든 TypeInfo (이전 세대 포함)
    std::unordered_map<std::string, const TypeInfo*> current;
    std::set<const TypeInfo*> everModule;
    void* module = nullptr; // 지금 쓰는 DLL (HMODULE)

    // 빌드 스레드
    std::thread             worker;
    std::atomic<bool>       workerDone{ false };
    bool                    workerOk = false;
    std::string             workerErr;
    std::mutex              lineMutex;
    std::vector<std::string> lines;
    std::string             firstError;
    std::chrono::steady_clock::time_point compileStart;
    bool                    compileAgain = false;
    std::string             pendingReason;

    // 라이브 코딩 감시
    SourceSnapshot builtSources;   // 마지막 컴파일을 시작한 시점의 소스
    SourceSnapshot seenSources;    // 마지막 검사 결과
    uint64_t       lastScanTicks = 0;
    uint64_t       lastChangeTicks = 0;
    // 빌드 트리(vcxproj)가 구성된 소스 파일 목록. 모르면(세션 첫 컴파일·실패 뒤) CMake 구성부터 한다
    // (/p:BuildProjectReferences=false 라 ZERO_CHECK 가 돌지 않아 GLOB 변경이 반영되지 않는다)
    std::set<std::string> configuredFiles;
    bool                  configuredKnown = false;
    std::set<std::string> compilingFiles; // 지금 컴파일 중인 소스 목록 (성공하면 configuredFiles 로)
    bool                  compilingRegenerate = false;
};

Global& G()
{
    static Global g;
    return g;
}

std::string SettingsFile() { return Project::SavedDir() + "/Config/HotReload.ini"; }

void SaveSettings()
{
    std::error_code ec;
    fs::create_directories(P(Project::SavedDir() + "/Config"), ec);
    std::ofstream f(P(SettingsFile()), std::ios::binary | std::ios::trunc);
    f << "liveCoding=" << (G().status.liveCoding ? 1 : 0) << "\n";
}

void LoadSettings()
{
    std::ifstream f(P(SettingsFile()), std::ios::binary);
    std::string line;
    while (std::getline(f, line))
        if (line.rfind("liveCoding=", 0) == 0) G().status.liveCoding = line.size() > 11 && line[11] == '1';
}

#ifdef _WIN32


std::string LastErrorText(DWORD code)
{
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string out;
    if (buf) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
        out.resize(static_cast<size_t>(n > 0 ? n - 1 : 0));
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, buf, -1, out.data(), n, nullptr, nullptr);
        LocalFree(buf);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out + " (" + std::to_string(code) + ")";
}

bool InModule(HMODULE module, const void* address)
{
    HMODULE owner = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(address), &owner) &&
           owner == module;
}
#endif

// 이전 실행이 남긴 복사본 정리 (다른 에디터가 쓰는 것은 잠겨 있어 지워지지 않는다)
void CleanOldCopies(const fs::path& dir)
{
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code rec;
        fs::remove_all(it->path(), rec);
    }
}

// 빌드 결과를 HotReload/<pid>-<번호>/ 로 복사해 불러온다 (원본은 잠기지 않아 다음 빌드가 덮어쓸 수 있다).
// 성공하면 이전 모듈 타입을 새 것으로 교체·정리하고 교체된 타입 수를 돌려준다. 실패 -1
int LoadModuleCopy(std::string& err)
{
#ifdef _WIN32
    Global& g = G();
    std::error_code ec;
    const fs::path src = P(g.dllPath);
    const fs::path dir = src.parent_path() / "HotReload" / (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++g.loadSerial));
    fs::create_directories(dir, ec);
    const fs::path dst = dir / src.filename();
    if (!fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec)) {
        err = "DLL 복사 실패: " + ec.message();
        return -1;
    }
    fs::path pdb = src;
    pdb.replace_extension(".pdb");
    if (fs::exists(pdb, ec)) fs::copy_file(pdb, dir / pdb.filename(), fs::copy_options::overwrite_existing, ec); // 실패해도 진행 (디버그 정보만 없음)
    const auto srcTime = fs::last_write_time(src, ec);

    // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 는 역슬래시 절대 경로가 필요하다
    fs::path native = dst;
    native.make_preferred();
    const uint64_t birthMark = GC::BirthMark();
    TypeRegistry::BeginModuleLoad();
    HMODULE h = LoadLibraryExW(native.wstring().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const DWORD loadErr = h ? 0 : GetLastError();
    // 실패: DLL 이 이미 내려갔으면 그 TypeInfo 메모리는 MEM_FREE — 그것만 되돌린다 (엔진 타입은 그대로)
    TypeRegistry::ModuleLoadResult r = TypeRegistry::EndModuleLoad(h != nullptr, [](const TypeInfo* t) {
        MEMORY_BASIC_INFORMATION mbi{};
        return VirtualQuery(t, &mbi, sizeof(mbi)) == 0 || mbi.State == MEM_FREE;
    });
    if (!h) {
        // 실패한 DLL 의 정적 초기화가 만든 오브젝트(CDO 의 하위 객체 등)도 vtable 이 사라졌다. GC 가 마크·집계 중 가상 함수를 부르지 않게
        // 로드 뒤에 생긴 것 중 메모리가 풀렸거나 vptr 이 풀린 영역을 가리키는 것만 목록에서 뺀다 (소멸하지 않음)
        auto freed = [](const void* p) {
            MEMORY_BASIC_INFORMATION mbi{};
            return VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT;
        };
        const size_t stale = GC::detail::ForgetBornAfter(birthMark, [&](const Object* o) {
            return freed(o) || freed(*reinterpret_cast<const void* const*>(o));
        });
        if (stale) CE_LOGW(HotReload, "로드에 실패한 모듈이 남긴 오브젝트 %zu개를 GC 목록에서 뺐습니다", stale);
        err = "모듈 DLL 로드 실패: " + LastErrorText(loadErr);
        return -1;
    }
    g.module = h;
    g.loadedDllTime = srcTime; // 로드가 성공한 뒤에만 (실패 뒤 "바뀐 코드 없음" 으로 착각하지 않게)
    // 이번 DLL 안에 정의된 타입만 모듈 타입으로 본다 (모듈 초기화 중 처음 등록된 엔진 타입 제외)
    std::unordered_map<std::string, const TypeInfo*> next;
    for (TypeInfo* t : r.registered)
        if (InModule(h, t)) next[t->name] = t;
    // 새 DLL 에 없는 이전 클래스는 목록에서 뺀다 (이미 붙은 컴포넌트는 이전 코드로 계속 동작)
    for (const auto& [name, old] : g.current)
        if (!next.count(name) && TypeRegistry::Find(name) == old) {
            TypeRegistry::Unregister(*old);
            CE_LOGW(HotReload, "모듈에서 클래스가 사라졌습니다: %s (이미 붙은 컴포넌트는 이전 코드로 남습니다)", name.c_str());
        }
    int replaced = 0;
    for (const auto& [name, t] : next) {
        g.everModule.insert(t);
        if (g.current.count(name)) ++replaced;
    }
    g.current = std::move(next);
    g.status.moduleTypes.clear();
    for (const auto& [name, t] : g.current) g.status.moduleTypes.push_back(name);
    std::sort(g.status.moduleTypes.begin(), g.status.moduleTypes.end());
    g.status.modulePath = S(dst);
    return replaced;
#else
    err = "핫 리로드는 Windows 에디터에서만 지원합니다";
    return -1;
#endif
}

int ApplyToWorlds(EditorContext& ctx)
{
    Global& g = G();
    auto remap = [&g](const TypeInfo& t) -> const TypeInfo* {
        if (!g.everModule.count(&t)) return nullptr;
        const TypeInfo* now = TypeRegistry::Find(t.name);
        return now != &t ? now : nullptr;
    };
    int n = ctx.EditorWorld().ReplaceComponentTypes(remap);
    if (World* play = ctx.PlayWorld()) n += play->ReplaceComponentTypes(remap);
    return n;
}

#ifdef _WIN32
// 객체의 vtable 포인터 (MSVC: 다형 클래스 객체의 첫 포인터). 단일 상속 Object 계열만 쓴다
const void* VPtr(const Object& o) { return *reinterpret_cast<const void* const*>(&o); }
#endif

VTableReport CheckVTablesImpl(EditorContext& ctx)
{
    VTableReport r;
#ifdef _WIN32
    Global& g = G();
    if (!g.module) return r;
    const HMODULE mod = static_cast<HMODULE>(g.module);
    auto bad = [&r](std::string line) {
        if (r.problems.size() < 20) r.problems.push_back(std::move(line));
    };
    // 1) 지금 모듈 클래스의 CDO: 새 DLL factory 로 만들어져 vtable 이 새 DLL 안에 있어야 한다
    for (const auto& [name, t] : g.current) {
        if (!t->factory) continue;
        const Object* cdo = t->DefaultObject();
        if (!cdo) continue;
        ++r.cdos;
        if (!InModule(mod, VPtr(*cdo)) || &cdo->GetType() != t) {
            ++r.staleCdos;
            bad("CDO " + name + ": vtable 이 지금 모듈 밖");
        }
    }
    // 2) 월드의 모듈 클래스 컴포넌트: 타입이 지금 등록된 것이고 vtable 이 새 DLL 안에 있어야 한다
    auto scan = [&](World& w, const char* label) {
        w.ForEach([&](GameObject& go) {
            for (const auto& c : go.Components()) {
                const TypeInfo& t = c->GetType();
                if (!g.everModule.count(&t)) continue;
                const auto cur = g.current.find(t.name);
                if (cur == g.current.end()) { ++r.removedClass; continue; } // 새 DLL 에서 사라진 클래스: 이전 코드로 남는 것이 정상
                ++r.instances;
                if (cur->second != &t || !InModule(mod, VPtr(*c))) {
                    ++r.stale;
                    bad(std::string(label) + " " + go.name + "/" + t.name + ": 이전 DLL vtable");
                }
            }
            return true;
        });
    };
    scan(ctx.EditorWorld(), "에디터");
    if (World* play = ctx.PlayWorld()) scan(*play, "플레이");
#else
    (void)ctx;
#endif
    return r;
}

void StartWorker(bool regenerate)
{
    Global& g = G();
    g.workerDone = false;
    g.workerOk = false;
    g.workerErr.clear();
    g.firstError.clear();
    g.compileStart = std::chrono::steady_clock::now();
    g.status.state = State::Compiling;
    g.status.message = "컴파일 중...";
    const std::string file = g.projectFile;
    g.worker = std::thread([file, regenerate] {
        Global& gg = G();
        std::string err;
        const bool ok = PT::BuildModule(file, PT::RunningConfig(), regenerate, err, [](const std::string& line) {
            std::lock_guard<std::mutex> lock(G().lineMutex);
            G().lines.push_back(line);
        });
        gg.workerOk = ok;
        gg.workerErr = err;
        gg.workerDone = true;
    });
}

void DrainLines()
{
    Global& g = G();
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(g.lineMutex);
        lines.swap(g.lines);
    }
    for (const std::string& l : lines) {
        if (l.find_first_not_of(" \t\r\n") == std::string::npos) continue; // MSBuild 빈 줄
        if (l.find(": error") != std::string::npos || l.find(" error ") != std::string::npos) {
            if (g.firstError.empty()) g.firstError = l;
            CE_LOGE(HotReload, "%s", l.c_str());
        } else if (l.find(": warning") != std::string::npos) {
            CE_LOGW(HotReload, "%s", l.c_str());
        } else {
            CE_LOGI(HotReload, "%s", l.c_str());
        }
    }
}

void FinishCompile(EditorContext& ctx)
{
    Global& g = G();
    g.worker.join();
    DrainLines();
    g.status.lastBuildSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - g.compileStart).count();
    ++g.status.finishedCompiles;
    if (!g.workerOk) {
        g.configuredKnown = false; // 구성이 실패했을 수도 있으니 다음 컴파일은 CMake 구성부터
        g.status.state = State::Failed;
        g.status.lastOk = false;
        g.status.message = g.workerErr + (g.firstError.empty() ? "" : "\n" + g.firstError);
        CE_LOGE(HotReload, "컴파일 실패 (%.1f초): %s — 이전 코드로 계속 동작합니다", g.status.lastBuildSeconds, g.workerErr.c_str());
        return;
    }
    g.configuredFiles = g.compilingFiles;
    g.configuredKnown = true;
    std::error_code ec;
    const auto t = fs::last_write_time(P(g.dllPath), ec);
    if (!ec && t == g.loadedDllTime && !g.status.modulePath.empty()) {
        g.status.state = State::Idle;
        g.status.lastOk = true;
        g.status.message = "바뀐 코드 없음 (모듈이 최신)";
        CE_LOGI(HotReload, "컴파일 완료 (%.1f초): 바뀐 코드가 없습니다", g.status.lastBuildSeconds);
        return;
    }
    std::string err;
    const int types = LoadModuleCopy(err);
    if (types < 0) {
        g.status.state = State::Failed;
        g.status.lastOk = false;
        g.status.message = err;
        CE_LOGE(HotReload, "%s", err.c_str());
        return;
    }
    const int comps = ApplyToWorlds(ctx);
    g.status.vtables = CheckVTablesImpl(ctx);
    for (const std::string& p : g.status.vtables.problems) CE_LOGE(HotReload, "vtable 점검: %s", p.c_str());
    ++g.status.reloadCount;
    g.status.lastReplacedTypes = types;
    g.status.lastReplacedComponents = comps;
    g.status.state = State::Idle;
    g.status.lastOk = true;
    char msg[256];
    SDL_snprintf(msg, sizeof(msg), "핫 리로드 #%d 완료 — 클래스 %d개 · 컴포넌트 %d개 교체 (%.1f초)%s", g.status.reloadCount, types, comps,
                 g.status.lastBuildSeconds, ctx.IsPlayingInEditor() ? " · 플레이 중 적용" : "");
    g.status.message = msg;
    CE_LOGI(HotReload, "%s", msg);
}

} // namespace

void Initialize()
{
    Global& g = G();
#ifdef _WIN32
    if (Project::CompiledProjectName().empty() || Project::IsPackaged()) return; // 엔진 기본 에디터: 모듈 없음
    g.projectFile = Project::ProjectFile();
    g.dllPath = PT::ModuleDllPath(g.projectFile, PT::RunningConfig());
    g.status.state = State::Idle;
    LoadSettings();
    CleanOldCopies(P(g.dllPath).parent_path() / "HotReload");
    g.builtSources = g.seenSources = ScanSources();
    g.configuredKnown = ReadConfiguredFiles(g.configuredFiles);
    std::error_code ec;
    // VS 에서 에디터만 빌드하고 띄운 경우 등: 소스가 DLL 보다 새로우면 "소스 바뀜" 으로 표시 (라이브 코딩이면 곧 컴파일)
    if (fs::exists(P(g.dllPath), ec) && g.builtSources.newest > fs::last_write_time(P(g.dllPath), ec)) g.builtSources.newest = {};
    if (!fs::exists(P(g.dllPath), ec)) {
        g.status.message = "모듈 DLL 이 아직 없습니다 — 컴파일하면 불러옵니다";
        CE_LOGW(HotReload, "모듈 DLL 이 없습니다: %s", g.dllPath.c_str());
        return;
    }
    std::string err;
    if (LoadModuleCopy(err) < 0) {
        g.status.state = State::Failed;
        g.status.lastOk = false;
        g.status.message = err;
        CE_LOGE(HotReload, "%s", err.c_str());
        return;
    }
    g.status.message = "모듈 로드: 클래스 " + std::to_string(g.current.size()) + "개";
    CE_LOGI(HotReload, "프로젝트 모듈 로드: %s (클래스 %zu개, 라이브 코딩 %s)", g.status.modulePath.c_str(), g.current.size(),
            g.status.liveCoding ? "켬" : "끔");
#endif
}

void Shutdown()
{
    Global& g = G();
    if (g.worker.joinable()) {
        PT::CancelAllProcesses(); // 빌드 중이면 자식 cmake·MSBuild 를 끝내고 (기다리면 수십 초 멈춘다)
        g.worker.join();
    }
}

bool Compile(const char* reason)
{
    Global& g = G();
    if (g.status.state == State::Unavailable) return false;
    if (g.status.state == State::Compiling) {
        g.compileAgain = true;
        g.pendingReason = reason ? reason : "";
        return true;
    }
    const SourceSnapshot now = ScanSources();
    // 빌드 트리가 구성된 목록과 다르거나 모르면 CMake 구성부터 (파일 추가·삭제, 에디터 밖 sync, 이전 구성 실패)
    const bool regenerate = !g.configuredKnown || now.files != g.configuredFiles;
    g.compilingFiles = now.files;
    g.builtSources = g.seenSources = now;
    g.status.sourcesChanged = false;
    CE_LOGI(HotReload, "컴파일 시작 (%s)%s", reason ? reason : "요청", regenerate ? " — 소스 파일 목록이 바뀌어 CMake 구성부터" : "");
    StartWorker(regenerate);
    return true;
}

void SetLiveCoding(bool enable)
{
    Global& g = G();
    if (g.status.liveCoding == enable) return;
    g.status.liveCoding = enable;
    SaveSettings();
    CE_LOGI(HotReload, "라이브 코딩 %s", enable ? "켬 (Source/ 저장 시 자동 컴파일)" : "끔");
}

void Tick(EditorContext& ctx)
{
    Global& g = G();
    if (g.status.state == State::Unavailable) return;
    if (g.status.state == State::Compiling) {
        DrainLines();
        if (g.workerDone) {
            FinishCompile(ctx);
            if (g.compileAgain) {
                g.compileAgain = false;
                Compile(g.pendingReason.empty() ? "대기 중이던 요청" : g.pendingReason.c_str());
            }
        }
        return;
    }
    // Source/ 감시 (0.5초마다). 바뀐 뒤 0.4초 조용하면 라이브 코딩 컴파일 (편집기의 연속 저장을 한 번으로)
    const uint64_t nowTicks = SDL_GetTicks();
    if (nowTicks - g.lastScanTicks >= 500) {
        g.lastScanTicks = nowTicks;
        SourceSnapshot s = ScanSources();
        if (!(s == g.seenSources)) {
            g.seenSources = std::move(s);
            g.lastChangeTicks = nowTicks;
        }
        g.status.sourcesChanged = !(g.seenSources == g.builtSources);
    }
    if (g.status.liveCoding && g.status.sourcesChanged && nowTicks - g.lastChangeTicks >= 400) Compile("라이브 코딩: 소스 저장 감지");
}

VTableReport CheckVTables(EditorContext& ctx) { return CheckVTablesImpl(ctx); }
const Status& GetStatus() { return G().status; }
bool          IsCompiling() { return G().status.state == State::Compiling; }

const char* StateName(State s)
{
    switch (s) {
    case State::Unavailable: return "사용 불가";
    case State::Idle: return "대기";
    case State::Compiling: return "컴파일 중";
    case State::Failed: return "실패";
    }
    return "?";
}

} // namespace ce::editor::HotReload
