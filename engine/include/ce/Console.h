#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// 개발용 콘솔 명령·변수 (UE 의 콘솔 명령 / CVar 대응). docs/CONSOLE.md
//
// 명령 추가 (어느 .cpp 에서나, 엔진·에디터·프로젝트 모듈 모두):
//
//   CE_CONSOLE_COMMAND("gc.collect", "[full:bool]", "GC 를 지금 실행한다 (full=끝까지)")
//   {
//       ce::GC::Collect(args.Bool("full", true));
//       out.Print("GC 완료");
//   }
//
// 사용법 문자열이 인자 검사·자동 완성·가이드 텍스트를 만든다:
//   <이름:형식>  필수     [이름:형식]  선택     ...      마지막 인자가 나머지 전부(공백 포함)
//   형식: int · float · bool · string · enum(a|b|c) · 등록된 후보 형식(command · logcat · 에디터의 object · scene · component · mcptool ...)
//
// 변수 (값 확인: 이름만, 바꾸기: 이름 값):
//   CE_CONSOLE_VAR(float, g_myScale, "game.myScale", 1.0f, "설명");
//
// 실행: Console::Execute("a 1; b 2") — ';' 로 여러 명령. 결과는 Console 로그 카테고리와 반환 문자열로.
// 메인 스레드에서만 부른다.
// ─────────────────────────────────────────────────────────────────────────────

namespace ce::Console {

// 실행 인자. 사용법의 이름이나 위치로 꺼낸다 (없거나 비었으면 기본값)
class Args
{
public:
    size_t             Count() const { return m_values.size(); }
    bool               Has(const char* name) const;
    const std::string& At(size_t i) const;
    std::string        Str(const char* name, const std::string& def = {}) const;
    int                Int(const char* name, int def = 0) const;
    float              Float(const char* name, float def = 0.0f) const;
    bool               Bool(const char* name, bool def = false) const;

    // 내부 (Execute 가 채운다)
    std::vector<std::string> m_values;
    std::vector<std::string> m_names;
};

// 명령 출력: 줄 단위로 모아 실행 결과·Console 로그로 보낸다
class Output
{
public:
    void Print(const char* fmt, ...);
    void Error(const char* fmt, ...);
    void Line(const std::string& text, bool error = false);
    bool Failed() const { return m_failed; }
    const std::vector<std::pair<std::string, bool>>& Lines() const { return m_lines; } // (줄, 오류)

private:
    std::vector<std::pair<std::string, bool>> m_lines;
    bool m_failed = false;
};

using CommandFn = std::function<void(const Args& args, Output& out)>;
// 후보 형식: 값 목록 (값, 설명). prefix = 지금 입력 중인 앞부분, previous = 이 명령의 앞 인자들 (예: 오브젝트 → 그 속성)
using CandidateFn = std::function<std::vector<std::pair<std::string, std::string>>(const std::string& prefix, const std::vector<std::string>& previous)>;

// 명령 등록 (같은 이름이면 바꾼다 — 핫 리로드한 모듈이 다시 등록해도 안전). 성공하면 true
bool Register(const char* name, const char* usage, const char* help, CommandFn fn);
bool Unregister(const char* name);
// 후보 형식 등록 ("object" → 씬 오브젝트 이름 등). 사용법의 <x:형식> 이 이 이름이면 자동 완성 후보로 쓴다
void RegisterCandidates(const char* typeName, CandidateFn fn, const char* description = nullptr); // description = 가이드의 인자 설명

// 변수 등록 (포인터는 프로그램 끝까지 유효해야 한다). onChange 는 값이 바뀐 뒤 불린다
bool RegisterVar(const char* name, bool* v, const char* help, std::function<void()> onChange = {});
bool RegisterVar(const char* name, int* v, const char* help, std::function<void()> onChange = {});
bool RegisterVar(const char* name, float* v, const char* help, std::function<void()> onChange = {});
bool RegisterVar(const char* name, std::string* v, const char* help, std::function<void()> onChange = {});

struct Result
{
    bool        ok = true;
    std::string text; // 출력 줄 (개행으로 이음)
};
// 한 줄 실행 (';' 로 여러 명령). 입력 줄·출력은 Console 로그로도 남긴다. record = 기록(위·아래 화살표)에 넣기
Result Execute(const std::string& line, bool record = true);

// ─── 가이드 (입력 칸 아래 자동 완성 목록 + 사용법 안내) ───
struct Suggestion
{
    std::string value;  // 고르면 현재 단어를 이것으로 바꾼다
    std::string label;  // 목록 표시 (명령이면 "이름 사용법")
    std::string detail; // 설명 · 변수의 현재 값
};
struct UsagePart
{
    std::string text;
    bool        active = false; // 지금 입력 중인 인자
    bool        optional = false;
};
struct Guide
{
    std::vector<Suggestion> items;
    size_t      replaceFrom = 0; // 고른 후보로 바꿀 범위의 시작 (입력 문자열 바이트 위치, 끝은 입력 끝)
    std::string command;         // 알아본 명령 이름 (없으면 빈 문자열)
    std::vector<UsagePart> usage;
    std::string help;
    std::string argHelp;         // 지금 인자 설명 (형식·enum 값·변수 현재 값)
    std::string error;           // 알 수 없는 명령 · 잘못된 값 · 인자 초과
};
// text = 입력 칸 내용 (커서가 끝에 있다고 본다)
Guide BuildGuide(const std::string& text);
// 후보를 적용한 새 입력 (현재 단어를 바꾸고 공백을 붙인다)
std::string Apply(const std::string& text, const Guide& guide, size_t index);

// 기록 (오래된 것부터, 최대 100줄, 같은 줄 연속은 한 번)
const std::vector<std::string>& History();

struct CommandInfo
{
    std::string name, usage, help;
    bool        isVar = false;
    std::string value; // 변수면 현재 값
};
std::vector<CommandInfo> List(const std::string& filter = {});

// 프레임률 상한 (콘솔 변수 t.maxfps, 0 = 제한 없음). 메인 루프 맨 앞에서 부른다: 이전 프레임 시작 시각(SDL_GetTicksNS)으로부터 1/maxfps 초가 지날 때까지 정밀하게 잔다
void LimitFrameRate(uint64_t prevFrameStartNs);

namespace detail {
struct AutoRegister
{
    AutoRegister(const char* name, const char* usage, const char* help, void (*fn)(const Args&, Output&))
    {
        Register(name, usage, help, fn);
    }
};
} // namespace detail

} // namespace ce::Console

#define CE_CONSOLE_CONCAT2(a, b) a##b
#define CE_CONSOLE_CONCAT(a, b) CE_CONSOLE_CONCAT2(a, b)
// 명령 정의: 뒤따르는 { } 가 본문. 본문에서 args(인자)·out(출력)을 쓴다
#ifdef CE_SHIPPING
// 출시판: 명령은 등록하지 않는다 (본문은 컴파일만 하고 링크에서 빠진다 — 이름·도움말 문자열도 실행 파일에 남지 않는다)
#define CE_CONSOLE_COMMAND(Name, Usage, Help)                                                                         \
    [[maybe_unused]] static void CE_CONSOLE_CONCAT(ceConsoleCmd_, __LINE__)([[maybe_unused]] const ::ce::Console::Args& args, \
                                                                             [[maybe_unused]] ::ce::Console::Output& out)
#define CE_CONSOLE_VAR(Type, Var, Name, Default, Help) Type Var = (Default)
#else
#define CE_CONSOLE_COMMAND(Name, Usage, Help)                                                                            \
    static void CE_CONSOLE_CONCAT(ceConsoleCmd_, __LINE__)(const ::ce::Console::Args& args, ::ce::Console::Output& out); \
    static const ::ce::Console::detail::AutoRegister CE_CONSOLE_CONCAT(ceConsoleReg_, __LINE__)(                         \
        Name, Usage, Help, &CE_CONSOLE_CONCAT(ceConsoleCmd_, __LINE__));                                                 \
    static void CE_CONSOLE_CONCAT(ceConsoleCmd_, __LINE__)([[maybe_unused]] const ::ce::Console::Args& args,             \
                                                            [[maybe_unused]] ::ce::Console::Output& out)
// 변수 정의 (전역 변수 + 등록)
#define CE_CONSOLE_VAR(Type, Var, Name, Default, Help)                                                                   \
    Type Var = (Default);                                                                                                \
    static const bool CE_CONSOLE_CONCAT(ceConsoleVar_, __LINE__) = ::ce::Console::RegisterVar((Name), &(Var), (Help))
#endif
