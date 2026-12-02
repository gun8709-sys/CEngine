#include "ce/CrashReporter.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// windows.h 다음에 와야 한다
#include <dbghelp.h>
#include <shellapi.h>
#include <csignal>
#include <cstdlib>
#include <exception>
#ifdef _DEBUG
#include <crtdbg.h>
#endif
#endif

namespace ce::Crash {

namespace {

constexpr int    kCrumbs = 64;
constexpr size_t kCrumbText = 200;
constexpr size_t kReportLogLines = 300;

struct Crumb
{
    double time = 0.0;
    char   text[kCrumbText] = {};
};

std::mutex                         g_ctxMutex;
std::map<std::string, std::string> g_context;
Crumb                              g_crumbs[kCrumbs];
std::atomic<uint32_t>              g_crumbNext{ 0 };
std::atomic<bool>                  g_installed{ false };
char                               g_app[64] = "app";
std::atomic<Crash::CrashCallback>  g_callbacks[8] = {};
Uint64                             g_start = 0;
std::string                        g_crashesDir; // Install 때 구해 둔다 (크래시 처리 중 로그 잠금 회피)
std::string                        g_logPath;

std::string Stamp(bool forFile)
{
    SDL_Time t = 0;
    SDL_DateTime d{};
    if (!SDL_GetCurrentTime(&t) || !SDL_TimeToDateTime(t, &d, true)) return "unknown";
    char buf[64];
    if (forFile)
        SDL_snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d", d.year, d.month, d.day, d.hour, d.minute, d.second);
    else
        SDL_snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", d.year, d.month, d.day, d.hour, d.minute, d.second);
    return buf;
}

std::string SeenFile() { return CrashesDir() + "seen.txt"; }

std::vector<std::string> ReadSeen()
{
    std::vector<std::string> out;
    size_t size = 0;
    char* data = static_cast<char*>(SDL_LoadFile(SeenFile().c_str(), &size));
    if (!data) return out;
    std::string all(data, size);
    SDL_free(data);
    size_t pos = 0;
    while (pos < all.size()) {
        size_t end = all.find('\n', pos);
        if (end == std::string::npos) end = all.size();
        std::string line = all.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(line);
        pos = end + 1;
    }
    return out;
}

// report.txt 앞부분에서 "키: 값" 을 찾는다
std::string HeaderValue(const std::string& text, const char* key)
{
    const std::string k = std::string(key) + ": ";
    const size_t p = text.find(k);
    if (p == std::string::npos) return {};
    const size_t e = text.find('\n', p);
    std::string v = text.substr(p + k.size(), (e == std::string::npos ? text.size() : e) - p - k.size());
    if (!v.empty() && v.back() == '\r') v.pop_back();
    return v;
}

#ifdef _WIN32

constexpr DWORD kCodeNoException = 0xE0000CE1; // terminate·abort 등 SEH 예외가 아닌 크래시

struct CrashRequest
{
    EXCEPTION_POINTERS* ep = nullptr;
    DWORD               threadId = 0;
    const char*         reason = nullptr;
};

HANDLE                       g_requestEvent = nullptr;
HANDLE                       g_doneEvent = nullptr;
HANDLE                       g_worker = nullptr;
CrashRequest                 g_request;
std::atomic<bool>            g_handling{ false };
LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;
std::terminate_handler       g_prevTerminate = nullptr;
char                         g_reasonBuf[512] = {};
bool                         g_showDialog = true;

std::wstring Widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string Narrow(const wchar_t* w)
{
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

void Appendf(std::string& out, const char* fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out += buf;
}

const char* CodeName(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "접근 위반 (ACCESS_VIOLATION)";
    case EXCEPTION_STACK_OVERFLOW: return "스택 넘침 (STACK_OVERFLOW)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "정수 0 나누기 (INT_DIVIDE_BY_ZERO)";
    case EXCEPTION_INT_OVERFLOW: return "정수 넘침 (INT_OVERFLOW)";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "잘못된 명령 (ILLEGAL_INSTRUCTION)";
    case EXCEPTION_PRIV_INSTRUCTION: return "특권 명령 (PRIV_INSTRUCTION)";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "배열 범위 초과 (ARRAY_BOUNDS_EXCEEDED)";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "정렬 안 된 접근 (DATATYPE_MISALIGNMENT)";
    case EXCEPTION_IN_PAGE_ERROR: return "페이지 읽기 오류 (IN_PAGE_ERROR)";
    case EXCEPTION_BREAKPOINT: return "중단점 (BREAKPOINT)";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "실수 0 나누기 (FLT_DIVIDE_BY_ZERO)";
    case EXCEPTION_FLT_INVALID_OPERATION: return "실수 잘못된 연산 (FLT_INVALID_OPERATION)";
    case 0xC0000374: return "힙 손상 (HEAP_CORRUPTION)";
    case 0xC0000409: return "스택 버퍼 넘침/빠른 실패 (STACK_BUFFER_OVERRUN)";
    case 0xE06D7363: return "처리 안 된 C++ 예외";
    case kCodeNoException: return "치명적 오류";
    default: return "알 수 없는 예외";
    }
}

// 주소 → "모듈+오프셋 함수 (파일:줄)"
std::string DescribeAddress(HANDLE process, DWORD64 addr)
{
    std::string out;
    char modName[MAX_PATH] = "?";
    DWORD64 modBase = SymGetModuleBase64(process, addr);
    if (modBase) {
        wchar_t wpath[MAX_PATH];
        if (GetModuleFileNameW(reinterpret_cast<HMODULE>(modBase), wpath, MAX_PATH)) { // NOLINT(performance-no-int-to-ptr)
            const std::string p = Narrow(wpath);
            const size_t slash = p.find_last_of("\\/");
            SDL_strlcpy(modName, slash == std::string::npos ? p.c_str() : p.c_str() + slash + 1, sizeof(modName));
        }
    }
    Appendf(out, "0x%016llx %s+0x%llx", static_cast<unsigned long long>(addr), modName,
            static_cast<unsigned long long>(modBase ? addr - modBase : addr));

    alignas(SYMBOL_INFO) char symBuf[sizeof(SYMBOL_INFO) + 512] = {};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 511;
    DWORD64 disp = 0;
    if (SymFromAddr(process, addr, &disp, sym)) Appendf(out, "  %s+0x%llx", sym->Name, static_cast<unsigned long long>(disp));
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD lineDisp = 0;
    if (SymGetLineFromAddr64(process, addr, &lineDisp, &line)) Appendf(out, "  (%s:%lu)", line.FileName, line.LineNumber);
    return out;
}

// 요약 위치에서 건너뛸 프레임: 크래시 처리기·CRT·OS 의 예외 발생 경로 (실제 원인은 그 바깥 호출자)
bool IsHandlerFrame(const std::string& d)
{
    static const char* kNoise[] = { "Crash::`anonymous namespace'", "KERNELBASE.dll", "ntdll.dll", "ucrtbase", "vcruntime", "msvcp",
                                    "\\crt\\", "\\crts\\", "\\vctools\\", " abort", " raise", "terminate", "_invoke_watson", "_invalid_parameter",
                                    "purecall", "CxxThrowException", "RaiseException", "strcpy_s", "_CrtDbg", "__chkstk" };
    std::string lower = d;
    for (char& ch : lower) ch = static_cast<char>(SDL_tolower(static_cast<unsigned char>(ch)));
    for (const char* n : kNoise) {
        std::string ln = n;
        for (char& ch : ln) ch = static_cast<char>(SDL_tolower(static_cast<unsigned char>(ch)));
        if (lower.find(ln) != std::string::npos) return true;
    }
    return false;
}

// 처리 안 된 C++ 예외(0xE06D7363)의 형식 이름과 what() (MSVC x64 ThrowInfo 배치). 잘못된 메모리를 읽어도 죽지 않게 SEH 로 감싼다
struct CeCatchableType { unsigned props; int pType; int mdisp; int pdisp; int vdisp; int size; int copyFn; };
struct CeCatchableTypeArray { int count; int types[1]; };
struct CeThrowInfo { unsigned attrs; int unwind; int forwardCompat; int catchableTypes; };
struct CeTypeDescriptor { const void* vft; void* spare; char name[1]; };

void DemangleTypeName(const char* raw, char* out, size_t outSize)
{
    // ".?AVruntime_error@std@@" → "std::runtime_error"
    const char* p = raw;
    if (p[0] == '.' && p[1] == '?' && p[2] == 'A' && (p[3] == 'V' || p[3] == 'U')) p += 4;
    const char* parts[8];
    size_t lens[8];
    int n = 0;
    while (*p && *p != '@' && n < 8) {
        const char* s = p;
        while (*p && *p != '@') ++p;
        parts[n] = s;
        lens[n++] = static_cast<size_t>(p - s);
        if (*p == '@') ++p;
    }
    out[0] = 0;
    for (int i = n - 1; i >= 0; --i) {
        if (i != n - 1) SDL_strlcat(out, "::", outSize);
        char tmp[128];
        SDL_strlcpy(tmp, parts[i], std::min(sizeof(tmp), lens[i] + 1));
        SDL_strlcat(out, tmp, outSize);
    }
    if (!out[0]) SDL_strlcpy(out, raw, outSize);
}

void DescribeCppExceptionRaw(const EXCEPTION_RECORD* rec, char* out, size_t outSize)
{
    out[0] = 0;
    __try {
        if (rec->NumberParameters < 4) return;
        const ULONG_PTR obj = rec->ExceptionInformation[1];
        const auto* ti = reinterpret_cast<const CeThrowInfo*>(rec->ExceptionInformation[2]); // NOLINT(performance-no-int-to-ptr)
        const ULONG_PTR base = rec->ExceptionInformation[3];
        if (!ti || !base) return;
        const auto* cta = reinterpret_cast<const CeCatchableTypeArray*>(base + static_cast<ULONG_PTR>(ti->catchableTypes)); // NOLINT(performance-no-int-to-ptr)
        const char* firstName = nullptr;
        int exceptionDisp = -1;
        for (int i = 0; i < cta->count && i < 16; ++i) {
            const auto* ct = reinterpret_cast<const CeCatchableType*>(base + static_cast<ULONG_PTR>(cta->types[i])); // NOLINT(performance-no-int-to-ptr)
            const auto* td = reinterpret_cast<const CeTypeDescriptor*>(base + static_cast<ULONG_PTR>(ct->pType)); // NOLINT(performance-no-int-to-ptr)
            if (!firstName) firstName = td->name;
            if (SDL_strcmp(td->name, ".?AVexception@std@@") == 0) exceptionDisp = ct->mdisp;
        }
        if (firstName) DemangleTypeName(firstName, out, outSize);
        if (exceptionDisp >= 0 && obj) {
            const auto* ex = reinterpret_cast<const std::exception*>(obj + static_cast<ULONG_PTR>(exceptionDisp)); // NOLINT(performance-no-int-to-ptr)
            SDL_strlcat(out, ": ", outSize);
            SDL_strlcat(out, ex->what(), outSize);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        SDL_strlcat(out, " (형식 정보를 읽지 못함)", outSize);
    }
}

std::string WalkStack(HANDLE process, HANDLE thread, const CONTEXT& ctxIn, int maxFrames, std::string* topFrame)
{
    std::string out;
    CONTEXT ctx = ctxIn;
    STACKFRAME64 frame{};
    DWORD machine = 0;
#if defined(_M_X64)
    machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrStack.Offset = ctx.Rsp;
#elif defined(_M_ARM64)
    machine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset = ctx.Pc;
    frame.AddrFrame.Offset = ctx.Fp;
    frame.AddrStack.Offset = ctx.Sp;
#else
    machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset = ctx.Eip;
    frame.AddrFrame.Offset = ctx.Ebp;
    frame.AddrStack.Offset = ctx.Esp;
#endif
    frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
    DWORD64 lastPc = 0;
    int repeats = 0;
    for (int i = 0; i < maxFrames; ++i) {
        if (!StackWalk64(machine, process, thread, &frame, &ctx, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
        if (frame.AddrPC.Offset == 0) break;
        const std::string d = DescribeAddress(process, frame.AddrPC.Offset);
        if (topFrame && topFrame->empty() && !IsHandlerFrame(d)) *topFrame = d;
        if (frame.AddrPC.Offset == lastPc) { // 재귀(스택 넘침)는 같은 프레임이 수천 번 — 접어서 보여 준다
            ++repeats;
            continue;
        }
        if (repeats) Appendf(out, "       … 위 프레임 %d번 더 반복\n", repeats);
        repeats = 0;
        lastPc = frame.AddrPC.Offset;
        Appendf(out, "  #%-2d %s\n", i, d.c_str());
    }
    if (repeats) Appendf(out, "       … 위 프레임 %d번 더 반복\n", repeats);
    return out;
}

std::string OsVersion()
{
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion"))); // NOLINT(bugprone-casting-through-void)
        if (fn && fn(&v) == 0) {
            char buf[64];
            SDL_snprintf(buf, sizeof(buf), "Windows %lu.%lu (빌드 %lu)", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
            return buf;
        }
    }
    return "Windows";
}

bool WriteAll(const std::string& path, const std::string& data)
{
    HANDLE f = CreateFileW(Widen(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(f);
    return ok && written == data.size();
}

// 크래시 처리 스레드가 부른다 (스택이 넘친 스레드 대신 멀쩡한 스레드에서 덤프·심볼 처리)
void WriteCrashReport(const CrashRequest& req)
{
    const HANDLE process = GetCurrentProcess();
    const DWORD pid = GetCurrentProcessId();
    char dirName[160];
    SDL_snprintf(dirName, sizeof(dirName), "%s_%s_%lu", g_app, Stamp(true).c_str(), pid);
    const std::string dir = g_crashesDir + dirName + "/"; // 미리 구한 경로 (로그 잠금을 크래시 중에 잡지 않게)
    CreateDirectoryW(Widen(g_crashesDir).c_str(), nullptr);
    CreateDirectoryW(Widen(dir).c_str(), nullptr);

    // 1) 미니덤프 (가장 먼저: 이후 단계에서 또 문제가 나도 덤프는 남게)
    HANDLE dumpFile = CreateFileW(Widen(dir + "minidump.dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool dumpOk = false;
    if (dumpFile != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = req.threadId;
        mei.ExceptionPointers = req.ep;
        mei.ClientPointers = FALSE;
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) — 플래그 조합
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory | MiniDumpWithThreadInfo |
                                                     MiniDumpWithUnloadedModules | MiniDumpWithDataSegs);
        dumpOk = MiniDumpWriteDump(process, pid, dumpFile, type, req.ep ? &mei : nullptr, nullptr, nullptr) != FALSE;
        CloseHandle(dumpFile);
    }

    // 2) 심볼 (실행 파일 폴더의 .pdb)
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
    const char* base = SDL_GetBasePath();
    const bool symOk = SymInitialize(process, base, TRUE) != FALSE;

    std::string r;
    r.reserve(size_t{ 64 } * 1024);
    std::string where;
    std::string stack;
    DWORD code = 0;
    if (req.ep && req.ep->ExceptionRecord && req.ep->ContextRecord) {
        code = req.ep->ExceptionRecord->ExceptionCode;
        HANDLE thread = OpenThread(THREAD_ALL_ACCESS, FALSE, req.threadId);
        stack = WalkStack(process, thread ? thread : GetCurrentThread(), *req.ep->ContextRecord, 1024, &where);
        if (thread) CloseHandle(thread);
        if (where.empty() && symOk) where = DescribeAddress(process, reinterpret_cast<DWORD64>(req.ep->ExceptionRecord->ExceptionAddress));
    }

    std::string what = CodeName(code);
    if (code == EXCEPTION_ACCESS_VIOLATION && req.ep->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR op = req.ep->ExceptionRecord->ExceptionInformation[0];
        Appendf(what, " — %s 0x%016llx", op == 0 ? "읽기" : op == 1 ? "쓰기" : "실행",
                static_cast<unsigned long long>(req.ep->ExceptionRecord->ExceptionInformation[1]));
    }
    if (code == 0xE06D7363) {
        char cpp[512];
        DescribeCppExceptionRaw(req.ep->ExceptionRecord, cpp, sizeof(cpp));
        if (cpp[0]) Appendf(what, " — %s", cpp);
    }
    if (req.reason && *req.reason) Appendf(what, " — %s", req.reason);

    Appendf(r, "CustomEngine 크래시 보고서\n");
    Appendf(r, "앱: %s\n", g_app);
    Appendf(r, "시각: %s\n", Stamp(false).c_str());
    Appendf(r, "요약: %s @ %s\n", what.c_str(), where.empty() ? "?" : where.c_str());
    Appendf(r, "예외 코드: 0x%08lX\n", code);
    Appendf(r, "PID: %lu  스레드: %lu%s\n", pid, req.threadId, req.threadId == GetCurrentThreadId() ? "" : "");
    Appendf(r, "실행 시간: %.1f초\n", static_cast<double>(SDL_GetTicksNS() - g_start) * 1e-9);
    Appendf(r, "빌드: %s %s (%s)\n", __DATE__, __TIME__,
#ifdef NDEBUG
            "Release"
#else
            "Debug"
#endif
    );
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    Appendf(r, "실행 파일: %s\n", Narrow(exe).c_str());
    Appendf(r, "명령줄: %s\n", Narrow(GetCommandLineW()).c_str());
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    GlobalMemoryStatusEx(&mem);
    Appendf(r, "OS: %s  CPU 코어: %d  메모리: %llu/%llu MB 사용\n", OsVersion().c_str(), SDL_GetNumLogicalCPUCores(),
            static_cast<unsigned long long>((mem.ullTotalPhys - mem.ullAvailPhys) >> 20), static_cast<unsigned long long>(mem.ullTotalPhys >> 20));
    Appendf(r, "미니덤프: %s\n", dumpOk ? "minidump.dmp (Visual Studio 로 열고 '네이티브만 디버그')" : "쓰기 실패");
    Appendf(r, "심볼: %s\n", symOk ? "로드됨 (실행 파일 옆 .pdb)" : "없음");

    Appendf(r, "\n[콜스택 — 크래시 스레드 %lu]\n", req.threadId);
    r += stack.empty() ? "  (콜스택을 얻지 못함)\n" : stack;

    Appendf(r, "\n[앱 상태]\n");
    {
        std::unique_lock<std::mutex> lock(g_ctxMutex, std::try_to_lock); // 크래시 중엔 기다리지 않는다
        if (g_context.empty()) r += "  (없음)\n";
        for (const auto& kv : g_context) Appendf(r, "  %s = %s\n", kv.first.c_str(), kv.second.c_str());
    }

    Appendf(r, "\n[최근 동작 — 오래된 것부터]\n");
    const uint32_t next = g_crumbNext.load();
    const uint32_t n = std::min<uint32_t>(next, kCrumbs);
    if (n == 0) r += "  (없음)\n";
    for (uint32_t i = next - n; i < next; ++i) {
        const Crumb& c = g_crumbs[i % kCrumbs];
        Appendf(r, "  [%9.3f] %s\n", c.time, c.text);
    }

    Appendf(r, "\n[최근 로그 %zu줄 — 오래된 것부터]\n", kReportLogLines);
    DumpRecentLogsUnsafe(
        [&](const LogEntry& e) {
            Appendf(r, "  [%9.3f][%s][%s] ", e.time, LogPriorityName(e.priority), LogCatName(e.cat));
            r += e.text;
            r += '\n';
        },
        kReportLogLines);

    WriteAll(dir + "report.txt", r);
    for (auto& cb : g_callbacks)
        if (CrashCallback fn = cb.load()) fn();
    FlushLogFile();
    const std::string logPath = g_logPath;
    if (!logPath.empty()) { // 로그 파일은 쓰기용으로 열려 있어 CopyFile 이 실패한다 → 공유 모드로 직접 읽어 복사
        HANDLE src = CreateFileW(Widen(logPath).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (src != INVALID_HANDLE_VALUE) {
            std::string data;
            char buf[64 * 1024];
            DWORD got = 0;
            while (data.size() < size_t{ 64 } * 1024 * 1024 && ReadFile(src, buf, sizeof(buf), &got, nullptr) && got > 0) data.append(buf, got);
            CloseHandle(src);
            WriteAll(dir + "log.txt", data);
        }
    }
    if (symOk) SymCleanup(process);

    // 화면 알림 (자동 시험은 환경 변수 CE_NO_CRASH_DIALOG=1 로 끈다)
    const char* noDialog = SDL_getenv("CE_NO_CRASH_DIALOG");
    if (g_showDialog && !(noDialog && *noDialog == '1')) {
        std::string msg = std::string("프로그램에 문제가 생겨 종료합니다.\n\n") + what + "\n\n보고서를 저장했습니다:\n" + dir +
                          "\n\n보고서 폴더를 열까요?";
        if (MessageBoxW(nullptr, Widen(msg).c_str(), Widen(std::string(g_app) + " 크래시").c_str(),
                        MB_YESNO | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND) == IDYES)
            ShellExecuteW(nullptr, L"open", Widen(dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

DWORD WINAPI WorkerMain(LPVOID)
{
    if (WaitForSingleObject(g_requestEvent, INFINITE) == WAIT_OBJECT_0 && g_request.ep) WriteCrashReport(g_request);
    SetEvent(g_doneEvent);
    return 0;
}

void HandleCrash(EXCEPTION_POINTERS* ep, const char* reason)
{
    if (g_handling.exchange(true)) { // 다른 스레드가 이미 처리 중 → 끝날 때까지 기다렸다 종료
        if (g_doneEvent) WaitForSingleObject(g_doneEvent, 120000);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    g_request.ep = ep;
    g_request.threadId = GetCurrentThreadId();
    g_request.reason = reason;
    if (g_worker && g_requestEvent) {
        SetEvent(g_requestEvent);
        WaitForSingleObject(g_doneEvent, 300000); // 대화 상자를 띄웠을 수 있어 넉넉히
    } else {
        WriteCrashReport(g_request);
    }
}

LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS* ep)
{
    HandleCrash(ep, nullptr);
    return EXCEPTION_EXECUTE_HANDLER; // 기본 처리(WER 창) 없이 종료
}

[[noreturn]] void CrashNoException(const char* reason)
{
    CONTEXT ctx{};
    RtlCaptureContext(&ctx);
    EXCEPTION_RECORD rec{};
    rec.ExceptionCode = kCodeNoException;
#if defined(_M_X64)
    rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip); // NOLINT(performance-no-int-to-ptr)
#elif defined(_M_ARM64)
    rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Pc); // NOLINT(performance-no-int-to-ptr)
#endif
    EXCEPTION_POINTERS ep{ &rec, &ctx };
    HandleCrash(&ep, reason);
    TerminateProcess(GetCurrentProcess(), 3);
    for (;;) Sleep(INFINITE);
}

void OnTerminate()
{
    const char* reason = "std::terminate 호출";
    if (std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            SDL_snprintf(g_reasonBuf, sizeof(g_reasonBuf), "처리 안 된 C++ 예외: %s", ex.what());
            reason = g_reasonBuf;
        } catch (...) {
            reason = "처리 안 된 C++ 예외 (std::exception 아님)";
        }
    }
    CrashNoException(reason);
}

void OnPurecall() { CrashNoException("순수 가상 함수 호출 (purecall)"); }

void OnInvalidParameter(const wchar_t* expr, const wchar_t* func, const wchar_t* file, unsigned line, uintptr_t)
{
    if (expr || func || file) {
        SDL_snprintf(g_reasonBuf, sizeof(g_reasonBuf), "잘못된 CRT 인자: %s (%s %s:%u)", Narrow(expr).c_str(), Narrow(func).c_str(),
                     Narrow(file).c_str(), line);
        CrashNoException(g_reasonBuf);
    }
    CrashNoException("잘못된 CRT 인자");
}

void OnAbortSignal(int) { CrashNoException("abort() 호출"); }

} // namespace
#ifndef CE_SHIPPING // 시험용 크래시는 출시판에서 뺀다
namespace test {
#pragma warning(push)
#pragma warning(disable : 4717) // 일부러 끝없는 재귀
__declspec(noinline) int Recurse(volatile int n)
{
    volatile char pad[4096];
    pad[0] = static_cast<char>(n);
    return Recurse(n + 1) + pad[0];
}
#pragma warning(pop)

struct PureBase
{
    PureBase() { Call(); }
    virtual ~PureBase() = default;
    virtual void F() = 0;
    __declspec(noinline) void Call() { F(); } // NOLINT(clang-analyzer-cplusplus.PureVirtualCall) — 일부러 (purecall 시험)
};
struct PureDerived : PureBase
{
    void F() override {}
};
} // namespace test
#endif
namespace {

#endif // _WIN32

// SDL_assert 실패: 숨은 대화 상자에서 멈추지 않게 로그·흔적으로 남기고 계속 (디버거가 붙어 있으면 중단점)
SDL_AssertState SDLCALL OnSdlAssert(const SDL_AssertData* d, void*)
{
#ifdef _WIN32
    if (IsDebuggerPresent()) return SDL_ASSERTION_BREAK;
#endif
    if (d->trigger_count <= 1 || d->trigger_count % 1000 == 0) {
        const char* file = d->filename ? d->filename : "?";
        const char* slash = std::max(std::strrchr(file, '/'), std::strrchr(file, '\\'));
        CE_LOGE(Core, "SDL assert 실패 (%u회): %s — %s:%d %s", d->trigger_count, d->condition ? d->condition : "?", slash ? slash + 1 : file,
                d->linenum, d->function ? d->function : "");
        Breadcrumb("Assert", std::string(d->condition ? d->condition : "?") + " @ " + (slash ? slash + 1 : file) + ":" + std::to_string(d->linenum));
    }
    return SDL_ASSERTION_IGNORE;
}

} // namespace

std::string CrashesDir() { return SavedDir() + "Crashes/"; }

void Install(const char* appName)
{
    if (g_installed.exchange(true)) return;
    SDL_strlcpy(g_app, appName ? appName : "app", sizeof(g_app));
    g_start = SDL_GetTicksNS();
    g_crashesDir = CrashesDir();
    SDL_SetAssertionHandler(OnSdlAssert, nullptr);
    g_logPath = LogFilePath();
    SDL_CreateDirectory(CrashesDir().c_str());
#ifdef _WIN32
    g_requestEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_requestEvent && g_doneEvent) g_worker = CreateThread(nullptr, SIZE_T{ 256 } * 1024, WorkerMain, nullptr, 0, nullptr);
    ULONG guarantee = 64 * 1024; // 스택 넘침 때도 필터가 돌 여유
    SetThreadStackGuarantee(&guarantee);
    g_prevFilter = SetUnhandledExceptionFilter(UnhandledFilter);
    g_prevTerminate = std::set_terminate(OnTerminate);
    _set_purecall_handler(OnPurecall);
    _set_invalid_parameter_handler(OnInvalidParameter);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#ifdef _DEBUG
    // 디버거가 없으면 Debug CRT 의 assert 대화 상자(숨은 창에서 멈춤) 대신 디버그 출력으로 보내고 크래시 처리로 넘긴다
    if (!IsDebuggerPresent()) {
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_DEBUG);
        _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_DEBUG);
    }
#endif
    signal(SIGABRT, OnAbortSignal);
    CE_LOGI(Core, "크래시 보고 켬 → %s", CrashesDir().c_str());
#else
    CE_LOGW(Core, "크래시 보고는 아직 Windows 에서만 동작합니다");
#endif
    // 지난 실행의 크래시 알림
    const std::vector<ReportInfo> pending = PendingReports();
    if (!pending.empty()) {
        const ReportInfo& r = pending.front();
        CE_LOGW(Core, "확인 안 한 크래시 보고서 %d개. 가장 최근 (%s %s): %s → %sreport.txt", static_cast<int>(pending.size()), r.app.c_str(),
                r.time.c_str(), r.summary.c_str(), r.dir.c_str());
    }
}

void Uninstall()
{
    if (!g_installed.exchange(false)) return;
#ifdef _WIN32
    SDL_SetAssertionHandler(nullptr, nullptr);
    SetUnhandledExceptionFilter(g_prevFilter);
    std::set_terminate(g_prevTerminate);
    signal(SIGABRT, SIG_DFL);
    if (g_worker) {
        g_request.ep = nullptr;
        SetEvent(g_requestEvent); // 처리 스레드를 깨워 끝낸다
        WaitForSingleObject(g_worker, 2000);
        CloseHandle(g_worker);
        g_worker = nullptr;
    }
    if (g_requestEvent) CloseHandle(g_requestEvent);
    if (g_doneEvent) CloseHandle(g_doneEvent);
    g_requestEvent = g_doneEvent = nullptr;
#endif
}

bool IsInstalled() { return g_installed.load(); }

void SetContext(const char* key, const std::string& value)
{
    if (!key) return;
    std::lock_guard<std::mutex> lock(g_ctxMutex);
    if (value.empty()) g_context.erase(key);
    else g_context[key] = value;
}

void AddCrashCallback(CrashCallback fn)
{
    for (auto& cb : g_callbacks) {
        CrashCallback expected = nullptr;
        if (cb.compare_exchange_strong(expected, fn)) return;
    }
}

void RemoveCrashCallback(CrashCallback fn)
{
    for (auto& cb : g_callbacks) {
        CrashCallback expected = fn;
        cb.compare_exchange_strong(expected, nullptr);
    }
}

void Breadcrumb(const char* category, const std::string& text)
{
    const uint32_t i = g_crumbNext.fetch_add(1);
    Crumb& c = g_crumbs[i % kCrumbs];
    c.time = static_cast<double>(SDL_GetTicksNS() - g_start) * 1e-9;
    SDL_snprintf(c.text, sizeof(c.text), "%s: %s", category ? category : "", text.c_str());
}

std::vector<ReportInfo> ListReports(size_t maxCount)
{
    std::vector<ReportInfo> out;
    const std::string root = CrashesDir();
    int n = 0;
    char** list = SDL_GlobDirectory(root.c_str(), "*", 0, &n);
    if (!list) return out;
    std::vector<std::string> names(list, list + n);
    SDL_free(static_cast<void*>(list));
    const std::vector<std::string> seen = ReadSeen();
    struct Item { SDL_Time t; ReportInfo info; };
    std::vector<Item> items;
    for (const std::string& name : names) {
        const std::string dir = root + name + "/";
        SDL_PathInfo pi{};
        if (!SDL_GetPathInfo((dir + "report.txt").c_str(), &pi) || pi.type != SDL_PATHTYPE_FILE) continue;
        ReportInfo info;
        info.dir = dir;
        const std::string head = ReadReport(dir, 4096);
        info.app = HeaderValue(head, "앱");
        info.time = HeaderValue(head, "시각");
        info.summary = HeaderValue(head, "요약");
        info.isNew = std::find(seen.begin(), seen.end(), name) == seen.end();
        items.push_back({ pi.modify_time, std::move(info) });
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.t > b.t; });
    for (size_t i = 0; i < items.size() && i < maxCount; ++i) out.push_back(std::move(items[i].info));
    return out;
}

std::string ReadReport(const std::string& dir, size_t maxBytes)
{
    std::string path = dir;
    if (!path.empty() && path.back() != '/' && path.back() != '\\') path += '/';
    SDL_IOStream* io = SDL_IOFromFile((path + "report.txt").c_str(), "rb");
    if (!io) return {};
    std::string s(maxBytes, '\0');
    const size_t got = SDL_ReadIO(io, s.data(), maxBytes);
    SDL_CloseIO(io);
    s.resize(got);
    return s;
}

std::vector<ReportInfo> PendingReports()
{
    std::vector<ReportInfo> all = ListReports(50);
    all.erase(std::remove_if(all.begin(), all.end(), [](const ReportInfo& r) { return !r.isNew; }), all.end());
    return all;
}

void MarkReportsSeen()
{
    std::string text;
    for (const ReportInfo& r : ListReports(200)) {
        std::string name = r.dir;
        if (!name.empty() && name.back() == '/') name.pop_back();
        const size_t slash = name.find_last_of("/\\");
        text += (slash == std::string::npos ? name : name.substr(slash + 1)) + "\n";
    }
    SDL_SaveFile(SeenFile().c_str(), text.data(), text.size());
}

bool TriggerTestCrash(const char* kind)
{
#ifdef CE_SHIPPING
    (void)kind; // 출시판: 시험용 크래시 없음
    return false;
#else
    if (!kind) return false;
    CE_LOGW(Core, "시험용 크래시 실행: %s", kind);
    Breadcrumb("Crash", std::string("시험용 크래시 ") + kind);
    FlushLogFile();
    if (SDL_strcmp(kind, "access") == 0) {
        volatile int* p = nullptr;
        *p = 1; // NOLINT(clang-analyzer-core.NullDereference)
        return true;
    }
    if (SDL_strcmp(kind, "divzero") == 0) {
        volatile int z = 0;
        volatile int r = 1 / z;
        (void)r;
        return true;
    }
    if (SDL_strcmp(kind, "abort") == 0) std::abort();
    if (SDL_strcmp(kind, "terminate") == 0) std::terminate();
    if (SDL_strcmp(kind, "throw") == 0) throw std::runtime_error("시험용 처리 안 된 예외");
#ifdef _WIN32
    if (SDL_strcmp(kind, "stack") == 0) return test::Recurse(0) != 0;
    if (SDL_strcmp(kind, "purecall") == 0) {
        test::PureDerived d;
        return true;
    }
    if (SDL_strcmp(kind, "invalidparam") == 0) {
        char buf[4];
        strcpy_s(buf, sizeof(buf), "너무 긴 문자열");
        return true;
    }
#endif
    return false;
#endif
}

} // namespace ce::Crash
