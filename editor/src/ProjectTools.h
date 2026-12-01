#pragma once
#include <functional>
#include <string>
#include <vector>

// 프로젝트 도구 (UE 의 프로젝트 브라우저·UnrealVersionSelector·GenerateProjectFiles 대응). ImGui 에 의존하지 않아
// 에디터 메뉴·프로젝트 브라우저·명령줄(--new-project / --generate-solution / --build-project)·MCP 가 같이 쓴다.
//
//   <프로젝트>/<이름>.ceproject   프로젝트 파일 (설정 + engineAssociation)
//   <프로젝트>/Content/            애셋
//   <프로젝트>/Source/<이름>/      C++ 모듈 (있으면 프로젝트 전용 에디터·게임 실행 파일을 빌드해서 쓴다)
//   <프로젝트>/Intermediate/ProjectFiles/CMakeLists.txt  생성된 CMake (엔진을 add_subdirectory)
//   <프로젝트>/Intermediate/Build/                        CMake 빌드 트리
//   <프로젝트>/<이름>.slnx                                Visual Studio 솔루션 (빌드 트리의 솔루션을 경로만 바꿔 복사)
//   <프로젝트>/Binaries/<구성>/<이름>Editor.exe, <이름>.exe
//   <프로젝트>/Saved/                                     로그·크래시·임시 씬·레이아웃 (버전 관리 제외)
namespace ce::editor::ProjectTools {

using LineFn = std::function<void(const std::string& line)>;

enum class Template { Empty, Cpp, Sample };

struct NewProjectOptions
{
    std::string parentDir;            // 이 폴더 아래 <이름>/ 을 만든다
    std::string name;                 // 영문·숫자·_ (C++ 식별자로도 쓰인다)
    Template    templ = Template::Empty;
};

const char* RunningConfig();                              // 이 실행 파일의 구성 ("Debug"/"Release")
std::string EngineEditorExe();                            // 엔진 기본 에디터 (콘텐츠 전용 프로젝트·프로젝트 브라우저)
std::string DefaultProjectsDir();                         // 문서/CustomEngine Projects
bool        IsValidProjectName(const std::string& name, std::string* why = nullptr);
std::string SampleProjectFile();                          // 엔진에 들어 있는 샘플 프로젝트 (Samples/BotShowcase)

bool        CreateProject(const NewProjectOptions& opt, std::string& outProjectFile, std::string& err);
bool        AddCppComponent(const std::string& projectFile, const std::string& className, std::string& outHeader, std::string& err);

std::string ProjectDirOf(const std::string& projectFile);
std::string ProjectNameOf(const std::string& projectFile);
bool        HasSource(const std::string& projectFile);
std::string SolutionPath(const std::string& projectFile); // <프로젝트>/<이름>.slnx (없으면 빈 문자열이 아닌 예상 경로)
std::string ProjectEditorExe(const std::string& projectFile, const char* config);
std::string ProjectGameExe(const std::string& projectFile, const char* config);
// 프로젝트 전용 에디터가 없거나, Source/ 파일·엔진 실행 파일보다 오래됐으면 true (빌드 필요)
bool        NeedsBuild(const std::string& projectFile, const char* config, std::string* reason = nullptr);

// CMake 생성 + 루트 솔루션 복사. log 로 진행 줄을 받는다
bool        GenerateSolution(const std::string& projectFile, std::string& outSolution, std::string& err, const LineFn& log = {});
// 필요하면 솔루션 생성 후 <이름>Editor(+게임) 빌드
bool        BuildProject(const std::string& projectFile, const char* config, std::string& err, const LineFn& log = {});
// 핫 리로드용 프로젝트 모듈 DLL (<프로젝트>/Binaries/<구성>/<이름>Module.dll, docs/HOT_RELOAD.md)
std::string ModuleDllPath(const std::string& projectFile, const char* config);
// 모듈 DLL 만 빌드한다 (에디터 실행 중 가능). regenerate = 소스 파일이 더해지거나 지워졌으면 CMake 구성부터
bool        BuildModule(const std::string& projectFile, const char* config, bool regenerate, std::string& err, const LineFn& log = {});
bool        OpenSolution(const std::string& projectFile, std::string& err);

// 다른 실행 파일을 띄우고 기다리지 않는다
bool        LaunchDetached(const std::vector<std::string>& args);
// 프로젝트 열기: C++ 모듈이 있으면 프로젝트 전용 에디터, 아니면 이 엔진의 ce_editor
bool        LaunchEditorFor(const std::string& projectFile, const std::vector<std::string>& extraArgs = {});

std::vector<std::string> RecentProjects();               // 최근 연 순서, 없는 파일 제외
void        AddRecentProject(const std::string& projectFile);
void        RemoveRecentProject(const std::string& projectFile);

// .ceproject 파일 연결 (HKCU, 관리자 권한 불필요): 열기 / Visual Studio 솔루션 생성 / 빌드
bool        RegisterFileAssociation(bool enable, std::string& err);
bool        IsFileAssociationRegistered();

// 명령줄 처리. 해당 인자가 있으면 처리하고 true (exitCode 에 결과). 없으면 false → 일반 실행
bool        HandleCommandLine(int argc, char** argv, int& exitCode);

// 자식 프로세스를 창 없이 띄우고 출력(stdout+stderr)을 줄 단위로 넘긴다. 종료 코드 반환 (실행 실패 -1).
// 에디터는 콘솔을 떼어 내므로(main.cpp) 콘솔 프로그램(cmake·MSBuild)이 자기 콘솔 창을 띄우지 않게 CREATE_NO_WINDOW 로 연다
int         RunProcess(const std::vector<std::string>& args, const LineFn& log);
// 실행 중인 RunProcess 자식(과 그 자식)을 모두 끝낸다. 이후 RunProcess 는 바로 -1 (에디터 종료 중 빌드 취소)
void        CancelAllProcesses();

} // namespace ce::editor::ProjectTools
