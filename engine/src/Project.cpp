#include "ce/Project.h"
#include "ce/Log.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

namespace ce {

CE_IMPLEMENT_CLASS(ProjectSettings, "프로젝트 설정")
{
    type.hiddenInEditor = true;
    type.Property(&ProjectSettings::gameName, "gameName", "게임 이름").Category("일반").Tooltip("패키지 실행 파일 이름·창 제목");
    type.Property(&ProjectSettings::companyName, "companyName", "회사 이름").Category("일반");
    type.Property(&ProjectSettings::version, "version", "버전").Category("일반");
    type.Property(&ProjectSettings::identifier, "identifier", "번들 ID").Category("일반").Tooltip("Android 패키지 이름 / iOS 번들 ID (예: com.company.game)");
    type.Property(&ProjectSettings::startScene, "startScene", "시작 씬").Category("일반").Tooltip("content 기준 경로");
    type.Property(&ProjectSettings::windowWidth, "windowWidth", "창 너비").Range(320.0f, 7680.0f).Category("창");
    type.Property(&ProjectSettings::windowHeight, "windowHeight", "창 높이").Range(240.0f, 4320.0f).Category("창");
    type.Property(&ProjectSettings::fullscreen, "fullscreen", "전체 화면으로 시작").Category("창");
    type.Property(&ProjectSettings::vsync, "vsync", "수직 동기화").Category("창");
    type.Property(&ProjectSettings::steamAppId, "steamAppId", "Steam App ID").Range(0.0f, 2147483647.0f).Category("Steam").Tooltip("0 이면 Steam 연동 끔 (테스트용 480 = Spacewar)");
    type.Property(&ProjectSettings::steamworksSdkDir, "steamworksSdkDir", "Steamworks SDK 폴더").Category("Steam").Tooltip("partner.steamgames.com 에서 받은 SDK 를 푼 폴더 (sdk). 비우면 tools/steam/steam_api64.dll");
    type.Property(&ProjectSettings::steamAppIdFileInPackage, "steamAppIdFileInPackage", "패키지에 steam_appid.txt").Category("Steam").Tooltip("Steam 클라이언트로 실행하지 않고 테스트할 때 필요. 출시 빌드에서는 끈다");
}

namespace Project {

namespace {
ProjectSettings g_settings;
std::string     g_contentDir;
std::string     g_settingsPath;
bool            g_packaged = false;
bool            g_initialized = false;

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

void Initialize()
{
    if (g_initialized) return;
    g_initialized = true;
    const std::string base = SDL_GetBasePath() ? SDL_GetBasePath() : "";
    const std::string packagedCfg = base + "game.json";
    if (SDL_GetPathInfo(packagedCfg.c_str(), nullptr) && LoadFrom(packagedCfg)) {
        g_packaged = true;
        g_settingsPath = packagedCfg;
        g_contentDir = base + "content";
#if defined(__ANDROID__)
    } else if (SDL_GetPathInfo("game.json", nullptr) && LoadFrom("game.json")) { // APK assets/ (SDL 이 상대 경로를 애셋으로 연다)
        g_packaged = true;
        g_settingsPath = "game.json";
        g_contentDir = "content";
#endif
    } else {
        g_settingsPath = std::string(CE_SOURCE_DIR) + "/project.json";
        g_contentDir = CE_CONTENT_DIR;
        if (!LoadFrom(g_settingsPath)) g_settings = ProjectSettings{};
    }
    CE_LOGI(Core, "프로젝트 '%s' %s (콘텐츠 %s)", g_settings.gameName.c_str(), g_packaged ? "패키지 실행" : "개발 실행", g_contentDir.c_str());
}

ProjectSettings&   Settings() { return g_settings; }
const std::string& ContentDir() { return g_contentDir; }
const std::string& SettingsPath() { return g_settingsPath; }
bool               IsPackaged() { return g_packaged; }

std::string StartScenePath() { return g_contentDir + "/" + g_settings.startScene; }

std::string SteamDllDir()
{
    if (!g_settings.steamworksSdkDir.empty()) return g_settings.steamworksSdkDir + "/redistributable_bin/win64";
    return std::string(CE_SOURCE_DIR) + "/tools/steam";
}

bool SaveTo(const ProjectSettings& s, const std::string& path)
{
    detail::json j = detail::json::object();
    detail::WriteProperties(s, j);
    return detail::WriteTextFile(path, j.dump(2));
}

bool Save() { return SaveTo(g_settings, g_settingsPath); }

} // namespace Project
} // namespace ce
