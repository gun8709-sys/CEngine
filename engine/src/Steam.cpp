#include "ce/Steam.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>

#ifndef _WIN32
#define __cdecl
#endif

namespace ce::Steam {

namespace {

// steam_api 의 공개 flat C API (steam_api_flat.h) — 필요한 함수만 이름으로 찾는다.
// 인터페이스 접근자 이름에는 버전이 붙어 SDK 마다 다르므로 여러 버전을 차례로 시도한다.
using FnBool = bool(__cdecl*)();
using FnVoid = void(__cdecl*)();
using FnInitFlat = int(__cdecl*)(char* errMsg1024);         // ESteamAPIInitResult (0 = OK)
using FnRestart = bool(__cdecl*)(uint32_t appId);
using FnAccessor = void*(__cdecl*)();
using FnGetPersonaName = const char*(__cdecl*)(void* friends);
using FnGetSteamID = uint64_t(__cdecl*)(void* user);
using FnSetAchievement = bool(__cdecl*)(void* stats, const char* name);
using FnSetStatInt = bool(__cdecl*)(void* stats, const char* name, int32_t v);
using FnSetStatFloat = bool(__cdecl*)(void* stats, const char* name, float v);
using FnStoreStats = bool(__cdecl*)(void* stats);
using FnOverlayEnabled = bool(__cdecl*)(void* utils);

SDL_SharedObject* g_dll = nullptr;
bool        g_ok = false;
std::string g_status = "꺼짐 (App ID 없음)";
std::string g_searchDir;
FnVoid      g_runCallbacks = nullptr;
FnVoid      g_shutdown = nullptr;
void*       g_stats = nullptr;
void*       g_friends = nullptr;
void*       g_user = nullptr;
void*       g_utils = nullptr;
FnGetPersonaName g_getPersonaName = nullptr;
FnGetSteamID     g_getSteamId = nullptr;
FnSetAchievement g_setAchievement = nullptr;
FnSetAchievement g_clearAchievement = nullptr;
FnSetStatInt     g_setStatInt = nullptr;
FnSetStatFloat   g_setStatFloat = nullptr;
FnStoreStats     g_storeStats = nullptr;
FnOverlayEnabled g_overlayEnabled = nullptr;

template <class T> T Sym(const char* name) { return reinterpret_cast<T>(SDL_LoadFunction(g_dll, name)); }

void* Accessor(std::initializer_list<const char*> names)
{
    for (const char* n : names)
        if (auto f = Sym<FnAccessor>(n)) return f();
    return nullptr;
}

#if defined(_WIN64)
constexpr const char* kDllName = "steam_api64.dll";
#elif defined(_WIN32)
constexpr const char* kDllName = "steam_api.dll";
#elif defined(__APPLE__)
constexpr const char* kDllName = "libsteam_api.dylib";
#else
constexpr const char* kDllName = "libsteam_api.so";
#endif

} // namespace

void SetSearchDir(const std::string& dllDir) { g_searchDir = dllDir; }

bool Init(uint32_t appId, bool writeAppIdFile)
{
    if (g_ok) return true;
    if (appId == 0) {
        g_status = "꺼짐 (App ID 없음)";
        return false;
    }
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    g_status = "이 플랫폼은 Steam 미지원";
    return false;
#else
    // DLL 찾기: 실행 파일 옆 → 지정 폴더
    const std::string base = SDL_GetBasePath() ? SDL_GetBasePath() : "";
    g_dll = SDL_LoadObject((base + kDllName).c_str());
    if (!g_dll && !g_searchDir.empty()) g_dll = SDL_LoadObject((g_searchDir + "/" + kDllName).c_str());
    if (!g_dll) {
        g_status = std::string("꺼짐 (") + kDllName + " 없음 — Steamworks SDK redistributable_bin 에서 복사)";
        CE_LOGI(Steam, "Steam: %s", g_status.c_str());
        return false;
    }
    // 개발 중(Steam 으로 실행하지 않음)에는 steam_appid.txt 가 실행 파일 옆에 있어야 초기화된다
    const std::string appIdFile = base + "steam_appid.txt";
    if (writeAppIdFile && !SDL_GetPathInfo(appIdFile.c_str(), nullptr)) {
        if (SDL_IOStream* io = SDL_IOFromFile(appIdFile.c_str(), "w")) {
            SDL_IOprintf(io, "%u", appId);
            SDL_CloseIO(io);
        }
    }
    bool initialized = false;
    char err[1024] = {};
    if (auto initFlat = Sym<FnInitFlat>("SteamAPI_InitFlat")) initialized = initFlat(err) == 0;
    else if (auto init = Sym<FnBool>("SteamAPI_Init")) initialized = init();
    if (!initialized) {
        g_status = std::string("Steam 초기화 실패 (Steam 클라이언트 실행·로그인 확인) ") + err;
        CE_LOGW(Steam, "Steam: %s", g_status.c_str());
        SDL_UnloadObject(g_dll);
        g_dll = nullptr;
        return false;
    }
    g_runCallbacks = Sym<FnVoid>("SteamAPI_RunCallbacks");
    g_shutdown = Sym<FnVoid>("SteamAPI_Shutdown");
    g_stats = Accessor({ "SteamAPI_SteamUserStats_v013", "SteamAPI_SteamUserStats_v012", "SteamAPI_SteamUserStats_v011" });
    g_friends = Accessor({ "SteamAPI_SteamFriends_v018", "SteamAPI_SteamFriends_v017", "SteamAPI_SteamFriends_v015" });
    g_user = Accessor({ "SteamAPI_SteamUser_v023", "SteamAPI_SteamUser_v022", "SteamAPI_SteamUser_v021", "SteamAPI_SteamUser_v020" });
    g_utils = Accessor({ "SteamAPI_SteamUtils_v010", "SteamAPI_SteamUtils_v009" });
    g_getPersonaName = Sym<FnGetPersonaName>("SteamAPI_ISteamFriends_GetPersonaName");
    g_getSteamId = Sym<FnGetSteamID>("SteamAPI_ISteamUser_GetSteamID");
    g_setAchievement = Sym<FnSetAchievement>("SteamAPI_ISteamUserStats_SetAchievement");
    g_clearAchievement = Sym<FnSetAchievement>("SteamAPI_ISteamUserStats_ClearAchievement");
    g_setStatInt = Sym<FnSetStatInt>("SteamAPI_ISteamUserStats_SetStatInt32");
    g_setStatFloat = Sym<FnSetStatFloat>("SteamAPI_ISteamUserStats_SetStatFloat");
    g_storeStats = Sym<FnStoreStats>("SteamAPI_ISteamUserStats_StoreStats");
    g_overlayEnabled = Sym<FnOverlayEnabled>("SteamAPI_ISteamUtils_IsOverlayEnabled");
    g_ok = true;
    g_status = "연결됨 — " + PlayerName() + " (App " + std::to_string(appId) + ")";
    CE_LOGI(Steam, "Steam: %s", g_status.c_str());
    return true;
#endif
}

void Shutdown()
{
    if (g_ok && g_shutdown) g_shutdown();
    g_ok = false;
    if (g_dll) SDL_UnloadObject(g_dll);
    g_dll = nullptr;
    g_stats = g_friends = g_user = g_utils = nullptr;
}

void RunCallbacks()
{
    if (g_ok && g_runCallbacks) g_runCallbacks();
}

bool IsAvailable() { return g_ok; }
const std::string& Status() { return g_status; }

std::string PlayerName()
{
    if (!g_ok || !g_friends || !g_getPersonaName) return "";
    const char* n = g_getPersonaName(g_friends);
    return n ? n : "";
}

uint64_t SteamId() { return (g_ok && g_user && g_getSteamId) ? g_getSteamId(g_user) : 0; }

bool StoreStats() { return g_ok && g_stats && g_storeStats && g_storeStats(g_stats); }

bool UnlockAchievement(const char* apiName)
{
    if (!g_ok || !g_stats || !g_setAchievement) {
        CE_LOGI(Steam, "Steam 업적(오프라인): %s", apiName);
        return false;
    }
    const bool ok = g_setAchievement(g_stats, apiName) && StoreStats();
    CE_LOGI(Steam, "Steam 업적 %s: %s", ok ? "달성" : "실패", apiName);
    return ok;
}

bool ClearAchievement(const char* apiName) { return g_ok && g_stats && g_clearAchievement && g_clearAchievement(g_stats, apiName) && StoreStats(); }
bool SetStatInt(const char* apiName, int32_t v) { return g_ok && g_stats && g_setStatInt && g_setStatInt(g_stats, apiName, v); }
bool SetStatFloat(const char* apiName, float v) { return g_ok && g_stats && g_setStatFloat && g_setStatFloat(g_stats, apiName, v); }
bool IsOverlayEnabled() { return g_ok && g_utils && g_overlayEnabled && g_overlayEnabled(g_utils); }

} // namespace ce::Steam
