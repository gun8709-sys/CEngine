#include "ce/Geometry2D.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <unordered_map>

namespace ce::geom2d {

namespace {
Vec2  Sub(const Vec2& a, const Vec2& b) { return { a.x - b.x, a.y - b.y }; }
float Cross(const Vec2& a, const Vec2& b) { return a.x * b.y - a.y * b.x; }
float Cross3(const Vec2& o, const Vec2& a, const Vec2& b) { return Cross(Sub(a, o), Sub(b, o)); }
float Dist2(const Vec2& a, const Vec2& b)
{
    const float dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

// 선분 ab 와 cd 가 닿거나 교차하는가 (끝점 접촉 포함)
bool SegmentsTouch(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d)
{
    const auto sgn = [](float v) { return v > 1e-9f ? 1 : (v < -1e-9f ? -1 : 0); };
    const int o1 = sgn(Cross3(a, b, c)), o2 = sgn(Cross3(a, b, d)), o3 = sgn(Cross3(c, d, a)), o4 = sgn(Cross3(c, d, b));
    if (o1 != o2 && o3 != o4) return true;
    const auto onSeg = [](const Vec2& p, const Vec2& q, const Vec2& r) { // q 가 pr 위 (일직선 가정)
        return std::min(p.x, r.x) <= q.x && q.x <= std::max(p.x, r.x) && std::min(p.y, r.y) <= q.y && q.y <= std::max(p.y, r.y);
    };
    return (o1 == 0 && onSeg(a, c, b)) || (o2 == 0 && onSeg(a, d, b)) || (o3 == 0 && onSeg(c, a, d)) || (o4 == 0 && onSeg(c, b, d));
}

// p 가 삼각형 abc(반시계) 안 또는 변 위
bool InTriangle(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c)
{
    return Cross3(a, b, p) >= -1e-9f && Cross3(b, c, p) >= -1e-9f && Cross3(c, a, p) >= -1e-9f;
}
// 변 위는 빼고 안쪽만
bool InTriangleStrict(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c)
{
    return Cross3(a, b, p) > 1e-9f && Cross3(b, c, p) > 1e-9f && Cross3(c, a, p) > 1e-9f;
}

float SegDist2(const Vec2& p, const Vec2& a, const Vec2& b)
{
    const Vec2 ab = Sub(b, a), ap = Sub(p, a);
    const float l2 = ab.x * ab.x + ab.y * ab.y;
    const float t = l2 > 0.0f ? std::clamp((ap.x * ab.x + ap.y * ab.y) / l2, 0.0f, 1.0f) : 0.0f;
    return Dist2(p, { a.x + ab.x * t, a.y + ab.y * t });
}

void DouglasPeucker(const std::vector<Vec2>& pts, size_t i0, size_t i1, float tol2, std::vector<char>& keep)
{
    // 재귀 대신 스택 (긴 외곽선에서 스택 넘침 방지)
    std::vector<std::pair<size_t, size_t>> st{ { i0, i1 } };
    while (!st.empty()) {
        const auto [a, b] = st.back();
        st.pop_back();
        if (b <= a + 1) continue;
        float best = -1.0f;
        size_t bi = a;
        for (size_t i = a + 1; i < b; ++i) {
            const float d = SegDist2(pts[i], pts[a], pts[b]);
            if (d > best) {
                best = d;
                bi = i;
            }
        }
        if (best > tol2) {
            keep[bi] = 1;
            st.push_back({ a, bi });
            st.push_back({ bi, b });
        }
    }
}
} // namespace

float SignedArea(const std::vector<Vec2>& poly)
{
    double a = 0.0;
    for (size_t i = 0, n = poly.size(); i < n; ++i) {
        const Vec2& p = poly[i];
        const Vec2& q = poly[(i + 1) % n];
        a += static_cast<double>(p.x) * q.y - static_cast<double>(q.x) * p.y;
    }
    return static_cast<float>(a * 0.5);
}

bool Normalize(std::vector<Vec2>& poly, float eps)
{
    const float eps2 = eps * eps;
    bool changed = true;
    while (changed && poly.size() >= 3) {
        changed = false;
        // 한 번 훑어 새 벡터로 (erase 반복은 n² — 수천 점 외곽선에서 느리다). 남은 것이 없을 때까지 반복
        const size_t n = poly.size();
        std::vector<Vec2> kept;
        kept.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            const Vec2& prev = kept.empty() ? poly[(i + n - 1) % n] : kept.back();
            const Vec2& cur = poly[i];
            const Vec2& next = poly[(i + 1) % n];
            // 겹친 점, 또는 일직선(되돌아가는 바늘 포함) 위 점은 버린다. 길이에 비례한 허용치
            const float len = std::sqrt(std::max(Dist2(prev, cur), Dist2(cur, next)));
            if (Dist2(prev, cur) <= eps2 || std::fabs(Cross3(prev, cur, next)) <= eps * std::max(len, 1e-6f)) changed = true;
            else kept.push_back(cur);
        }
        poly.swap(kept);
    }
    if (poly.size() < 3) return false;
    if (SignedArea(poly) < 0.0f) std::reverse(poly.begin(), poly.end());
    return std::fabs(SignedArea(poly)) > eps2;
}

bool IsSimple(const std::vector<Vec2>& poly)
{
    const size_t n = poly.size();
    if (n < 3) return false;
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j) {
            if (j == i + 1 || (i == 0 && j == n - 1)) continue; // 이웃한 변은 끝점을 공유한다
            if (SegmentsTouch(poly[i], poly[(i + 1) % n], poly[j], poly[(j + 1) % n])) return false;
        }
    return true;
}

bool IsConvex(const std::vector<Vec2>& poly, float eps)
{
    const size_t n = poly.size();
    if (n < 3) return false;
    for (size_t i = 0; i < n; ++i)
        if (Cross3(poly[i], poly[(i + 1) % n], poly[(i + 2) % n]) < -eps) return false;
    return true;
}

std::vector<Vec2> ConvexHull(std::vector<Vec2> pts)
{
    std::sort(pts.begin(), pts.end(), [](const Vec2& a, const Vec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    if (pts.size() < 3) return pts;
    std::vector<Vec2> h(pts.size() * 2);
    size_t k = 0;
    for (const Vec2& p : pts) {
        while (k >= 2 && Cross3(h[k - 2], h[k - 1], p) <= 0.0f) --k;
        h[k++] = p;
    }
    for (size_t i = pts.size() - 1, t = k + 1; i-- > 0;) {
        while (k >= t && Cross3(h[k - 2], h[k - 1], pts[i]) <= 0.0f) --k;
        h[k++] = pts[i];
    }
    h.resize(k - 1);
    return h;
}

bool DecomposeConvex(const std::vector<Vec2>& poly, std::vector<std::vector<Vec2>>& out, int maxVerts)
{
    out.clear();
    const size_t n = poly.size();
    if (n < 3 || maxVerts < 3) return false;
    if (IsConvex(poly) && static_cast<int>(n) <= maxVerts) {
        out.push_back(poly);
        return true;
    }

    // 1) 귀 자르기 (반시계 가정). 조각은 원래 꼭짓점 번호로 든다
    std::vector<std::vector<int>> pieces;
    std::vector<int> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<int>(i);
    while (v.size() > 3) {
        const size_t m = v.size();
        bool cut = false;
        // 1차: 다른 꼭짓점이 삼각형 안이나 변 위에 있으면 귀가 아니다.
        // 2차(1차에서 못 찾으면): 변 위 접촉은 허용 (격자 외곽에서 오목 꼭짓점이 대각선 위에 정확히 놓이는 경우)
        for (int pass = 0; pass < 2 && !cut; ++pass)
            for (size_t i = 0; i < m && !cut; ++i) {
                const int ip = v[(i + m - 1) % m], ic = v[i], in = v[(i + 1) % m];
                const Vec2 &a = poly[ip], &b = poly[ic], &c = poly[in];
                if (Cross3(a, b, c) <= 1e-9f) continue; // 오목·일직선 꼭짓점은 귀가 아니다
                bool inside = false;
                for (size_t j = 0; j < m && !inside; ++j) {
                    const int k = v[j];
                    if (k == ip || k == ic || k == in) continue;
                    const Vec2& p = poly[k];
                    if ((p == a) || (p == b) || (p == c)) continue;
                    inside = pass == 0 ? InTriangle(p, a, b, c) : InTriangleStrict(p, a, b, c);
                }
                if (inside) continue;
                pieces.push_back({ ip, ic, in });
                v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
                cut = true;
            }
        if (!cut) {
            // 그래도 없으면 일직선(넓이 0) 꼭짓점만 버린다. 그것도 없으면 단순 다각형이 아니다 → 호출자가 볼록 껍질로
            size_t flat = m;
            for (size_t i = 0; i < m && flat == m; ++i)
                if (std::fabs(Cross3(poly[v[(i + m - 1) % m]], poly[v[i]], poly[v[(i + 1) % m]])) <= 1e-9f) flat = i;
            if (flat == m) return false;
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(flat));
        }
    }
    if (Cross3(poly[v[0]], poly[v[1]], poly[v[2]]) > 1e-9f) pieces.push_back(v);

    // 2) Hertel-Mehlhorn: 공유 변(대각선)을 지워도 볼록하고 maxVerts 이하이면 합친다
    const auto key = [](int a, int b) { return (static_cast<uint64_t>(static_cast<uint32_t>(a)) << 32) | static_cast<uint32_t>(b); };
    std::unordered_map<uint64_t, int> edgeOwner; // 방향 있는 변 → 조각
    for (size_t p = 0; p < pieces.size(); ++p)
        for (size_t i = 0; i < pieces[p].size(); ++i) edgeOwner[key(pieces[p][i], pieces[p][(i + 1) % pieces[p].size()])] = static_cast<int>(p);
    std::vector<char> alive(pieces.size(), 1);
    std::vector<Vec2> tmp;
    for (size_t p = 0; p < pieces.size(); ++p) {
        if (!alive[p]) continue;
        bool merged = true;
        while (merged) {
            merged = false;
            const auto& A = pieces[p];
            for (size_t i = 0; i < A.size() && !merged; ++i) {
                const int a = A[i], b = A[(i + 1) % A.size()];
                const auto it = edgeOwner.find(key(b, a));
                if (it == edgeOwner.end()) continue;
                const int q = it->second;
                if (q == static_cast<int>(p) || !alive[q]) continue;
                const auto& B = pieces[q];
                if (static_cast<int>(A.size() + B.size()) - 2 > maxVerts) continue;
                // A 를 b 에서 시작해 a 로 끝나게, B 는 a 다음부터 b 앞까지
                std::vector<int> mergedIdx;
                mergedIdx.reserve(A.size() + B.size() - 2);
                for (size_t k = 0; k < A.size(); ++k) mergedIdx.push_back(A[(i + 1 + k) % A.size()]);
                const size_t jb = static_cast<size_t>(std::find(B.begin(), B.end(), a) - B.begin());
                for (size_t k = 0; k + 2 < B.size(); ++k) mergedIdx.push_back(B[(jb + 1 + k) % B.size()]);
                tmp.clear();
                for (int idx : mergedIdx) tmp.push_back(poly[idx]);
                if (!IsConvex(tmp, 1e-7f)) continue;
                for (size_t k = 0; k < B.size(); ++k) edgeOwner.erase(key(B[k], B[(k + 1) % B.size()]));
                for (size_t k = 0; k < A.size(); ++k) edgeOwner.erase(key(A[k], A[(k + 1) % A.size()]));
                alive[q] = 0;
                pieces[p] = std::move(mergedIdx);
                for (size_t k = 0; k < pieces[p].size(); ++k) edgeOwner[key(pieces[p][k], pieces[p][(k + 1) % pieces[p].size()])] = static_cast<int>(p);
                merged = true;
            }
        }
    }
    for (size_t p = 0; p < pieces.size(); ++p) {
        if (!alive[p]) continue;
        std::vector<Vec2> piece;
        for (int idx : pieces[p]) piece.push_back(poly[idx]);
        out.push_back(std::move(piece));
    }
    return !out.empty();
}

std::vector<Vec2> SimplifyClosed(const std::vector<Vec2>& poly, float tolerance)
{
    const size_t n = poly.size();
    if (n <= 3 || tolerance <= 0.0f) return poly;
    // 0번에서 가장 먼 점으로 둘로 나눠 각각 단순화
    size_t far = 0;
    float best = -1.0f;
    for (size_t i = 1; i < n; ++i) {
        const float d = Dist2(poly[0], poly[i]);
        if (d > best) {
            best = d;
            far = i;
        }
    }
    std::vector<Vec2> loop(poly);
    loop.push_back(poly[0]);
    std::vector<char> keep(loop.size(), 0);
    keep[0] = keep[far] = keep[n] = 1;
    const float tol2 = tolerance * tolerance;
    DouglasPeucker(loop, 0, far, tol2, keep);
    DouglasPeucker(loop, far, n, tol2, keep);
    std::vector<Vec2> out;
    for (size_t i = 0; i < n; ++i)
        if (keep[i]) out.push_back(loop[i]);
    return out;
}

std::vector<Vec2> TraceAlphaOutline(const uint8_t* rgba, int width, int height, int x0, int y0, int x1, int y1, int threshold)
{
    x0 = std::clamp(x0, 0, width);
    x1 = std::clamp(x1, 0, width);
    y0 = std::clamp(y0, 0, height);
    y1 = std::clamp(y1, 0, height);
    if (!rgba || x1 <= x0 || y1 <= y0) return {};
    const auto solid = [&](int x, int y) {
        return x >= x0 && x < x1 && y >= y0 && y < y1 && rgba[(static_cast<size_t>(y) * width + x) * 4 + 3] > threshold;
    };
    // 불투명 픽셀의 경계 변을 화면 시계 방향(동·남·서·북)으로 모은다 → 불투명이 진행 방향 오른쪽
    struct Edge { int x, y, dir; };
    static constexpr int kDx[4] = { 1, 0, -1, 0 }, kDy[4] = { 0, 1, 0, -1 };
    std::vector<Edge> edges;
    const int gw = x1 - x0 + 1;
    const auto vkey = [&](int x, int y) { return static_cast<uint32_t>((y - y0) * gw + (x - x0)); };
    std::unordered_map<uint32_t, std::array<int, 2>> outgoing; // 꼭짓점 → 나가는 변 (최대 2)
    const auto add = [&](int x, int y, int dir) {
        auto it = outgoing.try_emplace(vkey(x, y), std::array<int, 2>{ -1, -1 }).first;
        it->second[it->second[0] < 0 ? 0 : 1] = static_cast<int>(edges.size());
        edges.push_back({ x, y, dir });
    };
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            if (!solid(x, y)) continue;
            if (!solid(x, y - 1)) add(x, y, 0);         // 위 변: 동쪽
            if (!solid(x + 1, y)) add(x + 1, y, 1);     // 오른 변: 남쪽
            if (!solid(x, y + 1)) add(x + 1, y + 1, 2); // 아래 변: 서쪽
            if (!solid(x - 1, y)) add(x, y + 1, 3);     // 왼 변: 북쪽
        }
    std::vector<char> used(edges.size(), 0);
    std::vector<Vec2> best, loop;
    double bestArea = 0.0;
    for (size_t s = 0; s < edges.size(); ++s) {
        if (used[s]) continue;
        loop.clear();
        int e = static_cast<int>(s);
        int prevDir = -1;
        while (e >= 0 && !used[e]) {
            used[e] = 1;
            const Edge& E = edges[e];
            if (loop.empty() || E.dir != prevDir) loop.push_back({ static_cast<float>(E.x), static_cast<float>(E.y) }); // 꺾이는 곳만
            prevDir = E.dir;
            const int nx = E.x + kDx[E.dir], ny = E.y + kDy[E.dir];
            const auto it = outgoing.find(vkey(nx, ny));
            int next = -1;
            if (it != outgoing.end()) {
                // 대각선으로만 닿은 픽셀은 나누도록 오른쪽(불투명 쪽) 회전을 먼저 고른다 → 4방향 연결 덩어리
                for (const int turn : { 1, 0, 3 }) {
                    for (const int cand : it->second)
                        if (cand >= 0 && !used[cand] && edges[cand].dir == (E.dir + turn) % 4) {
                            next = cand;
                            break;
                        }
                    if (next >= 0) break;
                }
            }
            e = next;
        }
        // y 아래 좌표계에서 바깥 외곽은 수학적 넓이가 양수, 구멍은 음수
        double a = 0.0;
        for (size_t i = 0, n = loop.size(); i < n; ++i)
            a += static_cast<double>(loop[i].x) * loop[(i + 1) % n].y - static_cast<double>(loop[(i + 1) % n].x) * loop[i].y;
        if (a > bestArea) {
            bestArea = a;
            best = loop;
        }
    }
    // 대각선으로만 맞닿은 이음매는 같은 꼭짓점을 두 번 지난다 (끝점 접촉 → 단순 다각형 아님).
    // 각 자리를 자기 이웃 쪽(쐐기 안쪽)으로 0.05px 밀어 떼어 놓는다
    if (best.size() >= 4) {
        std::unordered_map<uint64_t, int> seen;
        const auto pkey = [](const Vec2& p) {
            return (static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int>(p.x))) << 32) | static_cast<uint32_t>(static_cast<int>(p.y));
        };
        for (const Vec2& p : best) ++seen[pkey(p)];
        const std::vector<Vec2> src = best;
        for (size_t i = 0, n = src.size(); i < n; ++i) {
            if (seen[pkey(src[i])] < 2) continue;
            const Vec2& a = src[(i + n - 1) % n];
            const Vec2& b = src[(i + 1) % n];
            Vec2 d{ (a.x + b.x) * 0.5f - src[i].x, (a.y + b.y) * 0.5f - src[i].y };
            const float l = std::sqrt(d.x * d.x + d.y * d.y);
            if (l > 1e-6f) best[i] = { src[i].x + d.x / l * 0.05f, src[i].y + d.y / l * 0.05f };
        }
    }
    return best;
}

bool ParsePoints(const std::string& text, std::vector<Vec2>& out)
{
    out.clear();
    std::vector<float> nums;
    const char* p = text.data();
    const char* end = p + text.size();
    while (p < end) {
        const char c = *p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == ';' || c == '(' || c == ')') {
            ++p;
            continue;
        }
        float v = 0.0f;
        const char* start = (c == '+') ? p + 1 : p;
        const auto r = std::from_chars(start, end, v);
        if (r.ec != std::errc() || !std::isfinite(v)) return false;
        nums.push_back(v);
        p = r.ptr;
    }
    if (nums.size() % 2 != 0) return false;
    for (size_t i = 0; i < nums.size(); i += 2) out.push_back({ nums[i], nums[i + 1] });
    return true;
}

std::string FormatPoints(const std::vector<Vec2>& pts)
{
    std::string s;
    char buf[64];
    const auto num = [&](float v) {
        if (std::fabs(v) < 5e-5f) v = 0.0f; // -0 방지
        auto r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 4);
        if (r.ec != std::errc()) r = std::to_chars(buf, buf + sizeof(buf), v); // 아주 큰 값은 지수 표기
        std::string t(buf, r.ec == std::errc() ? r.ptr : buf);
        if (t.find('.') != std::string::npos) {
            while (!t.empty() && t.back() == '0') t.pop_back();
            if (!t.empty() && t.back() == '.') t.pop_back();
        }
        s += t;
    };
    for (size_t i = 0; i < pts.size(); ++i) {
        if (i) s += "; ";
        num(pts[i].x);
        s += ' ';
        num(pts[i].y);
    }
    return s;
}

} // namespace ce::geom2d
