#pragma once
#include <cstdint>
#include <string>

namespace ce {

// Steam 연동 (Windows). Steamworks SDK 헤더 없이 steam_api64.dll 을 실행 중에 불러와 공개 flat C API 를 쓴다.
//   → 저장소에 Valve SDK 를 넣지 않아도 되고, DLL 이 없으면 조용히 꺼진다 (Steam 없는 빌드도 같은 실행 파일).
//
// 연동 순서 (간편):
//   1) 프로젝트 설정 > Steam App ID 입력 (테스트는 480 = Spacewar)
//   2) Steamworks SDK 의 redistributable_bin/win64/steam_api64.dll 을 tools/steam/ 에 두거나,
//      프로젝트 설정 > Steamworks SDK 폴더 를 지정
//   3) 패키징하면 DLL·steam_appid.txt 가 함께 들어가고, 게임 시작 시 자동 초기화
// 게임 코드: Steam::UnlockAchievement("ACH_WIN"), Steam::SetStatInt("kills", n), Steam::PlayerName() ...
namespace Steam {

// appId 0 이면 아무것도 안 함. DLL·Steam 클라이언트가 없으면 false (게임은 계속).
// writeAppIdFile: 실행 파일 옆 steam_appid.txt 가 없으면 만든다 (Steam 으로 실행하지 않는 개발·테스트용)
bool Init(uint32_t appId, bool writeAppIdFile = true);
void Shutdown();
void RunCallbacks();           // 매 프레임
bool IsAvailable();
const std::string& Status();   // 사람이 읽는 상태 (에디터·로그용)

std::string PlayerName();
uint64_t    SteamId();
bool        UnlockAchievement(const char* apiName); // 즉시 서버에 저장 (StoreStats)
bool        ClearAchievement(const char* apiName);
bool        SetStatInt(const char* apiName, int32_t value);
bool        SetStatFloat(const char* apiName, float value);
bool        StoreStats();
bool        IsOverlayEnabled();
// steam_api64.dll 을 찾는 위치: 실행 파일 옆 → dllDir (개발 중 SDK 경로)
void        SetSearchDir(const std::string& dllDir);

} // namespace Steam
} // namespace ce
