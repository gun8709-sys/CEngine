#include "UnityYaml.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ce::editor::unity {

namespace {

const YNode kEmpty;

struct Line
{
    int         indent = 0;
    std::string text;
};

bool IsSeqItem(const Line& l) { return !l.text.empty() && l.text[0] == '-' && (l.text.size() == 1 || l.text[1] == ' '); }

void AppendUtf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
}

uint32_t Hex(const std::string& s, size_t pos, size_t len)
{
    if (pos + len > s.size()) return 0xFFFD;
    uint32_t v = 0;
    for (size_t k = 0; k < len; ++k) {
        const char c = s[pos + k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
        else return 0xFFFD;
    }
    return v;
}

// s[pos] == '"' 부터 닫는 따옴표까지. pos 는 닫는 따옴표 다음으로
std::string ReadDoubleQuoted(const std::string& s, size_t& pos)
{
    std::string out;
    ++pos;
    while (pos < s.size() && s[pos] != '"') {
        char c = s[pos++];
        if (c != '\\' || pos >= s.size()) { out += c; continue; }
        c = s[pos++];
        switch (c) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case '0': out += '\0'; break;
        case ' ': out += ' '; break;
        case 'x': AppendUtf8(out, Hex(s, pos, 2)); pos += 2; break;
        case 'u': {
            uint32_t cp = Hex(s, pos, 4);
            pos += 4;
            // 서로게이트 쌍
            if (cp >= 0xD800 && cp < 0xDC00 && pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                const uint32_t lo = Hex(s, pos + 2, 4);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    pos += 6;
                }
            }
            AppendUtf8(out, cp);
            break;
        }
        case 'U': AppendUtf8(out, Hex(s, pos, 8)); pos += 8; break;
        default: out += c; break; // \" \\ \/
        }
    }
    if (pos < s.size()) ++pos;
    return out;
}

std::string ReadSingleQuoted(const std::string& s, size_t& pos)
{
    std::string out;
    ++pos;
    while (pos < s.size()) {
        if (s[pos] == '\'') {
            if (pos + 1 < s.size() && s[pos + 1] == '\'') { out += '\''; pos += 2; continue; }
            ++pos;
            break;
        }
        out += s[pos++];
    }
    return out;
}

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

void SkipWs(const std::string& s, size_t& p)
{
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
}

YNode ParseFlow(const std::string& s, size_t& p, int depth);

YNode FlowScalar(const std::string& s, size_t& p)
{
    YNode n;
    n.kind = YNode::Kind::Scalar;
    SkipWs(s, p);
    if (p < s.size() && s[p] == '"') { n.scalar = ReadDoubleQuoted(s, p); return n; }
    if (p < s.size() && s[p] == '\'') { n.scalar = ReadSingleQuoted(s, p); return n; }
    const size_t a = p;
    while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']') ++p;
    n.scalar = Trim(s.substr(a, p - a));
    if (n.scalar.empty()) n.kind = YNode::Kind::Null;
    return n;
}

YNode ParseFlow(const std::string& s, size_t& p, int depth)
{
    SkipWs(s, p);
    if (p >= s.size() || depth > 64) return {};
    if (s[p] == '{') {
        YNode n;
        n.kind = YNode::Kind::Map;
        ++p;
        while (p < s.size()) {
            SkipWs(s, p);
            if (p < s.size() && s[p] == '}') { ++p; break; }
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            std::string key;
            if (p < s.size() && s[p] == '"') key = ReadDoubleQuoted(s, p);
            else if (p < s.size() && s[p] == '\'') key = ReadSingleQuoted(s, p);
            else {
                const size_t a = p;
                while (p < s.size() && s[p] != ':' && s[p] != ',' && s[p] != '}') ++p;
                key = Trim(s.substr(a, p - a));
            }
            SkipWs(s, p);
            YNode v;
            if (p < s.size() && s[p] == ':') {
                ++p;
                v = ParseFlow(s, p, depth + 1);
            }
            n.map.emplace_back(std::move(key), std::move(v));
        }
        return n;
    }
    if (s[p] == '[') {
        YNode n;
        n.kind = YNode::Kind::Seq;
        ++p;
        while (p < s.size()) {
            SkipWs(s, p);
            if (p < s.size() && s[p] == ']') { ++p; break; }
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            const size_t before = p;
            n.seq.push_back(ParseFlow(s, p, depth + 1));
            if (p == before) ++p; // 진행 보장
        }
        return n;
    }
    return FlowScalar(s, p);
}

int BracketBalance(const std::string& s)
{
    int d = 0;
    bool dq = false, sq = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (dq) { if (c == '\\') ++i; else if (c == '"') dq = false; continue; }
        if (sq) { if (c == '\'') sq = false; continue; }
        if (c == '"') dq = true;
        else if (c == '\'') sq = true;
        else if (c == '{' || c == '[') ++d;
        else if (c == '}' || c == ']') --d;
    }
    return d;
}

bool QuoteOpen(const std::string& s)
{
    if (s.empty()) return false;
    if (s[0] == '"') {
        for (size_t i = 1; i < s.size(); ++i) {
            if (s[i] == '\\') { ++i; continue; }
            if (s[i] == '"') return false;
        }
        return true;
    }
    if (s[0] == '\'') {
        for (size_t i = 1; i < s.size(); ++i) {
            if (s[i] == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') { ++i; continue; }
                return false;
            }
        }
        return true;
    }
    return false;
}

class Parser
{
public:
    explicit Parser(std::vector<Line>& lines) : L(lines) {}

    YNode Block(size_t& i, int minIndent)
    {
        if (i >= L.size() || L[i].indent < minIndent) return {};
        return IsSeqItem(L[i]) ? Seq(i, L[i].indent) : Map(i, L[i].indent);
    }

private:
    std::vector<Line>& L;

    static bool SplitKey(const std::string& t, std::string& key, std::string& rest)
    {
        if (t.empty() || t[0] == '{' || t[0] == '[') return false;
        size_t p = 0;
        if (t[0] == '"' || t[0] == '\'') {
            size_t q = 0;
            key = t[0] == '"' ? ReadDoubleQuoted(t, q) : ReadSingleQuoted(t, q);
            p = q;
            if (p >= t.size() || t[p] != ':') return false;
        } else {
            for (;; ++p) {
                if (p >= t.size()) return false;
                if (t[p] == ':' && (p + 1 == t.size() || t[p + 1] == ' ')) break;
            }
            key = Trim(t.substr(0, p));
        }
        rest = p + 1 < t.size() ? Trim(t.substr(p + 1)) : std::string();
        return true;
    }

    // rest = 키 뒤 값 글자. i 는 이미 다음 줄. ind 보다 깊은 줄은 이어진 값
    YNode Inline(std::string rest, size_t& i, int ind)
    {
        if (!rest.empty() && (rest[0] == '{' || rest[0] == '[')) {
            while (BracketBalance(rest) > 0 && i < L.size() && L[i].indent > ind) rest += " " + L[i++].text;
            size_t p = 0;
            return ParseFlow(rest, p, 0);
        }
        if (!rest.empty() && (rest[0] == '"' || rest[0] == '\'')) {
            while (QuoteOpen(rest) && i < L.size()) {
                // 접힌 줄: 빈 줄은 줄바꿈, 나머지는 공백 하나
                rest += " " + L[i++].text;
            }
            size_t p = 0;
            YNode n;
            n.kind = YNode::Kind::Scalar;
            n.scalar = rest[0] == '"' ? ReadDoubleQuoted(rest, p) : ReadSingleQuoted(rest, p);
            return n;
        }
        while (i < L.size() && L[i].indent > ind) rest += " " + L[i++].text; // 여러 줄 평문
        YNode n;
        if (rest.empty() || rest == "~" || rest == "null") return n;
        n.kind = YNode::Kind::Scalar;
        n.scalar = rest;
        return n;
    }

    YNode Map(size_t& i, int ind)
    {
        YNode n;
        n.kind = YNode::Kind::Map;
        while (i < L.size() && L[i].indent >= ind) {
            if (L[i].indent > ind || IsSeqItem(L[i])) { ++i; continue; } // 예상 밖 줄은 건너뛴다 (무한 반복 방지)
            std::string key, rest;
            if (!SplitKey(L[i].text, key, rest)) { ++i; continue; }
            ++i;
            YNode v;
            if (!rest.empty()) v = Inline(rest, i, ind);
            else if (i < L.size() && L[i].indent > ind) v = Block(i, L[i].indent);
            else if (i < L.size() && L[i].indent == ind && IsSeqItem(L[i])) v = Seq(i, ind); // Unity: 키와 같은 들여쓰기의 목록
            n.map.emplace_back(std::move(key), std::move(v));
        }
        return n;
    }

    YNode Seq(size_t& i, int ind)
    {
        YNode n;
        n.kind = YNode::Kind::Seq;
        while (i < L.size() && L[i].indent == ind && IsSeqItem(L[i])) {
            const std::string& t = L[i].text;
            size_t off = 1;
            while (off < t.size() && t[off] == ' ') ++off;
            std::string content = t.substr(off);
            if (content.empty()) {
                ++i;
                n.seq.push_back(i < L.size() && L[i].indent > ind ? Block(i, L[i].indent) : YNode{});
                continue;
            }
            std::string key, rest;
            if (SplitKey(content, key, rest)) {
                // "- key: v" → 그 자리를 들여쓰기 ind+off 의 매핑 첫 줄로 바꿔 매핑으로 읽는다
                L[i].indent = ind + static_cast<int>(off);
                L[i].text = content;
                n.seq.push_back(Map(i, L[i].indent));
                continue;
            }
            ++i;
            n.seq.push_back(Inline(content, i, ind));
        }
        return n;
    }
};

void SplitLines(const std::string& text, size_t from, size_t to, std::vector<Line>& out)
{
    size_t p = from;
    while (p < to) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos || e > to) e = to;
        std::string raw = text.substr(p, e - p);
        p = e + 1;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        int ind = 0;
        while (ind < static_cast<int>(raw.size()) && raw[static_cast<size_t>(ind)] == ' ') ++ind;
        if (ind == static_cast<int>(raw.size())) continue; // 빈 줄
        const char c0 = raw[static_cast<size_t>(ind)];
        if (ind == 0 && (c0 == '%' || c0 == '#')) continue; // %YAML, %TAG, 주석
        out.push_back({ ind, raw.substr(static_cast<size_t>(ind)) });
    }
}

} // namespace

const YNode& YNode::operator[](const std::string& key) const
{
    if (kind != Kind::Map) return kEmpty;
    for (const auto& [k, v] : map)
        if (k == key) return v;
    return kEmpty;
}

const YNode& YNode::operator[](size_t i) const
{
    return kind == Kind::Seq && i < seq.size() ? seq[i] : kEmpty;
}

double YNode::Num(double def) const
{
    if (kind != Kind::Scalar || scalar.empty()) return def;
    char* end = nullptr;
    const double v = std::strtod(scalar.c_str(), &end);
    return end == scalar.c_str() ? def : v;
}

int64_t YNode::Int(int64_t def) const
{
    if (kind != Kind::Scalar || scalar.empty()) return def;
    char* end = nullptr;
    const long long v = std::strtoll(scalar.c_str(), &end, 10);
    return end == scalar.c_str() ? def : static_cast<int64_t>(v);
}

std::vector<YDoc> Parse(const std::string& text)
{
    std::vector<YDoc> docs;
    // 문서 경계 찾기
    std::vector<size_t> starts;
    size_t p = 0;
    while (p < text.size()) {
        if (text.compare(p, 4, "--- ") == 0 || text.compare(p, 4, "---\n") == 0 || text.compare(p, 5, "---\r\n") == 0) starts.push_back(p);
        const size_t e = text.find('\n', p);
        if (e == std::string::npos) break;
        p = e + 1;
    }
    auto parseBody = [&](YDoc& d, size_t from, size_t to) {
        std::vector<Line> lines;
        SplitLines(text, from, to, lines);
        if (lines.empty()) return;
        Parser parser(lines);
        size_t i = 0;
        if (d.classId != 0 && lines[0].indent == 0 && !lines[0].text.empty() && lines[0].text.back() == ':') {
            d.typeName = lines[0].text.substr(0, lines[0].text.size() - 1);
            i = 1;
            d.body = parser.Block(i, 1);
        } else {
            d.body = parser.Block(i, 0);
        }
    };
    if (starts.empty()) {
        YDoc d;
        parseBody(d, 0, text.size());
        docs.push_back(std::move(d));
        return docs;
    }
    for (size_t k = 0; k < starts.size(); ++k) {
        const size_t hs = starts[k];
        size_t he = text.find('\n', hs);
        if (he == std::string::npos) he = text.size();
        const std::string header = text.substr(hs, he - hs);
        YDoc d;
        // --- !u!1 &12345 stripped
        const size_t u = header.find("!u!");
        if (u != std::string::npos) d.classId = static_cast<int>(std::strtol(header.c_str() + u + 3, nullptr, 10));
        const size_t amp = header.find('&');
        if (amp != std::string::npos) d.fileId = std::strtoll(header.c_str() + amp + 1, nullptr, 10);
        d.stripped = header.find("stripped") != std::string::npos;
        if (d.classId == 0) d.classId = -1; // 머리는 있지만 Unity 클래스가 아님
        const size_t end = k + 1 < starts.size() ? starts[k + 1] : text.size();
        parseBody(d, std::min(he + 1, end), end);
        docs.push_back(std::move(d));
    }
    return docs;
}

bool ParseFile(const std::string& path, std::vector<YDoc>& out)
{
    namespace fs = std::filesystem;
    std::ifstream f(fs::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size())), std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) text.erase(0, 3);
    // 바이너리 직렬화(Force Binary)는 읽지 않는다
    if (text.compare(0, 5, "%YAML") != 0 && text.find("guid:") == std::string::npos && text.find("fileFormatVersion") == std::string::npos) return false;
    out = Parse(text);
    return true;
}

} // namespace ce::editor::unity
