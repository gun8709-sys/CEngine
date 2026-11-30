#pragma once
#include <string>

#include "ce/Object.h"

namespace ce {

// 프로젝트 설정 (UE Project Settings / Unity Player Settings 대응). 저장소 루트 project.json,
// 패키징된 게임에서는 실행 파일 옆 game.json (같은 형식). 리플렉션 → 에디터 창·MCP 자동 편집
class ProjectSettings : public Object
{
    CE_CLASS(ProjectSettings, Object)
public:
    // 일반
    std::string gameName = "CustomEngine Game"; // 패키지 실행 파일·창 제목
    std::string companyName = "CustomEngine";
    std::string version = "0.1.0";
    std::string identifier = "dev.customengine.game"; // 모바일 번들 ID (com.회사.게임)
    std::string startScene = "scenes/Main.scene";     // content 기준 시작 씬
    // 창 (Windows)
    int  windowWidth = 1280;
    int  windowHeight = 720;
    bool fullscreen = false;
    bool vsync = true;
    // Steam (5단계)
    int  steamAppId = 0; // 0 이면 Steam 연동 끔
    std::string steamworksSdkDir;     // Steamworks SDK 폴더 (비우면 tools/steam/ 에서 DLL 을 찾는다)
    bool steamAppIdFileInPackage = true; // 패키지에 steam_appid.txt 포함 (Steam 밖에서 실행 테스트용, 출시 전 끄기)
};

// 실행 환경의 프로젝트·콘텐츠 경로 결정
//   패키징된 게임: 실행 파일 옆 game.json 이 있으면 그 설정 + 실행 파일 옆 content/
//   개발(에디터·빌드 폴더): 저장소 루트 project.json + 저장소 content/
namespace Project {

void                   Initialize();          // 위 규칙으로 설정·경로 결정 (앱 시작 시 한 번)
ProjectSettings&       Settings();
const std::string&     ContentDir();
const std::string&     SettingsPath();        // 저장할 파일 (project.json 또는 game.json)
bool                   IsPackaged();          // game.json 으로 실행 중
std::string            StartScenePath();      // 절대 경로
std::string            SteamDllDir();         // steam_api64.dll 을 찾을 개발용 폴더 (SDK 또는 tools/steam)
bool                   Save();                // project.json 저장 (에디터)
bool                   SaveTo(const ProjectSettings& s, const std::string& path);

} // namespace Project
} // namespace ce
