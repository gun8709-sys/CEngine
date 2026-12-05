#include "ce/Fluid.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdlib>

#include "ce/JobSystem.h"

// PBF (Position Based Fluids, Macklin & Müller 2013) 입자 유체.
//   하위 스텝마다: 예측(중력·외력) → 컨테이너 투영 → 격자 정렬 이웃 목록 → Jacobi 반복(λ → Δp → 적용·충돌) → 속도 갱신·XSPH.
//   입자별 계산은 이웃 목록 순서(셀 순서, 셀 안은 입자 번호 오름차순)에만 의존하므로 스레드 수와 무관하게 결과가 같다.
namespace ce {
namespace {

// ─── 작은 수학 ─────────────────────────────────────────────────────────────
struct Mat3
{
    Vec3 c[3];
    Vec3 Mul(const Vec3& v) const { return c[0] * v.x + c[1] * v.y + c[2] * v.z; }
    Vec3 MulT(const Vec3& v) const { return { Dot(c[0], v), Dot(c[1], v), Dot(c[2], v) }; }
};

Mat3 ToMat3(Quat q)
{
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l > 1e-8f) { q.x /= l; q.y /= l; q.z /= l; q.w /= l; }
    else { q = Quat{}; }
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat3 m;
    m.c[0] = { 1 - 2 * (yy + zz), 2 * (xy + wz), 2 * (xz - wy) };
    m.c[1] = { 2 * (xy - wz), 1 - 2 * (xx + zz), 2 * (yz + wx) };
    m.c[2] = { 2 * (xz + wy), 2 * (yz - wx), 1 - 2 * (xx + yy) };
    return m;
}

Mat3 Mul(const Mat3& a, const Mat3& b)
{
    Mat3 m;
    for (int i = 0; i < 3; ++i) m.c[i] = a.Mul(b.c[i]);
    return m;
}

inline float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline Vec3 VMax0(const Vec3& a) { return { std::max(a.x, 0.0f), std::max(a.y, 0.0f), std::max(a.z, 0.0f) }; }
inline float SignNZ(float v) { return v < 0.0f ? -1.0f : 1.0f; }

// ─── 형상 (월드 또는 컨테이너 로컬 — 같은 공간의 점에만 쓴다) ──────────────────
struct WShape
{
    Shape3D::Type type = Shape3D::Type::Sphere;
    Vec3  c;
    Mat3  R{ { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } };
    Vec3  half;
    float radius = 0, hh = 0;
};

// 부호 있는 거리(안쪽 음수)와 바깥 법선
float ShapeSdf(const WShape& s, const Vec3& p, Vec3& n)
{
    const Vec3 d = p - s.c;
    switch (s.type) {
    case Shape3D::Type::Sphere: {
        const float l = Length(d);
        n = l > 1e-8f ? d * (1.0f / l) : Vec3{ 0, 1, 0 };
        return l - s.radius;
    }
    case Shape3D::Type::Box: {
        const Vec3 q = s.R.MulT(d);
        const Vec3 a{ std::fabs(q.x) - s.half.x, std::fabs(q.y) - s.half.y, std::fabs(q.z) - s.half.z };
        if (a.x > 0 || a.y > 0 || a.z > 0) {
            const Vec3 o = VMax0(a);
            const float dist = Length(o);
            const Vec3 nl{ SignNZ(q.x) * o.x / dist, SignNZ(q.y) * o.y / dist, SignNZ(q.z) * o.z / dist };
            n = s.R.Mul(nl);
            return dist;
        }
        int ax = 0;
        if (a.y > a[ax]) ax = 1;
        if (a.z > a[ax]) ax = 2;
        Vec3 nl{ 0, 0, 0 };
        nl[ax] = SignNZ(q[ax]);
        n = s.R.Mul(nl);
        return a[ax];
    }
    case Shape3D::Type::Capsule: {
        const Vec3 q = s.R.MulT(d);
        const float cy = Clampf(q.y, -s.hh, s.hh);
        const Vec3 v{ q.x, q.y - cy, q.z };
        const float l = Length(v);
        const Vec3 nl = l > 1e-8f ? v * (1.0f / l) : Vec3{ 1, 0, 0 };
        n = s.R.Mul(nl);
        return l - s.radius;
    }
    }
    n = { 0, 1, 0 };
    return 0;
}

// 점이 형상 표면에서 margin 안쪽이면 밀어낸다. 밀었으면 true (n = 표면 법선)
bool PushOutShape(const WShape& s, Vec3& p, float margin, Vec3& n)
{
    const float sd = ShapeSdf(s, p, n);
    if (sd >= margin) return false;
    p += n * (margin - sd);
    return true;
}

// 선분 p0→p1 (입자 반경 r) 이 상자(r 만큼 부풀림)를 밖에서 안으로 가로지르면, 부풀린 면의 진입점을 hit 로 돌려준다.
// 얇은 상자를 한 하위 스텝에 통째로 건너뛰는(SDF 최근접 면이 반대편이 되는) 터널링을 막는다. p0 가 이미 부풀린 상자 안이면 false
bool SegmentBoxEntry(const WShape& bx, const Vec3& p0, const Vec3& p1, float r, Vec3& hit)
{
    const Vec3 q0 = bx.R.MulT(p0 - bx.c), q1 = bx.R.MulT(p1 - bx.c);
    const Vec3 h{ bx.half.x + r, bx.half.y + r, bx.half.z + r };
    if (std::fabs(q0.x) < h.x && std::fabs(q0.y) < h.y && std::fabs(q0.z) < h.z) return false;
    const Vec3 d = q1 - q0;
    float t0 = 0.0f, t1 = 1.0f;
    int axis = -1;
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(d[a]) < 1e-12f) {
            if (std::fabs(q0[a]) >= h[a]) return false;
            continue;
        }
        float ta = (-h[a] - q0[a]) / d[a], tb = (h[a] - q0[a]) / d[a];
        if (ta > tb) std::swap(ta, tb);
        if (ta > t0) { t0 = ta; axis = a; }
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    }
    if (axis < 0) return false;
    Vec3 q = q0 + d * t0;
    q[axis] += (q0[axis] > 0 ? 1.0f : -1.0f) * 1e-5f; // 면 밖으로 살짝
    hit = bx.c + bx.R.Mul(q);
    return true;
}

float ShapeVolumeOf(const Shape3D& s)
{
    switch (s.type) {
    case Shape3D::Type::Sphere: return 4.0f / 3.0f * kPi * s.radius * s.radius * s.radius;
    case Shape3D::Type::Box: return 8.0f * s.halfExtents.x * s.halfExtents.y * s.halfExtents.z;
    case Shape3D::Type::Capsule:
        return kPi * s.radius * s.radius * 2.0f * s.halfHeight + 4.0f / 3.0f * kPi * s.radius * s.radius * s.radius;
    }
    return 0;
}

// 형상 로컬 좌표의 결정론 샘플 점 (형상 부피 안, 약 64개)
void GenSamples(const Shape3D& sh, std::vector<Vec3>& out)
{
    out.clear();
    const float vol = ShapeVolumeOf(sh);
    if (vol <= 0) { out.push_back({ 0, 0, 0 }); return; }
    const float sc = std::cbrt(vol / 64.0f);
    Vec3 b;
    switch (sh.type) {
    case Shape3D::Type::Sphere: b = { sh.radius, sh.radius, sh.radius }; break;
    case Shape3D::Type::Box: b = sh.halfExtents; break;
    default: b = { sh.radius, sh.halfHeight + sh.radius, sh.radius }; break;
    }
    int n[3];
    for (int a = 0; a < 3; ++a) n[a] = std::clamp(static_cast<int>(std::lround(2.0f * b[a] / sc)), 1, 16);
    for (int k = 0; k < n[2]; ++k)
        for (int j = 0; j < n[1]; ++j)
            for (int i = 0; i < n[0]; ++i) {
                const Vec3 q{ -b.x + 2.0f * b.x * (static_cast<float>(i) + 0.5f) / static_cast<float>(n[0]),
                              -b.y + 2.0f * b.y * (static_cast<float>(j) + 0.5f) / static_cast<float>(n[1]),
                              -b.z + 2.0f * b.z * (static_cast<float>(k) + 0.5f) / static_cast<float>(n[2]) };
                bool in = true;
                if (sh.type == Shape3D::Type::Sphere) in = Dot(q, q) < sh.radius * sh.radius;
                else if (sh.type == Shape3D::Type::Capsule) {
                    const float cy = Clampf(q.y, -sh.halfHeight, sh.halfHeight);
                    const Vec3 v{ q.x, q.y - cy, q.z };
                    in = Dot(v, v) < sh.radius * sh.radius;
                }
                if (in) out.push_back(q);
            }
    if (out.empty()) out.push_back({ 0, 0, 0 });
}

// 안쪽 점 p 에서 dir 방향으로 형상을 벗어나는 거리 (볼록 형상이라 이분법)
float ExitAlong(const WShape& s, const Vec3& p, const Vec3& dir)
{
    float bound = 0;
    switch (s.type) {
    case Shape3D::Type::Sphere: bound = s.radius; break;
    case Shape3D::Type::Box: bound = Length(s.half); break;
    default: bound = s.hh + s.radius; break;
    }
    float lo = 0, hi = 2.0f * bound + 1e-4f;
    Vec3 n;
    for (int it = 0; it < 18; ++it) {
        const float mid = 0.5f * (lo + hi);
        if (ShapeSdf(s, p + dir * mid, n) < 0.0f) lo = mid; else hi = mid;
    }
    return hi;
}

// ─── 삼각형 ────────────────────────────────────────────────────────────────
Vec3 ClosestPointTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
{
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = Dot(ab, ap), d2 = Dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const Vec3 bp = p - b;
    const float d3 = Dot(ab, bp), d4 = Dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    const Vec3 cp = p - c;
    const float d5 = Dot(ab, cp), d6 = Dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = 1.0f / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

// 선분 p0→p1 이 삼각형을 가로지르면 t(0..1) 반환
bool SegmentTriangle(const Vec3& p0, const Vec3& p1, const Vec3& a, const Vec3& b, const Vec3& c, float& tOut)
{
    const Vec3 dir = p1 - p0, e1 = b - a, e2 = c - a;
    const Vec3 pv = Cross(dir, e2);
    const float det = Dot(e1, pv);
    if (std::fabs(det) < 1e-14f) return false;
    const float inv = 1.0f / det;
    const Vec3 tv = p0 - a;
    const float u = Dot(tv, pv) * inv;
    if (u < 0 || u > 1) return false;
    const Vec3 qv = Cross(tv, e1);
    const float v = Dot(dir, qv) * inv;
    if (v < 0 || u + v > 1) return false;
    const float t = Dot(e2, qv) * inv;
    if (t < 0 || t > 1) return false;
    tOut = t;
    return true;
}

// 삼각형 메시 가속 격자 (컨테이너 로컬)
struct MeshGrid
{
    bool valid = false;
    std::vector<Vec3> v;
    std::vector<uint32_t> idx; // 삼각형 3개씩
    Vec3 bmin, bmax, org;
    float cell = 1, inv = 1;
    int n[3] = { 1, 1, 1 };
    std::vector<uint32_t> start, items;

    void Clear() { valid = false; v.clear(); idx.clear(); start.clear(); items.clear(); }

    void Build(const std::vector<Vec3>& verts, const std::vector<uint32_t>& indices)
    {
        Clear();
        v = verts;
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            if (indices[i] < v.size() && indices[i + 1] < v.size() && indices[i + 2] < v.size()) {
                idx.push_back(indices[i]); idx.push_back(indices[i + 1]); idx.push_back(indices[i + 2]);
            }
        }
        if (idx.empty()) return;
        bmin = bmax = v[idx[0]];
        for (uint32_t i : idx)
            for (int a = 0; a < 3; ++a) { bmin[a] = std::min(bmin[a], v[i][a]); bmax[a] = std::max(bmax[a], v[i][a]); }
        org = bmin;
        const float longest = std::max({ bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z, 1e-3f });
        cell = std::max(longest / 48.0f, 1e-4f);
        inv = 1.0f / cell;
        for (int a = 0; a < 3; ++a) n[a] = std::clamp(static_cast<int>((bmax[a] - bmin[a]) * inv) + 1, 1, 64);
        const size_t cells = static_cast<size_t>(n[0]) * n[1] * n[2];
        start.assign(cells + 1, 0);
        const size_t tris = idx.size() / 3;
        auto range = [&](size_t t, int lo[3], int hi[3]) {
            Vec3 mn = v[idx[t * 3]], mx = mn;
            for (int k = 1; k < 3; ++k)
                for (int a = 0; a < 3; ++a) { mn[a] = std::min(mn[a], v[idx[t * 3 + k]][a]); mx[a] = std::max(mx[a], v[idx[t * 3 + k]][a]); }
            for (int a = 0; a < 3; ++a) {
                lo[a] = std::clamp(static_cast<int>((mn[a] - org[a]) * inv), 0, n[a] - 1);
                hi[a] = std::clamp(static_cast<int>((mx[a] - org[a]) * inv), 0, n[a] - 1);
            }
        };
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<uint32_t> cursor;
            if (pass == 1) {
                for (size_t c = 0; c < cells; ++c) start[c + 1] += start[c];
                items.resize(start[cells]);
                cursor.assign(start.begin(), start.end() - 1);
            }
            for (size_t t = 0; t < tris; ++t) {
                int lo[3], hi[3];
                range(t, lo, hi);
                for (int z = lo[2]; z <= hi[2]; ++z)
                    for (int y = lo[1]; y <= hi[1]; ++y)
                        for (int x = lo[0]; x <= hi[0]; ++x) {
                            const size_t ci = static_cast<size_t>(x) + static_cast<size_t>(n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(n[1]) * z);
                            if (pass == 0) ++start[ci + 1];
                            else items[cursor[ci]++] = static_cast<uint32_t>(t);
                        }
            }
        }
        valid = true;
    }

    template <class F>
    void Query(const Vec3& lo3, const Vec3& hi3, F f) const
    {
        int lo[3], hi[3];
        for (int a = 0; a < 3; ++a) {
            lo[a] = static_cast<int>(std::floor((lo3[a] - org[a]) * inv));
            hi[a] = static_cast<int>(std::floor((hi3[a] - org[a]) * inv));
            lo[a] = std::max(lo[a], 0);
            hi[a] = std::min(hi[a], n[a] - 1);
            if (lo[a] > hi[a]) return;
        }
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int x = lo[0]; x <= hi[0]; ++x) {
                    const size_t ci = static_cast<size_t>(x) + static_cast<size_t>(n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(n[1]) * z);
                    for (uint32_t t = start[ci]; t < start[ci + 1]; ++t) f(items[t]);
                }
    }

    // 점과 메시 사이 최소 거리 제곱 (maxDist 안에서만 정확, 밖이면 큰 값)
    float MinDistSq(const Vec3& p, float maxDist) const
    {
        if (!valid) return 1e30f;
        float best = 1e30f;
        const Vec3 m{ maxDist, maxDist, maxDist };
        Query(p - m, p + m, [&](uint32_t t) {
            const Vec3 cp = ClosestPointTriangle(p, v[idx[t * 3]], v[idx[t * 3 + 1]], v[idx[t * 3 + 2]]);
            const Vec3 d = p - cp;
            best = std::min(best, Dot(d, d));
        });
        return best;
    }

    // 입자(반경 r)를 메시 밖으로: 선분(pold→p) 이 면을 가로지르면 이전 쪽으로 되돌리고, 가까우면 최근접점에서 r 만큼 밀어낸다
    void Collide(Vec3& p, const Vec3& pold, float r) const
    {
        if (!valid) return;
        const Vec3 lo{ std::min(p.x, pold.x) - r, std::min(p.y, pold.y) - r, std::min(p.z, pold.z) - r };
        const Vec3 hi{ std::max(p.x, pold.x) + r, std::max(p.y, pold.y) + r, std::max(p.z, pold.z) + r };
        if (hi.x < bmin.x || lo.x > bmax.x || hi.y < bmin.y || lo.y > bmax.y || hi.z < bmin.z || lo.z > bmax.z) return;
        float bestT = 2.0f;
        Vec3 hitN;
        Query(lo, hi, [&](uint32_t t) {
            const Vec3& a = v[idx[t * 3]]; const Vec3& b = v[idx[t * 3 + 1]]; const Vec3& c = v[idx[t * 3 + 2]];
            float tt;
            if (SegmentTriangle(pold, p, a, b, c, tt) && tt < bestT) {
                Vec3 n = Normalize(Cross(b - a, c - a));
                if (Dot(n, pold - a) < 0.0f) n = -n;
                bestT = tt;
                hitN = n;
            }
        });
        if (bestT <= 1.0f) p = pold + (p - pold) * bestT + hitN * r;
        const Vec3 m{ r, r, r };
        Query(p - m, p + m, [&](uint32_t t) {
            const Vec3& a = v[idx[t * 3]]; const Vec3& b = v[idx[t * 3 + 1]]; const Vec3& c = v[idx[t * 3 + 2]];
            const Vec3 cp = ClosestPointTriangle(p, a, b, c);
            const Vec3 d = p - cp;
            const float d2 = Dot(d, d);
            if (d2 >= r * r) return;
            const float dist = std::sqrt(d2);
            Vec3 n;
            if (dist > 1e-7f) n = d * (1.0f / dist);
            else {
                n = Normalize(Cross(b - a, c - a));
                if (Dot(n, pold - a) < 0.0f) n = -n;
            }
            p = cp + n * r;
        });
    }
};

// ─── 균일 격자 (정렬 기반, 셀 안은 입자 번호 오름차순) ───────────────────────
constexpr uint32_t kNoCell = 0xFFFFFFFFu; // 비유한 입자 표시
struct Grid
{
    Vec3 org;
    float cell = 1, inv = 1;
    int n[3] = { 1, 1, 1 };
    std::vector<uint32_t> start, items, cellOf, cursor;

    void Build(const std::vector<Vec3>& p, float c)
    {
        cell = c;
        inv = 1.0f / cell;
        // 비유한 입자는 격자에 넣지 않는다 (경계·칸 번호 계산이 깨지지 않게). 축마다 칸 수는 [1,1024] 로 제한한다
        const size_t N = p.size();
        bool any = false;
        Vec3 mn{ 0, 0, 0 }, mx{ 0, 0, 0 };
        for (const Vec3& q : p) {
            if (!std::isfinite(q.x + q.y + q.z)) continue;
            if (!any) { mn = mx = q; any = true; continue; }
            for (int a = 0; a < 3; ++a) { mn[a] = std::min(mn[a], q[a]); mx[a] = std::max(mx[a], q[a]); }
        }
        if (!any) { org = {}; n[0] = n[1] = n[2] = 1; start.assign(2, 0); items.clear(); cellOf.assign(N, kNoCell); return; }
        org = mn;
        for (;;) {
            double tot = 1;
            for (int a = 0; a < 3; ++a) {
                const double nn = (static_cast<double>(mx[a]) - static_cast<double>(mn[a])) * static_cast<double>(inv) + 1.0;
                n[a] = static_cast<int>(std::min(std::max(nn, 1.0), 1024.0));
                tot *= n[a];
            }
            bool tooBig = tot > 4.0e6;
            for (int a = 0; a < 3; ++a)
                if ((static_cast<double>(mx[a]) - static_cast<double>(mn[a])) * static_cast<double>(inv) > 1023.0) tooBig = true;
            if (!tooBig) break;
            cell *= 1.5f;
            inv = 1.0f / cell;
        }
        const size_t cells = static_cast<size_t>(n[0]) * n[1] * n[2];
        start.assign(cells + 1, 0);
        cellOf.resize(N);
        size_t valid = 0;
        for (size_t i = 0; i < N; ++i) {
            if (!std::isfinite(p[i].x + p[i].y + p[i].z)) { cellOf[i] = kNoCell; continue; }
            int c3[3];
            for (int a = 0; a < 3; ++a) c3[a] = std::clamp(static_cast<int>((p[i][a] - org[a]) * inv), 0, n[a] - 1);
            const uint32_t ci = static_cast<uint32_t>(c3[0] + n[0] * (c3[1] + n[1] * c3[2]));
            cellOf[i] = ci;
            ++start[ci + 1];
            ++valid;
        }
        for (size_t c2 = 0; c2 < cells; ++c2) start[c2 + 1] += start[c2];
        items.resize(valid);
        cursor.assign(start.begin(), start.end() - 1);
        for (size_t i = 0; i < N; ++i)
            if (cellOf[i] != kNoCell) items[cursor[cellOf[i]]++] = static_cast<uint32_t>(i);
    }

    // 칸 좌표(실수) → 정수 범위로 안전하게 (NaN/무한/큰 값 방지)
    static int CellIdx(float f, int n) { return !(f > 0.0f) ? 0 : (f >= static_cast<float>(n - 1) ? n - 1 : static_cast<int>(f)); }

    uint32_t CellOfPoint(const Vec3& p) const
    {
        return static_cast<uint32_t>(CellIdx((p.x - org.x) * inv, n[0]) +
                                     n[0] * (CellIdx((p.y - org.y) * inv, n[1]) + n[1] * CellIdx((p.z - org.z) * inv, n[2])));
    }

    template <class F>
    void ForNear(const Vec3& q, float rad, F f) const
    {
        if (!std::isfinite(q.x + q.y + q.z) || !(rad >= 0.0f)) return;
        int lo[3], hi[3];
        for (int a = 0; a < 3; ++a) {
            const float flo = std::floor((q[a] - rad - org[a]) * inv), fhi = std::floor((q[a] + rad - org[a]) * inv);
            if (!(fhi >= 0.0f) || !(flo <= static_cast<float>(n[a] - 1))) return; // 범위 밖 (NaN 포함)
            lo[a] = CellIdx(flo, n[a]);
            hi[a] = CellIdx(fhi, n[a]);
        }
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y) {
                const size_t row = static_cast<size_t>(n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(n[1]) * z);
                for (uint32_t t = start[row + lo[0]]; t < start[row + hi[0] + 1]; ++t) f(items[t]);
            }
    }
};

struct Body
{
    bool active = false;
    FluidBodyInput in;
    FluidBodyOutput out;
};

struct BodyShapeW
{
    WShape s;
    Vec3 bpos, linVel, angVel;
};

constexpr int kMaxNbr = 96;
constexpr float kDragLin = 150.0f;  // 점성 항력 계수 (N·s/m^4, 잠긴 부피에 비례) — 저속 감쇠용. 고속은 이차 항력
constexpr float kDragQuad = 3.0f;  // 이차 항력 계수: ½·Cd·(A/V^(2/3)). 입자→몸 반작용을 안 더하므로 후류·압력 항력·수면 부근 끌려오는 물을 경험적으로 키운 값 (정육면체 Cd≈1.05, A=V^(2/3) 의 약 6배). 밀도 0.5 상자 종단속도 ≈ 0.3 m/s
constexpr float kAngDragK = 800.0f;
constexpr float kRelax = 1.0f;     // Jacobi Δp 완화
constexpr float kRestBias = 0.10f;  // 풀이 안에서만 쓰는 기준 밀도 여유 (정수압에 눌려 수위가 낮아지는 것을 상쇄). 0.05 면 정수 상태 수면이 약 -6%, 0.10 이면 약 -2% (독립 척도: 95퍼센타일+반경)

} // namespace

struct Fluid::Impl
{
    FluidParams P;
    Vec3 half{ 0.5f, 0.5f, 0.5f };
    float fillH = 0.5f;
    bool inited = false, fillDirty = false, stepped = false, poseSet = false;
    FluidPose cur, target;
    Vec3 gdir{ 0, -1, 0 };
    FluidForceFn ext;
    std::vector<Fluid::StaticBox> boxes;
    MeshGrid mesh;
    std::vector<Body> bodies;
    std::vector<int> freeIds;
    FluidBodyOutput zeroOut;

    std::vector<Vec3> pos, vel, initLocal;
    std::vector<Vec3> xs, dp, vtmp;
    std::vector<float> lambda, ratio;
    std::vector<uint32_t> nbr;
    std::vector<uint8_t> nbrN;
    Grid grid, qgrid;

    float s = 0.02f, r = 0.01f, H = 0.044f, H2 = H * H, Hs = H, Hs2 = H * H;
    float poly6C = 0, spikyC = 0, Vp = 1e-5f, partVol = 1e-5f;
    float eps = 1, scorrK = 0, WqInv = 0;
    float time = 0, lastMs = 0, avgRatio = 1;
    int nSub = 1;

    inline float Poly6(float r2) const { const float a = H2 - r2; return poly6C * a * a * a; }

    // ── 정적 충돌체 검사/조회
    WShape BoxShape(const Fluid::StaticBox& b) const
    {
        WShape w;
        w.type = Shape3D::Type::Box;
        w.c = b.center;
        w.R = ToMat3(b.rot);
        w.half = b.half;
        return w;
    }

    bool StaticBlocked(const Vec3& local, float margin) const
    {
        Vec3 n;
        for (const Fluid::StaticBox& b : boxes)
            if (ShapeSdf(BoxShape(b), local, n) < margin) return true;
        if (mesh.valid && mesh.MinDistSq(local, margin) < margin * margin) return true;
        return false;
    }

    // ── 채움
    void Refill()
    {
        fillDirty = false;
        pos.clear();
        initLocal.clear();
        const Vec3 full = half * 2.0f;
        const float fh = Clampf(fillH, 0.0f, full.y);
        const float vol = full.x * full.z * fh;
        const int tgt = std::max(P.targetParticles, 1);
        float s0 = vol > 0 ? std::cbrt(vol / static_cast<float>(tgt)) : 0.02f;
        s0 = std::max(s0, 1e-4f);
        // 격자 칸 수: 정적 충돌체가 없으면 간격 s0 에 맞춰 반올림. 있으면 배치 때와 똑같은 막힘 기준(0.9 r)으로 막히지 않는 칸 수를 직접 세어
        // 목표 입자 수에 가장 가까운 (nx,ny,nz) 를 고른다 (칸 수가 정수라 한 축의 반올림만으로도 ±10% 계단이 생기므로 축별로 탐색, 비등방은 벌점)
        int nx = std::max(1, static_cast<int>(std::lround(full.x / s0)));
        int ny = std::max(1, static_cast<int>(std::lround(fh / s0)));
        int nz = std::max(1, static_cast<int>(std::lround(full.z / s0)));
        if (vol > 0 && (!boxes.empty() || mesh.valid)) {
            auto countKept = [&](int ax, int ay, int az) {
                const float ddx = full.x / static_cast<float>(ax), ddy = fh / static_cast<float>(ay), ddz = full.z / static_cast<float>(az);
                const float rTry = 0.5f * std::cbrt(ddx * ddy * ddz);
                long kept = 0;
                for (int k = 0; k < az; ++k)
                    for (int j = 0; j < ay; ++j)
                        for (int i = 0; i < ax; ++i) {
                            const Vec3 p{ -half.x + ddx * (static_cast<float>(i) + 0.5f), -half.y + ddy * (static_cast<float>(j) + 0.5f),
                                          -half.z + ddz * (static_cast<float>(k) + 0.5f) };
                            if (!StaticBlocked(p, 0.9f * rTry)) ++kept;
                        }
                return kept;
            };
            const long k0 = countKept(nx, ny, nz);
            const long tot0 = static_cast<long>(nx) * ny * nz;
            if (k0 > 0) {
                const float grow = std::cbrt(static_cast<float>(tot0) / static_cast<float>(k0)); // 막힌 만큼 칸을 더 촘촘하게
                const float c3[3] = { full.x / s0 * grow, fh / s0 * grow, full.z / s0 * grow };
                int lo[3], hi[3];
                for (int a = 0; a < 3; ++a) {
                    lo[a] = std::max(1, static_cast<int>(std::floor(c3[a] * 0.9f)));
                    hi[a] = std::max(lo[a], static_cast<int>(std::ceil(c3[a] * 1.1f)));
                }
                double bestCost = 1e30;
                // 후보 (ax,ay,az) 마다 막히지 않는 칸 수를 세는 일이 채움 시간의 대부분이다 (지형 메시가 있으면 후보 수백 개 x 칸 수천 개) — 후보별로 병렬 계산하고,
                // 가장 가까운 후보는 원래 순서(az > ay > ax, 같으면 먼저 것)대로 고른다. 결과는 직렬 실행과 같다
                struct Cand { int ax, ay, az; long kept; };
                std::vector<Cand> cands;
                for (int az = lo[2]; az <= hi[2]; ++az)
                    for (int ay = lo[1]; ay <= hi[1]; ++ay)
                        for (int ax = lo[0]; ax <= hi[0]; ++ax) cands.push_back({ ax, ay, az, 0 });
                Jobs::ParallelFor(static_cast<uint32_t>(cands.size()), 1, [&](uint32_t b0, uint32_t b1) {
                    for (uint32_t ci = b0; ci < b1; ++ci) cands[ci].kept = countKept(cands[ci].ax, cands[ci].ay, cands[ci].az);
                });
                for (const Cand& c : cands) {
                    const float sx = full.x / static_cast<float>(c.ax), sy = fh / static_cast<float>(c.ay), sz = full.z / static_cast<float>(c.az);
                    const float aniso = std::max({ sx, sy, sz }) / std::min({ sx, sy, sz });
                    const double cost = std::fabs(static_cast<double>(c.kept) - tgt) / tgt + 0.25 * (aniso - 1.0);
                    if (cost < bestCost) { bestCost = cost; nx = c.ax; ny = c.ay; nz = c.az; }
                }
            }
        }
        const float dx = full.x / static_cast<float>(nx), dy = fh > 0 ? fh / static_cast<float>(ny) : s0, dz = full.z / static_cast<float>(nz);
        s = std::cbrt(dx * dy * dz);
        r = 0.5f * s;
        partVol = dx * dy * dz;
        SetupKernels(dx, dy, dz);

        uint32_t rng = P.seed * 747796405u + 2891336453u;
        auto rnd = [&]() {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return static_cast<float>(rng & 0xFFFFFF) / static_cast<float>(0x1000000) - 0.5f;
        };
        if (fh > 0) {
            for (int k = 0; k < nz; ++k)
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        Vec3 p{ -half.x + dx * (static_cast<float>(i) + 0.5f), -half.y + dy * (static_cast<float>(j) + 0.5f),
                                -half.z + dz * (static_cast<float>(k) + 0.5f) };
                        if (StaticBlocked(p, 0.9f * r)) continue;
                        p += Vec3{ rnd(), rnd(), rnd() } * (0.06f * s);
                        initLocal.push_back(p);
                    }
        }
        PlaceInitial();
    }

    void PlaceInitial()
    {
        const size_t N = initLocal.size();
        const Mat3 R = ToMat3(cur.rot);
        pos.resize(N);
        vel.assign(N, Vec3{ 0, 0, 0 });
        for (size_t i = 0; i < N; ++i) pos[i] = cur.pos + R.Mul(initLocal[i]);
        xs.resize(N); dp.resize(N); vtmp.resize(N);
        lambda.assign(N, 0.0f);
        ratio.assign(N, 1.0f);
        nbr.resize(N * kMaxNbr);
        nbrN.assign(N, 0);
        avgRatio = 1.0f;
        qgrid.Build(pos, H);
    }

    void SetupKernels(float dx, float dy, float dz)
    {
        H = P.smoothingFactor * s;
        H2 = H * H;
        Hs = H * 1.08f;
        Hs2 = Hs * Hs;
        poly6C = 315.0f / (64.0f * kPi * std::pow(H, 9.0f));
        spikyC = -45.0f / (kPi * std::pow(H, 6.0f));
        const float mn = std::min({ dx, dy, dz });
        const int nr = static_cast<int>(std::ceil(H / mn));
        double S = 0;
        for (int c = -nr; c <= nr; ++c)
            for (int b = -nr; b <= nr; ++b)
                for (int a = -nr; a <= nr; ++a) {
                    const Vec3 d{ static_cast<float>(a) * dx, static_cast<float>(b) * dy, static_cast<float>(c) * dz };
                    const float r2 = Dot(d, d);
                    if (r2 < H2) S += Poly6(r2);
                }
        Vp = S > 0 ? static_cast<float>(1.0 / S) : dx * dy * dz;
        double gsq = 0;
        for (int c = -nr; c <= nr; ++c)
            for (int b = -nr; b <= nr; ++b)
                for (int a = -nr; a <= nr; ++a) {
                    if (a == 0 && b == 0 && c == 0) continue;
                    const Vec3 d{ static_cast<float>(a) * dx, static_cast<float>(b) * dy, static_cast<float>(c) * dz };
                    const float r2 = Dot(d, d);
                    if (r2 >= H2) continue;
                    const float rr = std::sqrt(r2);
                    const float k = spikyC * (H - rr) * (H - rr) / rr * Vp;
                    gsq += static_cast<double>(k * k * r2);
                }
        const float gradSqRef = static_cast<float>(gsq);
        eps = std::max(0.05f * gradSqRef, 1e-6f);
        const float dq = 0.2f * H;
        const float wq = Poly6(dq * dq);
        WqInv = wq > 0 ? 1.0f / wq : 0.0f;
        scorrK = 0.04f / (gradSqRef + eps);
    }

    // ── 컨테이너 투영 (로컬 상자 안, 여유 = 입자 반경)
    Vec3 Limit() const { return { std::max(half.x - r, 0.0f), std::max(half.y - r, 0.0f), std::max(half.z - r, 0.0f) }; }

    void BuildBodyShapes(float tElapsed, std::vector<BodyShapeW>& out) const
    {
        out.clear();
        for (const Body& b : bodies) {
            if (!b.active) continue;
            const Mat3 Rb = ToMat3(b.in.rot);
            const Vec3 bp = b.in.pos + b.in.linVel * tElapsed;
            const size_t ns = std::min<size_t>(b.in.shapes.size(), 8);
            for (size_t k = 0; k < ns; ++k) {
                const Shape3D& sh = b.in.shapes[k];
                BodyShapeW w;
                w.s.type = sh.type;
                w.s.c = bp + Rb.Mul(sh.center);
                w.s.R = Mul(Rb, ToMat3(sh.rot));
                w.s.half = sh.halfExtents;
                w.s.radius = sh.radius;
                w.s.hh = sh.halfHeight;
                w.bpos = bp;
                w.linVel = b.in.linVel;
                w.angVel = b.in.angVel;
                out.push_back(w);
            }
        }
    }

    // 몸 형상 AABB(infl 만큼 부풀림)를 입자 격자 칸에 등록 — 입자는 자기 칸의 형상만 검사한다 (칸 안은 형상 번호 오름차순)
    std::vector<uint32_t> shStart, shItems;
    void BuildShapeGrid(const std::vector<BodyShapeW>& bs, float infl)
    {
        shStart.clear();
        shItems.clear();
        if (bs.empty()) return;
        const size_t cells = static_cast<size_t>(grid.n[0]) * grid.n[1] * grid.n[2];
        shStart.assign(cells + 1, 0);
        std::vector<uint32_t> cursor;
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1) {
                for (size_t c = 0; c < cells; ++c) shStart[c + 1] += shStart[c];
                shItems.resize(shStart[cells]);
                cursor.assign(shStart.begin(), shStart.end() - 1);
            }
            for (size_t k = 0; k < bs.size(); ++k) {
                const WShape& w = bs[k].s;
                Vec3 e;
                switch (w.type) {
                case Shape3D::Type::Sphere: e = { w.radius, w.radius, w.radius }; break;
                case Shape3D::Type::Box:
                    for (int a = 0; a < 3; ++a)
                        e[a] = std::fabs(w.R.c[0][a]) * w.half.x + std::fabs(w.R.c[1][a]) * w.half.y + std::fabs(w.R.c[2][a]) * w.half.z;
                    break;
                default:
                    for (int a = 0; a < 3; ++a) e[a] = std::fabs(w.R.c[1][a]) * w.hh + w.radius;
                    break;
                }
                int lo[3], hi[3];
                bool out = false;
                for (int a = 0; a < 3; ++a) {
                    const float flo = std::floor((w.c[a] - e[a] - infl - grid.org[a]) * grid.inv);
                    const float fhi = std::floor((w.c[a] + e[a] + infl - grid.org[a]) * grid.inv);
                    if (!(fhi >= 0.0f) || !(flo <= static_cast<float>(grid.n[a] - 1))) { out = true; break; }
                    lo[a] = Grid::CellIdx(flo, grid.n[a]);
                    hi[a] = Grid::CellIdx(fhi, grid.n[a]);
                }
                if (out) continue;
                for (int z = lo[2]; z <= hi[2]; ++z)
                    for (int y = lo[1]; y <= hi[1]; ++y)
                        for (int x = lo[0]; x <= hi[0]; ++x) {
                            const size_t ci = static_cast<size_t>(x) + static_cast<size_t>(grid.n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(grid.n[1]) * z);
                            if (pass == 0) ++shStart[ci + 1];
                            else shItems[cursor[ci]++] = static_cast<uint32_t>(k);
                        }
            }
        }
    }

    void SubStep(float h, const FluidPose& A, const FluidPose& B, float tNow, const std::vector<BodyShapeW>& bshapes,
                 const std::vector<WShape>& sboxes)
    {
        const uint32_t N = static_cast<uint32_t>(pos.size());
        if (N == 0) return;
        const Mat3 RA = ToMat3(A.rot), RB = ToMat3(B.rot);
        const Vec3 aw = gdir * P.gravity;
        const Vec3 lim = Limit();
        const float fric = Clampf(P.wallFriction, 0.0f, 1.0f);
        const uint32_t grain = Jobs::PickGrain(N, 64);
        const float maxSpeed = P.maxSpeed;
        const float rr = r;

        // 1. 예측 + 컨테이너 투영
        Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
            for (uint32_t i = b0; i < b1; ++i) {
                Vec3 a = aw;
                if (ext) a += RA.Mul(ext(RA.MulT(pos[i] - A.pos), tNow));
                const Vec3 v = vel[i] + a * h;
                const Vec3 x = pos[i] + v * h;
                Vec3 l = RB.MulT(x - B.pos);
                const Vec3 lo = RA.MulT(pos[i] - A.pos); // 벽 상대 변위의 시작점 (이전 하위 스텝 벽 자세 기준)
                bool clamped = false;
                for (int ax = 0; ax < 3; ++ax) {
                    if (l[ax] > lim[ax]) { l[ax] = lim[ax]; clamped = true; }
                    else if (l[ax] < -lim[ax]) { l[ax] = -lim[ax]; clamped = true; }
                }
                if (clamped && fric > 0) {
                    const Vec3 un = RB.MulT(x - B.pos);
                    for (int ax = 0; ax < 3; ++ax) {
                        if (un[ax] == l[ax]) l[ax] -= fric * (un[ax] - lo[ax]);
                    }
                    for (int ax = 0; ax < 3; ++ax) l[ax] = Clampf(l[ax], -lim[ax], lim[ax]);
                }
                xs[i] = B.pos + RB.Mul(l);
                if (!std::isfinite(xs[i].x + xs[i].y + xs[i].z)) xs[i] = pos[i]; // 비유한 외력·입력은 이전 위치로
            }
        });

        // 2. 격자 + 이웃 목록
        grid.Build(xs, Hs);
        BuildShapeGrid(bshapes, rr + 3.0f * 0.5f * s);
        Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
            for (uint32_t i = b0; i < b1; ++i) {
                uint32_t* out = &nbr[static_cast<size_t>(i) * kMaxNbr];
                int cnt = 0;
                const Vec3 xi = xs[i];
                grid.ForNear(xi, Hs, [&](uint32_t j) {
                    if (j == i || cnt >= kMaxNbr) return;
                    const Vec3 d = xi - xs[j];
                    if (Dot(d, d) < Hs2) out[cnt++] = j;
                });
                nbrN[i] = static_cast<uint8_t>(cnt);
            }
        });

        // 3. Jacobi 반복
        const int iters = std::max(P.solverIterations, 1);
        const float cohesion = P.cohesion;
        const float maxDp = 0.5f * s;
        const float w0 = poly6C * H2 * H2 * H2;
        const float Vs = Vp * (1.0f + kRestBias);
        for (int it = 0; it < iters; ++it) {
            Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
                for (uint32_t i = b0; i < b1; ++i) {
                    const Vec3 xi = xs[i];
                    const uint32_t* nb = &nbr[static_cast<size_t>(i) * kMaxNbr];
                    const int cnt = nbrN[i];
                    float rho = w0;
                    float gsq = 0;
                    Vec3 gsum{ 0, 0, 0 };
                    for (int k = 0; k < cnt; ++k) {
                        const Vec3 d = xi - xs[nb[k]];
                        const float r2 = Dot(d, d);
                        if (r2 >= H2) continue;
                        const float a = H2 - r2;
                        rho += poly6C * a * a * a;
                        if (r2 > 1e-14f) {
                            const float rl = std::sqrt(r2);
                            const float kk = spikyC * (H - rl) * (H - rl) / rl * Vs;
                            const Vec3 g = d * kk;
                            gsum += g;
                            gsq += Dot(g, g);
                        }
                    }
                    const float C = Vs * rho - 1.0f;
                    ratio[i] = Vp * rho;
                    lambda[i] = C > 0.0f ? -C / (gsq + Dot(gsum, gsum) + eps) : 0.0f;
                }
            });
            Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
                for (uint32_t i = b0; i < b1; ++i) {
                    const Vec3 xi = xs[i];
                    const uint32_t* nb = &nbr[static_cast<size_t>(i) * kMaxNbr];
                    const int cnt = nbrN[i];
                    const float li = lambda[i];
                    Vec3 acc{ 0, 0, 0 };
                    for (int k = 0; k < cnt; ++k) {
                        const uint32_t j = nb[k];
                        const Vec3 d = xi - xs[j];
                        const float r2 = Dot(d, d);
                        if (r2 >= H2 || r2 <= 1e-14f) continue;
                        const float rl = std::sqrt(r2);
                        const float a = H2 - r2;
                        const float wr = poly6C * a * a * a * WqInv;
                        const float sc = -scorrK * (wr * wr * wr * wr);
                        const float coef = (li + lambda[j] + sc) * spikyC * (H - rl) * (H - rl) / rl * Vs;
                        acc += d * coef;
                        if (cohesion > 0) acc -= d * (cohesion * 0.02f * (1.0f - rl / H) * (1.0f - rl / H));
                    }
                    acc *= kRelax;
                    const float l = Length(acc);
                    if (l > maxDp) acc *= maxDp / l;
                    dp[i] = acc;
                }
            });
            Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
                for (uint32_t i = b0; i < b1; ++i) {
                    Vec3 x = xs[i] + dp[i];
                    if (!std::isfinite(x.x + x.y + x.z)) x = pos[i];
                    // 강체: 형상 밖으로 (몸 속도에 대한 상대 변위로 마찰). 입자는 자기 칸에 등록된 형상만 검사한다
                    if (!shStart.empty()) {
                        const uint32_t ci = grid.CellOfPoint(x);
                        for (uint32_t q = shStart[ci]; q < shStart[ci + 1]; ++q) {
                            const BodyShapeW& bs = bshapes[shItems[q]];
                            Vec3 n;
                            if (PushOutShape(bs.s, x, rr, n)) {
                                const Vec3 vb = bs.linVel + Cross(bs.angVel, x - bs.bpos);
                                const Vec3 rel = (x - pos[i]) - vb * h;
                                const Vec3 tang = rel - n * Dot(rel, n);
                                x -= tang * 0.2f;
                            }
                        }
                    }
                    Vec3 l = RB.MulT(x - B.pos);
                    if (!sboxes.empty() || mesh.valid) {
                        // 이전 위치는 시작 자세(A) 기준 컨테이너 로컬 — 컨테이너가 빠르게 도는 동안에도 선분 교차가 맞다
                        const Vec3 lA = RA.MulT(pos[i] - A.pos);
                        for (const WShape& bx : sboxes) {
                            Vec3 n, hit;
                            if (SegmentBoxEntry(bx, lA, l, rr, hit)) l = hit;
                            PushOutShape(bx, l, rr, n);
                        }
                        if (mesh.valid) mesh.Collide(l, lA, rr);
                    }
                    for (int ax = 0; ax < 3; ++ax) l[ax] = Clampf(l[ax], -lim[ax], lim[ax]);
                    xs[i] = B.pos + RB.Mul(l);
                }
            });
        }

        // 4. 속도 갱신 + XSPH
        Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
            for (uint32_t i = b0; i < b1; ++i) {
                if (!std::isfinite(xs[i].x + xs[i].y + xs[i].z)) xs[i] = pos[i];
                Vec3 v = (xs[i] - pos[i]) * (1.0f / h);
                const float sp = Length(v);
                if (sp > maxSpeed) v *= maxSpeed / sp;
                vtmp[i] = v;
            }
        });
        const float visc = P.viscosity;
        Jobs::ParallelFor(N, grain, [&](uint32_t b0, uint32_t b1) {
            for (uint32_t i = b0; i < b1; ++i) {
                Vec3 v = vtmp[i];
                if (visc > 0) {
                    const Vec3 xi = xs[i];
                    const uint32_t* nb = &nbr[static_cast<size_t>(i) * kMaxNbr];
                    const int cnt = nbrN[i];
                    Vec3 acc{ 0, 0, 0 };
                    for (int k = 0; k < cnt; ++k) {
                        const uint32_t j = nb[k];
                        const Vec3 d = xi - xs[j];
                        const float r2 = Dot(d, d);
                        if (r2 >= H2) continue;
                        const float a = H2 - r2;
                        acc += (vtmp[j] - vtmp[i]) * (poly6C * a * a * a * Vp);
                    }
                    v += acc * visc;
                }
                vel[i] = v;
                pos[i] = xs[i];
            }
        });
        double sum = 0;
        for (uint32_t i = 0; i < N; ++i) sum += ratio[i];
        avgRatio = static_cast<float>(sum / N);
    }

    void StepImpl(float dt)
    {
        if (!inited || dt <= 0.0f) return;
        const auto t0 = std::chrono::steady_clock::now();
        if (fillDirty && !stepped) Refill();
        stepped = true;
        const int n = std::clamp(static_cast<int>(std::ceil(dt / std::max(P.maxSubstepDt, 1e-5f))), 1, std::max(P.maxSubsteps, 1));
        nSub = n;
        const float h = dt / static_cast<float>(n);
        std::vector<WShape> sboxes;
        sboxes.reserve(boxes.size());
        for (const Fluid::StaticBox& b : boxes) sboxes.push_back(BoxShape(b));
        std::vector<BodyShapeW> bshapes;
        const FluidPose start = cur;
        FluidPose A = start;
        for (int k = 0; k < n; ++k) {
            const float f = static_cast<float>(k + 1) / static_cast<float>(n);
            FluidPose B;
            if (k + 1 == n) B = target;
            else {
                B.pos = start.pos + (target.pos - start.pos) * f;
                B.rot = Slerp(start.rot, target.rot, f);
            }
            BuildBodyShapes(h * static_cast<float>(k + 1), bshapes);
            SubStep(h, A, B, time + h * static_cast<float>(k), bshapes, sboxes);
            A = B;
        }
        cur = target;
        time += dt;
        qgrid.Build(pos, H);
        ComputeBodyOutputs(dt);
        lastMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }

    // ── 질의
    float DensityAt(const Vec3& p) const
    {
        float sum = 0;
        qgrid.ForNear(p, H, [&](uint32_t j) {
            const Vec3 d = pos[j] - p;
            const float r2 = Dot(d, d);
            if (r2 < H2) sum += Poly6(r2);
        });
        return Vp * sum;
    }

    Vec3 VelocityAt(const Vec3& p) const
    {
        float wsum = 0;
        return VelocityAtW(p, wsum);
    }

    // 근처 입자 평균 속도와 커널 가중치 합(wsum). 물이 없으면 wsum = 0
    Vec3 VelocityAtW(const Vec3& p, float& wsumOut) const
    {
        float wsum = 0;
        Vec3 acc{ 0, 0, 0 };
        qgrid.ForNear(p, H, [&](uint32_t j) {
            const Vec3 d = pos[j] - p;
            const float r2 = Dot(d, d);
            if (r2 < H2) { const float w = Poly6(r2); wsum += w; acc += vel[j] * w; }
        });
        wsumOut = wsum;
        return wsum > 0 ? acc * (1.0f / wsum) : Vec3{ 0, 0, 0 };
    }

    // ── 높이장: 중력에 수직인 2D 격자. 칸마다 "자기 칸 + 둘레 8칸(≈ 커널 반경 0.9H) 안 입자의 최상층 평균 높이"와 물 유무.
    //   Step 끝에 O(N) 으로 한 번 만들고, 몸 샘플은 칸 하나만 읽는다 (예전: 샘플마다 기둥 전체 격자 훑기+정렬).
    struct HeightField
    {
        Vec3 up{ 0, 1, 0 }, e1{ 1, 0, 0 }, e2{ 0, 0, 1 };
        float u0 = 0, v0 = 0, cw = 1, inv = 1;
        int nu = 0, nv = 0;
        std::vector<float> top;
        std::vector<uint8_t> has;
        std::vector<uint32_t> start, items, cellOf;
        std::vector<float> ph;
    } hf;

    void BuildHeightField()
    {
        HeightField& f = hf;
        f.nu = f.nv = 0;
        const uint32_t N = static_cast<uint32_t>(pos.size());
        if (N == 0) return;
        f.up = -gdir;
        const Vec3 ref = std::fabs(f.up.x) < 0.9f ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 };
        f.e1 = Normalize(Cross(f.up, ref));
        f.e2 = Cross(f.up, f.e1);
        float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
        for (const Vec3& p : pos) {
            const float u = Dot(p, f.e1), v = Dot(p, f.e2);
            umin = std::min(umin, u); umax = std::max(umax, u);
            vmin = std::min(vmin, v); vmax = std::max(vmax, v);
        }
        f.cw = std::max(0.6f * H, 1e-5f);
        for (;;) {
            const double nu = (static_cast<double>(umax) - umin) / f.cw + 3.0, nv = (static_cast<double>(vmax) - vmin) / f.cw + 3.0;
            if (nu * nv <= 262144.0 && nu <= 4096.0 && nv <= 4096.0) { f.nu = static_cast<int>(nu); f.nv = static_cast<int>(nv); break; }
            f.cw *= 1.5f;
        }
        f.inv = 1.0f / f.cw;
        f.u0 = umin - f.cw;
        f.v0 = vmin - f.cw;
        const size_t cells = static_cast<size_t>(f.nu) * f.nv;
        f.start.assign(cells + 1, 0);
        f.cellOf.resize(N);
        f.ph.resize(N);
        for (uint32_t i = 0; i < N; ++i) {
            const int cu = std::clamp(static_cast<int>((Dot(pos[i], f.e1) - f.u0) * f.inv), 0, f.nu - 1);
            const int cv = std::clamp(static_cast<int>((Dot(pos[i], f.e2) - f.v0) * f.inv), 0, f.nv - 1);
            const uint32_t ci = static_cast<uint32_t>(cu + f.nu * cv);
            f.cellOf[i] = ci;
            f.ph[i] = Dot(pos[i], f.up);
            ++f.start[ci + 1];
        }
        for (size_t c = 0; c < cells; ++c) f.start[c + 1] += f.start[c];
        f.items.resize(N);
        std::vector<uint32_t> cursor(f.start.begin(), f.start.end() - 1);
        for (uint32_t i = 0; i < N; ++i) f.items[cursor[f.cellOf[i]]++] = i;
        f.top.assign(cells, 0.0f);
        f.has.assign(cells, 0);
        const float sp = s;
        Jobs::ParallelFor(static_cast<uint32_t>(cells), 64, [&](uint32_t c0, uint32_t c1) {
            std::vector<float> col;
            for (uint32_t c = c0; c < c1; ++c) {
                const int cu = static_cast<int>(c) % f.nu, cv = static_cast<int>(c) / f.nu;
                col.clear();
                for (int dv = -1; dv <= 1; ++dv)
                    for (int du = -1; du <= 1; ++du) {
                        const int uu = cu + du, vv = cv + dv;
                        if (uu < 0 || uu >= f.nu || vv < 0 || vv >= f.nv) continue;
                        const size_t cc = static_cast<size_t>(uu) + static_cast<size_t>(f.nu) * vv;
                        for (uint32_t t = f.start[cc]; t < f.start[cc + 1]; ++t) col.push_back(f.ph[f.items[t]]);
                    }
                if (col.empty()) continue;
                std::sort(col.begin(), col.end(), [](float a, float b) { return a > b; });
                // 수면 = 두께 s 안에 입자가 4개 이상 모인 가장 높은 층 (튄 방울·끼인 입자는 무시)
                constexpr size_t kMin = 4;
                float topMean = col[0];
                for (size_t k = 0; k + kMin <= col.size(); ++k) {
                    if (col[k + kMin - 1] >= col[k] - sp) {
                        float sum = 0;
                        for (size_t m2 = 0; m2 < kMin; ++m2) sum += col[k + m2];
                        topMean = sum / static_cast<float>(kMin);
                        break;
                    }
                }
                f.top[c] = topMean;
                f.has[c] = 1;
            }
        });
    }

    // p 위쪽 물 기둥의 수면 높이(중력축). 그 칸에 물이 없으면 false
    bool SurfaceAt(const Vec3& p, float& topH) const
    {
        const HeightField& f = hf;
        if (f.nu <= 0) return false;
        const float fu = std::floor((Dot(p, f.e1) - f.u0) * f.inv), fv = std::floor((Dot(p, f.e2) - f.v0) * f.inv);
        if (!(fu >= 0.0f && fu < static_cast<float>(f.nu) && fv >= 0.0f && fv < static_cast<float>(f.nv))) return false;
        const size_t c = static_cast<size_t>(fu) + static_cast<size_t>(f.nu) * static_cast<size_t>(fv);
        if (!f.has[c]) return false;
        topH = f.top[c];
        return true;
    }

    void ComputeOne(Body& b, float dt, std::vector<Vec3>& samples) const
    {
        const Vec3 up = -gdir;
        const float margin = s;
        FluidBodyOutput o;
        const Vec3 bpos = b.in.pos + b.in.linVel * dt;
        const Mat3 Rb = ToMat3(b.in.rot);
        float totalV = 0, wetV = 0;
        Vec3 cs{ 0, 0, 0 }, vs{ 0, 0, 0 };
        Vec3 farV{ 0, 0, 0 };
        float farW = 0;
        const size_t ns = std::min<size_t>(b.in.shapes.size(), 8);
        for (size_t k = 0; k < ns; ++k) {
            const Shape3D& sh = b.in.shapes[k];
            WShape w;
            w.type = sh.type;
            w.c = bpos + Rb.Mul(sh.center);
            w.R = Mul(Rb, ToMat3(sh.rot));
            w.half = sh.halfExtents;
            w.radius = sh.radius;
            w.hh = sh.halfHeight;
            const float vol = ShapeVolumeOf(sh);
            GenSamples(sh, samples);
            const float farDist = std::max(3.0f * s, 1.2f * std::cbrt(std::max(vol, 0.0f)));
            const float wgt = vol / static_cast<float>(samples.size());
            totalV += vol;
            for (const Vec3& q : samples) {
                const Vec3 p = w.c + w.R.Mul(q);
                Vec3 n;
                float sd = ShapeSdf(w, p, n);
                if (sd > 0) sd = 0;
                // 샘플이 수면(그 칸 최상층 평균 + 반 간격) 아래이면 잠김. 몸이 바닥에 납작해도(아래쪽에 입자가 없어도) 잠긴다.
                float topH = 0;
                if (SurfaceAt(p, topH) && Dot(p, up) <= topH + 0.5f * s) {
                    wetV += wgt;
                    cs += p * wgt;
                    vs += VelocityAt(p + n * (-sd + margin)) * wgt;
                    // 항력의 기준 속도: 몸이 밀어낸 물(몸 표면 바로 옆은 몸과 같이 움직인다)이 아니라 몸 크기만큼 떨어진 물의 속도
                    float fw = 0;
                    const Vec3 fv = VelocityAtW(p + n * (-sd + farDist), fw);
                    farV += fv * fw;
                    farW += fw;
                }
            }
        }
        o.submergedVolume = wetV;
        o.submergedFraction = totalV > 0 ? Clampf(wetV / totalV, 0.0f, 1.0f) : 0.0f;
        o.fluidDensity = P.restDensity;
        if (wetV > 0) {
            const Vec3 vw = vs * (1.0f / wetV);
            const Vec3 centroid = cs * (1.0f / wetV);
            const Vec3 fb = up * (P.restDensity * P.gravity * wetV);
            // 항력: ½ρ·Cd·A·|v|v (A ≈ 1.2·V^(2/3), Cd ≈ 1) + 작은 점성 항. 한 스텝에 상대 속도를 뒤집지 못하게 암묵 적분으로 계수를 줄인다.
            // 부가 질량 0.5ρV 는 ApplyFluid 가 가속도를 줄이는 데 쓴다 (addedMass)
            const Vec3 vAmb = farW > 0 ? farV * (1.0f / farW) : vw;
            const Vec3 vrel = vAmb - b.in.linVel;
            const float v23 = std::pow(wetV, 2.0f / 3.0f);
            const float coeff = kDragLin * wetV + kDragQuad * P.restDensity * v23 * Length(vrel);
            const float ma = 0.5f * P.restDensity * wetV;
            const float mEff = std::max(std::max(b.in.density, 0.0f) * totalV, 1e-6f) + ma;
            const float eff = coeff / (1.0f + coeff * dt / mEff);
            const Vec3 fd = vrel * eff;
            o.buoyancy = fb;
            o.drag = fd;
            o.force = fb + fd;
            o.buoyancyTorque = Cross(centroid - bpos, fb);
            o.dragTorque = -b.in.angVel * (kAngDragK * std::pow(wetV, 5.0f / 3.0f));
            o.torque = o.buoyancyTorque + o.dragTorque;
            o.addedMass = ma;
            o.fluidVelocity = vw;
        } else {
            o.fluidVelocity = VelocityAt(bpos);
        }
        b.out = o;
    }

    void ComputeBodyOutputs(float dt)
    {
        std::vector<int> act;
        for (size_t i = 0; i < bodies.size(); ++i) {
            Body& b = bodies[i];
            if (!b.active) continue;
            if (b.in.needOutput) act.push_back(static_cast<int>(i));
            else b.out = FluidBodyOutput{};
        }
        if (act.empty()) return;
        BuildHeightField();
        // 몸 단위 병렬 (몸마다 자기 출력만 쓴다 — 스레드 수와 무관한 결과)
        Jobs::ParallelFor(static_cast<uint32_t>(act.size()), 1, [&](uint32_t b0, uint32_t b1) {
            std::vector<Vec3> samples;
            for (uint32_t k = b0; k < b1; ++k) ComputeOne(bodies[static_cast<size_t>(act[k])], dt, samples);
        });
    }
};

// ─── 공개 API ──────────────────────────────────────────────────────────────
namespace {
inline bool FiniteV(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline bool FiniteQ(const Quat& q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
inline bool FinitePose(const FluidPose& p) { return FiniteV(p.pos) && FiniteQ(p.rot); }
bool FiniteBodyInput(const FluidBodyInput& in)
{
    if (!FiniteV(in.pos) || !FiniteQ(in.rot) || !FiniteV(in.linVel) || !FiniteV(in.angVel) || !std::isfinite(in.density)) return false;
    for (const Shape3D& sh : in.shapes)
        if (!FiniteV(sh.center) || !FiniteQ(sh.rot) || !FiniteV(sh.halfExtents) || !std::isfinite(sh.radius) || !std::isfinite(sh.halfHeight)) return false;
    return true;
}
} // namespace

Fluid::Fluid() : m(new Impl) {}
Fluid::~Fluid() { delete m; }

void Fluid::Init(const FluidParams& p, const Vec3& half, float fillHeight)
{
    m->P = p;
    m->half = half;
    m->fillH = fillHeight;
    m->inited = true;
    m->stepped = false;
    m->time = 0;
    m->Refill();
}

void Fluid::Reset()
{
    if (!m->inited) return;
    m->cur = m->target;
    m->time = 0;
    m->stepped = false;
    if (m->fillDirty) m->Refill();
    else m->PlaceInitial();
}

void Fluid::TeleportContainer(const FluidPose& pose)
{
    Impl& d = *m;
    if (!FinitePose(pose)) return; // 비유한 자세는 무시 (이전 자세 유지)
    const Mat3 R0 = ToMat3(d.cur.rot), R1 = ToMat3(pose.rot);
    for (Vec3& x : d.pos) x = pose.pos + R1.Mul(R0.MulT(x - d.cur.pos));
    d.cur = pose;
    d.target = pose;
    d.poseSet = true;
    d.qgrid.Build(d.pos, d.H);
}

void Fluid::SetContainerPose(const FluidPose& target)
{
    if (!FinitePose(target)) return; // 비유한 자세는 무시 (이전 목표 유지)
    if (!m->poseSet) { TeleportContainer(target); return; }
    m->target = target;
}

void Fluid::SetGravity(const Vec3& dir)
{
    const Vec3 n = Normalize(dir);
    if (Dot(n, n) > 0.5f) m->gdir = n;
}

void Fluid::SetExternalForce(FluidForceFn fn) { m->ext = std::move(fn); }

void Fluid::ApplyImpulse(const Vec3& worldPos, float radius, const Vec3& deltaVelocity)
{
    Impl& d = *m;
    if (!(radius > 1e-6f) || !std::isfinite(radius) || !FiniteV(worldPos) || !FiniteV(deltaVelocity)) return;
    const float r2 = radius * radius;
    const float maxSp = d.P.maxSpeed;
    for (size_t i = 0; i < d.pos.size(); ++i) {
        const Vec3 dv = d.pos[i] - worldPos;
        const float q = Dot(dv, dv);
        if (q >= r2) continue;
        const float w = 1.0f - std::sqrt(q) / radius;
        d.vel[i] += deltaVelocity * (w * w);
        const float sp = Length(d.vel[i]);
        if (sp > maxSp) d.vel[i] *= maxSp / sp;
    }
}

void Fluid::ClearStatics()
{
    m->boxes.clear();
    m->mesh.Clear();
    if (m->inited && !m->stepped) m->fillDirty = true;
}

void Fluid::AddStaticBox(const StaticBox& b)
{
    m->boxes.push_back(b);
    if (m->inited && !m->stepped) m->fillDirty = true;
}

void Fluid::SetStaticMesh(const std::vector<Vec3>& verts, const std::vector<uint32_t>& indices)
{
    m->mesh.Build(verts, indices);
    if (m->inited && !m->stepped) m->fillDirty = true;
}

int Fluid::AddBody()
{
    Impl& d = *m;
    int id;
    if (!d.freeIds.empty()) { id = d.freeIds.back(); d.freeIds.pop_back(); }
    else { id = static_cast<int>(d.bodies.size()); d.bodies.emplace_back(); }
    d.bodies[static_cast<size_t>(id)] = Body{};
    d.bodies[static_cast<size_t>(id)].active = true;
    return id;
}

void Fluid::RemoveBody(int id)
{
    if (id < 0 || id >= static_cast<int>(m->bodies.size()) || !m->bodies[static_cast<size_t>(id)].active) return;
    m->bodies[static_cast<size_t>(id)] = Body{};
    m->freeIds.push_back(id);
}

void Fluid::SetBody(int id, const FluidBodyInput& in)
{
    if (id < 0 || id >= static_cast<int>(m->bodies.size()) || !m->bodies[static_cast<size_t>(id)].active) return;
    if (!FiniteBodyInput(in)) return; // 비유한 입력은 무시 (이전 값 유지)
    m->bodies[static_cast<size_t>(id)].in = in;
}

const FluidBodyOutput& Fluid::GetBodyOutput(int id) const
{
    if (id < 0 || id >= static_cast<int>(m->bodies.size())) return m->zeroOut;
    return m->bodies[static_cast<size_t>(id)].out;
}

void Fluid::Step(float dt) { m->StepImpl(dt); }

bool Fluid::InWater(const Vec3& p) const { return m->DensityAt(p) >= 0.5f; }
float Fluid::Density(const Vec3& p) const { return m->DensityAt(p); }
Vec3 Fluid::Velocity(const Vec3& p) const { return m->VelocityAt(p); }

float Fluid::SurfaceHeightAlong(const Vec3& p, const Vec3& dirUp) const
{
    const Impl& d = *m;
    const Vec3 up = Normalize(dirUp);
    float best = -1e9f;
    if (d.pos.empty() || Dot(up, up) < 0.5f) return best;
    const Grid& g = d.qgrid;
    const float lat = 0.5f * g.cell;
    // 격자 AABB 와 직선이 만나는 구간을 셀 크기 0.9 간격으로 훑는다
    const Vec3 mn = g.org;
    const Vec3 mx{ g.org.x + g.n[0] * g.cell, g.org.y + g.n[1] * g.cell, g.org.z + g.n[2] * g.cell };
    float t0 = -1e30f, t1 = 1e30f;
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(up[a]) < 1e-8f) {
            if (p[a] < mn[a] - lat || p[a] > mx[a] + lat) return best;
        } else {
            float ta = (mn[a] - lat - p[a]) / up[a], tb = (mx[a] + lat - p[a]) / up[a];
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
        }
    }
    if (t0 > t1) return best;
    const float step = 0.9f * g.cell;
    const int cnt = static_cast<int>((t1 - t0) / step) + 2;
    for (int i = 0; i <= cnt; ++i) {
        const float t = std::min(t0 + step * static_cast<float>(i), t1);
        const Vec3 q = p + up * t;
        g.ForNear(q, g.cell * 0.75f, [&](uint32_t j) {
            const Vec3 dv = d.pos[j] - p;
            const float along = Dot(dv, up);
            const Vec3 perp = dv - up * along;
            if (Dot(perp, perp) <= lat * lat) best = std::max(best, Dot(d.pos[j], up));
        });
    }
    return best;
}

uint32_t Fluid::ParticleCount() const { return static_cast<uint32_t>(m->pos.size()); }
const std::vector<Vec3>& Fluid::Positions() const { return m->pos; }
const std::vector<Vec3>& Fluid::Velocities() const { return m->vel; }
float Fluid::ParticleSpacing() const { return m->s; }
float Fluid::ParticleVolume() const { return m->partVol; }
float Fluid::WaterVolume() const { return static_cast<float>(m->pos.size()) * m->partVol; }

uint32_t Fluid::CountOutside(float margin) const
{
    const Impl& d = *m;
    const Mat3 R = ToMat3(d.cur.rot);
    const Vec3 lim = d.half + Vec3{ margin + 1e-4f, margin + 1e-4f, margin + 1e-4f };
    uint32_t cnt = 0;
    for (const Vec3& x : d.pos) {
        const Vec3 l = R.MulT(x - d.cur.pos);
        if (std::fabs(l.x) > lim.x || std::fabs(l.y) > lim.y || std::fabs(l.z) > lim.z || !(std::isfinite(l.x + l.y + l.z))) ++cnt;
    }
    return cnt;
}

const FluidPose& Fluid::ContainerPose() const { return m->cur; }
Vec3 Fluid::ContainerHalf() const { return m->half; }
float Fluid::Time() const { return m->time; }
float Fluid::AvgDensityRatio() const { return m->avgRatio; }
float Fluid::LastStepMs() const { return m->lastMs; }

} // namespace ce
