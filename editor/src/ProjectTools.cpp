#include "ProjectTools.h"

#include "ce/Log.h"
#include "ce/Project.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cctype>
#include <filesystem>
#include <system_error>

#ifndef CE_CMAKE_COMMAND
#define CE_CMAKE_COMMAND "cmake"
#endif
#ifndef CE_CMAKE_GENERATOR
#define CE_CMAKE_GENERATOR ""
#endif

namespace ce::editor::ProjectTools {

namespace fs = std::filesystem;

namespace {

fs::path P(const std::string& s) { return fs::path(reinterpret_cast<const char8_t*>(s.c_str())); }

std::string S(const fs::path& p)
{
    const std::u8string u = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string Slashes(std::string p)
{
    std::replace(p.begin(), p.end(), '\\', '/');
    while (p.size() > 3 && p.back() == '/') p.pop_back();
    return p;
}

bool Exists(const std::string& p)
{
    std::error_code ec;
    return fs::exists(P(p), ec);
}

fs::file_time_type MTime(const fs::path& p)
{
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return ec ? fs::file_time_type::min() : t;
}

bool WriteText(const std::string& path, const std::string& text)
{
    std::error_code ec;
    fs::create_directories(P(path).parent_path(), ec);
    return detail::WriteTextFile(path, text);
}

// 줄 끝을 CRLF 로 (엔진 소스 규칙과 같게 — 생성 파일을 그대로 제출해도 되게)
std::string Crlf(const std::string& lf)
{
    std::string out;
    out.reserve(lf.size() + lf.size() / 16);
    for (char c : lf) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

std::string Replace(std::string s, const std::string& from, const std::string& to)
{
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}

std::string Lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// 자식 프로세스를 띄워 출력 줄을 실시간으로 넘긴다. 종료 코드 반환 (실행 실패 -1)
[[maybe_unused]] int RunStreamingSdl(const std::vector<std::string>& args, const LineFn& log)
{
    std::vector<const char*> argv;
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* p = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!p) {
        if (log) log(std::string("실행 실패: ") + args[0] + " — " + SDL_GetError());
        return -1;
    }
    SDL_IOStream* out = SDL_GetProcessOutput(p);
    std::string pending;
    char buf[4096];
    int code = -1;
    bool exited = false;
    // 파이프 EOF 만 기다리면 안 된다: MSBuild 노드처럼 출력 핸들을 물려받은 손자 프로세스가 남으면 EOF 가 오지 않는다.
    // 자식이 끝났는지 따로 보고, 끝난 뒤에는 남은 출력만 비우고 나온다
    for (int idleAfterExit = 0;;) {
        const size_t n = out ? SDL_ReadIO(out, buf, sizeof(buf)) : 0;
        if (n == 0) {
            if (!out || SDL_GetIOStatus(out) != SDL_IO_STATUS_NOT_READY) break; // EOF·오류
            if (!exited) exited = SDL_WaitProcess(p, false, &code);
            if (exited && ++idleAfterExit > 20) break; // 끝난 뒤 100ms 동안 더 나온 게 없으면
            SDL_Delay(5);
            continue;
        }
        idleAfterExit = 0;
        pending.append(buf, n);
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (log) log(line);
        }
    }
    if (!pending.empty() && log) log(pending);
    if (!exited) SDL_WaitProcess(p, true, &code);
    SDL_DestroyProcess(p);
    return code;
}

std::string RecentFile()
{
    char* pref = SDL_GetPrefPath("CustomEngine", "Editor");
    std::string path = pref ? std::string(pref) + "RecentProjects.json" : std::string();
    SDL_free(pref);
    return path;
}

std::vector<std::string> ReadRecent()
{
    std::vector<std::string> out;
    std::string text;
    const std::string f = RecentFile();
    if (f.empty() || !detail::ReadTextFile(f, text)) return out;
    auto j = detail::json::parse(text, nullptr, false);
    if (!j.is_object() || !j["projects"].is_array()) return out;
    for (const auto& v : j["projects"])
        if (v.is_string()) out.push_back(v.get<std::string>());
    return out;
}

void WriteRecent(const std::vector<std::string>& list)
{
    const std::string f = RecentFile();
    if (f.empty()) return;
    detail::json j = detail::json::object();
    j["projects"] = list;
    detail::WriteTextFile(f, j.dump(2));
}

bool SameFile(const std::string& a, const std::string& b) { return SDL_strcasecmp(Slashes(a).c_str(), Slashes(b).c_str()) == 0; }


constexpr const char* kSampleComponentH = R"CE(#pragma once
#include "ce/Components.h"

// 프로젝트 C++ 컴포넌트 예시 — 에디터 Details 의 "컴포넌트 추가" 메뉴에 "@DISPLAY@" 로 나온다.
// 새 컴포넌트는 에디터 메뉴 파일 > 새 C++ 컴포넌트 또는 같은 형식으로 Source/@PROJECT@/ 에 추가하고 다시 빌드한다.
class @CLASS@ : public ce::Component
{
    CE_CLASS(@CLASS@, ce::Component)
public:
    float degreesPerSecond = 90.0f; // Y 축 회전 속도
    float bobHeight = 0.25f;        // 위아래 흔들림 높이 (m)
    float bobSpeed = 2.0f;          // 흔들림 속도 (Hz 비슷)

    void BeginPlay() override;
    void Tick(float dt) override;

private:
    float m_time = 0.0f;
    float m_baseY = 0.0f;
};
)CE";

constexpr const char* kSampleComponentCpp = R"CE(#include "@CLASS@.h"

#include "ce/Console.h"
#include "ce/GameObject.h"

#include <cmath>

// 개발용 콘솔 변수·명령 예시 (docs/CONSOLE.md) — 에디터 Output Log 아래 입력 줄(` 키)에서
//   @CLASS@.speedScale 3      회전 속도 배율 바꾸기 (이름만 치면 현재 값)
//   @CLASS@.hello 철수         명령 실행
CE_CONSOLE_VAR(float, g_@CLASS@SpeedScale, "@CLASS@.speedScale", 1.0f, "@DISPLAY@ 회전 속도 배율");

CE_CONSOLE_COMMAND("@CLASS@.hello", "[name:string]", "콘솔 명령 예시: 인사")
{
    out.Print("안녕하세요, %s!", args.Str("name", "@PROJECT@").c_str());
}

CE_IMPLEMENT_CLASS(@CLASS@, "@DISPLAY@")
{
    type.Property(&@CLASS@::degreesPerSecond, "degreesPerSecond", "초당 회전(도)").Speed(1.0f);
    type.Property(&@CLASS@::bobHeight, "bobHeight", "흔들림 높이").Speed(0.01f);
    type.Property(&@CLASS@::bobSpeed, "bobSpeed", "흔들림 속도").Speed(0.05f);
    // 실행 상태: 저장되지 않고 핫 리로드 때만 새 객체로 이어받는다 (흔들림 기준 높이가 리로드마다 밀리지 않게)
    type.Transient(&@CLASS@::m_time, "m_time");
    type.Transient(&@CLASS@::m_baseY, "m_baseY");
}

void @CLASS@::BeginPlay()
{
    m_baseY = Owner()->position.y;
}

void @CLASS@::Tick(float dt)
{
    m_time += dt;
    ce::GameObject* go = Owner();
    go->rotation.y += degreesPerSecond * g_@CLASS@SpeedScale * dt;
    go->position.y = m_baseY + bobHeight * std::sin(m_time * bobSpeed * 6.2831853f);
}
)CE";

constexpr const char* kEmptyComponentH = R"CE(#pragma once
#include "ce/Components.h"

class @CLASS@ : public ce::Component
{
    CE_CLASS(@CLASS@, ce::Component)
public:
    // 리플렉션 속성은 .cpp 의 CE_IMPLEMENT_CLASS 블록에 등록하면 Details·씬 저장·실행 취소에 쓰인다
    float value = 1.0f;

    void BeginPlay() override;
    void Tick(float dt) override;
};
)CE";

constexpr const char* kEmptyComponentCpp = R"CE(#include "@CLASS@.h"

#include "ce/GameObject.h"

CE_IMPLEMENT_CLASS(@CLASS@, "@DISPLAY@")
{
    type.Property(&@CLASS@::value, "value", "값").Speed(0.1f);
}

void @CLASS@::BeginPlay()
{
}

void @CLASS@::Tick(float dt)
{
    (void)dt;
}
)CE";

constexpr const char* kIgnore = "Binaries/\nIntermediate/\nSaved/\nPackaged/\n*.slnx\n*.sln\n.vs/\n";

std::string Fill(const char* templ, const std::string& project, const std::string& cls, const std::string& display)
{
    std::string s = templ;
    s = Replace(s, "@PROJECT@", project);
    s = Replace(s, "@CLASS@", cls);
    s = Replace(s, "@DISPLAY@", display);
    return Crlf(s);
}

bool CopyDir(const fs::path& from, const fs::path& to, std::string& err)
{
    std::error_code ec;
    fs::create_directories(to, ec);
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        err = "복사 실패: " + S(from) + " → " + S(to) + " (" + ec.message() + ")";
        return false;
    }
    // P4 에서 받은 파일은 읽기 전용 → 새 프로젝트에서는 고칠 수 있게
    for (auto it = fs::recursive_directory_iterator(to, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, ec);
    return true;
}

// CMake 가 만든 솔루션을 프로젝트 루트로 옮겨 쓰면서 상대 경로를 고친다 (.slnx: Path="..", .sln: Project(..) = "이름", "경로", ..)
std::string RebaseSolutionKey(const std::string& text, const std::string& key, const std::string& prefix)
{
    std::string out;
    out.reserve(text.size() + 1024);
    size_t i = 0;
    while (i < text.size()) {
        const size_t at = text.find(key, i);
        if (at == std::string::npos) {
            out.append(text, i, std::string::npos);
            break;
        }
        out.append(text, i, at + key.size() - i);
        const size_t start = at + key.size();
        const size_t end = text.find('"', start);
        if (end == std::string::npos) {
            out.append(text, start, std::string::npos);
            break;
        }
        std::string path = text.substr(start, end - start);
        const bool looksPath = path.find(".vcxproj") != std::string::npos || path.find(".csproj") != std::string::npos ||
                               path.find(".vcxitems") != std::string::npos;
        const bool absolute = path.size() > 1 && (path[1] == ':' || path[0] == '\\' || path[0] == '/');
        if (looksPath && !absolute) path = prefix + path;
        out += path;
        i = end;
    }
    return out;
}

// .slnx 는 Path="..." 와 BuildDependency Project="..." 둘 다, .sln 은 Project(..) = "이름", "경로" 형식
std::string RebaseSolution(const std::string& text, bool slnx, const std::string& prefix)
{
    if (!slnx) return RebaseSolutionKey(text, "\", \"", prefix);
    return RebaseSolutionKey(RebaseSolutionKey(text, "Path=\"", prefix), "Project=\"", prefix);
}

} // namespace

const char* RunningConfig()
{
#ifdef NDEBUG
    return "Release";
#else
    return "Debug";
#endif
}

std::string EngineEditorExe()
{
    if (Project::CompiledProjectName().empty()) {
        const char* base = SDL_GetBasePath();
        return std::string(base ? base : "") + "ce_editor.exe";
    }
    return Project::EngineDir() + "/build/bin/" + RunningConfig() + "/ce_editor.exe";
}

std::string DefaultProjectsDir()
{
    // 문서 폴더가 OneDrive 등 동기화 폴더면 빌드 산출물(Intermediate·Binaries, 수 GB)이 업로드되므로 사용자 폴더 바로 아래로
    const char* docs = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
    std::string d = docs ? Slashes(docs) : std::string();
    if (d.empty() || d.find("OneDrive") != std::string::npos || d.find("Dropbox") != std::string::npos) {
        const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME);
        d = home ? Slashes(home) : std::string("C:");
    }
    return d + "/CustomEngine Projects";
}

bool IsValidProjectName(const std::string& name, std::string* why)
{
    auto fail = [&](const char* m) {
        if (why) *why = m;
        return false;
    };
    if (name.empty()) return fail("이름을 입력하세요");
    if (name.size() > 40) return fail("40자 이하로");
    if (!std::isalpha(static_cast<unsigned char>(name[0]))) return fail("영문자로 시작해야 합니다");
    for (char c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return fail("영문·숫자·_ 만 쓸 수 있습니다 (C++ 모듈 이름으로도 쓰임)");
    static const char* reserved[] = { "ce", "ce_editor", "ce_game", "ce_engine", "imgui", "Engine", "SDL3", "box2d" };
    for (const char* r : reserved)
        if (SDL_strcasecmp(name.c_str(), r) == 0) return fail("엔진이 쓰는 이름입니다");
    return true;
}

std::string SampleProjectFile() { return Project::EngineDir() + "/Samples/BotShowcase/BotShowcase.ceproject"; }

std::string ProjectDirOf(const std::string& projectFile) { return S(P(Slashes(projectFile)).parent_path()); }
std::string ProjectNameOf(const std::string& projectFile) { return S(P(projectFile).stem()); }

bool HasSource(const std::string& projectFile)
{
    const fs::path src = P(ProjectDirOf(projectFile)) / "Source";
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec) && Lower(S(it->path().extension())) == ".cpp") return true;
    return false;
}

std::string SolutionPath(const std::string& projectFile) { return ProjectDirOf(projectFile) + "/" + ProjectNameOf(projectFile) + ".slnx"; }

std::string ProjectEditorExe(const std::string& projectFile, const char* config)
{
    return ProjectDirOf(projectFile) + "/Binaries/" + config + "/" + ProjectNameOf(projectFile) + "Editor.exe";
}

std::string ProjectGameExe(const std::string& projectFile, const char* config)
{
    return ProjectDirOf(projectFile) + "/Binaries/" + config + "/" + ProjectNameOf(projectFile) + ".exe";
}

bool NeedsBuild(const std::string& projectFile, const char* config, std::string* reason)
{
    auto why = [&](const std::string& m) {
        if (reason) *reason = m;
        return true;
    };
    const fs::path exe = P(ProjectEditorExe(projectFile, config));
    if (!Exists(S(exe))) return why("프로젝트 에디터(" + S(exe.filename()) + ")가 아직 빌드되지 않았습니다");
    const fs::path dll = P(ModuleDllPath(projectFile, config));
    if (HasSource(projectFile) && !Exists(S(dll))) return why("프로젝트 모듈(" + S(dll.filename()) + ")이 아직 빌드되지 않았습니다");
    // 소스는 모듈 DLL(핫 리로드로 에디터 exe 보다 자주 바뀐다)과 견준다
    const auto exeTime = Exists(S(dll)) ? std::max(MTime(dll), MTime(exe)) : MTime(exe);
    std::error_code ec;
    const fs::path src = P(ProjectDirOf(projectFile)) / "Source";
    for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string ext = Lower(S(it->path().extension()));
        if ((ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".inl") && MTime(it->path()) > exeTime)
            return why("소스가 바뀌었습니다: " + S(it->path().filename()));
    }
    // 엔진이 다시 빌드됐으면 (엔진 에디터가 프로젝트 에디터보다 새것) 프로젝트도 다시 빌드
    const fs::path engineExe = P(Project::EngineDir() + "/build/bin/" + config + "/ce_editor.exe");
    if (Exists(S(engineExe)) && MTime(engineExe) > MTime(exe)) return why("엔진이 프로젝트 모듈보다 새로 빌드됐습니다");
    if (reason) reason->clear();
    return false;
}

bool CreateProject(const NewProjectOptions& opt, std::string& outProjectFile, std::string& err)
{
    std::string why;
    if (!IsValidProjectName(opt.name, &why)) {
        err = why;
        return false;
    }
    if (opt.parentDir.empty()) {
        err = "위치를 정하세요";
        return false;
    }
    const fs::path dir = P(Slashes(opt.parentDir)) / P(opt.name);
    std::error_code ec;
    if (fs::exists(dir, ec) && !fs::is_empty(dir, ec)) {
        err = "폴더가 이미 있고 비어 있지 않습니다: " + S(dir);
        return false;
    }
    fs::create_directories(dir / "Content" / "scenes", ec);
    if (ec) {
        err = "폴더를 만들 수 없습니다: " + S(dir) + " (" + ec.message() + ")";
        return false;
    }
    const std::string file = S(dir / P(opt.name + ".ceproject"));

    ProjectSettings ps;
    ps.gameName = opt.name;
    ps.identifier = "dev.customengine." + Lower(opt.name);
    ps.engineAssociation = Project::EngineDir();
    if (opt.templ == Template::Sample) {
        // 샘플 설정(시작 씬·창 크기 등)을 이어받는다
        std::string text;
        if (detail::ReadTextFile(SampleProjectFile(), text)) {
            auto j = detail::json::parse(text, nullptr, false);
            if (j.is_object()) detail::ReadProperties(ps, j);
        }
        ps.gameName = opt.name;
        ps.identifier = "dev.customengine." + Lower(opt.name);
        ps.engineAssociation = Project::EngineDir();
        if (!CopyDir(P(ProjectDirOf(SampleProjectFile())) / "Content", dir / "Content", err)) return false;
    }
    detail::json head = detail::json::object();
    head["fileVersion"] = 1;
    if (!WriteText(file, head.dump(2)) || !Project::SaveTo(ps, file)) {
        err = "프로젝트 파일을 쓸 수 없습니다: " + file;
        return false;
    }
    WriteText(S(dir / ".p4ignore"), Crlf(kIgnore));
    WriteText(S(dir / ".gitignore"), Crlf(kIgnore));
    if (opt.templ == Template::Cpp) {
        const std::string cls = opt.name + "Spinner";
        const fs::path src = dir / "Source" / P(opt.name);
        if (!WriteText(S(src / P(cls + ".h")), Fill(kSampleComponentH, opt.name, cls, opt.name + " 회전체")) ||
            !WriteText(S(src / P(cls + ".cpp")), Fill(kSampleComponentCpp, opt.name, cls, opt.name + " 회전체"))) {
            err = "소스 파일을 쓸 수 없습니다";
            return false;
        }
    }
    outProjectFile = Slashes(file);
    CE_LOGI(Editor, "새 프로젝트: %s (%s)", outProjectFile.c_str(),
            opt.templ == Template::Cpp ? "C++" : opt.templ == Template::Sample ? "샘플" : "빈 프로젝트");
    return true;
}

bool AddCppComponent(const std::string& projectFile, const std::string& className, std::string& outHeader, std::string& err)
{
    std::string why;
    if (!IsValidProjectName(className, &why)) {
        err = "클래스 이름: " + why;
        return false;
    }
    const std::string project = ProjectNameOf(projectFile);
    const fs::path src = P(ProjectDirOf(projectFile)) / "Source" / P(project);
    const fs::path h = src / P(className + ".h");
    const fs::path cpp = src / P(className + ".cpp");
    if (Exists(S(h)) || Exists(S(cpp))) {
        err = "이미 있습니다: " + S(h);
        return false;
    }
    if (!WriteText(S(h), Fill(kEmptyComponentH, project, className, className)) ||
        !WriteText(S(cpp), Fill(kEmptyComponentCpp, project, className, className))) {
        err = "파일을 쓸 수 없습니다: " + S(src);
        return false;
    }
    outHeader = S(h);
    CE_LOGI(Editor, "C++ 컴포넌트 추가: %s", outHeader.c_str());
    return true;
}

bool GenerateSolution(const std::string& projectFile, std::string& outSolution, std::string& err, const LineFn& log)
{
    const std::string dir = ProjectDirOf(projectFile);
    const std::string name = ProjectNameOf(projectFile);
    if (!Exists(projectFile)) {
        err = "프로젝트 파일이 없습니다: " + projectFile;
        return false;
    }
    std::string why;
    if (!IsValidProjectName(name, &why)) {
        err = "프로젝트 이름(" + name + ")을 C++ 모듈 이름으로 쓸 수 없습니다: " + why;
        return false;
    }
    const std::string engine = Slashes(Project::EngineDir());
    const std::string projFiles = dir + "/Intermediate/ProjectFiles";
    const std::string buildDir = dir + "/Intermediate/Build";
    // Source/<이름>/ 이 없으면 만든다 (빈 솔루션이라도 소스를 넣을 자리가 보이게)
    std::error_code ec;
    fs::create_directories(P(dir) / "Source" / P(name), ec);

    std::string cm;
    cm += "# 자동 생성 파일 — 고치지 마세요. 다시 만들기: 에디터 파일 > Visual Studio 솔루션 생성, 또는\n";
    cm += "#   ce_editor --generate-solution \"" + Slashes(projectFile) + "\"\n";
    cm += "cmake_minimum_required(VERSION 3.27)\n"; // $<COMPILE_ONLY:> (핫 리로드 모듈 DLL, cmake/CEProject.cmake)
    cm += "set(CE_PROJECT_NAME \"" + name + "\")\n";
    cm += "set(CE_PROJECT_DIR \"" + dir + "\")\n";
    cm += "set(CE_PROJECT_FILE \"" + Slashes(projectFile) + "\")\n";
    cm += "set(CE_RUNTIME_OUTPUT_DIR \"" + dir + "/Binaries\")\n";
    cm += "# 엔진 빌드가 받아 둔 외부 라이브러리 소스를 다시 받지 않고 쓴다 (빌드 결과물은 프로젝트 쪽에 따로)\n";
    cm += "foreach(_dep SDL3 JSON UFBX MESHOPTIMIZER BOX2D STB IMGUI IMGUIZMO)\n";
    cm += "    string(TOLOWER ${_dep} _lower)\n";
    cm += "    if(EXISTS \"" + engine + "/build/_deps/${_lower}-src\")\n";
    cm += "        set(FETCHCONTENT_SOURCE_DIR_${_dep} \"" + engine + "/build/_deps/${_lower}-src\")\n";
    cm += "    endif()\n";
    cm += "endforeach()\n";
    cm += "# 빌드 구성: Debug / Release(Development) / Shipping(출시용, 개발 도구 제외) — 엔진 cmake/BuildLevels.cmake\n";
    cm += "set(CMAKE_CONFIGURATION_TYPES \"Debug;Release;Shipping\" CACHE STRING \"\" FORCE)\n";
    cm += "project(" + name + " LANGUAGES C CXX)\n";
    cm += "file(GLOB_RECURSE CE_PROJECT_MODULE_SOURCES CONFIGURE_DEPENDS \"${CE_PROJECT_DIR}/Source/*.cpp\" \"${CE_PROJECT_DIR}/Source/*.h\")\n";
    cm += "add_subdirectory(\"" + engine + "\" Engine)\n";
    std::string oldCm; // 내용이 같으면 다시 쓰지 않는다 (mtime 이 바뀌면 CMake 가 전부 다시 생성)
    detail::ReadTextFile(projFiles + "/CMakeLists.txt", oldCm);
    if (oldCm != Crlf(cm) && !WriteText(projFiles + "/CMakeLists.txt", Crlf(cm))) {
        err = "CMakeLists 를 쓸 수 없습니다: " + projFiles;
        return false;
    }
    std::vector<std::string> args = { CE_CMAKE_COMMAND, "-S", projFiles, "-B", buildDir, "-Wno-dev", "-Wno-deprecated" }; // 외부 라이브러리 FetchContent 경고는 숨긴다
    const std::string gen = CE_CMAKE_GENERATOR;
    if (!gen.empty() && !Exists(buildDir + "/CMakeCache.txt")) {
        args.push_back("-G");
        args.push_back(gen);
        if (gen.rfind("Visual Studio", 0) == 0) {
            args.push_back("-A");
            args.push_back("x64");
        }
    }
    if (log) log("CMake 구성: " + projFiles);
    const int code = RunProcess(args, log);
    if (code != 0) {
        err = "CMake 구성 실패 (코드 " + std::to_string(code) + ")";
        return false;
    }
    // 빌드 트리의 솔루션 → 프로젝트 루트 <이름>.slnx / .sln
    for (const char* ext : { ".slnx", ".sln" }) {
        const std::string inner = buildDir + "/" + name + ext;
        std::string text;
        if (!detail::ReadTextFile(inner, text)) continue;
        const std::string outer = dir + "/" + name + ext;
        detail::EnsureWritable(outer);
        if (!detail::WriteTextFile(outer, RebaseSolution(text, std::string(ext) == ".slnx", "Intermediate/Build/"))) {
            err = "솔루션을 쓸 수 없습니다: " + outer;
            return false;
        }
        outSolution = outer;
        if (log) log("솔루션: " + outer);
        CE_LOGI(Editor, "솔루션 생성: %s", outer.c_str());
        return true;
    }
    err = "CMake 가 솔루션을 만들지 않았습니다 (생성기: " + gen + ")";
    return false;
}

bool BuildProject(const std::string& projectFile, const char* config, std::string& err, const LineFn& log)
{
    const std::string buildDir = ProjectDirOf(projectFile) + "/Intermediate/Build";
    std::string sln;
    // 매번 구성을 다시 돌린다 (몇 초): Source/ 에서 파일을 지우거나 더한 것을 빌드 전에 반영
    if (!GenerateSolution(projectFile, sln, err, log)) return false;
    if (log) log(std::string("빌드: ") + ProjectNameOf(projectFile) + "Editor (" + config + ")");
    std::vector<std::string> args = { CE_CMAKE_COMMAND, "--build", buildDir, "--config", config, "--target", "ce_editor", "--parallel" };
    if (std::string(CE_CMAKE_GENERATOR).rfind("Visual Studio", 0) == 0) // MSBuild: 노드 재사용 끔 (남은 노드가 출력 파이프를 붙잡지 않게)
        args.insert(args.end(), { "--", "/nodeReuse:false", "/v:minimal", "/nologo" });
    const int code = RunProcess(args, log);
    if (code != 0) {
        err = "빌드 실패 (코드 " + std::to_string(code) + ") — 출력의 error 줄을 확인하세요";
        return false;
    }
    // 모듈 DLL 은 에디터 exe 의 가져오기 라이브러리에 링크하므로 에디터 다음에 빌드한다 (빌드 의존은 걸지 않았다)
    if (HasSource(projectFile) && !BuildModule(projectFile, config, false, err, log)) return false;
    CE_LOGI(Editor, "프로젝트 빌드 완료: %s (%s)", ProjectEditorExe(projectFile, config).c_str(), config);
    return true;
}

std::string ModuleDllPath(const std::string& projectFile, const char* config)
{
    return ProjectDirOf(projectFile) + "/Binaries/" + config + "/" + ProjectNameOf(projectFile) + "Module.dll";
}

bool BuildModule(const std::string& projectFile, const char* config, bool regenerate, std::string& err, const LineFn& log)
{
    const std::string buildDir = ProjectDirOf(projectFile) + "/Intermediate/Build";
    if (regenerate || !Exists(buildDir + "/CMakeCache.txt")) {
        std::string sln;
        if (!GenerateSolution(projectFile, sln, err, log)) return false;
    }
    const std::string target = ProjectNameOf(projectFile) + "Module";
    if (log) log("빌드: " + target + " (" + config + ")");
    std::vector<std::string> args = { CE_CMAKE_COMMAND, "--build", buildDir, "--config", config, "--target", target, "--parallel" };
    // MSBuild: 참조 프로젝트(엔진 라이브러리 등) 최신 검사를 건너뛴다 — 모듈 소스만 컴파일·링크 (핫 리로드가 몇 초)
    if (std::string(CE_CMAKE_GENERATOR).rfind("Visual Studio", 0) == 0)
        args.insert(args.end(), { "--", "/nodeReuse:false", "/v:minimal", "/nologo", "/p:BuildProjectReferences=false" });
    const int code = RunProcess(args, log);
    if (code != 0) {
        err = "모듈 빌드 실패 (코드 " + std::to_string(code) + ") — 출력의 error 줄을 확인하세요";
        return false;
    }
    return true;
}

bool OpenSolution(const std::string& projectFile, std::string& err)
{
    std::string sln = SolutionPath(projectFile);
    if (!Exists(sln) && !GenerateSolution(projectFile, sln, err)) return false;
    if (!SDL_OpenURL(("file:///" + sln).c_str())) {
        err = std::string("솔루션을 열 수 없습니다: ") + SDL_GetError();
        return false;
    }
    return true;
}

bool LaunchDetached(const std::vector<std::string>& args)
{
    std::vector<const char*> argv;
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
    const std::string dir = ProjectDirOf(args[0]);
    SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, dir.c_str());
    SDL_Process* p = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!p) {
        CE_LOGE(Editor, "실행 실패 %s: %s", args[0].c_str(), SDL_GetError());
        return false;
    }
    SDL_DestroyProcess(p); // 자식은 계속 돈다
    return true;
}

bool LaunchEditorFor(const std::string& projectFile, const std::vector<std::string>& extraArgs)
{
    const bool code = HasSource(projectFile);
    const std::string exe = code ? ProjectEditorExe(projectFile, RunningConfig()) : EngineEditorExe();
    std::vector<std::string> args = { exe, Slashes(projectFile) };
    args.insert(args.end(), extraArgs.begin(), extraArgs.end());
    if (code && !Exists(exe)) {
        // 아직 빌드 전 → 엔진 에디터가 빌드 화면을 띄운다
        args[0] = EngineEditorExe();
    }
    AddRecentProject(projectFile);
    return LaunchDetached(args);
}

std::vector<std::string> RecentProjects()
{
    std::vector<std::string> out;
    for (const std::string& f : ReadRecent())
        if (Exists(f)) out.push_back(f);
    return out;
}

void AddRecentProject(const std::string& projectFile)
{
    const std::string f = Slashes(projectFile);
    std::vector<std::string> list = ReadRecent();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& s) { return SameFile(s, f); }), list.end());
    list.insert(list.begin(), f);
    if (list.size() > 16) list.resize(16);
    WriteRecent(list);
}

void RemoveRecentProject(const std::string& projectFile)
{
    std::vector<std::string> list = ReadRecent();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& s) { return SameFile(s, projectFile); }), list.end());
    WriteRecent(list);
}

bool HandleCommandLine(int argc, char** argv, int& exitCode)
{
    auto arg = [&](const char* name) -> const char* {
        for (int i = 1; i + 1 < argc; ++i)
            if (SDL_strcmp(argv[i], name) == 0) return argv[i + 1];
        return nullptr;
    };
    auto flag = [&](const char* name) {
        for (int i = 1; i < argc; ++i)
            if (SDL_strcmp(argv[i], name) == 0) return true;
        return false;
    };
    auto print = [](const std::string& line) {
        SDL_Log("%s", line.c_str());
    };
    std::string err;
    const char* cfg = arg("--config") ? arg("--config") : RunningConfig();

    if (const char* parent = arg("--new-project")) {
        NewProjectOptions o;
        o.parentDir = parent;
        o.name = arg("--name") ? arg("--name") : "";
        const std::string t = arg("--template") ? arg("--template") : "empty";
        o.templ = t == "cpp" ? Template::Cpp : t == "sample" ? Template::Sample : Template::Empty;
        std::string file;
        if (!CreateProject(o, file, err)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "새 프로젝트 실패: %s", err.c_str());
            exitCode = 1;
            return true;
        }
        print("프로젝트: " + file);
        AddRecentProject(file);
        exitCode = 0;
        if (flag("--open")) exitCode = LaunchEditorFor(file) ? 0 : 1;
        return true;
    }
    if (const char* file = arg("--generate-solution")) {
        std::string sln;
        exitCode = GenerateSolution(file, sln, err, print) ? 0 : 1;
        if (exitCode) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "솔루션 생성 실패: %s", err.c_str());
        else print("완료: " + sln);
        return true;
    }
    if (const char* file = arg("--build-project")) {
        exitCode = BuildProject(file, cfg, err, print) ? 0 : 1;
        if (exitCode) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "빌드 실패: %s", err.c_str());
        else print("완료: " + ProjectEditorExe(file, cfg));
        return true;
    }
    if (flag("--register-file-association") || flag("--unregister-file-association")) {
        const bool on = flag("--register-file-association");
        exitCode = RegisterFileAssociation(on, err) ? 0 : 1;
        if (exitCode) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "파일 연결 실패: %s", err.c_str());
        else print(on ? ".ceproject 파일 연결 등록" : ".ceproject 파일 연결 해제");
        return true;
    }
    return false;
}

} // namespace ce::editor::ProjectTools

// ─── Windows 레지스트리 (파일 연결) — windows.h 매크로를 위쪽에 퍼뜨리지 않으려고 파일 끝에 둔다 ───
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>

namespace ce::editor::ProjectTools {
namespace {
std::wstring W(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

bool SetKey(const std::wstring& path, const wchar_t* valueName, const std::wstring& value)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const LSTATUS st = RegSetValueExW(key, valueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                                      static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

constexpr const wchar_t* kProgId = L"CustomEngine.Project";
} // namespace

bool RegisterFileAssociation(bool enable, std::string& err)
{
    const std::wstring classes = L"Software\\Classes\\";
    if (!enable) {
        RegDeleteTreeW(HKEY_CURRENT_USER, (classes + kProgId).c_str());
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (classes + L".ceproject").c_str(), 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
            RegDeleteValueW(key, nullptr);
            RegCloseKey(key);
        }
        RegDeleteKeyW(HKEY_CURRENT_USER, (classes + L".ceproject").c_str());
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        return true;
    }
    std::string exe = EngineEditorExe();
    std::replace(exe.begin(), exe.end(), '/', '\\');
    const std::wstring wexe = W(exe);
    const std::wstring prog = classes + kProgId;
    bool ok = SetKey(classes + L".ceproject", nullptr, kProgId);
    ok = ok && SetKey(prog, nullptr, L"CustomEngine 프로젝트");
    ok = ok && SetKey(prog + L"\\DefaultIcon", nullptr, L"\"" + wexe + L"\",0");
    ok = ok && SetKey(prog + L"\\shell", nullptr, L"open");
    ok = ok && SetKey(prog + L"\\shell\\open", nullptr, L"에디터로 열기");
    ok = ok && SetKey(prog + L"\\shell\\open\\command", nullptr, L"\"" + wexe + L"\" \"%1\"");
    ok = ok && SetKey(prog + L"\\shell\\generate", nullptr, L"Visual Studio 솔루션 생성");
    ok = ok && SetKey(prog + L"\\shell\\generate\\command", nullptr, L"\"" + wexe + L"\" --generate-solution \"%1\"");
    ok = ok && SetKey(prog + L"\\shell\\build", nullptr, L"프로젝트 빌드");
    ok = ok && SetKey(prog + L"\\shell\\build\\command", nullptr, L"\"" + wexe + L"\" --build-project \"%1\"");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (!ok) err = "레지스트리(HKCU\\Software\\Classes)에 쓸 수 없습니다";
    else CE_LOGI(Editor, ".ceproject 파일 연결 등록: %s", exe.c_str());
    return ok;
}

bool IsFileAssociationRegistered()
{
    wchar_t buf[512];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Classes\\CustomEngine.Project\\shell\\open\\command", nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return false;
    std::string exe = EngineEditorExe();
    std::replace(exe.begin(), exe.end(), '/', '\\');
    return std::wstring(buf).find(W(exe)) != std::wstring::npos;
}

} // namespace ce::editor::ProjectTools

// ─── 자식 프로세스 (Windows): 창 없이, 출력 파이프만 넘긴다 ───
namespace ce::editor::ProjectTools {
namespace {
// CommandLineToArgvW 규칙에 맞게 인자 하나를 감싼다 (따옴표 앞 역슬래시는 두 배로)
void AppendQuoted(std::wstring& cmd, const std::wstring& arg)
{
    if (!cmd.empty()) cmd += L' ';
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) {
        cmd += arg;
        return;
    }
    cmd += L'"';
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') cmd.append(backslashes * 2 + 1, L'\\');
        else cmd.append(backslashes, L'\\');
        backslashes = 0;
        cmd += c;
    }
    cmd.append(backslashes * 2, L'\\');
    cmd += L'"';
}

std::string Utf8(const char* bytes, size_t n)
{
    // 콘솔 프로그램 출력은 대부분 UTF-8 이 아닌 코드 페이지(CP949)다. UTF-8 로 올바르지 않으면 ANSI 로 보고 바꾼다
    if (n == 0) return {};
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, static_cast<int>(n), nullptr, 0) > 0) return std::string(bytes, n);
    const int wn = MultiByteToWideChar(CP_ACP, 0, bytes, static_cast<int>(n), nullptr, 0);
    std::wstring w(static_cast<size_t>(wn), L'\0');
    MultiByteToWideChar(CP_ACP, 0, bytes, static_cast<int>(n), w.data(), wn);
    const int un = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wn, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(un), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wn, out.data(), un, nullptr, nullptr);
    return out;
}
} // namespace

// 실행 중인 자식 프로세스 묶음 (Job). CancelAllProcesses 가 한꺼번에 끝낸다 (에디터 종료 중 빌드 취소)
namespace {
std::mutex g_jobMutex;
std::vector<HANDLE> g_jobs;
std::atomic<bool> g_cancelAll{ false };
} // namespace

void CancelAllProcesses()
{
    g_cancelAll = true;
    std::lock_guard<std::mutex> lock(g_jobMutex);
    for (HANDLE j : g_jobs) TerminateJobObject(j, 1);
}

int RunProcess(const std::vector<std::string>& args, const LineFn& log)
{
    if (args.empty() || g_cancelAll) return -1;
    std::wstring cmd;
    for (const std::string& a : args) AppendQuoted(cmd, W(a));
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return -1;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    // 넘길 핸들을 파이프·NUL 로만 제한한다 (MCP 소켓·로그 파일 등 다른 상속 가능 핸들이 자식에게 새지 않게)
    HANDLE inherit[2] = { writePipe, nul };
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<unsigned char> attrBuf(attrSize);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    const bool haveAttrs = InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize) &&
                           UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, static_cast<void*>(inherit),
                                                     sizeof(HANDLE) * (nul != INVALID_HANDLE_VALUE ? 2 : 1), nullptr, nullptr);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul != INVALID_HANDLE_VALUE ? nul : nullptr;
    si.StartupInfo.hStdOutput = writePipe;
    si.StartupInfo.hStdError = writePipe;
    si.lpAttributeList = haveAttrs ? attrs : nullptr;
    PROCESS_INFORMATION pi{};
    // 자식과 그 자식(MSBuild 노드 등)을 Job 에 묶는다: 끝나면 남은 것까지 정리, 취소 시 한꺼번에 종료
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED |
                                       (haveAttrs ? EXTENDED_STARTUPINFO_PRESENT : 0),
                                   nullptr, nullptr, &si.StartupInfo, &pi);
    if (ok) {
        if (job && AssignProcessToJobObject(job, pi.hProcess)) {
            std::lock_guard<std::mutex> lock(g_jobMutex);
            g_jobs.push_back(job);
        } else if (job) {
            CloseHandle(job);
            job = nullptr;
        }
        ResumeThread(pi.hThread);
        if (g_cancelAll && job) TerminateJobObject(job, 1);
    } else if (job) {
        CloseHandle(job);
        job = nullptr;
    }
    if (haveAttrs) DeleteProcThreadAttributeList(attrs);
    CloseHandle(writePipe); // 우리 쪽 쓰기 끝을 닫아야 자식이 끝나면 EOF 가 온다
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(readPipe);
        if (log) log("실행 실패: " + args[0] + " (Windows 오류 " + std::to_string(GetLastError()) + ")");
        return -1;
    }
    CloseHandle(pi.hThread);

    std::string pending;
    char buf[4096];
    int idleAfterExit = 0;
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr)) break; // 쓰는 쪽이 모두 닫힘 = EOF
        if (avail == 0) {
            // 손자 프로세스(MSBuild 노드 등)가 파이프를 물고 있어도 자식이 끝났으면 잠깐 뒤 나온다
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0 && ++idleAfterExit > 20) break;
            Sleep(5);
            continue;
        }
        idleAfterExit = 0;
        DWORD n = 0;
        if (!ReadFile(readPipe, buf, static_cast<DWORD>(std::min<size_t>(sizeof(buf), avail)), &n, nullptr) || n == 0) break;
        pending.append(buf, n);
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (log) log(Utf8(line.data(), line.size()));
        }
    }
    if (!pending.empty() && log) log(Utf8(pending.data(), pending.size()));
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(readPipe);
    if (job) {
        {
            std::lock_guard<std::mutex> lock(g_jobMutex);
            g_jobs.erase(std::remove(g_jobs.begin(), g_jobs.end(), job), g_jobs.end());
        }
        CloseHandle(job); // KILL_ON_JOB_CLOSE: 남은 손자 프로세스 정리
    }
    return static_cast<int>(code);
}
} // namespace ce::editor::ProjectTools
#else
namespace ce::editor::ProjectTools {
int RunProcess(const std::vector<std::string>& args, const LineFn& log) { return RunStreamingSdl(args, log); }
void CancelAllProcesses() {}
bool RegisterFileAssociation(bool, std::string& err)
{
    err = "Windows 전용";
    return false;
}
bool IsFileAssociationRegistered() { return false; }
} // namespace ce::editor::ProjectTools
#endif
