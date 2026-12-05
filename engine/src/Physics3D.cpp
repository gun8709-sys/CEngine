#include "ce/Physics3D.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

// 작고 안정적인 3D 강체 월드.
//   - 모든 계산은 컨테이너 로컬 좌표. 내부 상태는 무게중심(COM) 기준이고, 공개 Body3D.pos 는 몸 로컬 원점의 위치로 유지한다.
//   - 하위 스텝(<= 1/120 s)마다: 외력(중력·관성력·앵커) → 접촉 생성(투기적 접촉 포함) → 순차 임펄스(웜스타트) → 분리 임펄스 위치 보정 → 적분.
namespace ce {

float Shape3D::Volume() const
{
    switch (type)
    {
    case Type::Sphere:  return 4.0f / 3.0f * kPi * radius * radius * radius;
    case Type::Box:     return 8.0f * halfExtents.x * halfExtents.y * halfExtents.z;
    case Type::Capsule: return kPi * radius * radius * (2.0f * halfHeight) + 4.0f / 3.0f * kPi * radius * radius * radius;
    }
    return 0.0f;
}

namespace {

constexpr float kMaxSubDt = 1.0f / 120.0f;
constexpr int   kMaxSubsteps = 16;
constexpr float kMargin = 0.004f;       // 투기적 접촉 거리
constexpr float kSlop = 0.0015f;        // 허용 침투
constexpr float kBeta = 0.3f;           // 위치 보정 비율 (분리 임펄스)
constexpr float kMaxCorrVel = 1.5f;     // 위치 보정 속도 상한
constexpr int   kVelIters = 10;
constexpr int   kPosIters = 4;
constexpr float kSleepLin = 0.06f;
constexpr float kSleepAng = 0.12f;
constexpr float kWakeLin = 0.15f;
constexpr float kWakeAng = 0.3f;
constexpr float kSleepTime = 0.5f;
constexpr int   kMaxShapes = 8;
constexpr uint32_t kStaticBoxBase = 0u;
constexpr uint32_t kStaticMeshBase = 0x10000u;

inline float Clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
inline bool  Finite(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
// 현재 접촉 생성 중인 몸의 투기 거리 (몸이 빠를수록 크다: max(kMargin, 속도·h 등)). Gen 이 몸마다 정하고 접촉 함수들이 읽는다
thread_local float g_margin = kMargin;

// ---- 3x3 행렬 (열 우선) ----
struct Mat3
{
    Vec3 c0{ 1, 0, 0 }, c1{ 0, 1, 0 }, c2{ 0, 0, 1 };
};
inline Vec3 operator*(const Mat3& m, const Vec3& v) { return m.c0 * v.x + m.c1 * v.y + m.c2 * v.z; }
inline Vec3 MulT(const Mat3& m, const Vec3& v) { return { Dot(m.c0, v), Dot(m.c1, v), Dot(m.c2, v) }; }
inline Mat3 operator*(const Mat3& a, const Mat3& b) { return { a * b.c0, a * b.c1, a * b.c2 }; }
inline Mat3 Transpose(const Mat3& m)
{
    return { { m.c0.x, m.c1.x, m.c2.x }, { m.c0.y, m.c1.y, m.c2.y }, { m.c0.z, m.c1.z, m.c2.z } };
}
inline Mat3 operator+(const Mat3& a, const Mat3& b) { return { a.c0 + b.c0, a.c1 + b.c1, a.c2 + b.c2 }; }
inline Mat3 operator*(const Mat3& a, float s) { return { a.c0 * s, a.c1 * s, a.c2 * s }; }
inline Mat3 Zero3() { return { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } }; }
inline Mat3 Diag3(float x, float y, float z) { return { { x, 0, 0 }, { 0, y, 0 }, { 0, 0, z } }; }
inline Mat3 Inverse3(const Mat3& m)
{
    const Vec3 r0 = Cross(m.c1, m.c2), r1 = Cross(m.c2, m.c0), r2 = Cross(m.c0, m.c1);
    const float det = Dot(m.c0, r0);
    if (std::fabs(det) < 1e-20f) return Zero3();
    const float inv = 1.0f / det;
    return { { r0.x * inv, r1.x * inv, r2.x * inv }, { r0.y * inv, r1.y * inv, r2.y * inv }, { r0.z * inv, r1.z * inv, r2.z * inv } };
}

// ---- 쿼터니언 ----
inline Quat QMul(const Quat& a, const Quat& b)
{
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
             a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
inline Quat QConj(const Quat& q) { return { -q.x, -q.y, -q.z, q.w }; }
inline Quat QNorm(const Quat& q)
{
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(l > 1e-12f)) return Quat{};
    const float i = 1.0f / l;
    return { q.x * i, q.y * i, q.z * i, q.w * i };
}
inline Mat3 ToMat3(const Quat& q)
{
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    return { { 1 - 2 * (yy + zz), 2 * (xy + wz), 2 * (xz - wy) },
             { 2 * (xy - wz), 1 - 2 * (xx + zz), 2 * (yz + wx) },
             { 2 * (xz + wy), 2 * (yz - wx), 1 - 2 * (xx + yy) } };
}
inline Vec3 QRot(const Quat& q, const Vec3& v) { return ToMat3(q) * v; }
// 각속도 w 로 시간 h 만큼 회전 적용
inline Quat QIntegrate(const Quat& q, const Vec3& w, float h)
{
    const float len = Length(w);
    const float ang = len * h;
    if (ang < 1e-9f) return q;
    const float s = std::sin(ang * 0.5f) / len;
    const Quat dq{ w.x * s, w.y * s, w.z * s, std::cos(ang * 0.5f) };
    return QNorm(QMul(dq, q));
}
// q 가 나타내는 회전의 회전벡터 (축 × 각, 짧은 경로)
inline Vec3 QToRotVec(const Quat& q0)
{
    Quat q = q0;
    if (q.w < 0) q = { -q.x, -q.y, -q.z, -q.w };
    const Vec3 v{ q.x, q.y, q.z };
    const float sn = Length(v);
    if (sn < 1e-8f) return v * 2.0f;
    return v * (2.0f * std::atan2(sn, q.w) / sn);
}

// ---- 형상 ----
struct ShapeL // 몸(COM 기준) 로컬
{
    Shape3D::Type type = Shape3D::Type::Sphere;
    Vec3 c; Mat3 R; Vec3 half; float r = 0, hh = 0;
};
struct ShapeW // 컨테이너 로컬
{
    Shape3D::Type type = Shape3D::Type::Sphere;
    Vec3 c; Mat3 R; Vec3 half; float r = 0, hh = 0;
    Vec3 p0, p1; // 구·캡슐 선분
};
inline bool IsBox(const ShapeW& s) { return s.type == Shape3D::Type::Box; }

void MakeShapeW(const ShapeL& l, const Vec3& comPos, const Mat3& bodyR, ShapeW& w)
{
    w.type = l.type; w.c = comPos + bodyR * l.c; w.R = bodyR * l.R; w.half = l.half; w.r = l.r; w.hh = l.hh;
    if (l.type == Shape3D::Type::Capsule)
    {
        const Vec3 ax = w.R.c1 * l.hh;
        w.p0 = w.c - ax; w.p1 = w.c + ax;
    }
    else { w.p0 = w.p1 = w.c; }
}
void ShapeBounds(const ShapeW& s, Vec3& mn, Vec3& mx)
{
    if (s.type == Shape3D::Type::Box)
    {
        const Vec3 e{ std::fabs(s.R.c0.x) * s.half.x + std::fabs(s.R.c1.x) * s.half.y + std::fabs(s.R.c2.x) * s.half.z,
                      std::fabs(s.R.c0.y) * s.half.x + std::fabs(s.R.c1.y) * s.half.y + std::fabs(s.R.c2.y) * s.half.z,
                      std::fabs(s.R.c0.z) * s.half.x + std::fabs(s.R.c1.z) * s.half.y + std::fabs(s.R.c2.z) * s.half.z };
        mn = s.c - e; mx = s.c + e;
    }
    else
    {
        mn = { std::min(s.p0.x, s.p1.x) - s.r, std::min(s.p0.y, s.p1.y) - s.r, std::min(s.p0.z, s.p1.z) - s.r };
        mx = { std::max(s.p0.x, s.p1.x) + s.r, std::max(s.p0.y, s.p1.y) + s.r, std::max(s.p0.z, s.p1.z) + s.r };
    }
}
inline bool Overlap(const Vec3& amn, const Vec3& amx, const Vec3& bmn, const Vec3& bmx, float m)
{
    return amn.x <= bmx.x + m && amx.x >= bmn.x - m && amn.y <= bmx.y + m && amx.y >= bmn.y - m && amn.z <= bmx.z + m && amx.z >= bmn.z - m;
}

// ---- 질량 ----
struct MassProps { float mass = 0; Vec3 com; Mat3 invIbody = Zero3(); };

MassProps ComputeMass(const Body3D& b)
{
    MassProps mp;
    const int n = std::min<int>(static_cast<int>(b.shapes.size()), kMaxShapes);
    float ms[kMaxShapes] = {};
    float total = 0;
    Vec3 com{ 0, 0, 0 };
    for (int i = 0; i < n; ++i)
    {
        ms[i] = std::max(b.density, 0.0f) * b.shapes[static_cast<size_t>(i)].Volume();
        total += ms[i];
        com += b.shapes[static_cast<size_t>(i)].center * ms[i];
    }
    if (!(total > 1e-9f)) return mp;
    com = com * (1.0f / total);
    Mat3 I = Zero3();
    for (int i = 0; i < n; ++i)
    {
        const Shape3D& sh = b.shapes[static_cast<size_t>(i)];
        const float m = ms[i];
        float ix = 0, iy = 0, iz = 0;
        const float r = sh.radius;
        switch (sh.type)
        {
        case Shape3D::Type::Sphere: ix = iy = iz = 0.4f * m * r * r; break;
        case Shape3D::Type::Box:
            ix = m / 3.0f * (sh.halfExtents.y * sh.halfExtents.y + sh.halfExtents.z * sh.halfExtents.z);
            iy = m / 3.0f * (sh.halfExtents.x * sh.halfExtents.x + sh.halfExtents.z * sh.halfExtents.z);
            iz = m / 3.0f * (sh.halfExtents.x * sh.halfExtents.x + sh.halfExtents.y * sh.halfExtents.y);
            break;
        case Shape3D::Type::Capsule:
        {
            const float vc = kPi * r * r * 2.0f * sh.halfHeight, vh = 4.0f / 3.0f * kPi * r * r * r;
            const float vt = vc + vh;
            const float mc = vt > 0 ? m * vc / vt : 0, mh = m - mc;
            const float h = sh.halfHeight;
            iy = mc * 0.5f * r * r + mh * 0.4f * r * r;
            ix = iz = mc * (r * r * 0.25f + h * h / 3.0f) + mh * (0.4f * r * r + h * h + 0.75f * h * r);
            break;
        }
        }
        const Mat3 Rs = ToMat3(QNorm(sh.rot));
        Mat3 Is = Rs * Diag3(ix, iy, iz) * Transpose(Rs);
        const Vec3 d = sh.center - com;
        const float dd = Dot(d, d);
        const Mat3 par = { { dd - d.x * d.x, -d.x * d.y, -d.x * d.z }, { -d.y * d.x, dd - d.y * d.y, -d.y * d.z }, { -d.z * d.x, -d.z * d.y, dd - d.z * d.z } };
        I = I + Is + par * m;
    }
    mp.mass = total; mp.com = com; mp.invIbody = Inverse3(I);
    return mp;
}

// ---- 기본 기하 ----
void ClosestSegSeg(const Vec3& p1, const Vec3& q1, const Vec3& p2, const Vec3& q2, float& s, float& t, Vec3& c1, Vec3& c2)
{
    const Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    const float a = Dot(d1, d1), e = Dot(d2, d2), f = Dot(d2, r);
    constexpr float eps = 1e-10f;
    if (a <= eps && e <= eps) { s = t = 0; }
    else if (a <= eps) { s = 0; t = Clampf(f / e, 0, 1); }
    else
    {
        const float c = Dot(d1, r);
        if (e <= eps) { t = 0; s = Clampf(-c / a, 0, 1); }
        else
        {
            const float b = Dot(d1, d2);
            const float denom = a * e - b * b;
            s = denom > 1e-12f * a * e ? Clampf((b * f - c * e) / denom, 0, 1) : 0;
            t = (b * s + f) / e;
            if (t < 0) { t = 0; s = Clampf(-c / a, 0, 1); }
            else if (t > 1) { t = 1; s = Clampf((b - c) / a, 0, 1); }
        }
    }
    c1 = p1 + d1 * s; c2 = p2 + d2 * t;
}
Vec3 ClosestPtTri(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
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
    const float inv = 1.0f / (va + vb + vc);
    return a + ab * (vb * inv) + ac * (vc * inv);
}
bool PointInTri(const Vec3& x, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& n, float eps)
{
    return Dot(Cross(b - a, x - a), n) >= -eps && Dot(Cross(c - b, x - b), n) >= -eps && Dot(Cross(a - c, x - c), n) >= -eps;
}

struct Raw { Vec3 p, n; float depth = 0; }; // n: A → B
using RawList = std::vector<Raw>;

// 점(반지름 r)과 상자: 상자 → 구 방향 법선
bool SphereBox(const Vec3& p, float r, const ShapeW& bx, Vec3& nBoxToSphere, float& depth, Vec3& pt)
{
    const Vec3 d = p - bx.c;
    const Vec3 q{ Dot(d, bx.R.c0), Dot(d, bx.R.c1), Dot(d, bx.R.c2) };
    const Vec3 cl{ Clampf(q.x, -bx.half.x, bx.half.x), Clampf(q.y, -bx.half.y, bx.half.y), Clampf(q.z, -bx.half.z, bx.half.z) };
    const Vec3 e = q - cl;
    const float d2 = Dot(e, e);
    Vec3 nl, pl;
    if (d2 > 1e-12f)
    {
        const float dist = std::sqrt(d2);
        if (dist > r + g_margin) return false;
        nl = e * (1.0f / dist); depth = r - dist; pl = cl;
    }
    else
    {
        int k = 0; float best = 1e30f;
        for (int i = 0; i < 3; ++i)
        {
            const float pen = bx.half[i] - std::fabs(q[i]);
            if (pen < best) { best = pen; k = i; }
        }
        const float sg = q[k] >= 0 ? 1.0f : -1.0f;
        nl = { 0, 0, 0 }; nl[k] = sg;
        depth = r + best; pl = q; pl[k] = sg * bx.half[k];
    }
    nBoxToSphere = bx.R * nl;
    pt = bx.c + bx.R * pl;
    return true;
}
float SdBox(const Vec3& p, const ShapeW& bx)
{
    const Vec3 d = p - bx.c;
    const Vec3 q{ std::fabs(Dot(d, bx.R.c0)) - bx.half.x, std::fabs(Dot(d, bx.R.c1)) - bx.half.y, std::fabs(Dot(d, bx.R.c2)) - bx.half.z };
    const Vec3 o{ std::max(q.x, 0.0f), std::max(q.y, 0.0f), std::max(q.z, 0.0f) };
    return Length(o) + std::min(std::max(q.x, std::max(q.y, q.z)), 0.0f);
}

void CapCap(const ShapeW& A, const ShapeW& B, RawList& out)
{
    const float rr = A.r + B.r;
    const Vec3 d1 = A.p1 - A.p0, d2 = B.p1 - B.p0;
    const float l1 = Length(d1), l2 = Length(d2);
    // 거의 평행하고 겹치는 구간이 있으면 접촉 2개 (누운 캡슐이 안정되도록)
    if (l1 > 1e-5f && l2 > 1e-5f)
    {
        const Vec3 u = d1 * (1.0f / l1), v = d2 * (1.0f / l2);
        if (Length(Cross(u, v)) < 0.02f)
        {
            const float sa = Dot(B.p0 - A.p0, u), sb = Dot(B.p1 - A.p0, u);
            const float lo = std::max(0.0f, std::min(sa, sb)), hi = std::min(l1, std::max(sa, sb));
            if (hi >= lo)
            {
                const float ss[2] = { lo, hi };
                const int cnt = hi - lo > 1e-4f ? 2 : 1;
                for (int i = 0; i < cnt; ++i)
                {
                    const Vec3 pa = A.p0 + u * ss[i];
                    const float tb = Clampf(Dot(pa - B.p0, v), 0, l2);
                    const Vec3 pb = B.p0 + v * tb;
                    Vec3 dd = pb - pa; const float dist = Length(dd);
                    if (dist > rr + g_margin) continue;
                    Vec3 n;
                    if (dist > 1e-6f) n = dd * (1.0f / dist);
                    else { n = Cross(u, Vec3{ 0, 1, 0 }); if (Length(n) < 1e-3f) n = Cross(u, Vec3{ 1, 0, 0 }); n = Normalize(n); }
                    out.push_back({ pa + n * (A.r - (rr - dist) * 0.5f), n, rr - dist });
                }
                if (!out.empty()) return;
            }
        }
    }
    float s, t; Vec3 ca, cb;
    ClosestSegSeg(A.p0, A.p1, B.p0, B.p1, s, t, ca, cb);
    const Vec3 dd = cb - ca; const float dist = Length(dd);
    if (dist > rr + g_margin) return;
    Vec3 n;
    if (dist > 1e-6f) n = dd * (1.0f / dist);
    else { n = Normalize(Cross(d1, d2)); if (Length(n) < 0.5f) n = { 0, 1, 0 }; }
    out.push_back({ ca + n * (A.r - (rr - dist) * 0.5f), n, rr - dist });
}

// 캡슐(또는 구) A, 상자 B. 법선 A → B
void CapBox(const ShapeW& A, const ShapeW& B, RawList& out)
{
    float ts[3]; int nt = 0;
    ts[nt++] = 0.0f;
    if (A.type == Shape3D::Type::Capsule)
    {
        ts[nt++] = 1.0f;
        float lo = 0, hi = 1;
        for (int i = 0; i < 24; ++i)
        {
            const float m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
            const float f1 = SdBox(A.p0 + (A.p1 - A.p0) * m1, B), f2 = SdBox(A.p0 + (A.p1 - A.p0) * m2, B);
            if (f1 < f2) hi = m2; else lo = m1;
        }
        const float tm = 0.5f * (lo + hi);
        if (tm > 0.03f && tm < 0.97f) ts[nt++] = tm;
    }
    for (int i = 0; i < nt; ++i)
    {
        const Vec3 p = A.p0 + (A.p1 - A.p0) * ts[i];
        Vec3 nbs, pt; float depth;
        if (!SphereBox(p, A.r, B, nbs, depth, pt)) continue;
        out.push_back({ (pt + p - nbs * A.r) * 0.5f, -nbs, depth });
    }
}

void ClipPoly(const Vec3* in, int n, Vec3* outp, int& no, const Vec3& nrm, float off)
{
    no = 0;
    for (int i = 0; i < n; ++i)
    {
        const Vec3& a = in[i]; const Vec3& b = in[(i + 1) % n];
        const float da = Dot(a, nrm) - off, db = Dot(b, nrm) - off;
        if (da <= 0) outp[no++] = a;
        if ((da < 0 && db > 0) || (da > 0 && db < 0))
        {
            const float t = da / (da - db);
            outp[no++] = a + (b - a) * t;
        }
        if (no > 12) break;
    }
}

void BoxBox(const ShapeW& A, const ShapeW& B, RawList& out)
{
    const Vec3 T = B.c - A.c;
    const Vec3 Ax[3] = { A.R.c0, A.R.c1, A.R.c2 };
    const Vec3 Bx[3] = { B.R.c0, B.R.c1, B.R.c2 };
    const float ha[3] = { A.half.x, A.half.y, A.half.z };
    const float hb[3] = { B.half.x, B.half.y, B.half.z };

    float bestFace = 1e30f; int faceIdx = 0; bool faceIsA = true;
    for (int i = 0; i < 3; ++i)
    {
        const float rB = hb[0] * std::fabs(Dot(Ax[i], Bx[0])) + hb[1] * std::fabs(Dot(Ax[i], Bx[1])) + hb[2] * std::fabs(Dot(Ax[i], Bx[2]));
        const float ov = ha[i] + rB - std::fabs(Dot(T, Ax[i]));
        if (ov < -g_margin) return;
        if (ov < bestFace) { bestFace = ov; faceIdx = i; faceIsA = true; }
    }
    for (int j = 0; j < 3; ++j)
    {
        const float rA = ha[0] * std::fabs(Dot(Bx[j], Ax[0])) + ha[1] * std::fabs(Dot(Bx[j], Ax[1])) + ha[2] * std::fabs(Dot(Bx[j], Ax[2]));
        const float ov = hb[j] + rA - std::fabs(Dot(T, Bx[j]));
        if (ov < -g_margin) return;
        if (ov < bestFace - 1e-5f) { bestFace = ov; faceIdx = j; faceIsA = false; }
    }
    float bestEdge = 1e30f; int ei = 0, ej = 0; Vec3 edgeN;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
        {
            Vec3 L = Cross(Ax[i], Bx[j]);
            const float len = Length(L);
            if (len < 1e-4f) continue;
            L = L * (1.0f / len);
            const float rA = ha[0] * std::fabs(Dot(L, Ax[0])) + ha[1] * std::fabs(Dot(L, Ax[1])) + ha[2] * std::fabs(Dot(L, Ax[2]));
            const float rB = hb[0] * std::fabs(Dot(L, Bx[0])) + hb[1] * std::fabs(Dot(L, Bx[1])) + hb[2] * std::fabs(Dot(L, Bx[2]));
            const float ov = rA + rB - std::fabs(Dot(T, L));
            if (ov < -g_margin) return;
            if (ov < bestEdge) { bestEdge = ov; ei = i; ej = j; edgeN = L; }
        }

    if (bestEdge < bestFace - 0.005f)
    {
        Vec3 n = edgeN;
        if (Dot(n, T) < 0) n = -n;
        Vec3 PA = A.c, PB = B.c;
        for (int k = 0; k < 3; ++k)
        {
            if (k != ei) PA += Ax[k] * (ha[k] * (Dot(n, Ax[k]) >= 0 ? 1.0f : -1.0f));
            if (k != ej) PB += Bx[k] * (hb[k] * (Dot(n, Bx[k]) >= 0 ? -1.0f : 1.0f));
        }
        const Vec3 w0 = PA - PB;
        const float b = Dot(Ax[ei], Bx[ej]), c = Dot(Ax[ei], w0), f = Dot(Bx[ej], w0);
        const float denom = 1.0f - b * b;
        float s = (b * f - c) / denom, t = (f - b * c) / denom;
        s = Clampf(s, -ha[ei], ha[ei]); t = Clampf(t, -hb[ej], hb[ej]);
        out.push_back({ (PA + Ax[ei] * s + PB + Bx[ej] * t) * 0.5f, n, bestEdge });
        return;
    }

    // 면 접촉: 기준 면 상자 ref, 입사 상자 inc
    Vec3 n = faceIsA ? Ax[faceIdx] : Bx[faceIdx];
    if (Dot(n, T) < 0) n = -n; // A → B
    const ShapeW& ref = faceIsA ? A : B;
    const ShapeW& inc = faceIsA ? B : A;
    const Vec3* refAx = faceIsA ? Ax : Bx;
    const Vec3* incAx = faceIsA ? Bx : Ax;
    const float* refH = faceIsA ? ha : hb;
    const float* incH = faceIsA ? hb : ha;
    const Vec3 refN = faceIsA ? n : -n; // 기준 상자 바깥 방향
    // 입사 면: 법선이 refN 과 가장 반대인 면
    int ij = 0; float bd = -1;
    for (int j = 0; j < 3; ++j)
    {
        const float d = std::fabs(Dot(incAx[j], refN));
        if (d > bd) { bd = d; ij = j; }
    }
    const float sgn = Dot(incAx[ij], refN) > 0 ? -1.0f : 1.0f; // 입사 면 바깥 법선 = sgn*axis
    const int k1 = (ij + 1) % 3, k2 = (ij + 2) % 3;
    const Vec3 fc = inc.c + incAx[ij] * (sgn * incH[ij]);
    const Vec3 e1 = incAx[k1] * incH[k1], e2 = incAx[k2] * incH[k2];
    Vec3 poly[16] = { fc + e1 + e2, fc - e1 + e2, fc - e1 - e2, fc + e1 - e2 };
    Vec3 tmp[16];
    int np = 4;
    for (int k = 0; k < 3 && np > 0; ++k)
    {
        if (k == faceIdx) continue;
        for (int sg = -1; sg <= 1; sg += 2)
        {
            const Vec3 nrm = refAx[k] * static_cast<float>(sg);
            const float off = Dot(ref.c, nrm) + refH[k];
            int no;
            ClipPoly(poly, np, tmp, no, nrm, off);
            for (int i = 0; i < no; ++i) poly[i] = tmp[i];
            np = no;
            if (np == 0) break;
        }
    }
    struct Pt { Vec3 p; float depth; };
    Pt pts[16]; int npt = 0;
    const float refOff = Dot(ref.c, refN) + refH[faceIdx];
    for (int i = 0; i < np; ++i)
    {
        const float dist = Dot(poly[i], refN) - refOff;
        if (-dist < -g_margin) continue;
        pts[npt++] = { poly[i] - refN * (dist * 0.5f), -dist };
    }
    if (npt == 0) return;
    int sel[4]; int ns = 0;
    if (npt <= 4) { for (int i = 0; i < npt; ++i) sel[ns++] = i; }
    else
    {
        int i0 = 0;
        for (int i = 1; i < npt; ++i) if (pts[i].depth > pts[i0].depth) i0 = i;
        int i1 = -1; float bd1 = -1;
        for (int i = 0; i < npt; ++i) { if (i == i0) continue; const float d = Dot(pts[i].p - pts[i0].p, pts[i].p - pts[i0].p); if (d > bd1) { bd1 = d; i1 = i; } }
        const Vec3 ln = pts[i1].p - pts[i0].p;
        int i2 = -1, i3 = -1; float mx = 0, mn = 0;
        for (int i = 0; i < npt; ++i)
        {
            if (i == i0 || i == i1) continue;
            const float a = Dot(Cross(ln, pts[i].p - pts[i0].p), refN);
            if (a > mx) { mx = a; i2 = i; }
            if (a < mn) { mn = a; i3 = i; }
        }
        sel[ns++] = i0; sel[ns++] = i1;
        if (i2 >= 0) sel[ns++] = i2;
        if (i3 >= 0) sel[ns++] = i3;
    }
    for (int i = 0; i < ns; ++i) out.push_back({ pts[sel[i]].p, n, pts[sel[i]].depth });
}

void Collide(const ShapeW& A, const ShapeW& B, RawList& out)
{
    const bool ac = !IsBox(A), bc = !IsBox(B);
    if (ac && bc) CapCap(A, B, out);
    else if (ac) CapBox(A, B, out);
    else if (bc)
    {
        const size_t s0 = out.size();
        CapBox(B, A, out);
        for (size_t i = s0; i < out.size(); ++i) out[i].n = -out[i].n;
    }
    else BoxBox(A, B, out);
}

// 정적 삼각형 vs 캡슐/구. 법선 = 형상 → 삼각형
bool CapTri(const ShapeW& s, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& N, Raw& out)
{
    const Vec3 p0 = s.p0, p1 = s.p1;
    const float sd0 = Dot(p0 - a, N), sd1 = Dot(p1 - a, N);
    if (sd0 * sd1 < 0)
    {
        const Vec3 x = p0 + (p1 - p0) * (sd0 / (sd0 - sd1));
        if (PointInTri(x, a, b, c, N, 1e-6f))
        {
            const float sign = std::fabs(sd0) >= std::fabs(sd1) ? (sd0 >= 0 ? 1.0f : -1.0f) : (sd1 >= 0 ? 1.0f : -1.0f);
            const float m = std::min(sd0 * sign, sd1 * sign);
            out.n = -(N * sign); out.depth = s.r - m; out.p = x;
            return true;
        }
    }
    float best = 1e30f; Vec3 bs, bt;
    auto consider = [&](const Vec3& ps, const Vec3& pt)
    {
        const Vec3 d = ps - pt; const float d2 = Dot(d, d);
        if (d2 < best) { best = d2; bs = ps; bt = pt; }
    };
    consider(p0, ClosestPtTri(p0, a, b, c));
    if (s.type == Shape3D::Type::Capsule)
    {
        consider(p1, ClosestPtTri(p1, a, b, c));
        const Vec3* tv[3] = { &a, &b, &c };
        for (int i = 0; i < 3; ++i)
        {
            float ss, tt; Vec3 c1, c2;
            ClosestSegSeg(p0, p1, *tv[i], *tv[(i + 1) % 3], ss, tt, c1, c2);
            consider(c1, c2);
        }
    }
    const float dist = std::sqrt(best);
    if (dist > s.r + g_margin) return false;
    Vec3 nts; // 삼각형 → 형상
    if (dist > 1e-6f) nts = (bs - bt) * (1.0f / dist);
    else nts = Dot(s.c - a, N) >= 0 ? N : -N;
    out.n = -nts; out.depth = s.r - dist;
    out.p = (bt + bs - nts * s.r) * 0.5f;
    return true;
}

// 정적 삼각형 vs 상자. 법선 = 상자 → 삼각형
void BoxTri(const ShapeW& bx, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& N, RawList& out)
{
    const float sign = Dot(bx.c - a, N) >= 0 ? 1.0f : -1.0f;
    const Vec3 Nc = N * sign;
    const float maxDepth = std::min(bx.half.x, std::min(bx.half.y, bx.half.z)) + 0.02f;
    const Vec3 ax[3] = { bx.R.c0 * bx.half.x, bx.R.c1 * bx.half.y, bx.R.c2 * bx.half.z };
    Vec3 verts[8];
    for (int i = 0; i < 8; ++i)
        verts[i] = bx.c + ax[0] * ((i & 1) ? 1.0f : -1.0f) + ax[1] * ((i & 2) ? 1.0f : -1.0f) + ax[2] * ((i & 4) ? 1.0f : -1.0f);
    auto tryPoint = [&](const Vec3& p)
    {
        const float sd = Dot(p - a, Nc);
        const float depth = -sd;
        if (depth < -g_margin || depth > maxDepth) return;
        const Vec3 pp = p - Nc * sd;
        if (!PointInTri(pp, a, b, c, N, 1e-3f)) return;
        out.push_back({ pp + Nc * (depth * 0.5f), -Nc, depth });
    };
    for (int i = 0; i < 8; ++i) tryPoint(verts[i]);
    for (int i = 0; i < 8; ++i)
        for (int k = 0; k < 3; ++k)
            if (!(i & (1 << k))) tryPoint((verts[i] + verts[i | (1 << k)]) * 0.5f);
    // 삼각형 꼭짓점이 상자 안쪽·가까이에 있으면
    const Vec3* tv[3] = { &a, &b, &c };
    for (int i = 0; i < 3; ++i)
    {
        Vec3 nbs, pt; float depth;
        if (SphereBox(*tv[i], 0.0f, bx, nbs, depth, pt) && depth > -g_margin && depth < maxDepth) out.push_back({ pt, nbs, depth });
    }
}

// ---- 정적 메시 (균일 격자) ----
struct StaticMesh
{
    std::vector<Vec3> v;
    std::vector<uint32_t> idx;
    std::vector<Vec3> tn;          // 삼각형 법선 (퇴화는 0 벡터)
    Vec3 gmn, gmx;
    float cell = 1;
    int nx = 1, ny = 1, nz = 1;
    std::vector<uint32_t> cellStart, items, stamp;
    uint32_t stampCounter = 0;
    uint32_t TriCount() const { return static_cast<uint32_t>(idx.size() / 3); }
    bool Empty() const { return idx.empty(); }

    void Clear() { v.clear(); idx.clear(); tn.clear(); cellStart.clear(); items.clear(); stamp.clear(); }

    void Build(const std::vector<Vec3>& verts, const std::vector<uint32_t>& indices)
    {
        Clear();
        v = verts;
        for (size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            if (indices[i] >= v.size() || indices[i + 1] >= v.size() || indices[i + 2] >= v.size()) continue;
            idx.push_back(indices[i]); idx.push_back(indices[i + 1]); idx.push_back(indices[i + 2]);
        }
        const uint32_t nt = TriCount();
        if (nt == 0) return;
        gmn = gmx = v[idx[0]];
        float edgeSum = 0;
        tn.resize(nt);
        for (uint32_t t = 0; t < nt; ++t)
        {
            const Vec3& a = v[idx[t * 3]]; const Vec3& b = v[idx[t * 3 + 1]]; const Vec3& c = v[idx[t * 3 + 2]];
            for (const Vec3* p : { &a, &b, &c })
            {
                gmn = { std::min(gmn.x, p->x), std::min(gmn.y, p->y), std::min(gmn.z, p->z) };
                gmx = { std::max(gmx.x, p->x), std::max(gmx.y, p->y), std::max(gmx.z, p->z) };
            }
            tn[t] = Normalize(Cross(b - a, c - a));
            edgeSum += Length(b - a) + Length(c - b) + Length(a - c);
        }
        const Vec3 ext = gmx - gmn;
        const float maxExt = std::max(ext.x, std::max(ext.y, ext.z));
        cell = std::max(std::max(edgeSum / (3.0f * static_cast<float>(nt)) * 2.0f, maxExt / 64.0f), 0.02f);
        for (;;)
        {
            nx = static_cast<int>(ext.x / cell) + 1; ny = static_cast<int>(ext.y / cell) + 1; nz = static_cast<int>(ext.z / cell) + 1;
            if (static_cast<long long>(nx) * ny * nz <= (1 << 20)) break;
            cell *= 1.5f;
        }
        const size_t nc = static_cast<size_t>(nx) * static_cast<size_t>(ny) * static_cast<size_t>(nz);
        cellStart.assign(nc + 1, 0);
        for (int pass = 0; pass < 2; ++pass)
        {
            std::vector<uint32_t> fill;
            if (pass == 1)
            {
                for (size_t i = 0; i < nc; ++i) cellStart[i + 1] += cellStart[i];
                items.assign(cellStart[nc], 0);
                fill.assign(cellStart.begin(), cellStart.end() - 1);
            }
            for (uint32_t t = 0; t < nt; ++t)
            {
                if (!(Length(tn[t]) > 0.5f)) continue;
                const Vec3& a = v[idx[t * 3]]; const Vec3& b = v[idx[t * 3 + 1]]; const Vec3& c = v[idx[t * 3 + 2]];
                const Vec3 mn{ std::min(a.x, std::min(b.x, c.x)), std::min(a.y, std::min(b.y, c.y)), std::min(a.z, std::min(b.z, c.z)) };
                const Vec3 mx{ std::max(a.x, std::max(b.x, c.x)), std::max(a.y, std::max(b.y, c.y)), std::max(a.z, std::max(b.z, c.z)) };
                int lo[3], hi[3];
                CellRange(mn, mx, lo, hi);
                for (int z = lo[2]; z <= hi[2]; ++z)
                    for (int y = lo[1]; y <= hi[1]; ++y)
                        for (int x = lo[0]; x <= hi[0]; ++x)
                        {
                            const size_t ci = (static_cast<size_t>(z) * static_cast<size_t>(ny) + static_cast<size_t>(y)) * static_cast<size_t>(nx) + static_cast<size_t>(x);
                            if (pass == 0) cellStart[ci + 1]++;
                            else items[fill[ci]++] = t;
                        }
            }
        }
        stamp.assign(nt, 0); stampCounter = 0;
    }
    void CellRange(const Vec3& mn, const Vec3& mx, int* lo, int* hi) const
    {
        const int dims[3] = { nx, ny, nz };
        for (int k = 0; k < 3; ++k)
        {
            lo[k] = std::max(0, std::min(dims[k] - 1, static_cast<int>(std::floor((mn[k] - gmn[k]) / cell))));
            hi[k] = std::max(0, std::min(dims[k] - 1, static_cast<int>(std::floor((mx[k] - gmn[k]) / cell))));
        }
    }
    void Query(const Vec3& mn, const Vec3& mx, std::vector<uint32_t>& out)
    {
        out.clear();
        if (Empty() || !Overlap(mn, mx, gmn, gmx, 0.0f)) return;
        int lo[3], hi[3];
        CellRange(mn, mx, lo, hi);
        ++stampCounter;
        if (stampCounter == 0) { std::fill(stamp.begin(), stamp.end(), 0u); stampCounter = 1; }
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int x = lo[0]; x <= hi[0]; ++x)
                {
                    const size_t ci = (static_cast<size_t>(z) * static_cast<size_t>(ny) + static_cast<size_t>(y)) * static_cast<size_t>(nx) + static_cast<size_t>(x);
                    for (uint32_t i = cellStart[ci]; i < cellStart[ci + 1]; ++i)
                    {
                        const uint32_t t = items[i];
                        if (stamp[t] == stampCounter) continue;
                        stamp[t] = stampCounter;
                        out.push_back(t);
                    }
                }
        std::sort(out.begin(), out.end()); // 결정론
    }
};

struct StaticBoxW { ShapeW sw; Vec3 mn, mx; };

// ---- 광선 ----
bool RaySphere(const Vec3& o, const Vec3& d, const Vec3& c, float r, float maxT, float& t)
{
    const Vec3 m = o - c;
    const float b = Dot(m, d), cc = Dot(m, m) - r * r;
    if (cc <= 0) { t = 0; return true; }
    if (b > 0) return false;
    const float disc = b * b - cc;
    if (disc < 0) return false;
    t = -b - std::sqrt(disc);
    return t <= maxT;
}
bool RayBoxLocal(const Vec3& o, const Vec3& d, const Vec3& h, float maxT, float& tOut)
{
    float t0 = 0, t1 = maxT;
    for (int i = 0; i < 3; ++i)
    {
        if (std::fabs(d[i]) < 1e-9f) { if (o[i] < -h[i] || o[i] > h[i]) return false; continue; }
        float a = (-h[i] - o[i]) / d[i], b = (h[i] - o[i]) / d[i];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a); t1 = std::min(t1, b);
        if (t0 > t1) return false;
    }
    tOut = t0;
    return true;
}
bool RayCapsuleLocal(const Vec3& o, const Vec3& d, float r, float hh, float maxT, float& tOut)
{
    float best = 1e30f; bool hit = false;
    float t;
    for (int e = -1; e <= 1; e += 2)
        if (RaySphere(o, d, { 0, hh * static_cast<float>(e), 0 }, r, maxT, t) && t < best) { best = t; hit = true; }
    const float a = d.x * d.x + d.z * d.z;
    if (a > 1e-12f)
    {
        const float b = o.x * d.x + o.z * d.z, c = o.x * o.x + o.z * o.z - r * r;
        const float disc = b * b - a * c;
        if (disc >= 0)
        {
            t = (-b - std::sqrt(disc)) / a;
            if (t >= 0 && t <= maxT && std::fabs(o.y + d.y * t) <= hh && t < best) { best = t; hit = true; }
        }
    }
    if (hit) tOut = best;
    return hit;
}

struct Con
{
    int a = -1, b = -1;             // 몸 슬롯 (b == -1: 정적)
    uint32_t sa = 0, sb = 0;        // 형상 식별
    Vec3 p, n;
    float depth = 0, fric = 0, rest = 0;
    Vec3 ra, rb, t1, t2;
    float mn = 0, mt1 = 0, mt2 = 0;
    float pn = 0, pt1 = 0, pt2 = 0, pp = 0;
    float vTarget = 0;
};

struct Slot
{
    bool alive = false;
    Body3D b;
    // 질량·형상
    float invM = 0;
    Vec3 com;
    Mat3 invIb = Zero3();
    std::vector<ShapeL> sl;
    std::vector<ShapeW> sw;
    // 수면·변경 감지
    float sleepT = 0;
    Vec3 lastPos; Quat lastRot;
    Vec3 sleepAmb;
    bool touching = false;
    // 유체: 마지막 ApplyFluid 의 유체 가속도(선·각)와 잠들 때의 값 — 잠든 몸은 이 값이 바뀔 때만 깨운다 (바닥 지지가 중력·부력을 상쇄하므로)
    Vec3 lastFluidAcc, lastFluidAlpha, sleepFluidAcc, sleepFluidAlpha;
    // 작업 상태 (Step 중)
    Vec3 c; Quat q; Vec3 v, w, vp, wp;
    Mat3 R, invIw = Zero3();
    float effInvM = 0;
    Mat3 effInvIw = Zero3();
    Vec3 mn, mx;
    int fluidId = -1;
    bool Dyn() const { return !b.isStatic && invM > 0; }
};

struct FrameState
{
    Vec3 pos, lin, ang, aLin, alpha;
    Quat rot;
    bool have = false;
    float accum = 0;
};

} // namespace

struct Physics3D::Impl
{
    std::vector<Slot> slots;
    std::vector<StaticBoxW> sboxes;
    StaticMesh mesh;
    bool hasContainer = false;
    Vec3 cHalf;
    FrameState fr;

    // 작업용
    std::vector<int> ids;
    std::vector<Con> cons, prev;
    std::vector<size_t> prevOrder;
    RawList raws;
    std::vector<uint32_t> triQuery;
    Slot dummy;
    Vec3 gLocal, wLoc, aLoc, aLinLoc; // 로컬 프레임 값
    bool hasSleepers = false;

    // 유체 연동
    Fluid* lastFluid = nullptr;
    std::vector<int> pendingFluidRemove;

    Slot& S(int i) { return i < 0 ? dummy : slots[static_cast<size_t>(i)]; }

    bool Valid(int id) const { return id >= 0 && static_cast<size_t>(id) < slots.size() && slots[static_cast<size_t>(id)].alive; }

    void WakeAll()
    {
        for (Slot& s : slots) if (s.alive && s.b.sleeping) { s.b.sleeping = false; s.sleepT = 0; }
    }

    void RefreshMass(Slot& s)
    {
        const MassProps mp = ComputeMass(s.b);
        s.b.mass = mp.mass;
        s.com = mp.com;
        s.invIb = mp.invIbody;
        s.invM = (!s.b.isStatic && mp.mass > 1e-9f) ? 1.0f / mp.mass : 0.0f;
        if (s.invM == 0) s.invIb = Zero3();
        const size_t n = static_cast<size_t>(std::min<int>(static_cast<int>(s.b.shapes.size()), kMaxShapes));
        s.sl.resize(n); s.sw.resize(n);
        for (size_t i = 0; i < n; ++i)
        {
            const Shape3D& sh = s.b.shapes[i];
            ShapeL& l = s.sl[i];
            l.type = sh.type; l.c = sh.center - s.com; l.R = ToMat3(QNorm(sh.rot)); l.half = sh.halfExtents; l.r = sh.radius; l.hh = sh.halfHeight;
        }
    }

    void UpdateShapes(Slot& s)
    {
        s.R = ToMat3(s.q);
        s.invIw = s.R * s.invIb * Transpose(s.R);
        bool first = true;
        for (size_t i = 0; i < s.sw.size(); ++i)
        {
            MakeShapeW(s.sl[i], s.c, s.R, s.sw[i]);
            Vec3 mn, mx;
            ShapeBounds(s.sw[i], mn, mx);
            if (first) { s.mn = mn; s.mx = mx; first = false; }
            else
            {
                s.mn = { std::min(s.mn.x, mn.x), std::min(s.mn.y, mn.y), std::min(s.mn.z, mn.z) };
                s.mx = { std::max(s.mx.x, mx.x), std::max(s.mx.y, mx.y), std::max(s.mx.z, mx.z) };
            }
        }
        if (first) { s.mn = s.mx = s.c; }
    }

    // 프레임 관성력 (중력 제외): 컨테이너 로컬 가속도
    Vec3 Fict(const Vec3& c, const Vec3& v) const
    {
        return -aLinLoc - Cross(aLoc, c) - Cross(wLoc, Cross(wLoc, c)) - Cross(wLoc, v) * 2.0f;
    }

    void SetupFrame(const Vec3& gravity)
    {
        const Quat inv = QConj(fr.rot);
        gLocal = QRot(inv, gravity);
        wLoc = QRot(inv, fr.ang);
        aLoc = QRot(inv, fr.alpha);
        aLinLoc = QRot(inv, fr.aLin);
    }

    // ---- Step ----
    void Run(float dt, const Vec3& gravity, std::vector<ContactInfo>& outContacts)
    {
        if (!(dt > 0)) return;
        fr.accum += dt;
        int n = static_cast<int>(std::ceil(dt / kMaxSubDt - 1e-4f));
        n = std::max(1, std::min(n, kMaxSubsteps));
        const float h = dt / static_cast<float>(n);
        SetupFrame(gravity);

        ids.clear();
        for (size_t i = 0; i < slots.size(); ++i)
        {
            Slot& s = slots[i];
            if (!s.alive) continue;
            ids.push_back(static_cast<int>(i));
            RefreshMass(s);
            Body3D& b = s.b;
            if (b.sleeping && (!(b.pos == s.lastPos) || b.rot.x != s.lastRot.x || b.rot.y != s.lastRot.y || b.rot.z != s.lastRot.z || b.rot.w != s.lastRot.w
                               || Dot(b.linVel, b.linVel) > 0 || Dot(b.angVel, b.angVel) > 0))
            {
                b.sleeping = false; s.sleepT = 0;
            }
            b.rot = QNorm(b.rot);
            s.q = b.rot;
            s.R = ToMat3(s.q);
            s.c = b.pos + s.R * s.com;
            s.v = b.linVel; s.w = b.angVel;
            if (!Finite(s.c) || !Finite(s.v) || !Finite(s.w)) { s.v = s.w = Vec3{ 0, 0, 0 }; if (!Finite(s.c)) s.c = Vec3{ 0, 0, 0 }; }
            s.touching = false;
            UpdateShapes(s);
        }
        for (int step = 0; step < n; ++step) Sub(h);

        for (int id : ids)
        {
            Slot& s = slots[static_cast<size_t>(id)];
            Body3D& b = s.b;
            if (b.isStatic) continue;
            b.rot = s.q;
            b.pos = s.c - ToMat3(s.q) * s.com;
            b.linVel = s.v; b.angVel = s.w;
            s.lastPos = b.pos; s.lastRot = b.rot;
        }

        outContacts.clear();
        for (const Con& k : cons)
        {
            if (k.depth < 0) continue;
            ContactInfo ci; ci.a = k.a; ci.b = k.b; ci.point = k.p; ci.normal = k.n; ci.depth = k.depth;
            outContacts.push_back(ci);
        }
    }

    void Sub(float h)
    {
        // 1. 외력
        for (int id : ids)
        {
            Slot& s = slots[static_cast<size_t>(id)];
            s.vp = s.wp = Vec3{ 0, 0, 0 };
            if (!s.Dyn()) { s.effInvM = 0; s.effInvIw = Zero3(); continue; }
            if (s.b.sleeping)
            {
                const Vec3 amb = gLocal + Fict(s.c, Vec3{ 0, 0, 0 });
                const Vec3 df = amb - s.sleepAmb;
                if (Dot(df, df) > 0.25f) { s.b.sleeping = false; s.sleepT = 0; }
            }
            if (s.b.sleeping) { s.effInvM = 0; s.effInvIw = Zero3(); continue; }
            Vec3 a = Fict(s.c, s.v);
            if (!s.b.anchored) a += gLocal;
            Vec3 alpha{ 0, 0, 0 };
            if (s.b.anchored)
            {
                const Vec3 pa = s.c + s.R * (s.b.anchorPoint - s.com);
                const Vec3 va = s.v + Cross(s.w, pa - s.c);
                a += (s.b.anchorRoot - pa) * s.b.anchorStiffness - va * s.b.anchorDamping;
                const Vec3 e = QToRotVec(QMul(s.q, QConj(QNorm(s.b.rotRest))));
                alpha = e * (-s.b.anchorAngularStiffness) - s.w * s.b.anchorDamping;
            }
            s.v += a * h;
            s.w += alpha * h;
            s.v *= 1.0f / (1.0f + std::max(s.b.linearDamping, 0.0f) * h);
            s.w *= 1.0f / (1.0f + std::max(s.b.angularDamping, 0.0f) * h);
            s.effInvM = s.invM; s.effInvIw = s.invIw;
        }
        // 2. 접촉 생성
        Gen(h);
        // 3. 풀기
        Prep(h);
        for (int it = 0; it < kVelIters; ++it)
        {
            if (it & 1) { for (size_t i = cons.size(); i-- > 0;) SolveVel(cons[i]); }
            else { for (size_t i = 0; i < cons.size(); ++i) SolveVel(cons[i]); }
        }
        for (int it = 0; it < kPosIters; ++it)
            for (size_t i = 0; i < cons.size(); ++i) SolvePos(cons[i], h);
        // 4. 적분
        for (int id : ids)
        {
            Slot& s = slots[static_cast<size_t>(id)];
            if (!s.Dyn() || s.b.sleeping) continue;
            s.c += (s.v + s.vp) * h;
            s.q = QIntegrate(s.q, s.w + s.wp, h);
            if (!Finite(s.c) || !Finite(s.v) || !Finite(s.w)) { s.v = s.w = Vec3{ 0, 0, 0 }; s.c = Vec3{ 0, 0, 0 }; s.q = Quat{}; }
            UpdateShapes(s);
            if (hasContainer) ClampToContainer(s);
        }
        // 5. 수면
        for (int id : ids)
        {
            Slot& s = slots[static_cast<size_t>(id)];
            if (!s.Dyn() || s.b.sleeping) continue;
            bool ok = Dot(s.v, s.v) < kSleepLin * kSleepLin && Dot(s.w, s.w) < kSleepAng * kSleepAng;
            if (ok && s.b.anchored)
            {
                const Vec3 pa = s.c + s.R * (s.b.anchorPoint - s.com);
                const Vec3 e = QToRotVec(QMul(s.q, QConj(QNorm(s.b.rotRest))));
                ok = Length(s.b.anchorRoot - pa) < 0.01f && Length(e) < 0.03f;
            }
            const Vec3 amb = gLocal + Fict(s.c, Vec3{ 0, 0, 0 });
            if (ok && !(s.touching || s.b.anchored || Dot(amb, amb) < 0.0025f)) ok = false;
            if (ok) s.sleepT += h; else s.sleepT = 0;
            if (s.sleepT >= kSleepTime)
            {
                s.b.sleeping = true; s.v = s.w = Vec3{ 0, 0, 0 }; s.sleepAmb = amb; s.sleepFluidAcc = s.lastFluidAcc; s.sleepFluidAlpha = s.lastFluidAlpha;
                s.effInvM = 0; s.effInvIw = Zero3();
            }
        }
    }

    void ClampToContainer(Slot& s)
    {
        Vec3 shift{ 0, 0, 0 };
        bool any = false;
        for (int k = 0; k < 3; ++k)
        {
            const float lo = -cHalf[k], hi = cHalf[k];
            if (s.mx[k] - s.mn[k] > hi - lo) continue;
            if (s.mx[k] > hi) { shift[k] = hi - s.mx[k]; if (s.v[k] > 0) s.v[k] = 0; any = true; }
            else if (s.mn[k] < lo) { shift[k] = lo - s.mn[k]; if (s.v[k] < 0) s.v[k] = 0; any = true; }
        }
        if (any) { s.c += shift; UpdateShapes(s); }
    }

    void AddCon(int a, int b, uint32_t sa, uint32_t sb, const Raw& r)
    {
        Con k;
        k.a = a; k.b = b; k.sa = sa; k.sb = sb; k.p = r.p; k.n = r.n; k.depth = r.depth;
        const Body3D& A = slots[static_cast<size_t>(a)].b;
        if (b >= 0)
        {
            const Body3D& B = slots[static_cast<size_t>(b)].b;
            k.fric = std::sqrt(std::max(A.friction, 0.0f) * std::max(B.friction, 0.0f));
            k.rest = std::max(A.restitution, B.restitution);
        }
        else { k.fric = std::max(A.friction, 0.0f); k.rest = A.restitution; }
        cons.push_back(k);
    }

    bool Moving(const Slot& s) const
    {
        return Dot(s.v, s.v) > kWakeLin * kWakeLin || Dot(s.w, s.w) > kWakeAng * kWakeAng;
    }

    // 몸의 투기 거리: 한 하위 스텝에 움직일 거리 이상 (얇은 정적 메시·상자를 한 스텝에 건너뛰지 못하게)
    static float BodyMargin(const Slot& s, float h)
    {
        const Vec3 e = (s.mx - s.mn) * 0.5f;
        const float mv = (Length(s.v) + Length(s.w) * Length(e)) * h;
        return std::min(std::max(kMargin, mv), 0.5f);
    }

    void Gen(float h)
    {
        prev.swap(cons);
        cons.clear();
        for (size_t ii = 0; ii < ids.size(); ++ii)
        {
            const int ia = ids[ii];
            Slot& A = slots[static_cast<size_t>(ia)];
            const bool aAct = A.Dyn() && !A.b.sleeping;
            const float mA = aAct ? BodyMargin(A, h) : kMargin;
            // 정적 충돌체·컨테이너: 깨어 있는 동적 몸만
            if (aAct)
            {
                for (size_t si = 0; si < A.sw.size(); ++si)
                {
                    const ShapeW& sa = A.sw[si];
                    Vec3 smn, smx;
                    ShapeBounds(sa, smn, smx);
                    for (size_t bi = 0; bi < sboxes.size(); ++bi)
                    {
                        if (!Overlap(smn, smx, sboxes[bi].mn, sboxes[bi].mx, mA)) continue;
                        g_margin = mA;
                        raws.clear();
                        Collide(sa, sboxes[bi].sw, raws);
                        for (const Raw& r : raws) { AddCon(ia, -1, static_cast<uint32_t>(si), kStaticBoxBase + static_cast<uint32_t>(bi), r); A.touching = true; }
                    }
                    if (!mesh.Empty())
                    {
                        g_margin = mA;
                        mesh.Query(smn - Vec3{ mA, mA, mA }, smx + Vec3{ mA, mA, mA }, triQuery);
                        for (uint32_t t : triQuery)
                        {
                            const Vec3& a = mesh.v[mesh.idx[t * 3]]; const Vec3& b = mesh.v[mesh.idx[t * 3 + 1]]; const Vec3& c = mesh.v[mesh.idx[t * 3 + 2]];
                            const Vec3& N = mesh.tn[t];
                            if (IsBox(sa))
                            {
                                raws.clear();
                                BoxTri(sa, a, b, c, N, raws);
                                for (const Raw& r : raws) { AddCon(ia, -1, static_cast<uint32_t>(si), kStaticMeshBase + t, r); A.touching = true; }
                            }
                            else
                            {
                                Raw r;
                                if (CapTri(sa, a, b, c, N, r)) { AddCon(ia, -1, static_cast<uint32_t>(si), kStaticMeshBase + t, r); A.touching = true; }
                            }
                        }
                    }
                    if (hasContainer) { g_margin = mA; ContainerContacts(ia, static_cast<uint32_t>(si), sa, A); }
                }
            }
            // 몸끼리
            for (size_t jj = ii + 1; jj < ids.size(); ++jj)
            {
                const int ib = ids[jj];
                Slot& B = slots[static_cast<size_t>(ib)];
                const bool bAct = B.Dyn() && !B.b.sleeping;
                if (!aAct && !bAct) continue;
                if (A.sw.empty() || B.sw.empty()) continue;
                const float mB = bAct ? BodyMargin(B, h) : kMargin;
                const float mAB = std::max(mA, mB);
                if (!Overlap(A.mn, A.mx, B.mn, B.mx, mAB)) continue;
                g_margin = mAB;
                bool any = false;
                const size_t startCon = cons.size();
                for (size_t si = 0; si < A.sw.size(); ++si)
                    for (size_t sj = 0; sj < B.sw.size(); ++sj)
                    {
                        raws.clear();
                        Collide(A.sw[si], B.sw[sj], raws);
                        for (const Raw& r : raws) { AddCon(ia, ib, static_cast<uint32_t>(si), static_cast<uint32_t>(sj), r); any = true; }
                    }
                if (!any) continue;
                if (aAct) A.touching = true;
                if (bAct) B.touching = true;
                // 깨우기: 움직이는 몸이 잠든 몸에 닿으면
                if (aAct && !bAct && B.Dyn() && B.b.sleeping && Moving(A)) Wake(B);
                else if (bAct && !aAct && A.Dyn() && A.b.sleeping && Moving(B)) Wake(A);
                (void)startCon;
            }
        }
        WarmStart();
    }

    void Wake(Slot& s)
    {
        s.b.sleeping = false; s.sleepT = 0;
        s.effInvM = s.invM; s.effInvIw = s.invIw;
    }

    void ContainerContacts(int ia, uint32_t si, const ShapeW& sa, Slot& A)
    {
        Vec3 pts[8]; int np = 0; float r = 0;
        if (sa.type == Shape3D::Type::Box)
        {
            const Vec3 ax[3] = { sa.R.c0 * sa.half.x, sa.R.c1 * sa.half.y, sa.R.c2 * sa.half.z };
            for (int i = 0; i < 8; ++i)
                pts[np++] = sa.c + ax[0] * ((i & 1) ? 1.0f : -1.0f) + ax[1] * ((i & 2) ? 1.0f : -1.0f) + ax[2] * ((i & 4) ? 1.0f : -1.0f);
        }
        else
        {
            r = sa.r; pts[np++] = sa.p0;
            if (sa.type == Shape3D::Type::Capsule) pts[np++] = sa.p1;
        }
        for (int i = 0; i < np; ++i)
            for (int k = 0; k < 3; ++k)
                for (int sg = -1; sg <= 1; sg += 2)
                {
                    const float coord = pts[i][k] * static_cast<float>(sg);
                    const float depth = coord + r - cHalf[k];
                    if (depth < -g_margin) continue;
                    Raw rw;
                    rw.n = { 0, 0, 0 }; rw.n[k] = static_cast<float>(sg);
                    rw.p = pts[i]; rw.p[k] = cHalf[k] * static_cast<float>(sg);
                    rw.depth = depth;
                    AddCon(ia, -1, si, 0xFFFFFF00u + static_cast<uint32_t>(k * 2 + (sg > 0 ? 1 : 0)), rw);
                    A.touching = true;
                }
    }

    static bool KeyLess(const Con& x, const Con& y)
    {
        if (x.a != y.a) return x.a < y.a;
        if (x.b != y.b) return x.b < y.b;
        if (x.sa != y.sa) return x.sa < y.sa;
        return x.sb < y.sb;
    }
    void WarmStart()
    {
        if (prev.empty()) return;
        prevOrder.resize(prev.size());
        for (size_t i = 0; i < prev.size(); ++i) prevOrder[i] = i;
        std::stable_sort(prevOrder.begin(), prevOrder.end(), [&](size_t x, size_t y) { return KeyLess(prev[x], prev[y]); });
        for (Con& k : cons)
        {
            if (k.depth <= 0) continue;
            // 같은 키의 첫 위치
            size_t lo = 0, hi = prevOrder.size();
            while (lo < hi)
            {
                const size_t mid = (lo + hi) / 2;
                if (KeyLess(prev[prevOrder[mid]], k)) lo = mid + 1; else hi = mid;
            }
            float bestD = 0.03f * 0.03f; const Con* best = nullptr;
            for (size_t i = lo; i < prevOrder.size(); ++i)
            {
                const Con& p = prev[prevOrder[i]];
                if (KeyLess(k, p)) break;
                const Vec3 d = p.p - k.p;
                const float d2 = Dot(d, d);
                if (d2 < bestD && Dot(p.n, k.n) > 0.9f) { bestD = d2; best = &p; }
            }
            if (best) { k.pn = best->pn; k.pt1 = best->pt1; k.pt2 = best->pt2; }
        }
    }

    void Prep(float h)
    {
        for (Con& k : cons)
        {
            Slot& A = S(k.a); Slot& B = S(k.b);
            k.ra = k.p - A.c;
            k.rb = k.b >= 0 ? k.p - B.c : Vec3{ 0, 0, 0 };
            Vec3 t1 = std::fabs(k.n.x) > 0.7f ? Cross(k.n, Vec3{ 0, 1, 0 }) : Cross(k.n, Vec3{ 1, 0, 0 });
            k.t1 = Normalize(t1); k.t2 = Cross(k.n, k.t1);
            auto kmass = [&](const Vec3& d)
            {
                const Vec3 rna = Cross(k.ra, d), rnb = Cross(k.rb, d);
                const float kk = A.effInvM + B.effInvM + Dot(Cross(A.effInvIw * rna, k.ra) + Cross(B.effInvIw * rnb, k.rb), d);
                return kk > 1e-12f ? 1.0f / kk : 0.0f;
            };
            k.mn = kmass(k.n); k.mt1 = kmass(k.t1); k.mt2 = kmass(k.t2);
            const Vec3 dv = B.v + Cross(B.w, k.rb) - A.v - Cross(A.w, k.ra);
            const float vn0 = Dot(dv, k.n);
            if (k.depth > 0) k.vTarget = (vn0 < -1.0f) ? -k.rest * vn0 : 0.0f;
            else k.vTarget = k.depth / h;
            k.pp = 0;
            if (k.pn != 0 || k.pt1 != 0 || k.pt2 != 0)
            {
                const Vec3 P = k.n * k.pn + k.t1 * k.pt1 + k.t2 * k.pt2;
                Apply(k, A, B, P);
            }
        }
    }

    static void Apply(const Con& k, Slot& A, Slot& B, const Vec3& P)
    {
        A.v -= P * A.effInvM; A.w -= A.effInvIw * Cross(k.ra, P);
        B.v += P * B.effInvM; B.w += B.effInvIw * Cross(k.rb, P);
    }

    void SolveVel(Con& k)
    {
        Slot& A = S(k.a); Slot& B = S(k.b);
        for (int f = 0; f < 2; ++f)
        {
            const Vec3 dv = B.v + Cross(B.w, k.rb) - A.v - Cross(A.w, k.ra);
            const Vec3& t = f == 0 ? k.t1 : k.t2;
            float& acc = f == 0 ? k.pt1 : k.pt2;
            const float lim = k.fric * k.pn;
            float lam = -Dot(dv, t) * (f == 0 ? k.mt1 : k.mt2);
            const float np = Clampf(acc + lam, -lim, lim);
            lam = np - acc; acc = np;
            if (lam != 0) Apply(k, A, B, t * lam);
        }
        const Vec3 dv = B.v + Cross(B.w, k.rb) - A.v - Cross(A.w, k.ra);
        float lam = (k.vTarget - Dot(dv, k.n)) * k.mn;
        const float np = std::max(k.pn + lam, 0.0f);
        lam = np - k.pn; k.pn = np;
        if (lam != 0) Apply(k, A, B, k.n * lam);
    }

    void SolvePos(Con& k, float h)
    {
        if (k.depth <= kSlop) return;
        Slot& A = S(k.a); Slot& B = S(k.b);
        const Vec3 dv = B.vp + Cross(B.wp, k.rb) - A.vp - Cross(A.wp, k.ra);
        const float bias = std::min(kBeta * (k.depth - kSlop) / h, kMaxCorrVel);
        float lam = (bias - Dot(dv, k.n)) * k.mn;
        const float np = std::max(k.pp + lam, 0.0f);
        lam = np - k.pp; k.pp = np;
        const Vec3 P = k.n * lam;
        A.vp -= P * A.effInvM; A.wp -= A.effInvIw * Cross(k.ra, P);
        B.vp += P * B.effInvM; B.wp += B.effInvIw * Cross(k.rb, P);
    }

    // 몸 로컬 공개 상태 기준 형상 (질의용)
    static void PublicShapeW(const Slot& s, const Shape3D& sh, ShapeW& w)
    {
        const Mat3 R = ToMat3(QNorm(s.b.rot));
        ShapeL l;
        l.type = sh.type; l.c = sh.center; l.R = ToMat3(QNorm(sh.rot)); l.half = sh.halfExtents; l.r = sh.radius; l.hh = sh.halfHeight;
        MakeShapeW(l, s.b.pos, R, w);
    }
};

Physics3D::Physics3D() : m(new Impl) {}
Physics3D::~Physics3D() { delete m; }

void Physics3D::SetFrame(const Vec3& pos, const Quat& rot, const Vec3& linVel, const Vec3& angVel)
{
    FrameState& f = m->fr;
    if (f.have && f.accum > 1e-6f)
    {
        f.aLin = (linVel - f.lin) * (1.0f / f.accum);
        f.alpha = (angVel - f.ang) * (1.0f / f.accum);
        f.accum = 0;
    }
    else if (!f.have) { f.aLin = f.alpha = Vec3{ 0, 0, 0 }; f.accum = 0; }
    f.pos = pos; f.rot = QNorm(rot); f.lin = linVel; f.ang = angVel; f.have = true;
}

int Physics3D::AddBody(const Body3D& b)
{
    size_t id = m->slots.size();
    for (size_t i = 0; i < m->slots.size(); ++i) if (!m->slots[i].alive) { id = i; break; }
    if (id == m->slots.size()) m->slots.emplace_back();
    Slot& s = m->slots[id];
    s = Slot{};
    s.alive = true;
    s.b = b;
    s.b.rot = QNorm(s.b.rot);
    s.b.sleeping = false;
    m->RefreshMass(s);
    s.lastPos = s.b.pos; s.lastRot = s.b.rot;
    return static_cast<int>(id);
}

void Physics3D::RemoveBody(int id)
{
    if (!m->Valid(id)) return;
    Slot& s = m->slots[static_cast<size_t>(id)];
    if (s.fluidId >= 0) m->pendingFluidRemove.push_back(s.fluidId);
    s = Slot{};
    m->WakeAll();
}

namespace { Body3D g_dummyBody; }
Body3D& Physics3D::Get(int id) { return m->Valid(id) ? m->slots[static_cast<size_t>(id)].b : g_dummyBody; }
const Body3D& Physics3D::Get(int id) const { return m->Valid(id) ? m->slots[static_cast<size_t>(id)].b : g_dummyBody; }
bool Physics3D::Valid(int id) const { return m->Valid(id); }
int Physics3D::BodyCount() const
{
    int n = 0;
    for (const Slot& s : m->slots) if (s.alive) ++n;
    return n;
}
int Physics3D::IdAt(int dense) const
{
    int n = 0;
    for (size_t i = 0; i < m->slots.size(); ++i)
        if (m->slots[i].alive) { if (n == dense) return static_cast<int>(i); ++n; }
    return -1;
}

void Physics3D::ClearStatics()
{
    m->sboxes.clear();
    m->mesh.Clear();
    m->WakeAll();
}
void Physics3D::AddStaticBox(const Vec3& center, const Vec3& half, const Quat& rot)
{
    StaticBoxW sb;
    ShapeL l; l.type = Shape3D::Type::Box; l.c = { 0, 0, 0 }; l.R = Mat3{}; l.half = half; l.r = 0; l.hh = 0;
    MakeShapeW(l, center, ToMat3(QNorm(rot)), sb.sw);
    ShapeBounds(sb.sw, sb.mn, sb.mx);
    m->sboxes.push_back(sb);
    m->WakeAll();
}
void Physics3D::SetStaticMesh(const std::vector<Vec3>& verts, const std::vector<uint32_t>& indices)
{
    m->mesh.Build(verts, indices);
    m->WakeAll();
}
void Physics3D::SetContainerHalf(const Vec3& half)
{
    m->hasContainer = half.x > 0 && half.y > 0 && half.z > 0;
    m->cHalf = half;
    m->WakeAll();
}

void Physics3D::Step(float dt)
{
    m->Run(dt, m_gravity, m_contacts);
}

float Physics3D::TotalKineticEnergy() const
{
    float e = 0;
    for (const Slot& s : m->slots)
    {
        if (!s.alive || !s.Dyn()) continue;
        const Mat3 R = ToMat3(QNorm(s.b.rot));
        const Vec3 wb = MulT(R, s.b.angVel);
        // I = inverse(invIb) — 대각 근사 대신 정확히
        const Mat3 I = Inverse3(s.invIb);
        e += 0.5f * s.b.mass * Dot(s.b.linVel, s.b.linVel) + 0.5f * Dot(wb, I * wb);
    }
    return e;
}

bool Physics3D::Raycast(const Vec3& origin, const Vec3& dir, float maxDist, int& bodyId, float& dist) const
{
    const Vec3 d = Normalize(dir);
    if (Dot(d, d) < 0.5f) return false;
    float best = maxDist; int bestId = -1;
    for (size_t i = 0; i < m->slots.size(); ++i)
    {
        const Slot& s = m->slots[i];
        if (!s.alive) continue;
        for (const Shape3D& sh : s.b.shapes)
        {
            ShapeW w;
            Impl::PublicShapeW(s, sh, w);
            float t = 0; bool hit = false;
            if (w.type == Shape3D::Type::Sphere) hit = RaySphere(origin, d, w.c, w.r, best, t);
            else
            {
                const Vec3 o = MulT(w.R, origin - w.c), dl = MulT(w.R, d);
                if (w.type == Shape3D::Type::Box) hit = RayBoxLocal(o, dl, w.half, best, t);
                else hit = RayCapsuleLocal(o, dl, w.r, w.hh, best, t);
            }
            if (hit && t <= best) { best = t; bestId = static_cast<int>(i); }
        }
    }
    if (bestId < 0) return false;
    bodyId = bestId; dist = best;
    return true;
}

void Physics3D::PrepareFluid(Fluid& fluid)
{
    Impl& I = *m;
    if (I.lastFluid && I.lastFluid != &fluid)
    {
        // 다른 유체로 바뀜: 이전 등록은 버린다 (이전 유체가 이미 없을 수 있어 호출하지 않음)
        for (Slot& s : I.slots) s.fluidId = -1;
        I.pendingFluidRemove.clear();
    }
    I.lastFluid = &fluid;
    for (int fid : I.pendingFluidRemove) fluid.RemoveBody(fid);
    I.pendingFluidRemove.clear();
    for (Slot& s : I.slots)
    {
        if (!s.alive) continue;
        if (s.b.shapes.empty())
        {
            if (s.fluidId >= 0) { fluid.RemoveBody(s.fluidId); s.fluidId = -1; }
            continue;
        }
        if (s.fluidId < 0) s.fluidId = fluid.AddBody();
        const Quat fq = I.fr.rot;
        const Mat3 R = ToMat3(QNorm(s.b.rot));
        const Vec3 rOrigin = R * s.com; // 원점 → COM
        const Vec3 vOrigin = s.b.linVel + Cross(s.b.angVel, -rOrigin);
        FluidBodyInput in;
        in.pos = I.fr.pos + QRot(fq, s.b.pos);
        in.rot = QMul(fq, s.b.rot);
        in.linVel = I.fr.lin + QRot(fq, vOrigin) + Cross(I.fr.ang, QRot(fq, s.b.pos));
        in.angVel = I.fr.ang + QRot(fq, s.b.angVel);
        // 정적 몸: 컨테이너와 같이만 움직이고(속도 0) 물은 밀어내지만 부력·항력은 계산하지 않는다
        if (s.b.isStatic)
        {
            in.linVel = I.fr.lin + Cross(I.fr.ang, QRot(fq, s.b.pos));
            in.angVel = I.fr.ang;
            in.needOutput = false;
        }
        const size_t n = static_cast<size_t>(std::min<int>(static_cast<int>(s.b.shapes.size()), kMaxShapes));
        in.shapes.assign(s.b.shapes.begin(), s.b.shapes.begin() + static_cast<std::ptrdiff_t>(n));
        in.density = s.b.density;
        fluid.SetBody(s.fluidId, in);
    }
}

void Physics3D::ApplyFluid(Fluid& fluid, float dt)
{
    Impl& I = *m;
    I.SetupFrame(m_gravity);
    const Quat inv = QConj(I.fr.rot);
    // 물의 관성계 가속도 a_물 (압력 기울기 ρV·a_물 과 부가 질량에 쓴다) = 수조 점의 강체 가속도(−Fict, 속도 항 제외)를
    // 병진(aLin)과 회전(α×r + ω×(ω×r))으로 나눠, 병진은 그대로(닫힌 수조의 물은 벽에 밀려 같이 가속한다), 회전은 중력 방향 성분은 그대로·
    // 그에 수직인 성분만 WaterFollow 배를 쓴다 (SetWaterFollow). 바닥과 수면 사이에 중력으로 눌린 물 기둥은 수직으로는 수조를 따라가고,
    // 따라가지 않는 것은 단면 안을 도는 수평 순환뿐이다 (수직까지 줄이면 수면 근처 뜨는 몸이 회전의 원심력에 수면 밖으로 밀려났다).
    // 기본 1 이면 예전과 같이 «물이 수조와 같이 강체 운동» 한다
    const float follow = m_waterFollow;
    const float gl = Length(I.gLocal);
    const Vec3 gd = gl > 1e-6f ? I.gLocal * (1.0f / gl) : Vec3{ 0, 0, 0 };
    for (Slot& s : I.slots)
    {
        if (!s.alive || s.fluidId < 0 || s.b.isStatic || !s.Dyn()) continue;
        const FluidBodyOutput& o = fluid.GetBodyOutput(s.fluidId);
        s.b.submergedFraction = o.submergedFraction;
        const Mat3 R = ToMat3(QNorm(s.b.rot));
        const Vec3 comPos = s.b.pos + R * s.com;
        const Vec3 rigid = I.Fict(comPos, Vec3{ 0, 0, 0 }) * -1.0f; // 수조 점의 가속도 (컨테이너 로컬 축) = aLin + α×r + ω×(ω×r)
        const Vec3 rotAcc = rigid - I.aLinLoc;
        const Vec3 rotVert = gd * Dot(rotAcc, gd);
        const Vec3 aWater = I.aLinLoc + rotVert + (rotAcc - rotVert) * follow;
        const float bs = std::max(s.b.buoyancyScale, 0.0f);
        Vec3 F, tq;
        if (s.b.anchored)
        {
            // 앵커 몸은 중력을 받지 않으므로(스프링이 지탱) 중력과 짝인 부력은 주지 않는다 — 항력(선·각)만
            F = QRot(inv, o.drag);
            tq = QRot(inv, o.dragTorque);
        }
        else
        {
            F = QRot(inv, o.drag + o.buoyancy * bs);
            tq = QRot(inv, o.dragTorque + o.buoyancyTorque * bs);
            // 물이 가속하면 잠긴 부피만큼의 물을 가속하는 압력 기울기가 몸도 같이 민다 (Froude–Krylov: +ρ·V_wet·a_물). 정수압 부분(−ρVg)은 부력에 있다
            F += aWater * (o.fluidDensity * o.submergedVolume * bs);
        }
        const Vec3 r = -(R * s.com); // COM → 원점
        const Vec3 tc = tq + Cross(r, F);
        const Mat3 invIw = R * s.invIb * Transpose(R);
        const Vec3 fa = F * s.invM;       // 유체가 주는 가속도
        const Vec3 fal = invIw * tc;      // 유체가 주는 각가속도
        if (s.b.sleeping)
        {
            // 잠든 몸은 바닥 지지가 중력·부력을 상쇄하고 있다: 잠들 때의 유체 가속도에서 달라졌을 때만 깨운다
            if (Length(fa - s.sleepFluidAcc) > 0.3f || Length((fal - s.sleepFluidAlpha) * dt) > 0.05f) { s.b.sleeping = false; s.sleepT = 0; }
            else continue;
        }
        s.lastFluidAcc = fa;
        s.lastFluidAlpha = fal;
        Vec3 dv = fa * dt;
        const Vec3 dw = fal * dt;
        if (!s.b.anchored && o.addedMass > 0 && s.b.mass > 1e-9f)
        {
            // 부가 질량: 잠긴 몸은 주변 물을 같이 끌어 «물에 대한» 가속도가 m/(m+ma) 배가 된다 → (중력+유체력) 가속도와 물 가속도(관성계)의 차이의 κ 배를 뺀다
            // (관성력은 몸과 물에 똑같이 보이므로 차이에서 빠진다)
            const float ma = o.addedMass * bs;
            const float kappa = ma / (s.b.mass + ma);
            const Vec3 net = I.gLocal + fa - aWater;
            dv -= net * (kappa * dt);
        }
        s.b.linVel += dv;
        s.b.angVel += dw;
    }
}

} // namespace ce
