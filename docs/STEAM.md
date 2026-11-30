# Steam 연동 (5단계)

Steamworks SDK 헤더·라이브러리를 저장소에 넣지 않고, **실행 중에 `steam_api64.dll` 을 불러와 공개 flat C API** 를 쓴다.
DLL 이 없거나 App ID 가 0 이면 조용히 꺼지므로 Steam 빌드·비 Steam 빌드가 같은 실행 파일이다.

## 바로 쓰기 (3단계)
1. **DLL 준비** — partner.steamgames.com 에서 Steamworks SDK 를 받아 `sdk/redistributable_bin/win64/steam_api64.dll` 을
   `tools/steam/` 에 복사 (또는 프로젝트 설정 > *Steamworks SDK 폴더* 에 SDK 경로 지정). DLL 은 저장소에 올리지 않는다(.p4ignore).
2. **App ID** — 파일 > 프로젝트 설정 > Steam App ID (테스트: `480` = Valve 공식 예제 Spacewar). 상태 줄에서 연결 확인, *Steam 다시 연결*.
3. **패키징** — 파일 > 프로젝트 패키징 > Windows: `steam_api64.dll` 과 (옵션) `steam_appid.txt` 가 자동 포함.
   출시 빌드는 *패키지에 steam_appid.txt* 를 끈다 (Steam 클라이언트로 실행하면 필요 없음).

Steam 클라이언트가 실행·로그인되어 있어야 초기화된다. 에디터도 App ID 가 있으면 연결해 PIE 에서 업적을 시험할 수 있다.

## 게임 코드
```cpp
#include "ce/Steam.h"
ce::Steam::UnlockAchievement("ACH_WIN_ONE_GAME");   // 즉시 StoreStats
ce::Steam::SetStatInt("NumGames", 3); ce::Steam::StoreStats();
std::string name = ce::Steam::PlayerName();
```
앙상블: 이벤트 트랙에 **Steam 업적 달성** 태스크(`SteamAchievementTask`) — 연출 타이밍에 업적·통계 갱신 (미리보기에서는 로그만).

## MCP
`steam_status`, `steam_achievement {name, clear}` — 연결 상태 확인·업적 시험.

## 검증 (2026-12-01)
App 480 + SDK 1.61 재배포 DLL 로 에디터·패키지 실행 파일 모두 연결, 업적 달성·초기화 성공.

## 구현 메모
- `engine/src/Steam.cpp`: `SteamAPI_InitFlat`(없으면 `SteamAPI_Init`), `SteamAPI_RunCallbacks`, 버전이 붙는 인터페이스 접근자
  (`SteamAPI_SteamUserStats_v013` 등)는 여러 버전을 차례로 시도
- Android·iOS 는 Steam 미지원 (Init 이 바로 false)
