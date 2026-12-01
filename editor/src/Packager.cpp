#include "Packager.h"
#include "ce/Asset.h"
#include "ce/Log.h"
#include "ce/Project.h"

#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ce::editor {

std::string SafePackageName(std::string s)
{
    for (char& c : s)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' ||
            static_cast<unsigned char>(c) < 0x20)
            c = '_';
    // Windows 는 끝의 점·공백을 무시한다 ("Game." == "Game", "." / ".." 는 상위 폴더) → 떼어 낸다
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    if (s.empty()) return "Game";
    // 예약 장치 이름 (확장자가 붙어도 예약: "CON.txt")
    std::string base = s.substr(0, s.find('.'));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    for (char& c : base) c = static_cast<char>(SDL_toupper(static_cast<unsigned char>(c)));
    static const char* const kReserved[] = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                             "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
    for (const char* r : kReserved)
        if (base == r) return "Game";
    return s;
}

namespace {

// P4 에서 온 파일은 읽기 전용 — 복사본·삭제 대상은 쓰기 가능으로 (Windows)
void MakeWritable(const std::string& path)
{
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n), wchar_t(0));
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    const DWORD a = GetFileAttributesW(w.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(w.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
#else
    (void)path;
#endif
}

bool RemoveTree(const std::string& path)
{
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(path.c_str(), &info)) return true;
    if (info.type == SDL_PATHTYPE_DIRECTORY) {
        std::vector<std::string> children;
        SDL_EnumerateDirectory(
            path.c_str(),
            [](void* ud, const char*, const char* fname) -> SDL_EnumerationResult {
                static_cast<std::vector<std::string>*>(ud)->push_back(fname);
                return SDL_ENUM_CONTINUE;
            },
            &children);
        for (const std::string& c : children) RemoveTree(path + "/" + c);
    }
    MakeWritable(path);
    return SDL_RemovePath(path.c_str());
}

// src 폴더를 dst 로 복사 (skipDirs 에 있는 하위 폴더 이름은 건너뜀). 복사한 파일 수 반환
int CopyTree(const std::string& src, const std::string& dst, const std::vector<std::string>& skipDirs)
{
    SDL_CreateDirectory(dst.c_str());
    std::vector<std::string> children;
    SDL_EnumerateDirectory(
        src.c_str(),
        [](void* ud, const char*, const char* fname) -> SDL_EnumerationResult {
            static_cast<std::vector<std::string>*>(ud)->push_back(fname);
            return SDL_ENUM_CONTINUE;
        },
        &children);
    int n = 0;
    for (const std::string& c : children) {
        const std::string s = src + "/" + c, d = dst + "/" + c;
        SDL_PathInfo info{};
        if (!SDL_GetPathInfo(s.c_str(), &info)) continue;
        if (info.type == SDL_PATHTYPE_DIRECTORY) {
            bool skip = false;
            for (const std::string& k : skipDirs)
                if (SDL_strcasecmp(k.c_str(), c.c_str()) == 0) skip = true;
            if (!skip) n += CopyTree(s, d, {});
        } else {
            MakeWritable(d);
            if (SDL_CopyFile(s.c_str(), d.c_str())) {
                MakeWritable(d);
                ++n;
            }
        }
    }
    return n;
}

} // namespace

Packager::~Packager()
{
    if (m_thread.joinable()) m_thread.join();
}

std::string Packager::Status()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

std::string Packager::OutputDir()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_outputDir;
}

void Packager::SetStatus(const std::string& s, float progress)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = s;
    }
    m_progress = progress;
    CE_LOGI(Package, "%s", s.c_str());
}

bool Packager::RunProcess(const std::vector<std::string>& args, int& exitCode)
{
    std::vector<const char*> argv;
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* p = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!p) {
        CE_LOGE(Package, "실행 실패 %s: %s", args[0].c_str(), SDL_GetError());
        return false;
    }
    // 출력은 종료까지 모두 읽는다 (파이프가 차서 자식이 멈추지 않도록). 오류 줄만 로그에
    size_t size = 0;
    exitCode = -1;
    char* output = static_cast<char*>(SDL_ReadProcess(p, &size, &exitCode));
    if (output) {
        std::string all(output, size);
        SDL_free(output);
        size_t start = 0;
        while (start < all.size()) {
            size_t end = all.find('\n', start);
            if (end == std::string::npos) end = all.size();
            std::string line = all.substr(start, end - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.find("error") != std::string::npos || line.find("오류") != std::string::npos || line.find("[패키지]") != std::string::npos)
                CE_LOGW(Package, "  %s", line.c_str());
            start = end + 1;
        }
    }
    SDL_DestroyProcess(p);
    return true;
}

bool Packager::Start(const std::string& platform)
{
    if (m_running) return false;
    if (m_thread.joinable()) m_thread.join();
    m_running = true;
    m_succeeded = false;
    m_progress = 0.0f;
    // 메인 스레드에서 설정·매니페스트를 확정
    const ProjectSettings& ps = Project::Settings();
    m_gameName = SafePackageName(ps.gameName);
    m_steamAppId = ps.steamAppId;
    m_steamAppIdFile = ps.steamAppIdFileInPackage;
    m_steamDllDir = Project::SteamDllDir();
    m_gameJson = std::string(SDL_GetBasePath()) + "Saved/package_game.json";
    m_manifestTemp = std::string(SDL_GetBasePath()) + "Saved/package_manifest.json";
    // 폴더를 먼저 만든다 (WriteFileAtomic 은 폴더를 만들지 않아 첫 패키징에 game.json 이 빠졌다)
    SDL_CreateDirectory((std::string(SDL_GetBasePath()) + "Saved").c_str());
    AssetManager::Rescan();
    if (!Project::SaveTo(ps, m_gameJson) || !AssetManager::WriteManifest(m_manifestTemp)) {
        SetStatus("게임 설정·매니페스트 저장 실패", 1.0f);
        m_running = false;
        return false;
    }

    if (platform == "windows") {
        m_thread = std::thread([this] { RunWindows(); });
    } else if (platform == "android") {
        m_thread = std::thread([this] {
            RunScript(std::string(CE_SOURCE_DIR) + "/tools/package/android/build_android.ps1", { "-GameJson", m_gameJson, "-Manifest", m_manifestTemp });
        });
    } else if (platform == "ios") {
        m_thread = std::thread([this] {
            RunScript(std::string(CE_SOURCE_DIR) + "/tools/package/ios/prepare_ios.ps1", { "-GameJson", m_gameJson, "-Manifest", m_manifestTemp });
        });
    } else {
        m_running = false;
        return false;
    }
    return true;
}

void Packager::RunScript(const std::string& script, const std::vector<std::string>& extra)
{
    SetStatus("스크립트 실행: " + script, 0.1f);
    std::vector<std::string> args = { "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script };
    args.insert(args.end(), extra.begin(), extra.end());
    int code = -1;
    const bool ok = RunProcess(args, code) && code == 0;
    SetStatus(ok ? "완료" : "실패 (Output Log 참고, 코드 " + std::to_string(code) + ")", 1.0f);
    m_succeeded = ok;
    m_running = false;
}

void Packager::RunWindows()
{
    const std::string src = CE_SOURCE_DIR;
    const std::string out = src + "/Packaged/Windows/" + m_gameName;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outputDir = out;
    }
    // 1) Release 빌드 (게임 런타임 + 셰이더)
    SetStatus("Release 빌드 중 (ce_game)...", 0.05f);
    int code = -1;
    if (!RunProcess({ CE_CMAKE_COMMAND, "--build", CE_BUILD_DIR, "--config", "Release", "--target", "ce_game" }, code) || code != 0) {
        SetStatus("빌드 실패 (코드 " + std::to_string(code) + ") — Output Log 의 오류 확인", 1.0f);
        m_running = false;
        return;
    }
    const std::string bin = std::string(CE_BUILD_DIR) + "/bin/Release";
    // 2) 출력 폴더 정리
    SetStatus("출력 폴더 준비: " + out, 0.6f);
    RemoveTree(out);
    SDL_CreateDirectory((src + "/Packaged").c_str());
    SDL_CreateDirectory((src + "/Packaged/Windows").c_str());
    SDL_CreateDirectory(out.c_str());
    // 3) 실행 파일·셰이더
    if (!SDL_CopyFile((bin + "/ce_game.exe").c_str(), (out + "/" + m_gameName + ".exe").c_str())) {
        SetStatus("실행 파일 복사 실패", 1.0f);
        m_running = false;
        return;
    }
    CopyTree(bin + "/shaders", out + "/shaders", {});
    CopyTree(bin + "/fonts", out + "/fonts", {}); // UI 기본 글꼴 (OFL)
    // 심볼(.pdb)은 배포 폴더 밖 <출력>_Symbols 에 둔다 — 사용자가 보낸 크래시 보고서(minidump.dmp)를 열 때 심볼 경로로 지정
    {
        const std::string sym = out + "_Symbols";
        RemoveTree(sym);
        SDL_CreateDirectory(sym.c_str());
        if (!SDL_CopyFile((bin + "/ce_game.pdb").c_str(), (sym + "/ce_game.pdb").c_str()))
            CE_LOGW(Package, "ce_game.pdb 복사 실패 — 크래시 덤프를 심볼 없이 봐야 합니다 (%s)", SDL_GetError());
    }
    // 4) 콘텐츠 (원본 소스 FBX·이미지 폴더는 제외)
    SetStatus("콘텐츠 복사...", 0.75f);
    const int files = CopyTree(src + "/content", out + "/content", { "source" });
    // 5) 설정·매니페스트·라이선스
    if (!SDL_CopyFile(m_gameJson.c_str(), (out + "/game.json").c_str()) ||
        !SDL_CopyFile(m_manifestTemp.c_str(), (out + "/content/manifest.json").c_str())) {
        SetStatus("game.json·매니페스트 복사 실패", 1.0f);
        m_running = false;
        return;
    }
    SDL_CopyFile((src + "/THIRD_PARTY_LICENSES.md").c_str(), (out + "/THIRD_PARTY_LICENSES.md").c_str());
    // Steam: App ID 가 있으면 steam_api64.dll (+ 테스트용 steam_appid.txt)
    if (m_steamAppId > 0) {
        const std::string dll = m_steamDllDir + "/steam_api64.dll";
        if (SDL_CopyFile(dll.c_str(), (out + "/steam_api64.dll").c_str())) {
            if (m_steamAppIdFile)
                if (SDL_IOStream* io = SDL_IOFromFile((out + "/steam_appid.txt").c_str(), "w")) {
                    SDL_IOprintf(io, "%d", m_steamAppId);
                    SDL_CloseIO(io);
                }
            SetStatus("Steam 포함 (App " + std::to_string(m_steamAppId) + ")", 0.95f);
        } else {
            CE_LOGW(Package, "Steam App ID 는 있지만 %s 가 없습니다 — Steam 없이 패키징 (Steamworks SDK 의 redistributable_bin/win64 에서 복사)", dll.c_str());
        }
    }
    SetStatus("완료: " + out + " (콘텐츠 파일 " + std::to_string(files) + "개)", 1.0f);
    m_succeeded = true;
    m_running = false;
}

} // namespace ce::editor
