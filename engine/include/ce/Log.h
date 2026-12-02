#pragma once
#include <SDL3/SDL_log.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// 기능별 로그 (UE 의 LogCategory 대응).
//   CE_LOGI(Physics, "몸체 %d개", n);   // 카테고리 + 수준(V/D/I/W/E)
//   카테고리마다 출력 수준을 따로 정한다: 실행 인자 --log=Physics=verbose,Render=warn 또는 환경 변수 CE_LOG,
//   에디터 Output Log 의 카테고리 메뉴, MCP log_set_level.
// 모든 로그는 실행 파일 옆 <앱>.log 에 "[시간][수준][카테고리] 내용" 으로 남고, 이전 실행 로그는 Saved/Logs 에 10개까지 보관한다.
// 최근 로그는 메모리 링 버퍼에도 남아 크래시 보고서(CrashReporter)에 함께 들어간다.
namespace ce {

enum class LogCat : int {
    General,  // 분류 안 된 로그 (CE_LOG_INFO 등 옛 매크로)
    Core,     // 앱 시작·종료, 잡 시스템, 설정
    Asset,    // 애셋 로드·저장·캐시
    Render,   // 렌더러·GPU·셰이더 (SDL GPU 로그 포함)
    Physics,  // 2D 물리
    Audio,
    Ensemble, // 앙상블(시퀀서)
    Event,    // 이벤트 버스·이벤트 컴포넌트
    Input,    // 입력·전역 단축키·훅
    UI,       // 게임 UI·폰트
    Scene,    // 월드·오브젝트·직렬화·타일맵
    Video,    // 녹화
    Steam,
    Platform, // 창·트레이·PIP·OS 연동
    Editor,
    MCP,
    Import,   // FBX·텍스처 가져오기
    Package,  // 패키징
    Game,     // 게임 실행 파일 고유 로직
    GC,       // 가비지 컬렉션 (도달 가능성·증분 정리)
    HotReload, // 프로젝트 C++ 모듈 핫 리로드·라이브 코딩
    Console,  // 개발용 콘솔 명령
    Body,     // 몸 추적 (카메라 골격)
    Count
};

const char* LogCatName(LogCat c);
bool        LogCatFromName(const char* name, LogCat& out); // 대소문자 무시
inline int  LogCatToSdl(LogCat c) { return SDL_LOG_CATEGORY_CUSTOM + static_cast<int>(c); }
LogCat      LogCatFromSdl(int sdlCategory); // SDL 기본 카테고리도 대응 (GPU → Render 등)
const char* LogPriorityName(SDL_LogPriority p);
bool        ParsePriority(const char* name, SDL_LogPriority& out); // verbose/debug/info/warn/error/critical

struct LogEntry
{
    double          time = 0.0; // 앱 시작 후 초
    LogCat          cat = LogCat::General;
    SDL_LogPriority priority = SDL_LOG_PRIORITY_INFO;
    std::string     text;
};

struct LogOptions
{
    const char* appName = "app"; // 로그 파일 이름 (<앱>.log)
    bool        verbose = false; // 모든 카테고리 VERBOSE
    const char* spec = nullptr;  // "Physics=verbose,Render=warn,*=info" (실행 인자 --log=)
    bool        writeFile = true;
    const char* savedDir = nullptr; // 프로젝트 Saved 폴더 (지정하면 로그는 <Saved>/Logs/<앱>.log). 없으면 실행 파일 옆
};

void InitLog(const LogOptions& opt);
void InitLog(bool verbose); // 옛 호출 호환: 파일 없이 수준만 설정
void ShutdownLog();
// argv 에서 --log=<spec> / --log-verbose 를 찾아 LogOptions 에 채운다 (spec 문자열은 argv 를 가리킨다)
void ParseLogArgs(int argc, char** argv, LogOptions& opt);

// 카테고리 출력 수준
void            SetLogLevel(LogCat c, SDL_LogPriority p);
SDL_LogPriority GetLogLevel(LogCat c);
bool            ApplyLogSpec(const char* spec); // 잘못된 항목이 있으면 false (나머지는 적용)

// 최근 로그 (링 버퍼, 최대 2000줄). 크래시 보고서·MCP 용
std::vector<LogEntry> RecentLogs(size_t maxCount);
std::string           LogFilePath(); // 지금 쓰는 로그 파일 (없으면 빈 문자열)
std::string           SavedDir();    // 프로젝트 Saved/ (프로젝트가 없으면 실행 파일 옆 Saved/). Logs·Crashes 상위, 끝에 '/' 포함
const char*           LogAppName();

// 로그 리스너 (에디터 Output Log 등). 반환값으로 해제. 아무 스레드에서나 불릴 수 있다 (로그 잠금 밖에서 호출)
using LogListener = std::function<void(const LogEntry&)>;
int  AddLogListener(LogListener fn);
void RemoveLogListener(int id);

// 크래시 처리기 전용: 잠금 없이 링 버퍼를 읽는다 (다른 스레드가 쓰는 중이면 일부 줄이 깨질 수 있음)
void DumpRecentLogsUnsafe(const std::function<void(const LogEntry&)>& fn, size_t maxCount);
void FlushLogFile();

// 사이트마다 한 번만 남기는 오류 (CE_ENSURE)
void LogEnsureFailed(LogCat c, const char* expr, const char* file, int line, const char* func);

} // namespace ce

#define CE_LOG(cat, prio, ...) SDL_LogMessage(::ce::LogCatToSdl(::ce::LogCat::cat), prio, __VA_ARGS__)
#define CE_LOGV(cat, ...) CE_LOG(cat, SDL_LOG_PRIORITY_VERBOSE, __VA_ARGS__)
#define CE_LOGD(cat, ...) CE_LOG(cat, SDL_LOG_PRIORITY_DEBUG, __VA_ARGS__)
#define CE_LOGI(cat, ...) CE_LOG(cat, SDL_LOG_PRIORITY_INFO, __VA_ARGS__)
#define CE_LOGW(cat, ...) CE_LOG(cat, SDL_LOG_PRIORITY_WARN, __VA_ARGS__)
#define CE_LOGE(cat, ...) CE_LOG(cat, SDL_LOG_PRIORITY_ERROR, __VA_ARGS__)

// 옛 매크로 (General 카테고리)
#define CE_LOG_INFO(...)  CE_LOGI(General, __VA_ARGS__)
#define CE_LOG_WARN(...)  CE_LOGW(General, __VA_ARGS__)
#define CE_LOG_ERROR(...) CE_LOGE(General, __VA_ARGS__)

// 조건이 거짓이면 그 자리에서 한 번만 오류 로그(파일:줄·함수)를 남기고 false 를 돌려준다. 크래시하지 않는다.
//   if (!CE_ENSURE(Physics, body != nullptr)) return;
#define CE_ENSURE(cat, expr)                                                                                \
    ((expr) ? true : ([](const char* f_, int l_, const char* fn_) {                                         \
        static bool s_once = false;                                                                         \
        if (!s_once) {                                                                                      \
            s_once = true;                                                                                  \
            ::ce::LogEnsureFailed(::ce::LogCat::cat, #expr, f_, l_, fn_);                                   \
        }                                                                                                   \
        return false;                                                                                       \
    }(__FILE__, __LINE__, __func__)))
