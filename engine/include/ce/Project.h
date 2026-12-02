#pragma once
#include <string>

#include "ce/Object.h"

namespace ce {

// 프로젝트 설정 (UE Project Settings / Unity Player Settings 대응).
//   개발: 프로젝트 폴더의 <이름>.ceproject (JSON, UE .uproject 대응)
//   패키징된 게임: 실행 파일 옆 game.json (같은 형식). 리플렉션 → 에디터 창·MCP 자동 편집
// 패키징 단계 (UE Build Configuration 대응, docs/DEV_TOOLS.md)
//   Debug       : 최적화 없음 + 개발 도구 (게임 MCP 서버·입력 재현)  — 빌드 구성 Debug
//   Development : 최적화 + 개발 도구                                  — 빌드 구성 Release
//   Shipping    : 최적화, 개발 도구 제외 (최종 출시용)                — 빌드 구성 Shipping
enum class PackageLevel : int { Debug = 0, Development = 1, Shipping = 2 };
const char* PackageLevelName(PackageLevel l);   // "Debug" | "Development" | "Shipping"
const char* PackageLevelConfig(PackageLevel l); // CMake 빌드 구성: "Debug" | "Release" | "Shipping"
bool        PackageLevelFromName(const std::string& s, PackageLevel& out); // 대소문자 무시, "release" 도 Development

class ProjectSettings : public Object
{
    CE_CLASS(ProjectSettings, Object)
public:
    // 일반
    std::string gameName = "CustomEngine Game"; // 패키지 실행 파일·창 제목
    std::string companyName = "CustomEngine";
    std::string version = "0.1.0";
    std::string identifier = "dev.customengine.game"; // 모바일 번들 ID (com.회사.게임)
    std::string startScene = "scenes/Main.scene";     // Content 기준 시작 씬
    // 창 (Windows)
    int  windowWidth = 1280;
    int  windowHeight = 720;
    bool fullscreen = false;
    bool vsync = true;
    // Steam (5단계)
    int  steamAppId = 0; // 0 이면 Steam 연동 끔
    std::string steamworksSdkDir;     // Steamworks SDK 폴더 (비우면 엔진 tools/steam/ 에서 DLL 을 찾는다)
    bool steamAppIdFileInPackage = true; // 패키지에 steam_appid.txt 포함 (Steam 밖에서 실행 테스트용, 출시 전 끄기)
    // 패키징
    PackageLevel packageLevel = PackageLevel::Development; // 메뉴·MCP 에서 고르지 않을 때의 기본 단계
    int  contentProtection = 2;      // ContentProtection (ce/Pak.h): 0 Off, 1 IndexOnly, 2 Full. Shipping 은 Off 여도 IndexOnly 로 올린다
    bool protectDevelopment = false; // Development 패키지에도 콘텐츠 보호 적용 (Debug 는 항상 끔)
    // 엔진 (UE EngineAssociation 대응) — 이 프로젝트를 여는 엔진 루트 폴더. 비우면 연 엔진을 그대로 쓴다
    std::string engineAssociation;
};

// 엔진과 프로젝트는 서로 다른 폴더다 (UE 처럼).
//   엔진 : <엔진>/ (engine·editor·game 소스, build/bin/<구성>/ce_editor.exe·ce_game.exe)
//   프로젝트 : <폴더>/<이름>.ceproject, Content/, Saved/, [Source/<이름>/ C++ 모듈], Intermediate/, Binaries/
// 프로젝트 찾는 순서 (Locate)
//   1) 실행 파일 옆 game.json            → 패키징된 게임 (Content = 실행 파일 옆 content/)
//   2) 인자 --project <파일> 또는 첫 번째 .ceproject 인자
//   3) 프로젝트 전용 빌드에 박힌 기본 프로젝트 (CE_DEFAULT_PROJECT, <이름>Editor.exe·<이름>.exe)
//   4) 없음 → 에디터는 프로젝트 브라우저를 띄운다
namespace Project {

bool                   Locate(int argc, char** argv); // 경로만 결정 (로그 초기화 전에 부른다). 프로젝트를 찾았으면 true
bool                   Initialize();                  // 설정 읽기 (Locate 를 안 불렀으면 인자 없이 부른다). 프로젝트가 있으면 true
bool                   HasProject();
bool                   IsPackaged();                  // game.json 으로 실행 중
ProjectSettings&       Settings();
const std::string&     ProjectFile();                 // <폴더>/<이름>.ceproject (패키지면 game.json)
const std::string&     ProjectDir();                  // 끝에 '/' 없음
const std::string&     ProjectName();                 // .ceproject 파일 이름(확장자 뺌)
const std::string&     ContentDir();
std::string            SavedDir();                    // <프로젝트>/Saved (패키지·프로젝트 없음이면 빈 문자열 → 실행 파일 옆)
const std::string&     SettingsPath();                // 저장할 파일 (.ceproject 또는 game.json)
std::string            StartScenePath();              // 절대 경로
std::string            EngineDir();                   // 엔진 루트 (빌드 시 박힌 값)
std::string            SteamDllDir();                 // steam_api64.dll 을 찾을 개발용 폴더 (SDK 또는 엔진 tools/steam)
bool                   HasCodeModule();               // Source/ 에 C++ 파일이 있는 프로젝트
std::string            CompiledProjectName();         // 이 실행 파일에 프로젝트 모듈이 들어 있으면 그 이름 (엔진 기본 실행 파일은 빈 문자열)
std::string            GameExeName();                 // 같은 폴더의 게임 실행 파일 이름 (ce_game.exe 또는 <이름>.exe)
bool                   Save();                        // .ceproject 저장 (에디터). 알지 못하는 키는 보존
bool                   SaveTo(const ProjectSettings& s, const std::string& path);

} // namespace Project
} // namespace ce
