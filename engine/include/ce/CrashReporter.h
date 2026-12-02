#pragma once
#include <string>
#include <vector>

// 크래시 보고 (Windows: 미니덤프 + 사람이 읽는 보고서).
//   Install 하면 처리 안 된 예외·std::terminate·abort·순수 가상 호출·잘못된 CRT 인자·스택 넘침을 잡아
//   Saved/Crashes/<앱>_<시각>_<pid>/ 에 다음을 남긴다:
//     report.txt  : 예외 종류·주소(모듈+오프셋), 심볼이 붙은 콜스택(함수·파일:줄), 앱 상태(컨텍스트), 최근 브레드크럼, 최근 로그 300줄
//     minidump.dmp: Visual Studio / WinDbg 로 열어 그 순간을 그대로 디버깅 (빌드 폴더의 .pdb 와 함께)
//   다음 실행 때 PendingReports() 로 지난 크래시를 알 수 있다 (에디터는 알림 창, MCP crash_list / crash_get).
namespace ce::Crash {

void Install(const char* appName);
void Uninstall();
bool IsInstalled();

// 보고서에 넣을 앱 상태 (키별 최신 값). 예: SetContext("scene", "Demo2D"), SetContext("mode", "PIE")
void SetContext(const char* key, const std::string& value);
// 최근 동작 흔적 (최대 64개 원형). 예: Breadcrumb("MCP", "object_create")
void Breadcrumb(const char* category, const std::string& text);

// 크래시 때 보고서를 쓴 뒤 부를 정리 함수 (트레이 아이콘 지우기 등). 처리 스레드에서 불리므로 잠금·할당이 적은 일만. 최대 8개
using CrashCallback = void (*)();
void AddCrashCallback(CrashCallback fn);
void RemoveCrashCallback(CrashCallback fn);

struct ReportInfo
{
    std::string dir;     // 보고서 폴더 (끝에 '/')
    std::string app;
    std::string time;    // "2026-12-01 10:20:30"
    std::string summary; // 한 줄 요약 (예외 + 위치)
    bool        isNew = false; // 아직 확인 안 한 보고서
};
std::string             CrashesDir(); // Saved/Crashes/
std::vector<ReportInfo> ListReports(size_t maxCount = 20); // 최신순
std::string             ReadReport(const std::string& dir, size_t maxBytes = size_t{ 256 } * 1024);
std::vector<ReportInfo> PendingReports();    // 확인 안 한 보고서 (최신순)
void                    MarkReportsSeen();   // 지금까지의 보고서를 확인한 것으로

// 시험용 크래시: "access" | "divzero" | "abort" | "terminate" | "purecall" | "stack" | "invalidparam" | "throw".
// 모르는 종류면 false
// 출시판(CE_SHIPPING)에는 없다 (항상 false)
bool TriggerTestCrash(const char* kind);

} // namespace ce::Crash
