#include "ce/Project.h"
#include "ce/Log.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

#ifndef CE_ENGINE_DIR
#define CE_ENGINE_DIR ""
#endif

namespace ce {

const char* PackageLevelName(PackageLevel l)
{
    switch (l) {
    case PackageLevel::Debug: return "Debug";
    case PackageLevel::Shipping: return "Shipping";
    default: return "Development";
    }
}

const char* PackageLevelConfig(PackageLevel l)
{
    switch (l) {
    case PackageLevel::Debug: return "Debug";
    case PackageLevel::Shipping: return "Shipping";
    default: return "Release";
    }
}

bool PackageLevelFromName(const std::string& s, PackageLevel& out)
{
    if (SDL_strcasecmp(s.c_str(), "debug") == 0) out = PackageLevel::Debug;
    else if (SDL_strcasecmp(s.c_str(), "development") == 0 || SDL_strcasecmp(s.c_str(), "release") == 0) out = PackageLevel::Development;
    else if (SDL_strcasecmp(s.c_str(), "shipping") == 0) out = PackageLevel::Shipping;
    else return false;
    return true;
}

CE_IMPLEMENT_CLASS(ProjectSettings, "프로젝트 설정")
{
    type.hiddenInEditor = true;
    type.Property(&ProjectSettings::gameName, "gameName", "게임 이름").Category("일반").Tooltip("패키지 실행 파일 이름·창 제목");
    type.Property(&ProjectSettings::companyName, "companyName", "회사 이름").Category("일반");
    type.Property(&ProjectSettings::version, "version", "버전").Category("일반");
    type.Property(&ProjectSettings::identifier, "identifier", "번들 ID").Category("일반").Tooltip("Android 패키지 이름 / iOS 번들 ID (예: com.company.game)");
    type.Property(&ProjectSettings::startScene, "startScene", "시작 씬").Category("일반").Tooltip("Content 기준 경로");
    type.Property(&ProjectSettings::windowWidth, "windowWidth", "창 너비").Range(320.0f, 7680.0f).Category("창");
    type.Property(&ProjectSettings::windowHeight, "windowHeight", "창 높이").Range(240.0f, 4320.0f).Category("창");
    type.Property(&ProjectSettings::fullscreen, "fullscreen", "전체 화면으로 시작").Category("창");
    type.Property(&ProjectSettings::vsync, "vsync", "수직 동기화").Category("창");
    type.Property(&ProjectSettings::steamAppId, "steamAppId", "Steam App ID").Range(0.0f, 2147483647.0f).Category("Steam").Tooltip("0 이면 Steam 연동 끔 (테스트용 480 = Spacewar)");
    type.Property(&ProjectSettings::steamworksSdkDir, "steamworksSdkDir", "Steamworks SDK 폴더").Category("Steam").Tooltip("partner.steamgames.com 에서 받은 SDK 를 푼 폴더 (sdk). 비우면 엔진 tools/steam/steam_api64.dll");
    type.Property(&ProjectSettings::steamAppIdFileInPackage, "steamAppIdFileInPackage", "패키지에 steam_appid.txt").Category("Steam").Tooltip("Steam 클라이언트로 실행하지 않고 테스트할 때 필요. 출시 빌드에서는 끈다");
    type.Property(&ProjectSettings::engineAssociation, "engineAssociation", "엔진 폴더").Category("엔진").Tooltip("이 프로젝트를 여는 엔진 루트 (UE EngineAssociation). 비우면 연 엔진");
    type.EnumProperty(&ProjectSettings::packageLevel, "packageLevel", "패키징 단계",
                      { { 0, "Debug", "디버그 (개발 도구 포함)" }, { 1, "Development", "개발 (개발 도구 포함)" }, { 2, "Shipping", "출시 (개발 도구 제외)" } })
        .Category("패키징")
        .Tooltip("개발 도구 = 게임 내장 MCP 서버(입력 재현·화면 캡처·상태 조회). 최종 출시용은 Shipping");
    type.EnumProperty(&ProjectSettings::contentProtection, "contentProtection", "콘텐츠 보호",
                      { { 0, "Off", "끔 (content/ 원본 그대로)" }, { 1, "IndexOnly", "목차 암호화 + 서명 (데이터는 압축만, 빠름)" }, { 2, "Full", "목차 + 데이터 암호화 + 서명" } })
        .Category("패키징")
        .Tooltip("content/ 를 content.cepak 하나로 묶는다 (docs/PACKAGE_PROTECTION.md). Shipping 은 끔이어도 IndexOnly 로 적용");
    type.Property(&ProjectSettings::protectDevelopment, "protectDevelopment", "Development 에도 보호").Category("패키징").Tooltip("Debug 패키지는 항상 보호하지 않는다");
}

namespace Project {

namespace {
ProjectSettings g_settings;
std::string     g_projectFile;
std::string     g_projectDir;
std::string     g_projectName;
std::string     g_contentDir;
std::string     g_settingsPath;
bool            g_packaged = false;
bool            g_located = false;
bool            g_initialized = false;

std::string Slashes(std::string p)
{
    for (char& c : p)
        if (c == '\\') c = '/';
    while (p.size() > 3 && p.back() == '/') p.pop_back();
    return p;
}

bool EndsWithNoCase(const std::string& s, const char* suffix)
{
    const size_t n = SDL_strlen(suffix);
    return s.size() >= n && SDL_strcasecmp(s.c_str() + s.size() - n, suffix) == 0;
}

bool IsFile(const std::string& p)
{
    SDL_PathInfo info{};
    return SDL_GetPathInfo(p.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

// 상대 경로는 현재 작업 폴더 기준 절대 경로로
std::string Absolute(const std::string& p)
{
    std::string s = Slashes(p);
    const bool abs = (s.size() > 1 && s[1] == ':') || (!s.empty() && s[0] == '/');
    if (abs) return s;
    char* cwd = SDL_GetCurrentDirectory();
    std::string out = cwd ? Slashes(cwd) + "/" + s : s;
    SDL_free(cwd);
    return out;
}

void UseProjectFile(const std::string& file)
{
    g_projectFile = Absolute(file);
    const size_t slash = g_projectFile.find_last_of('/');
    g_projectDir = slash == std::string::npos ? std::string(".") : g_projectFile.substr(0, slash);
    std::string name = slash == std::string::npos ? g_projectFile : g_projectFile.substr(slash + 1);
    if (const size_t dot = name.find_last_of('.'); dot != std::string::npos) name.resize(dot);
    g_projectName = name;
    g_contentDir = g_projectDir + "/Content";
    g_settingsPath = g_projectFile;
}

bool LoadFrom(const std::string& path)
{
    std::string text;
    if (!detail::ReadTextFile(path, text)) return false;
    auto j = detail::json::parse(text, nullptr, false);
    if (j.is_discarded()) return false;
    g_settings = ProjectSettings{};
    detail::ReadProperties(g_settings, j);
    return true;
}
} // namespace

bool Locate(int argc, char** argv)
{
    if (g_located) return HasProject();
    g_located = true;
    const std::string base = SDL_GetBasePath() ? SDL_GetBasePath() : "";
    // 1) 패키지
    if (IsFile(base + "game.json")) {
        g_packaged = true;
        g_projectFile = g_settingsPath = base + "game.json";
        g_projectDir = Slashes(base);
        g_contentDir = base + "content";
        return true;
    }
#if defined(__ANDROID__)
    if (SDL_GetPathInfo("game.json", nullptr)) { // APK assets/ (SDL 이 상대 경로를 애셋으로 연다)
        g_packaged = true;
        g_projectFile = g_settingsPath = "game.json";
        g_contentDir = "content";
        return true;
    }
#endif
    // 2) 인자
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--project" && i + 1 < argc) {
            UseProjectFile(argv[i + 1]);
            return true;
        }
        if (a.rfind("--", 0) != 0 && EndsWithNoCase(a, ".ceproject")) {
            UseProjectFile(a);
            return true;
        }
    }
    // 3) 프로젝트 전용 빌드의 기본 프로젝트
#ifdef CE_DEFAULT_PROJECT
    if (IsFile(CE_DEFAULT_PROJECT)) {
        UseProjectFile(CE_DEFAULT_PROJECT);
        return true;
    }
#endif
    return false;
}

bool Initialize()
{
    if (g_initialized) return HasProject();
    g_initialized = true;
    if (!g_located) Locate(0, nullptr);
    if (!HasProject()) {
        CE_LOGW(Core, "프로젝트가 없습니다 (--project <파일.ceproject>)");
        return false;
    }
    if (!LoadFrom(g_settingsPath)) {
        CE_LOGW(Core, "프로젝트 파일을 읽지 못함: %s — 기본 설정 사용", g_settingsPath.c_str());
        g_settings = ProjectSettings{};
    }
    if (!g_packaged && !g_settings.engineAssociation.empty() &&
        SDL_strcasecmp(Slashes(g_settings.engineAssociation).c_str(), Slashes(EngineDir()).c_str()) != 0)
        CE_LOGW(Core, "프로젝트의 엔진(%s)과 실행 중인 엔진(%s)이 다릅니다", g_settings.engineAssociation.c_str(), EngineDir().c_str());
    CE_LOGI(Core, "프로젝트 '%s' %s (%s, 콘텐츠 %s)", g_settings.gameName.c_str(), g_packaged ? "패키지 실행" : "개발 실행",
            g_projectFile.c_str(), g_contentDir.c_str());
    return true;
}

bool               HasProject() { return !g_projectFile.empty(); }
bool               IsPackaged() { return g_packaged; }
ProjectSettings&   Settings() { return g_settings; }
const std::string& ProjectFile() { return g_projectFile; }
const std::string& ProjectDir() { return g_projectDir; }
const std::string& ProjectName() { return g_projectName; }
const std::string& ContentDir() { return g_contentDir; }
const std::string& SettingsPath() { return g_settingsPath; }

std::string SavedDir()
{
    if (g_packaged || g_projectDir.empty()) return {};
    return g_projectDir + "/Saved";
}

std::string StartScenePath() { return g_contentDir + "/" + g_settings.startScene; }

std::string EngineDir() { return CE_ENGINE_DIR; }

std::string SteamDllDir()
{
    if (!g_settings.steamworksSdkDir.empty()) return g_settings.steamworksSdkDir + "/redistributable_bin/win64";
    return EngineDir() + "/tools/steam";
}

bool HasCodeModule()
{
    if (g_packaged || g_projectDir.empty()) return false;
    const std::string src = g_projectDir + "/Source";
    int n = 0;
    char** list = SDL_GlobDirectory(src.c_str(), "*.cpp", SDL_GLOB_CASEINSENSITIVE, &n);
    SDL_free(static_cast<void*>(list));
    if (n > 0) return true;
    // Source/<모듈>/*.cpp
    list = SDL_GlobDirectory(src.c_str(), "*/*.cpp", SDL_GLOB_CASEINSENSITIVE, &n);
    SDL_free(static_cast<void*>(list));
    return n > 0;
}

std::string CompiledProjectName()
{
#ifdef CE_PROJECT_NAME
    return CE_PROJECT_NAME;
#else
    return {};
#endif
}

std::string GameExeName()
{
#ifdef CE_GAME_EXE
    return CE_GAME_EXE;
#else
    return "ce_game.exe";
#endif
}

bool SaveTo(const ProjectSettings& s, const std::string& path)
{
    // 알지 못하는 키(다른 도구가 넣은 값)는 그대로 두고 설정 키만 덮어쓴다
    detail::json j = detail::json::object();
    std::string text;
    if (detail::ReadTextFile(path, text)) {
        auto old = detail::json::parse(text, nullptr, false);
        if (old.is_object()) j = std::move(old);
    }
    detail::json props = detail::json::object();
    detail::WriteProperties(s, props); // 전체 쓰기 (사람이 읽고 고치는 파일이라 기본값도 남긴다)
    for (auto it = props.begin(); it != props.end(); ++it) j[it.key()] = it.value();
    return detail::WriteTextFile(path, j.dump(2));
}

bool Save() { return SaveTo(g_settings, g_settingsPath); }

} // namespace Project
} // namespace ce
