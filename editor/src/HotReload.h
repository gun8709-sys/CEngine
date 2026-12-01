#pragma once
#include <cstdint>
#include <string>
#include <vector>

// 핫 리로드·라이브 코딩 (UE Live Coding 대응, docs/HOT_RELOAD.md)
//
// C++ 프로젝트의 에디터(<이름>Editor.exe)는 프로젝트 모듈을 DLL(<이름>Module.dll)로 불러 쓴다.
//   - 컴파일(Ctrl+Alt+F11 · 툴바 "컴파일"): 모듈 DLL 만 백그라운드로 다시 빌드 → 복사본을 새로 불러 타입을 교체 →
//     에디터 월드·PIE 월드의 해당 컴포넌트를 새 클래스 객체로 바꿔 끼운다 (리플렉션 속성 유지, PIE 면 BeginPlay 다시)
//   - 라이브 코딩: Source/ 파일 저장을 감지해 자동으로 컴파일·적용
//   - 이전 DLL 은 내리지 않는다 (남은 포인터·CDO 가 안전). 세션이 끝나면 HotReload/ 복사본은 다음 실행 때 지운다
namespace ce::editor {

class EditorContext;

namespace HotReload {

enum class State
{
    Unavailable, // 엔진 기본 에디터(프로젝트 모듈 없음) 또는 Windows 아님
    Idle,
    Compiling,
    Failed,      // 마지막 컴파일·로드 실패 (이전 코드로 계속 동작)
};

// 핫 리로드 뒤 vtable 점검 결과 (UE 는 FVTableHelper 로 기존 객체의 vtable 포인터를 고쳐 쓰지만,
// 여기서는 기존 객체를 새 DLL factory 로 다시 만들어 바꿔 끼우므로 새 객체·CDO 가 처음부터 새 vtable 을 가진다 — 그것을 확인)
struct VTableReport
{
    int cdos = 0;         // 점검한 지금 모듈 클래스 CDO
    int staleCdos = 0;    // vtable 이 지금 DLL 밖 (0 이어야 정상)
    int instances = 0;    // 점검한 월드의 모듈 클래스 컴포넌트
    int stale = 0;        // 이전 DLL vtable·이전 TypeInfo 로 남은 것 (0 이어야 정상)
    int removedClass = 0; // 새 DLL 에서 사라진 클래스의 컴포넌트 (이전 코드로 남는 것이 정상)
    std::vector<std::string> problems; // 최대 20줄
};

struct Status
{
    State       state = State::Unavailable;
    bool        liveCoding = false;     // 소스 저장 시 자동 컴파일
    bool        sourcesChanged = false; // 마지막 컴파일 뒤 Source/ 가 바뀜
    int         reloadCount = 0;        // 이번 세션에서 적용한 횟수 (첫 로드 제외)
    int         lastReplacedComponents = 0;
    int         lastReplacedTypes = 0;
    double      lastBuildSeconds = 0.0;
    uint64_t    finishedCompiles = 0;   // 끝난 컴파일 수 (성공·실패 모두, MCP 가 완료를 기다릴 때)
    bool        lastOk = true;
    std::string message;                // 마지막 결과 한 줄 (첫 오류 줄 포함)
    std::string modulePath;             // 지금 불러 쓰는 DLL 복사본
    std::vector<std::string> moduleTypes; // 모듈이 등록한 타입 이름
    VTableReport vtables;                 // 마지막 적용 뒤 점검
};

// 에디터 시작 시 (RegisterEngineTypes·Project::Initialize 뒤, 시작 씬을 열기 전) — 모듈 DLL 첫 로드
void Initialize();
void Shutdown();
// 매 프레임 (게임 Tick 밖): 빌드 출력 로그, 완료 시 적용, 라이브 코딩 감시
void Tick(EditorContext& ctx);
// 컴파일 요청. 이미 컴파일 중이면 끝난 뒤 한 번 더. 사용할 수 없으면 false
bool Compile(const char* reason);
void SetLiveCoding(bool enable);
const Status& GetStatus();
// 지금 월드·CDO 의 모듈 클래스 vtable 점검 (콘솔 hotreload.verify, MCP hot_reload_verify)
VTableReport  CheckVTables(EditorContext& ctx);
// 백그라운드 빌드 중 (같은 빌드 폴더에 CMake 구성·빌드를 따로 돌리지 말 것)
bool          IsCompiling();
const char*   StateName(State s);

} // namespace HotReload
} // namespace ce::editor
