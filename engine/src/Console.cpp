#include "ce/Console.h"

#include "ce/GC.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <map>

namespace ce::Console {

namespace {
float s_maxFps = 0.0f; // t.maxfps
#ifdef CE_SHIPPING
constexpr bool kEnabled = false; // 출시판: 명령·변수 등록과 실행을 막는다 (docs/DEV_TOOLS.md)
#else
constexpr bool kEnabled = true;
#endif

struct ArgDef
{
    std::string name;
    std::string type; // int · float · bool · string · enum · 후보 형식 이름
    std::vector<std::string> enumValues;
    bool optional = false;
    bool rest = false; // 나머지 전부
};

enum class VarKind { None, Bool, Int, Float, String };

struct Entry
{
    std::string name, usage, help;
    std::vector<ArgDef> args;
    CommandFn fn;
    VarKind   var = VarKind::None;
    void*     ptr = nullptr;
    std::function<void()> onChange;
};

std::string Lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return s;
}

std::map<std::string, Entry>& Entries() // 키 = 소문자 이름 (정렬된 목록)
{
    static std::map<std::string, Entry> s;
    return s;
}
struct CandidateType
{
    CandidateFn fn;
    std::string description;
};
std::map<std::string, CandidateType>& CandidateTypes()
{
    static std::map<std::string, CandidateType> s;
    return s;
}
std::vector<std::string>& HistoryList()
{
    static std::vector<std::string> s;
    return s;
}

std::vector<ArgDef> ParseUsage(const std::string& usage)
{
    std::vector<ArgDef> out;
    size_t i = 0;
    while (i < usage.size()) {
        while (i < usage.size() && usage[i] == ' ') ++i;
        if (i >= usage.size()) break;
        const char open = usage[i];
        const char close = open == '<' ? '>' : open == '[' ? ']' : 0;
        size_t end = close ? usage.find(close, i + 1) : usage.find(' ', i);
        if (end == std::string::npos) end = usage.size();
        std::string body = close ? usage.substr(i + 1, end - i - 1) : usage.substr(i, end - i);
        i = end + 1;
        ArgDef a;
        a.optional = open == '[';
        if (body.size() >= 3 && body.compare(body.size() - 3, 3, "...") == 0) {
            a.rest = true;
            body.resize(body.size() - 3);
        }
        const size_t colon = body.find(':');
        a.name = body.substr(0, colon);
        a.type = colon == std::string::npos ? "string" : body.substr(colon + 1);
        if (a.type.rfind("enum(", 0) == 0) {
            const std::string list = a.type.substr(5, a.type.size() - 5 - (a.type.back() == ')' ? 1 : 0));
            size_t p = 0;
            while (p <= list.size()) {
                const size_t bar = list.find('|', p);
                std::string v = list.substr(p, bar == std::string::npos ? std::string::npos : bar - p);
                if (!v.empty()) a.enumValues.push_back(v);
                if (bar == std::string::npos) break;
                p = bar + 1;
            }
            a.type = "enum";
        }
        out.push_back(std::move(a));
    }
    return out;
}

// 표시용 사용법: enum(a|b|c) 는 enum 으로 줄인다 (값은 가이드 후보·help <명령> 에)
std::string CompactUsage(const std::vector<ArgDef>& args)
{
    std::string s;
    for (const ArgDef& a : args) {
        if (!s.empty()) s += ' ';
        s += (a.optional ? "[" : "<") + a.name + ":" + a.type + (a.rest ? "..." : "") + (a.optional ? "]" : ">");
    }
    return s;
}

struct Token
{
    std::string text;  // 따옴표를 벗긴 값
    size_t      begin = 0;
};

// 공백으로 나눈다 ("..." 안의 공백은 유지). trailingSpace = 마지막 단어 뒤에 공백이 있다 (다음 인자를 입력할 차례)
std::vector<Token> Tokenize(const std::string& s, bool* trailingSpace = nullptr)
{
    std::vector<Token> out;
    size_t i = 0;
    bool quoted = false;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        Token t;
        t.begin = i;
        quoted = false;
        while (i < s.size() && (quoted || (s[i] != ' ' && s[i] != '\t'))) {
            // 따옴표 안의 \" · \\ 는 글자 그대로
            if (quoted && s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\\')) {
                t.text += s[i + 1];
                i += 2;
                continue;
            }
            if (s[i] == '"') quoted = !quoted;
            else t.text += s[i];
            ++i;
        }
        out.push_back(std::move(t));
    }
    // 따옴표가 열린 채 끝나면 끝의 공백은 값의 일부 (다음 인자로 넘어가지 않는다)
    if (trailingSpace) *trailingSpace = !quoted && !s.empty() && (s.back() == ' ' || s.back() == '\t');
    return out;
}

// ';' 로 나눈다 (따옴표 안은 제외, 따옴표 안의 \" 는 닫는 따옴표가 아님). 각 조각의 시작 위치도
std::vector<std::pair<std::string, size_t>> SplitCommands(const std::string& line)
{
    std::vector<std::pair<std::string, size_t>> out;
    bool quoted = false;
    size_t start = 0;
    for (size_t i = 0; i <= line.size(); ++i) {
        if (quoted && i + 1 < line.size() && line[i] == '\\' && (line[i + 1] == '"' || line[i + 1] == '\\')) {
            ++i;
            continue;
        }
        if (i < line.size() && line[i] == '"') quoted = !quoted;
        if (i == line.size() || (line[i] == ';' && !quoted)) {
            out.emplace_back(line.substr(start, i - start), start);
            start = i + 1;
        }
    }
    return out;
}

bool ParseBool(const std::string& s, bool& out)
{
    const std::string l = Lower(s);
    if (l == "1" || l == "true" || l == "on" || l == "yes" || l == "켬") { out = true; return true; }
    if (l == "0" || l == "false" || l == "off" || l == "no" || l == "끔") { out = false; return true; }
    return false;
}
bool ParseInt(const std::string& s, int& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    // 10진 (앞의 0 을 8진으로 읽지 않는다). 16진은 0x 접두어만
    const bool hex = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    const long v = std::strtol(s.c_str(), &end, hex ? 16 : 10);
    if (errno != 0 || *end != '\0' || v < INT_MIN || v > INT_MAX) return false;
    out = static_cast<int>(v);
    return true;
}
bool ParseFloat(const std::string& s, float& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (*end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

// 값 검사. enum 은 대소문자를 무시하고 정식 표기로 바꾼다. 실패하면 이유
bool CheckValue(const ArgDef& a, std::string& v, std::string& why)
{
    if (a.type == "int") {
        int x = 0;
        if (!ParseInt(v, x)) { why = a.name + " 은(는) 정수여야 합니다: " + v; return false; }
    } else if (a.type == "float") {
        float x = 0;
        if (!ParseFloat(v, x)) { why = a.name + " 은(는) 숫자여야 합니다: " + v; return false; }
    } else if (a.type == "bool") {
        bool x = false;
        if (!ParseBool(v, x)) { why = a.name + " 은(는) on/off · 1/0 · true/false 여야 합니다: " + v; return false; }
    } else if (a.type == "enum") {
        for (const std::string& e : a.enumValues)
            if (Lower(e) == Lower(v)) { v = e; return true; }
        why = a.name + " 은(는) 다음 중 하나여야 합니다: ";
        for (size_t i = 0; i < a.enumValues.size(); ++i) why += (i ? " | " : "") + a.enumValues[i];
        return false;
    }
    return true;
}

std::string VarValue(const Entry& e)
{
    switch (e.var) {
    case VarKind::Bool: return *static_cast<bool*>(e.ptr) ? "1" : "0";
    case VarKind::Int: return std::to_string(*static_cast<int*>(e.ptr));
    case VarKind::Float: {
        char b[48];
        SDL_snprintf(b, sizeof(b), "%g", static_cast<double>(*static_cast<float*>(e.ptr)));
        return b;
    }
    case VarKind::String: return "\"" + *static_cast<std::string*>(e.ptr) + "\"";
    case VarKind::None: break;
    }
    return {};
}

const char* VarTypeName(VarKind k)
{
    switch (k) {
    case VarKind::Bool: return "bool";
    case VarKind::Int: return "int";
    case VarKind::Float: return "float";
    case VarKind::String: return "string";
    case VarKind::None: break;
    }
    return "";
}

bool AddVar(const char* name, VarKind kind, void* ptr, const char* help, std::function<void()> onChange)
{
    if constexpr (!kEnabled) return false;
    if (!name || !*name || !ptr) return false;
    Entry e;
    e.name = name;
    e.help = help ? help : "";
    e.var = kind;
    e.ptr = ptr;
    e.onChange = std::move(onChange);
    e.usage = std::string("[value:") + VarTypeName(kind) + (kind == VarKind::String ? "...]" : "]");
    e.args = ParseUsage(e.usage);
    e.usage = CompactUsage(e.args);
    Entries()[Lower(name)] = std::move(e);
    return true;
}

const Entry* FindEntry(const std::string& name)
{
    auto& m = Entries();
    auto it = m.find(Lower(name));
    return it != m.end() ? &it->second : nullptr;
}

void RunOne(const std::string& cmdLine, Output& out)
{
    const std::vector<Token> toks = Tokenize(cmdLine);
    if (toks.empty()) return;
    const Entry* e = FindEntry(toks[0].text);
    if (!e) {
        out.Error("알 수 없는 명령: %s  (help 로 목록)", toks[0].text.c_str());
        return;
    }
    // 인자 묶기
    Args args;
    size_t ti = 1;
    for (const ArgDef& a : e->args) {
        std::string v;
        if (a.rest) {
            if (ti < toks.size()) {
                v = cmdLine.substr(toks[ti].begin);
                while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
                // 따옴표로 감싼 한 덩어리면 토큰 값 그대로 (따옴표를 벗기고 \" · \\ 를 푼 것). 아니면 원문 (JSON 등)
                if (v.size() >= 2 && v.front() == '"' && v.back() == '"' && toks.size() == ti + 1) v = toks[ti].text;
                ti = toks.size();
            }
        } else if (ti < toks.size()) {
            v = toks[ti++].text;
        }
        if (v.empty()) {
            if (!a.optional) {
                out.Error("인자가 부족합니다 (%s): %s %s", a.name.c_str(), e->name.c_str(), e->usage.c_str());
                return;
            }
        } else {
            std::string why;
            if (!CheckValue(a, v, why)) {
                out.Error("%s", why.c_str());
                return;
            }
        }
        args.m_names.push_back(a.name);
        args.m_values.push_back(v);
    }
    if (ti < toks.size()) {
        out.Error("인자가 너무 많습니다: %s %s", e->name.c_str(), e->usage.c_str());
        return;
    }
    // 변수
    if (e->var != VarKind::None) {
        const std::string& v = args.m_values.empty() ? std::string() : args.m_values[0];
        if (!v.empty()) {
            switch (e->var) {
            case VarKind::Bool: ParseBool(v, *static_cast<bool*>(e->ptr)); break;
            case VarKind::Int: ParseInt(v, *static_cast<int*>(e->ptr)); break;
            case VarKind::Float: ParseFloat(v, *static_cast<float*>(e->ptr)); break;
            case VarKind::String: *static_cast<std::string*>(e->ptr) = v; break;
            case VarKind::None: break;
            }
            if (e->onChange) e->onChange();
        }
        out.Print("%s = %s", e->name.c_str(), VarValue(*e).c_str());
        return;
    }
    // 명령이 자기 자신을 다시 등록·해제해도 안전하게 복사 (실행 뒤 e 는 무효일 수 있다)
    const CommandFn fn = e->fn;
    const std::string name = e->name;
    try {
        fn(args, out);
    } catch (const std::exception& ex) {
        out.Error("%s 실패: %s", name.c_str(), ex.what());
    } catch (...) {
        out.Error("%s 실패: 알 수 없는 예외", name.c_str());
    }
}

std::string Join(const std::vector<std::pair<std::string, bool>>& lines)
{
    std::string s;
    for (const auto& [l, err] : lines) {
        if (!s.empty()) s += '\n';
        s += l;
    }
    return s;
}

// 앞부분 일치 → 포함 순서, 대소문자 무시
int MatchRank(const std::string& candidate, const std::string& typed)
{
    if (typed.empty()) return 1;
    const std::string c = Lower(candidate), t = Lower(typed);
    if (c.rfind(t, 0) == 0) return 0;
    if (c.find(t) != std::string::npos) return 1;
    return -1;
}

} // namespace

// ─── Args ───────────────────────────────────────────────────────────────────
bool Args::Has(const char* name) const
{
    for (size_t i = 0; i < m_names.size(); ++i)
        if (m_names[i] == name) return !m_values[i].empty();
    return false;
}
const std::string& Args::At(size_t i) const
{
    static const std::string empty;
    return i < m_values.size() ? m_values[i] : empty;
}
std::string Args::Str(const char* name, const std::string& def) const
{
    for (size_t i = 0; i < m_names.size(); ++i)
        if (m_names[i] == name) return m_values[i].empty() ? def : m_values[i];
    return def;
}
int Args::Int(const char* name, int def) const
{
    int v = def;
    return ParseInt(Str(name), v) ? v : def;
}
float Args::Float(const char* name, float def) const
{
    float v = def;
    return ParseFloat(Str(name), v) ? v : def;
}
bool Args::Bool(const char* name, bool def) const
{
    bool v = def;
    return ParseBool(Str(name), v) ? v : def;
}

// ─── Output ─────────────────────────────────────────────────────────────────
void Output::Print(const char* fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Line(buf, false);
}
void Output::Error(const char* fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Line(buf, true);
}
void Output::Line(const std::string& text, bool error)
{
    // 여러 줄이면 나눠 넣는다
    size_t p = 0;
    while (p <= text.size()) {
        const size_t nl = text.find('\n', p);
        m_lines.emplace_back(text.substr(p, nl == std::string::npos ? std::string::npos : nl - p), error);
        if (nl == std::string::npos) break;
        p = nl + 1;
    }
    if (error) m_failed = true;
}

// ─── 등록 ───────────────────────────────────────────────────────────────────
bool Register(const char* name, const char* usage, const char* help, CommandFn fn)
{
    if constexpr (!kEnabled) return false; // 출시판: 콘솔 없음 (프로젝트 모듈이 CE_SHIPPING 없이 빌드돼도 등록되지 않게)
    if (!name || !*name || !fn) return false;
    Entry e;
    e.name = name;
    e.usage = usage ? usage : "";
    e.help = help ? help : "";
    e.args = ParseUsage(e.usage);
    e.usage = CompactUsage(e.args);
    e.fn = std::move(fn);
    Entries()[Lower(name)] = std::move(e);
    return true;
}
bool Unregister(const char* name) { return name && Entries().erase(Lower(name)) > 0; }
void RegisterCandidates(const char* typeName, CandidateFn fn, const char* description)
{
    if (typeName && fn) CandidateTypes()[typeName] = { std::move(fn), description ? description : "" };
}
bool RegisterVar(const char* name, bool* v, const char* help, std::function<void()> onChange) { return AddVar(name, VarKind::Bool, v, help, std::move(onChange)); }
bool RegisterVar(const char* name, int* v, const char* help, std::function<void()> onChange) { return AddVar(name, VarKind::Int, v, help, std::move(onChange)); }
bool RegisterVar(const char* name, float* v, const char* help, std::function<void()> onChange) { return AddVar(name, VarKind::Float, v, help, std::move(onChange)); }
bool RegisterVar(const char* name, std::string* v, const char* help, std::function<void()> onChange) { return AddVar(name, VarKind::String, v, help, std::move(onChange)); }

// ─── 실행 ───────────────────────────────────────────────────────────────────
Result Execute(const std::string& line, bool record)
{
    Result r;
    if constexpr (!kEnabled) {
        r.ok = false;
        r.text = "콘솔 없음 (Shipping)";
        return r;
    }
    std::string trimmed = line;
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' || trimmed.back() == '\r' || trimmed.back() == '\n')) trimmed.pop_back();
    const size_t first = trimmed.find_first_not_of(" \t");
    if (first == std::string::npos) return r;
    trimmed = trimmed.substr(first);
    if (record) {
        auto& h = HistoryList();
        if (h.empty() || h.back() != trimmed) h.push_back(trimmed);
        if (h.size() > 100) h.erase(h.begin());
    }
    CE_LOGI(Console, "> %s", trimmed.c_str());
    Output out;
    for (const auto& [cmd, pos] : SplitCommands(trimmed)) RunOne(cmd, out);
    for (const auto& [l, err] : out.Lines()) {
        if (err) CE_LOGE(Console, "%s", l.c_str());
        else CE_LOGI(Console, "%s", l.c_str());
    }
    r.ok = !out.Failed();
    r.text = Join(out.Lines());
    return r;
}

const std::vector<std::string>& History() { return HistoryList(); }

std::vector<CommandInfo> List(const std::string& filter)
{
    std::vector<CommandInfo> out;
    for (const auto& [key, e] : Entries()) {
        if (!filter.empty() && MatchRank(e.name, filter) < 0 && Lower(e.help).find(Lower(filter)) == std::string::npos) continue;
        out.push_back({ e.name, e.usage, e.help, e.var != VarKind::None, e.var != VarKind::None ? VarValue(e) : std::string() });
    }
    return out;
}

// ─── 가이드 ─────────────────────────────────────────────────────────────────
Guide BuildGuide(const std::string& text)
{
    Guide g;
    // 마지막 ';' 뒤 명령만 본다
    const auto parts = SplitCommands(text);
    const std::string seg = parts.empty() ? text : parts.back().first;
    const size_t segBase = parts.empty() ? 0 : parts.back().second;
    bool trailing = false;
    const std::vector<Token> toks = Tokenize(seg, &trailing);

    // 1) 명령 이름 입력 중
    if (toks.empty() || (toks.size() == 1 && !trailing)) {
        const std::string typed = toks.empty() ? std::string() : toks[0].text;
        g.replaceFrom = segBase + (toks.empty() ? seg.size() : toks[0].begin);
        std::vector<std::pair<int, const Entry*>> ranked;
        for (const auto& [key, e] : Entries()) {
            const int r = MatchRank(e.name, typed);
            if (r >= 0) ranked.emplace_back(r, &e);
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [r, e] : ranked) {
            Suggestion s;
            s.value = e->name;
            s.label = e->name + (e->usage.empty() ? "" : " " + e->usage);
            s.detail = e->var != VarKind::None ? "= " + VarValue(*e) + "   " + e->help : e->help;
            g.items.push_back(std::move(s));
            if (g.items.size() >= 40) break;
        }
        if (const Entry* exact = typed.empty() ? nullptr : FindEntry(typed)) {
            g.command = exact->name;
            g.help = exact->help;
        }
        if (!typed.empty() && ranked.empty()) g.error = "일치하는 명령이 없습니다: " + typed;
        return g;
    }

    // 2) 인자 입력 중
    const Entry* e = FindEntry(toks[0].text);
    if (!e) {
        g.error = "알 수 없는 명령: " + toks[0].text;
        g.replaceFrom = segBase + seg.size();
        return g;
    }
    g.command = e->name;
    g.help = e->help;
    // 지금 입력 중인 인자 번호 (rest 인자는 끝까지 그 인자)
    size_t argIndex = trailing ? toks.size() - 1 : toks.size() - 2;
    std::string typed = trailing ? std::string() : toks.back().text;
    g.replaceFrom = segBase + (trailing ? seg.size() : toks.back().begin);
    for (size_t i = 0; i < e->args.size(); ++i)
        if (e->args[i].rest && argIndex > i) {
            argIndex = i;
            g.replaceFrom = segBase + seg.size(); // 나머지 인자는 후보로 바꾸지 않고 끝에 붙인다
            typed.clear();
        }
    g.usage.push_back({ e->name, false, false });
    for (size_t i = 0; i < e->args.size(); ++i) {
        const ArgDef& a = e->args[i];
        std::string t = (a.optional ? "[" : "<") + a.name + ":" + a.type + (a.rest ? "..." : "") + (a.optional ? "]" : ">");
        g.usage.push_back({ t, i == argIndex, a.optional });
    }
    if (argIndex >= e->args.size()) {
        if (!e->args.empty() || toks.size() > 1) g.error = e->args.empty() ? "이 명령은 인자를 받지 않습니다" : "인자가 너무 많습니다";
        return g;
    }
    const ArgDef& a = e->args[argIndex];
    // 앞 인자 값 검사 (잘못된 값을 바로 알린다)
    for (size_t i = 0; i < argIndex && i + 1 < toks.size(); ++i) {
        std::string v = toks[i + 1].text, why;
        if (!CheckValue(e->args[i], v, why)) {
            g.error = why;
            break;
        }
    }
    // 인자 설명
    if (e->var != VarKind::None) g.argHelp = "현재 값: " + VarValue(*e) + " (" + VarTypeName(e->var) + ")";
    else if (a.type == "bool") g.argHelp = a.name + ": on/off · 1/0 · true/false";
    else if (a.type == "int") g.argHelp = a.name + ": 정수";
    else if (a.type == "float") g.argHelp = a.name + ": 숫자";
    else if (a.type == "enum") g.argHelp = a.name + ": 아래 값 중 하나";
    else if (auto ct = CandidateTypes().find(a.type); ct != CandidateTypes().end() && !ct->second.description.empty())
        g.argHelp = a.name + ": " + ct->second.description + (a.rest ? " (공백 포함 나머지 전부)" : "");
    else g.argHelp = a.name + ": " + (a.type == "string" ? std::string("글") : a.type) + (a.rest ? " (공백 포함 나머지 전부)" : "");
    if (a.optional) g.argHelp += " (선택)";
    // 후보
    std::vector<std::pair<std::string, std::string>> cands;
    if (a.type == "enum") {
        for (const std::string& v : a.enumValues) cands.emplace_back(v, "");
    } else if (a.type == "bool") {
        cands = { { "on", "켬 (1)" }, { "off", "끔 (0)" } };
    } else if (auto it = CandidateTypes().find(a.type); it != CandidateTypes().end()) {
        std::vector<std::string> previous;
        for (size_t i = 1; i < toks.size() && i <= argIndex; ++i) previous.push_back(toks[i].text);
        try { // 프로젝트 모듈이 등록한 후보 함수가 던져도 입력 중 매 프레임 죽지 않게
            cands = it->second.fn(typed, previous);
        } catch (const std::exception& ex) {
            g.error = std::string("후보 목록 오류: ") + ex.what();
        } catch (...) {
            g.error = "후보 목록 오류";
        }
    }
    std::vector<std::pair<int, size_t>> ranked;
    for (size_t i = 0; i < cands.size(); ++i) {
        const int r = MatchRank(cands[i].first, typed);
        if (r >= 0) ranked.emplace_back(r, i);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    for (const auto& [r, i] : ranked) {
        Suggestion s;
        s.value = cands[i].first.find(' ') != std::string::npos ? "\"" + cands[i].first + "\"" : cands[i].first;
        s.label = cands[i].first;
        s.detail = cands[i].second;
        g.items.push_back(std::move(s));
        if (g.items.size() >= 40) break;
    }
    return g;
}

std::string Apply(const std::string& text, const Guide& guide, size_t index)
{
    if (index >= guide.items.size()) return text;
    const size_t from = std::min(guide.replaceFrom, text.size());
    return text.substr(0, from) + guide.items[index].value + " ";
}

// ─── 기본 명령 ──────────────────────────────────────────────────────────────
#ifndef CE_SHIPPING // 출시판: 기본 명령 등록 코드·문자열도 뺀다
namespace {
struct Builtins
{
    Builtins()
    {
        RegisterVar("t.maxfps", &s_maxFps, "프레임률 상한 (0 = 제한 없음). 프레임률 의존성 시험용");
        RegisterCandidates("command", [](const std::string&, const std::vector<std::string>&) {
            std::vector<std::pair<std::string, std::string>> v;
            for (const auto& [k, e] : Entries()) v.emplace_back(e.name, e.help);
            return v;
        }, "명령 이름");
        RegisterCandidates("logcat", [](const std::string&, const std::vector<std::string>&) {
            std::vector<std::pair<std::string, std::string>> v = { { "*", "모든 카테고리" } };
            for (int i = 0; i < static_cast<int>(LogCat::Count); ++i) v.emplace_back(LogCatName(static_cast<LogCat>(i)), "");
            return v;
        }, "로그 카테고리 (* = 전체)");
        Register("help", "[filter:command]", "명령·변수 목록과 사용법 (filter: 이름·설명 일부)", [](const Args& args, Output& out) {
            const std::string f = args.Str("filter");
            if (const Entry* e = f.empty() ? nullptr : FindEntry(f)) {
                out.Print("%s %s", e->name.c_str(), e->usage.c_str());
                out.Print("  %s", e->help.c_str());
                for (const ArgDef& a : e->args)
                    if (a.type == "enum") {
                        std::string vals;
                        for (const std::string& v : a.enumValues) vals += (vals.empty() ? "" : " | ") + v;
                        out.Print("  %s: %s", a.name.c_str(), vals.c_str());
                    }
                if (e->var != VarKind::None) out.Print("  현재 값: %s", VarValue(*e).c_str());
                return;
            }
            const auto list = List(f);
            for (const CommandInfo& c : list)
                out.Print("%-22s %-28s %s%s", c.name.c_str(), c.usage.c_str(), c.help.c_str(), c.isVar ? ("  (= " + c.value + ")").c_str() : "");
            out.Print("%zu개. 입력 중 Tab = 자동 완성, ↑↓ = 후보·기록, ';' 로 여러 명령", list.size());
        });
        Register("echo", "<text:string...>", "글을 그대로 출력", [](const Args& args, Output& out) { out.Print("%s", args.Str("text").c_str()); });
        Register("history", "", "최근 실행한 명령", [](const Args&, Output& out) {
            const auto& h = History();
            for (size_t i = 0; i < h.size(); ++i) out.Print("%3zu  %s", i + 1, h[i].c_str());
        });
        Register("log.level", "<category:logcat> <level:enum(verbose|debug|info|warn|error)>", "로그 카테고리 출력 수준 (* = 전체)",
                 [](const Args& args, Output& out) {
                     static const char* kNames[] = { "verbose", "debug", "info", "warn", "error" };
                     static const SDL_LogPriority kValues[] = { SDL_LOG_PRIORITY_VERBOSE, SDL_LOG_PRIORITY_DEBUG, SDL_LOG_PRIORITY_INFO,
                                                                SDL_LOG_PRIORITY_WARN, SDL_LOG_PRIORITY_ERROR };
                     SDL_LogPriority p = SDL_LOG_PRIORITY_INFO;
                     for (int i = 0; i < 5; ++i)
                         if (args.Str("level") == kNames[i]) p = kValues[i];
                     const std::string c = args.Str("category");
                     if (c == "*") {
                         for (int i = 0; i < static_cast<int>(LogCat::Count); ++i) SetLogLevel(static_cast<LogCat>(i), p);
                     } else {
                         LogCat cat{};
                         if (!LogCatFromName(c.c_str(), cat)) {
                             out.Error("알 수 없는 카테고리: %s", c.c_str());
                             return;
                         }
                         SetLogLevel(cat, p);
                     }
                     out.Print("%s = %s", c.c_str(), args.Str("level").c_str());
                 });
        Register("gc.collect", "[full:bool]", "GC 를 지금 실행 (full=on 끝까지, off 증분 주기 시작)", [](const Args& args, Output& out) {
            GC::Collect(args.Bool("full", true));
            const GC::Stats s = GC::GetStats();
            out.Print("GC 주기 %llu: 도달 %zu · 해제 %zu · 캐시 내림 %zu · %.2fms", static_cast<unsigned long long>(s.cycles), s.lastMarked,
                      s.lastFreed, s.lastEvicted, s.lastTotalMs);
        });
        Register("gc.stats", "", "GC 상태 (오브젝트 수·지난 주기·애셋 캐시 크기)", [](const Args&, Output& out) {
            const GC::Stats s = GC::GetStats();
            out.Print("오브젝트 %zu (GC %zu · 캐시 %zu · 루트 %zu) · 주기 %llu · 다음 %.0f초", s.liveObjects, s.gcObjects, s.cachedObjects,
                      s.rootObjects, static_cast<unsigned long long>(s.cycles), static_cast<double>(s.secondsUntilNext));
            out.Print("지난 주기 (%s): 도달 %zu · 해제 %zu · %u단계 · 합 %.2fms · 최대 단계 %.2fms", s.lastTrigger, s.lastMarked, s.lastFreed, s.lastSteps,
                      s.lastTotalMs, s.lastMaxStepMs);
            out.Print("애셋 캐시 %.1fMB / 예산 %gMB · 메모리로 앞당긴 주기 %llu", static_cast<double>(s.cacheBytes) / (1024.0 * 1024.0),
                      static_cast<double>(GC::GetConfig().cacheBudgetMB), static_cast<unsigned long long>(s.pressureCycles));
        });
        Register("gc.config", "[interval:float] [budget:float] [cacheBudgetMB:float]", "GC 주기(초)·프레임 예산(ms)·애셋 캐시 예산(MB, 0 끔). 인자 없이 현재 값",
                 [](const Args& args, Output& out) {
            GC::Config c = GC::GetConfig();
            c.intervalSeconds = args.Float("interval", c.intervalSeconds);
            c.budgetMs = args.Float("budget", c.budgetMs);
            c.cacheBudgetMB = args.Float("cacheBudgetMB", c.cacheBudgetMB);
            GC::SetConfig(c);
            const GC::Config& n = GC::GetConfig();
            out.Print("interval = %g초 · budget = %gms · cacheBudget = %gMB · enabled = %d", static_cast<double>(n.intervalSeconds),
                      static_cast<double>(n.budgetMs), static_cast<double>(n.cacheBudgetMB), n.enabled ? 1 : 0);
        });
        Register("gc.list", "[filter:string]", "GC 오브젝트 타입별 개수·소유·추정 크기 (UE obj list, filter = 타입 이름 일부)", [](const Args& args, Output& out) {
            const std::string filter = args.Str("filter");
            size_t total = 0, bytes = 0, shown = 0;
            for (const GC::TypeCount& c : GC::Census()) {
                total += c.count;
                bytes += c.bytes;
                if (!filter.empty() && std::string(c.type->name).find(filter) == std::string::npos) continue;
                if (++shown > 40) continue;
                const std::string size = c.bytes ? " · " + std::to_string(c.bytes / 1024) + "KB" : "";
                out.Print("%-28s %6zu개  GC %zu · 캐시 %zu · C++ %zu · 루트 %zu%s", c.type->name, c.count, c.gc, c.cache, c.external, c.rooted, size.c_str());
            }
            out.Print("합계 %zu개, 추정 크기 %.1fMB%s", total, static_cast<double>(bytes) / (1024.0 * 1024.0), shown > 40 ? " (40줄까지만)" : "");
        });
    }
};
const Builtins s_builtins;
} // namespace
#endif

void LimitFrameRate(uint64_t prevFrameStartNs)
{
    const float fps = s_maxFps;
    if (!(fps >= 1.0f)) return;
    const uint64_t target = prevFrameStartNs + static_cast<uint64_t>(1e9 / static_cast<double>(std::min(fps, 100000.0f)));
    const uint64_t now = SDL_GetTicksNS();
    if (now < target) SDL_DelayPrecise(target - now);
}

} // namespace ce::Console
