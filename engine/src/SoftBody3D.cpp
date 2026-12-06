// 범용 연체 (XPBD + 형상 맞춤). 설계·알고리즘 요약은 SoftBody3D.h 머리말.
#include "ce/SoftBody3D.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace ce {

namespace {

// ── 작은 수학 보조 (Math.h 에 3×3 행렬이 없어 여기 둔다) ──
struct M3
{
    Vec3 c0, c1, c2; // 열
};
inline Vec3  Mul(const M3& a, const Vec3& v) { return a.c0 * v.x + a.c1 * v.y + a.c2 * v.z; }
inline float Comp(const Vec3& v, int i) { return i == 0 ? v.x : (i == 1 ? v.y : v.z); }
inline void  SetComp(Vec3& v, int i, float s) { (i == 0 ? v.x : (i == 1 ? v.y : v.z)) = s; }
inline Vec3  Hadamard(const Vec3& a, const Vec3& b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
inline Vec3  Min3(const Vec3& a, const Vec3& b) { return { std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z) }; }
inline Vec3  Max3(const Vec3& a, const Vec3& b) { return { std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z) }; }
inline Vec3  Abs3(const Vec3& a) { return { std::fabs(a.x), std::fabs(a.y), std::fabs(a.z) }; }
inline bool  Finite(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline Vec3  Axis(int k) { return { k == 0 ? 1.0f : 0.0f, k == 1 ? 1.0f : 0.0f, k == 2 ? 1.0f : 0.0f }; }

inline Quat QMul(const Quat& a, const Quat& b)
{
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
inline Quat QConj(const Quat& q) { return { -q.x, -q.y, -q.z, q.w }; }
inline Quat QNormalize(const Quat& q)
{
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(l > 1e-12f) || !std::isfinite(l)) return {};
    const float s = 1.0f / l;
    return { q.x * s, q.y * s, q.z * s, q.w * s };
}
inline Vec3 QRot(const Quat& q, const Vec3& v)
{
    const Vec3 u{ q.x, q.y, q.z };
    const Vec3 t = Cross(u, v) * 2.0f;
    return v + t * q.w + Cross(u, t);
}
inline M3 QToM3(const Quat& q) { return { QRot(q, { 1, 0, 0 }), QRot(q, { 0, 1, 0 }), QRot(q, { 0, 0, 1 }) }; }
inline bool QIdentity(const Quat& q) { return q.x == 0 && q.y == 0 && q.z == 0; }

// 극분해의 회전 부분 (Müller·Bender·Chentanez·Macklin 2016): 앞 회전으로 시작해 몇 번 반복. A = Σ m (x−c)(q−c0)ᵀ
void ExtractRotation(const M3& A, Quat& q, int iters)
{
    for (int k = 0; k < iters; ++k) {
        const M3 R = QToM3(q);
        Vec3 omega = Cross(R.c0, A.c0) + Cross(R.c1, A.c1) + Cross(R.c2, A.c2);
        const float denom = std::fabs(Dot(R.c0, A.c0) + Dot(R.c1, A.c1) + Dot(R.c2, A.c2)) + 1e-30f;
        omega *= 1.0f / denom;
        const float w = Length(omega);
        if (!(w > 1e-9f)) break;
        // 증분 exp(ω/2) 대신 1차 근사 (1, ω/2) 후 정규화 — 반복이 수렴을 맡는다. 한 번에 1 rad 넘게 돌지 않게
        const float hw = w > 1.0f ? 0.5f / w : 0.5f;
        q = QNormalize(QMul(Quat{ omega.x * hw, omega.y * hw, omega.z * hw, 1.0f }, q));
    }
    if (!std::isfinite(q.w)) q = {};
}

// 3×3 역행렬 (관성) — 특이면 false. 문턱은 크기 상대
bool Inverse3(const M3& a, M3& out)
{
    const Vec3 r0 = Cross(a.c1, a.c2), r1 = Cross(a.c2, a.c0), r2 = Cross(a.c0, a.c1);
    const float det = Dot(a.c0, r0);
    const float tr = std::fabs(a.c0.x + a.c1.y + a.c2.z) * (1.0f / 3.0f);
    if (!(std::fabs(det) > 1e-9f * tr * tr * tr) || det == 0.0f) return false;
    const float inv = 1.0f / det;
    out.c0 = { r0.x * inv, r1.x * inv, r2.x * inv };
    out.c1 = { r0.y * inv, r1.y * inv, r2.y * inv };
    out.c2 = { r0.z * inv, r1.z * inv, r2.z * inv };
    return true;
}

inline float TetVolume6(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) { return Dot(Cross(b - a, c - a), d - a); }

// 변형 기울기 F (원래 모서리 a1..a3 → 지금 모서리 b1..b3) 의 가장 작은 특이값 (가장 작은 주 늘임). FᵀF 의 가장 작은 고유값을 닫힌 꼴(삼각 함수 풀이)로
float MinStretch(const Vec3& a1, const Vec3& a2, const Vec3& a3, const Vec3& b1, const Vec3& b2, const Vec3& b3)
{
    const Vec3 r0 = Cross(a2, a3), r1 = Cross(a3, a1), r2 = Cross(a1, a2);
    const float det = Dot(a1, r0);
    if (!(std::fabs(det) > 1e-30f)) return 1.0f;
    const float inv = 1.0f / det;
    // A⁻¹ 의 행 = r0, r1, r2 (/det) → F 의 열 = B · (A⁻¹ 의 열)
    const Vec3 f0 = (b1 * r0.x + b2 * r1.x + b3 * r2.x) * inv;
    const Vec3 f1 = (b1 * r0.y + b2 * r1.y + b3 * r2.y) * inv;
    const Vec3 f2 = (b1 * r0.z + b2 * r1.z + b3 * r2.z) * inv;
    const float a11 = Dot(f0, f0), a22 = Dot(f1, f1), a33 = Dot(f2, f2), a12 = Dot(f0, f1), a13 = Dot(f0, f2), a23 = Dot(f1, f2);
    const float p1 = a12 * a12 + a13 * a13 + a23 * a23;
    float e;
    if (p1 < 1e-14f) {
        e = std::min(a11, std::min(a22, a33));
    } else {
        const float q = (a11 + a22 + a33) * (1.0f / 3.0f);
        const float p = std::sqrt(((a11 - q) * (a11 - q) + (a22 - q) * (a22 - q) + (a33 - q) * (a33 - q) + 2 * p1) * (1.0f / 6.0f));
        const float ip = 1.0f / p;
        const float b11 = (a11 - q) * ip, b22 = (a22 - q) * ip, b33 = (a33 - q) * ip, b12 = a12 * ip, b13 = a13 * ip, b23 = a23 * ip;
        const float r = std::clamp(0.5f * (b11 * (b22 * b33 - b23 * b23) - b12 * (b12 * b33 - b23 * b13) + b13 * (b12 * b23 - b22 * b13)), -1.0f, 1.0f);
        const float phi = std::acos(r) * (1.0f / 3.0f);
        e = q + 2 * p * std::cos(phi + 2.0943951f);
    }
    return std::sqrt(std::max(e, 0.0f));
}

// 삼각형-상자 겹침 (분리축 정리, Akenine-Möller 2001 의 13 축). c·h = 상자 중심·반길이
bool TriBoxOverlap(const Vec3& c, const Vec3& h, const Vec3& a, const Vec3& b, const Vec3& d)
{
    const Vec3 v0 = a - c, v1 = b - c, v2 = d - c;
    auto sep = [&](const Vec3& ax) {
        const float p0 = Dot(v0, ax), p1 = Dot(v1, ax), p2 = Dot(v2, ax);
        const float r = h.x * std::fabs(ax.x) + h.y * std::fabs(ax.y) + h.z * std::fabs(ax.z);
        return std::min(p0, std::min(p1, p2)) > r || std::max(p0, std::max(p1, p2)) < -r;
    };
    for (int k = 0; k < 3; ++k) {
        const float a0 = Comp(v0, k), a1 = Comp(v1, k), a2 = Comp(v2, k), hk = Comp(h, k);
        if (std::min(a0, std::min(a1, a2)) > hk || std::max(a0, std::max(a1, a2)) < -hk) return false;
    }
    const Vec3 e[3] = { v1 - v0, v2 - v1, v0 - v2 };
    const Vec3 n = Cross(e[0], e[1]);
    if (Dot(n, n) > 1e-30f && sep(n)) return false;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) {
            const Vec3 ax = Cross(Axis(k), e[i]);
            if (Dot(ax, ax) > 1e-30f && sep(ax)) return false;
        }
    return true;
}

// 일반화 감김수 (Jacobson 등 2013): 삼각형 입체각 합 / 4π (Van Oosterom·Strackee 식). 감기 방향과 무관하게 |w| > 0.5 이면 안쪽 — 열린 메시에도 안정
float WindingNumber(const Vec3& p, const Vec3* v, const std::vector<int>& tri)
{
    double sum = 0;
    for (size_t t = 0; t + 2 < tri.size(); t += 3) {
        const Vec3 a = v[tri[t]] - p, b = v[tri[t + 1]] - p, c = v[tri[t + 2]] - p;
        const float la = Length(a), lb = Length(b), lc = Length(c);
        const float num = Dot(a, Cross(b, c));
        const float den = la * lb * lc + Dot(a, b) * lc + Dot(b, c) * la + Dot(c, a) * lb;
        sum += 2.0 * std::atan2(static_cast<double>(num), static_cast<double>(den));
    }
    return static_cast<float>(sum / (4.0 * 3.14159265358979));
}

// 점에서 삼각형까지 가장 가까운 점 (Ericson, Real-Time Collision Detection 5.1.5)
Vec3 ClosestOnTri(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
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
    const float den = 1.0f / (va + vb + vc);
    return a + ab * (vb * den) + ac * (vc * den);
}

// 직선 p + t·d (t 부호 무관) 와 삼각형 교차 (Möller·Trumbore 1997)
bool LineTri(const Vec3& o, const Vec3& d, const Vec3& a, const Vec3& b, const Vec3& c, float& t)
{
    const Vec3 e1 = b - a, e2 = c - a, pv = Cross(d, e2);
    const float det = Dot(e1, pv);
    if (std::fabs(det) < 1e-20f) return false;
    const float inv = 1.0f / det;
    const Vec3 s = o - a;
    const float u = Dot(s, pv) * inv;
    if (u < 0 || u > 1) return false;
    const Vec3 qv = Cross(s, e1);
    const float v = Dot(d, qv) * inv;
    if (v < 0 || u + v > 1) return false;
    t = Dot(e2, qv) * inv;
    return true;
}

// 광선 o + t·d (t ∈ [0,1]) 와 구(중심 c, 반지름 R) 의 처음 교차
bool RaySphere(const Vec3& o, const Vec3& d, const Vec3& c, float R, float& t)
{
    const Vec3 m = o - c;
    const float a = Dot(d, d), b = Dot(m, d), cc = Dot(m, m) - R * R;
    if (cc <= 0 || a < 1e-20f) return false; // 시작이 안쪽이거나 움직임 없음
    if (b > 0) return false;
    const float disc = b * b - a * cc;
    if (disc < 0) return false;
    t = (-b - std::sqrt(disc)) / a;
    return t >= 0 && t <= 1;
}

// 광선과 캡슐(축 = 로컬 y, 원기둥 반길이 hh, 반지름 R) 의 처음 교차 (t ∈ [0,1])
bool RayCapsule(const Vec3& o, const Vec3& d, float hh, float R, float& tOut)
{
    float best = 2.0f;
    const float a = d.x * d.x + d.z * d.z;
    if (hh > 0 && a > 1e-20f) {
        const float b = o.x * d.x + o.z * d.z, c = o.x * o.x + o.z * o.z - R * R;
        const float disc = b * b - a * c;
        if (c > 0 && disc >= 0) {
            const float t = (-b - std::sqrt(disc)) / a;
            const float y = o.y + d.y * t;
            if (t >= 0 && t <= 1 && y >= -hh && y <= hh) best = t;
        }
    }
    float t;
    if (RaySphere(o, d, { 0, hh, 0 }, R, t) && t < best) best = t;
    if (hh > 0 && RaySphere(o, d, { 0, -hh, 0 }, R, t) && t < best) best = t;
    if (best > 1.0f) return false;
    tOut = best;
    return true;
}

// 휴지 굽힘 중심선: 머리(곡선 길이 0)에서 꼬리로 각도·위치 적분 (중점법)
constexpr int kBendSeg = 64;
void BendCenterline(const SoftBend& b, float L, float* ang, float* cx, float* cy)
{
    ang[0] = 0; cx[0] = 0; cy[0] = 0;
    const float ds = L / kBendSeg;
    const float kWave = 2.0f * kPi / std::max(1e-4f, b.wavelength);
    const float st = std::clamp(b.startFrac, 0.0f, 0.999f);
    auto kappa = [&](float u) {
        const float env = u <= st ? 0.0f : (u - st) / (1.0f - st);
        const float wave = b.standing ? std::sin(b.phase) * std::cos(kWave * u * L) : std::sin(b.phase - kWave * u * L);
        return b.bias + b.amplitude * env * wave;
    };
    for (int k = 0; k < kBendSeg; ++k) {
        const float um = (k + 0.5f) / kBendSeg;
        const float kk = kappa(um);
        const float am = ang[k] + 0.5f * kk * ds;
        ang[k + 1] = ang[k] + kk * ds;
        cx[k + 1] = cx[k] + std::cos(am) * ds;
        cy[k + 1] = cy[k] + std::sin(am) * ds;
    }
}

} // namespace

float SoftBend::CurvatureForTipAmplitude(float tipFrac, float length, float wavelength, float startFrac)
{
    if (!(tipFrac > 0) || !(length > 0)) return 0.0f;
    // 마지막 입력 4개 기억 (스레드마다) — 같은 물고기 종류를 프레임마다 불러도 약 40 µs 계산을 다시 하지 않는다
    struct Entry { float a, b, c, d, r; };
    thread_local Entry cache[4] = {};
    thread_local int next = 0;
    for (const Entry& e : cache) if (e.a == tipFrac && e.b == length && e.c == wavelength && e.d == startFrac && e.r != 0) return e.r;
    const float r = [&] {
    SoftBend b;
    b.wavelength = wavelength;
    b.startFrac = startFrac;
    float amp = 1.0f;
    float ang[kBendSeg + 1], cx[kBendSeg + 1], cy[kBendSeg + 1];
    // 진폭에 거의 선형이라 비율로 세 번 고친다
    for (int it = 0; it < 4; ++it) {
        b.amplitude = amp;
        float tip = 0;
        for (int ph = 0; ph < 16; ++ph) {
            b.phase = 2.0f * kPi * ph / 16.0f;
            BendCenterline(b, length, ang, cx, cy);
            tip = std::max(tip, std::fabs(cy[kBendSeg]));
        }
        if (!(tip > 1e-9f)) return 0.0f;
        amp *= tipFrac * length / tip;
    }
    return amp;
    }();
    cache[next] = { tipFrac, length, wavelength, startFrac, r };
    next = (next + 1) & 3;
    return r;
}

// ─────────────────────────────────────────────────────────────────────────────
// 환경 사전 계산 (Step 마다 한 번): 프레임 로컬 값, 충돌체 자세·경계 상자
struct EnvCache
{
    struct CC
    {
        const SoftCollider* c;
        Vec3 P;
        Quat Q, Qi;
        Vec3 mn, mx;
    };
    std::vector<CC> cc;
    bool  frame = false;
    Quat  fi;                  // 월드 → 로컬
    Vec3  wL, aL, aLinL;
    float follow = 1.0f;

    void Build(const SoftEnvironment& e)
    {
        const Quat r = QNormalize(e.frameRot);
        fi = QConj(r);
        wL = QRot(fi, e.frameAngVel);
        aL = QRot(fi, e.frameAngAcc);
        aLinL = QRot(fi, e.frameLinAcc);
        follow = std::clamp(e.waterFollow, 0.0f, 1.0f);
        frame = !QIdentity(r) || Dot(wL, wL) > 0 || Dot(aL, aL) > 0 || Dot(aLinL, aLinL) > 0;
        cc.resize(e.colliders.size());
        for (size_t k = 0; k < e.colliders.size(); ++k) {
            const SoftCollider& c = e.colliders[k];
            CC& o = cc[k];
            o.c = &c;
            o.P = c.pos + QRot(c.rot, c.shape.center);
            o.Q = QNormalize(QMul(c.rot, c.shape.rot));
            o.Qi = QConj(o.Q);
            Vec3 ext;
            if (c.shape.type == Shape3D::Type::Box) {
                const M3 R = QToM3(o.Q);
                ext = Abs3(R.c0) * c.shape.halfExtents.x + Abs3(R.c1) * c.shape.halfExtents.y + Abs3(R.c2) * c.shape.halfExtents.z;
            } else {
                const float hh = c.shape.type == Shape3D::Type::Capsule ? c.shape.halfHeight : 0.0f;
                const Vec3 ax = Abs3(QRot(o.Q, { 0, hh, 0 }));
                ext = ax + Vec3{ c.shape.radius, c.shape.radius, c.shape.radius };
            }
            o.mn = o.P - ext;
            o.mx = o.P + ext;
        }
    }
};

struct SoftBody3D::Impl
{
    SoftBodyParams  p;
    SoftEnvironment env;
    ForceFn   forceFn;
    SubstepFn substepFn;
    int              ambMode = 0; // 0 없음, 1 선형 장, 2 군집 표본
    SoftAmbientField field;
    AmbientFn        sampler;
    std::vector<Vec3> clAmb;

    // 입자
    std::vector<Vec3>  x, prev, v, rest, restOrig, force, grad;
    std::vector<float> mass, w, wc, imm; // wc = 접촉 보정 분배용 역질량 (꼭짓점 질량 하한 적용 — 가장자리 가벼운 꼭짓점이 혼자 크게 튀지 않게)

    // 환경 접촉 기록 (하위 스텝마다 비우고 끝에 (입자, 충돌체) 로 합쳐 마찰)
    struct EC { long long key; int seq; int i; Vec3 n; float d; Vec3 vel; float mu; };
    std::vector<EC> ec;

    struct Dist { int a, b; float rest; float lambda; float wsum; float invDen; };
    struct Tet { int i[4]; float rest; float lambda; };
    struct Cluster { int begin, count; float mass; Quat q; Quat q0; };
    struct PinC { int n = 0; int idx[8]; float wt[8]; Vec3 target; float compliance = 0; float lambda = 0; int far = -1; float farRest = 0; };
    std::vector<Dist> dist;
    std::vector<Tet>  tets;
    std::vector<Tet>  guard; // 격자 셀마다 반대 분할의 모서리 사면체 4개 — 부피가 휴지의 20% 아래로 줄 때만 미는 단방향 뒤집힘 방지
    float restVolOrig = 0, restVolCur = 0, globalLambda = 0;
    float distAt = -1.0f;
    std::vector<Cluster> clusters;
    std::vector<int>  clIdx;
    std::vector<Vec3> clRel, clRelOrig;
    std::vector<int>  primaryCluster;
    std::vector<PinC> pins;

    // 격자 (매립용)
    bool  lattice = false;
    int   nx = 0, ny = 0, nz = 0;
    Vec3  origin, spacing;
    std::vector<int> cellKept, nodeParticle;
    std::vector<int> cellCorners; // 남긴 격자 셀마다 꼭짓점 입자 8개 (모서리 비트 x=1·y=2·z=4) — 프록시 반지름 비율용

    struct Surface
    {
        int count = 0;
        int clamped = 0;
        std::vector<int>      idx;   // 정점당 8
        std::vector<float>    wt;
        std::vector<uint32_t> tris;
        std::vector<int>      weld;
        std::vector<Vec3>     restN;
        mutable std::vector<Vec3> accum;
    };
    std::vector<Surface> surfaces;
    struct Attach { int idx[8]; float wt[8]; Quat restRot; };
    std::vector<Attach> attaches;
    struct Region { std::vector<int> idx; std::vector<Vec3> rel; float mass = 0; mutable Quat q; };
    std::vector<Region> regions;
    mutable std::vector<M3> clRot;

    // 강체 구동·상태
    int   headRegion = -1;
    Vec3  headFwd{ 1, 0, 0 }, headUp{ 0, 1, 0 };
    float headK = 0;
    bool  collideAll = true, globalFinalOnly = false; // 월드 옵션 (단독 Step 은 기본)
    SoftBend lastBend;
    bool  lastBendValid = false;
    bool  driveOn = false;
    Vec3  driveVel, driveAng;
    float kLin = 0, kAng = 0;
    SoftRigidState rigid;
    Vec3  restCom0;

    float minEdge = 0.01f;
    float restLength = 0;
    float immBand = 0.01f;
    float time = 0, accum = 0;
    int   lastSubsteps = 0;
    int   recovered = 0;
    int   ecSeq = 0;
    Vec3  bbMn, bbMx; // 하위 스텝 몸 경계 상자 (충돌체 거르기)
    mutable Quat fitQ;

    // ── 접촉 표현 (모두 셀 삼선형 매립 — 스키닝과 같은 가중치, 보정은 8 꼭짓점에 wc·가중 / Σ 가중²·wc 로 나눈다) ──
    // 표면 표본: 보이는 메시 정점 — 컨테이너 벽·바닥·높이장 (무한 평면이라 표면 점이 먼저 닿는다)
    struct CSample { int idx[8]; float wt[8]; };
    std::vector<CSample> csamp;
    // 몸 안 구 프록시: 중심이 보이는 메시 안, 반지름 = 표면까지 거리 → 늘 몸 안이라 떨어진 물체를 미리 미는 일이 구조적으로 없다.
    // 보이는 표면의 모든 점이 어떤 구 표면에서 허용 오차 안 (탐욕 덮기) → 보이는 파고듦 ≤ 오차. 몸끼리·충돌체(구·캡슐·상자) 접촉에 쓴다
    struct Proxy { int idx[8]; float wt[8]; float r; };
    std::vector<Proxy> proxies;
    float proxyMaxR = 0, proxyTol = 0;
    std::vector<float> sfT, sfN, sfMu; std::vector<std::pair<Vec3, float>> sfDt; // 정지 마찰 묶음 판정 (재사용 버퍼)
    std::vector<int> sfCnt; std::vector<uint8_t> sfMark, envStuck; // 몸끼리 정지 마찰: 프록시별 휴지 접촉 수, 꼭짓점 처리 표시, 환경 정지 마찰로 붙은 입자 (재사용)
    bool staticDone = false; // 이번 하위 스텝 환경 정지 마찰을 이미 함 (몸 세계)
    std::vector<float> proxyScale; // 하위 스텝마다: 프록시 둘레 휴지 형상의 가장 작은 주 늘임 (≤1) — 근육으로 굽은 몸이 반지름 그대로 미리 밀지 않게
    std::vector<float> vtxStretch; // 꼭짓점별 닿은 사면체의 가장 작은 주 늘임 (재사용)
    bool proxyScaleDirty = true;   // RebuildRest 뒤 proxyScale 을 다시 계산
    float curH = 1.0f / 120.0f;   // 지금 하위 스텝 길이 (충돌체 이전 자세)
    std::vector<int> liveCol; // 하위 스텝 충돌체 후보 (용량 재사용)
    struct PrevPose { Vec3 P; Quat Qi; };
    std::vector<PrevPose> livePrev; // 후보 충돌체의 이전 자세 (위치, 역회전)
    std::vector<M3>   clR;     // 군집 회전 (원래 휴지 → 현재) 행렬, 하위 스텝 시작마다
    std::vector<Quat> bendQ;   // 입자별 휴지 굽힘 회전 (항력 축용)
    EnvCache cache;           // 단독 Step 용 (용량 재사용)

    int N() const { return static_cast<int>(x.size()); }
    template <class T> Vec3 EvalX(const T& s) const { Vec3 q{}; for (int k = 0; k < 8; ++k) q += x[s.idx[k]] * s.wt[k]; return q; }
    template <class T> Vec3 EvalP(const T& s) const { Vec3 q{}; for (int k = 0; k < 8; ++k) q += prev[s.idx[k]] * s.wt[k]; return q; }
    template <class T> Vec3 EvalV(const T& s) const { Vec3 q{}; for (int k = 0; k < 8; ++k) q += v[s.idx[k]] * s.wt[k]; return q; }
    template <class T> float Den(const T& s) const { float d = 0; for (int k = 0; k < 8; ++k) d += s.wt[k] * s.wt[k] * wc[s.idx[k]]; return d; }

    void Finalize();
    void RebuildRest();
    void SampleAmbient();
    void BeginSubstep(SoftBody3D& self, float h, const EnvCache& c, const SoftEnvironment& e);
    void SolveIteration(float h, const EnvCache& c, const SoftEnvironment& e, bool last);
    void SolvePins(float ih2);
    void SolveGlobalVolume(float ih2);
    void FinalProject(float h, const EnvCache& c, const SoftEnvironment& e);
    void Collide(const EnvCache& c, const SoftEnvironment& e);
    void Push(int i, const Vec3& n, float depth, const Vec3& vel, float mu, int colId);
    // 매립 점(표본·프록시)을 delta 만큼 옮긴다: 꼭짓점 k 에 delta·가중_k·wc_k / den (매립 점이 정확히 delta 만큼 간다). 마찰 기록 포함
    void PushEmbedded(const int* idx, const float* wt, float den, const Vec3& delta, const Vec3& vel, float mu, int colId);
    void EnvStaticFriction(float h);
    void EndSubstep(float h);
    bool Embed(const Vec3& r, int* id, float* wt) const; // 반환: 셀(사면체) 밖이라 가중치를 잘랐으면 true
    int AddPin(const PinC& pc);
};

// 모든 생성 경로 공통
void SoftBody3D::Impl::Finalize()
{
    const int n = N();
    prev = x;
    v.assign(n, {});
    rest = x;
    restOrig = x;
    force.assign(n, {});
    grad.assign(n, {});
    imm.assign(n, 1.0f);
    lastBendValid = false;
    bendQ.assign(n, Quat{});
    w.resize(n);
    for (int i = 0; i < n; ++i) w[i] = mass[i] > 0 ? 1.0f / mass[i] : 0.0f;
    // 접촉 분배용 역질량: 꼭짓점 질량 하한 = 평균의 0.25 (얇은 가장자리 꼭짓점이 매립 점 보정을 혼자 떠안아 튀지 않게)
    {
        float msum = 0;
        for (float mm : mass) msum += mm;
        const float floorM = 0.25f * msum / static_cast<float>(std::max(1, n));
        wc.resize(n);
        for (int i = 0; i < n; ++i) wc[i] = 1.0f / std::max(mass[i], floorM);
    }
    for (Dist& d : dist) d.wsum = w[d.a] + w[d.b];
    distAt = -1.0f;
    restVolOrig = 0;
    for (Tet& t : tets) {
        float v6 = TetVolume6(x[t.i[0]], x[t.i[1]], x[t.i[2]], x[t.i[3]]);
        if (v6 < 0) { std::swap(t.i[2], t.i[3]); v6 = -v6; }
        restVolOrig += v6 / 6.0f;
    }
    Vec3 mn = x[0], mx = x[0];
    for (const Vec3& q : x) { mn = Min3(mn, q); mx = Max3(mx, q); }
    const Vec3 ext = mx - mn;
    restLength = std::max(ext.x, std::max(ext.y, ext.z));
    float me = std::numeric_limits<float>::max();
    for (const Dist& d : dist) me = std::min(me, Length(x[d.a] - x[d.b]));
    minEdge = me < 1e30f ? me : 0.01f;
    immBand = std::max(minEdge, 1e-3f);
    clRelOrig.resize(clIdx.size());
    primaryCluster.assign(n, -1);
    std::vector<float> best(n, std::numeric_limits<float>::max());
    for (int c = 0; c < static_cast<int>(clusters.size()); ++c) {
        Cluster& cl = clusters[c];
        Vec3 cm{};
        float M = 0;
        for (int k = 0; k < cl.count; ++k) { const int i = clIdx[cl.begin + k]; cm += x[i] * mass[i]; M += mass[i]; }
        cl.mass = M;
        cm *= M > 0 ? 1.0f / M : 0.0f;
        cl.q = {};
        cl.q0 = {};
        for (int k = 0; k < cl.count; ++k) {
            const int i = clIdx[cl.begin + k];
            clRelOrig[cl.begin + k] = x[i] - cm;
            const float d2 = Dot(x[i] - cm, x[i] - cm);
            if (d2 < best[i]) { best[i] = d2; primaryCluster[i] = c; }
        }
    }
    clAmb.assign(clusters.size(), {});
    clRot.assign(clusters.size(), M3{});
    clR.assign(clusters.size(), QToM3(Quat{}));
    // 메시가 없는 몸(사면체): 표본 = 입자, 프록시 = 입자 중심 반지름 0.5·가장 짧은 모서리 (입자가 표면이라 구가 반지름만큼 밖으로 나온다)
    if (csamp.empty() && !lattice)
        for (int i = 0; i < n; ++i) { CSample cs{}; cs.idx[0] = i; cs.wt[0] = 1.0f; csamp.push_back(cs); }
    if (proxies.empty() && !lattice)
        for (int i = 0; i < n; ++i) { Proxy pr{}; pr.idx[0] = i; pr.wt[0] = 1.0f; pr.r = 0.5f * minEdge; proxies.push_back(pr); }
    proxyMaxR = 0;
    for (const Proxy& pr : proxies) proxyMaxR = std::max(proxyMaxR, pr.r);
    float M = 0;
    restCom0 = {};
    for (int i = 0; i < n; ++i) { restCom0 += x[i] * mass[i]; M += mass[i]; }
    restCom0 *= 1.0f / M;
    rigid = {};
    rigid.com = restCom0;
    pins.clear();
    time = 0;
    accum = 0;
    fitQ = {};
    RebuildRest();
}

void SoftBody3D::Impl::RebuildRest()
{
    proxyScaleDirty = true; // 휴지 형상이 바뀌면 프록시 반지름 비율을 다시 잰다
    for (Dist& d : dist) d.rest = Length(rest[d.a] - rest[d.b]);
    restVolCur = 0;
    for (Tet& t : tets) {
        t.rest = TetVolume6(rest[t.i[0]], rest[t.i[1]], rest[t.i[2]], rest[t.i[3]]) / 6.0f;
        restVolCur += t.rest;
    }
    for (Tet& t : guard) t.rest = TetVolume6(rest[t.i[0]], rest[t.i[1]], rest[t.i[2]], rest[t.i[3]]) / 6.0f;
    clRel.resize(clIdx.size());
    for (const Cluster& cl : clusters) {
        Vec3 cm{};
        for (int k = 0; k < cl.count; ++k) { const int i = clIdx[cl.begin + k]; cm += rest[i] * mass[i]; }
        cm *= cl.mass > 0 ? 1.0f / cl.mass : 0.0f;
        for (int k = 0; k < cl.count; ++k) clRel[cl.begin + k] = rest[clIdx[cl.begin + k]] - cm;
    }
}

// 군집 표본 유속: 프레임마다 군집 중심에서 한 번
void SoftBody3D::Impl::SampleAmbient()
{
    if (ambMode != 2 || !sampler) return;
    for (size_t c = 0; c < clusters.size(); ++c) {
        const Cluster& cl = clusters[c];
        Vec3 cm{};
        for (int k = 0; k < cl.count; ++k) { const int i = clIdx[cl.begin + k]; cm += x[i] * mass[i]; }
        cm *= 1.0f / cl.mass;
        const Vec3 u = sampler(cm);
        clAmb[c] = Finite(u) ? u : Vec3{};
    }
}

void SoftBody3D::Impl::BeginSubstep(SoftBody3D& self, float h, const EnvCache& c, const SoftEnvironment& e)
{
    if (substepFn) substepFn(self, time, h);
    const int n = N();
    curH = h;
    // 프록시 반지름 비율 = 가장 작은 주 늘임 (굽힌 휴지 형상 / 원래 휴지, 변형 기울기 F 의 가장 작은 특이값), ≤ 1 — 근육 굽힘으로 눌린 안쪽 구가 보이는
    // 표면 밖으로 나오지 않게. 셀마다 맞모서리 두 꼭짓점(0·7)에서 나가는 세 모서리로 F 를 재어 (굽힘으로 눌린 면이 어느 쪽이든 잡힌다) 그 셀 꼭짓점들에 최소를
    // 주고, 프록시는 자기 꼭짓점 8개의 최소 — 이웃 셀까지 본다 (구 반지름 = 표면까지 거리라 이웃 셀 표면까지 닿는다).
    // 지금 위치(x)가 아니라 휴지 형상으로 잰다: 충격으로 눌린 셀까지 구를 줄이면 충돌 순간 반지름이 작아져 관통이 커졌다. 휴지 형상이 바뀐 뒤(RebuildRest)에만
    if (proxyScaleDirty || proxyScale.size() != proxies.size()) {
        proxyScaleDirty = false;
        proxyScale.assign(proxies.size(), 1.0f);
        if (lattice && !proxies.empty() && !cellCorners.empty()) {
            vtxStretch.assign(static_cast<size_t>(n), 1.0f);
            bool bent = false;
            const Vec3* A = restOrig.data();
            const Vec3* B = rest.data();
            for (size_t ci = 0; ci + 8 <= cellCorners.size(); ci += 8) {
                const int* k8 = &cellCorners[ci];
                const float s0 = MinStretch(A[k8[1]] - A[k8[0]], A[k8[2]] - A[k8[0]], A[k8[4]] - A[k8[0]], B[k8[1]] - B[k8[0]], B[k8[2]] - B[k8[0]], B[k8[4]] - B[k8[0]]);
                const float s7 = MinStretch(A[k8[6]] - A[k8[7]], A[k8[5]] - A[k8[7]], A[k8[3]] - A[k8[7]], B[k8[6]] - B[k8[7]], B[k8[5]] - B[k8[7]], B[k8[3]] - B[k8[7]]);
                const float s = std::min(s0, s7);
                if (s < 0.9999f) bent = true;
                for (int q = 0; q < 8; ++q) vtxStretch[k8[q]] = std::min(vtxStretch[k8[q]], s);
            }
            if (bent) {
                for (size_t k = 0; k < proxies.size(); ++k) {
                    const Proxy& pr = proxies[k];
                    float s = 1.0f;
                    for (int q = 0; q < 8; ++q) if (pr.wt[q] > 0) s = std::min(s, vtxStretch[pr.idx[q]]);
                    proxyScale[k] = std::clamp(s, 0.3f, 1.0f);
                }
            }
        }
    }
    clR.resize(clusters.size());
    for (size_t c2 = 0; c2 < clusters.size(); ++c2) clR[c2] = QToM3(clusters[c2].q0);
    // 잠김 (수면 아래 한 셀 두께로 0→1)
    if (e.hasWater) {
        const float ib = 1.0f / immBand;
        for (int i = 0; i < n; ++i) {
            // 수면 아래 깊이: 콜백이 있으면 높이, 없으면 평면 dot(n, p) = level
            const float depth = e.waterSurface ? e.waterSurface(x[i].x, x[i].z) - x[i].y : e.waterLevel - Dot(e.waterNormal, x[i]);
            imm[i] = std::clamp(depth * ib + 0.5f, 0.0f, 1.0f);
        }
    } else {
        std::fill(imm.begin(), imm.end(), 1.0f);
    }
    const bool buoy = e.hasWater && p.densityRatio > 0;
    const float invRatio = buoy ? 1.0f / p.densityRatio : 0.0f;
    const Vec3 gL = c.frame ? QRot(c.fi, p.gravity) : p.gravity;
    const float gl = Length(gL);
    const Vec3 gd = gl > 1e-6f ? gL * (1.0f / gl) : Vec3{};
    if (forceFn) {
        std::fill(force.begin(), force.end(), Vec3{});
        forceFn(self, force.data());
    }
    for (int i = 0; i < n; ++i) {
        Vec3 a = gL;
        if (c.frame) {
            // 관성력 (Physics3D 와 같은 꼴): −a_lin − α×r − ω×(ω×r) − 2ω×v
            const Vec3 rotAcc = Cross(c.aL, x[i]) + Cross(c.wL, Cross(c.wL, x[i]));
            a -= c.aLinL + rotAcc + Cross(c.wL, v[i]) * 2.0f;
            if (buoy && imm[i] > 0) {
                // 물 가속도 (병진·회전의 중력 방향 성분은 그대로, 수평 회전 성분은 waterFollow 배) — 부력·압력 기울기 = (a_물 − g)·잠김/비율
                const Vec3 rotVert = gd * Dot(rotAcc, gd);
                const Vec3 aW = c.aLinL + rotVert + (rotAcc - rotVert) * c.follow;
                a += (aW - gL) * (imm[i] * invRatio);
            }
        } else if (buoy) {
            a -= gL * (imm[i] * invRatio);
        }
        if (forceFn) a += force[i] * w[i];
        v[i] += a * h;
    }
    // 내장 선형 항력 (축별 지수 감쇠, 잠김 비율만큼)
    const Vec3& k = p.dragCoeff;
    if (k.x > 0 || k.y > 0 || k.z > 0) {
        const Vec3 f1{ 1.0f - std::exp(-k.x * h), 1.0f - std::exp(-k.y * h), 1.0f - std::exp(-k.z * h) };
        const bool iso = k.x == k.y && k.y == k.z;
        for (int i = 0; i < n; ++i) {
            if (imm[i] <= 0) continue;
            Vec3 u{};
            if (ambMode == 1) {
                const Vec3 d = x[i] - field.origin;
                u = field.v0 + field.dvdx * d.x + field.dvdy * d.y + field.dvdz * d.z;
            } else if (ambMode == 2 && primaryCluster[i] >= 0) {
                u = clAmb[primaryCluster[i]];
            }
            const Vec3 f = imm[i] >= 1.0f ? f1 : Vec3{ 1.0f - std::exp(-k.x * h * imm[i]), 1.0f - std::exp(-k.y * h * imm[i]), 1.0f - std::exp(-k.z * h * imm[i]) };
            const Vec3 rel = u - v[i];
            if (iso || primaryCluster[i] < 0) {
                v[i] += rel * f.x;
            } else {
                // 국소 축 = 형상 맞춤 군집 회전(현재 휴지 → 현재) ∘ 입자 자리의 휴지 굽힘 회전 (꼬리 끝에서도 실제 접선을 따른다)
                const Quat q = QMul(clusters[primaryCluster[i]].q, bendQ[i]);
                v[i] += QRot(q, Hadamard(QRot(QConj(q), rel), f));
            }
        }
    }
    Vec3 mn{ 1e30f, 1e30f, 1e30f }, mx{ -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < n; ++i) {
        prev[i] = x[i];
        x[i] += v[i] * h;
        mn = Min3(mn, Min3(prev[i], x[i]));
        mx = Max3(mx, Max3(prev[i], x[i]));
    }
    const float pad = proxyMaxR + std::fabs(p.collisionMargin) + minEdge;
    bbMn = mn - Vec3{ pad, pad, pad };
    bbMx = mx + Vec3{ pad, pad, pad };
    for (Dist& d : dist) d.lambda = 0;
    for (Tet& t : tets) t.lambda = 0;
    for (PinC& pc : pins) pc.lambda = 0;
    globalLambda = 0;
    ec.clear();
    ecSeq = 0;
}

void SoftBody3D::Impl::SolvePins(float ih2)
{
    for (PinC& pc : pins) {
        if (pc.n <= 0) continue;
        Vec3 tgt = pc.target;
        // 늘임 상한: 목표점을 가장 먼 입자에서 pinMaxStretch × 휴지 거리 안으로
        if (p.pinMaxStretch > 0 && pc.far >= 0 && pc.farRest > 0) {
            const Vec3 d = tgt - x[pc.far];
            const float l = Length(d), lm = p.pinMaxStretch * pc.farRest;
            if (l > lm) tgt = x[pc.far] + d * (lm / l);
        }
        Vec3 pos{};
        float den = 0;
        for (int k = 0; k < pc.n; ++k) { pos += x[pc.idx[k]] * pc.wt[k]; den += pc.wt[k] * pc.wt[k] * w[pc.idx[k]]; }
        const Vec3 d = pos - tgt;
        const float C = Length(d);
        if (!(C > 1e-9f) || !std::isfinite(C)) continue;
        const float at = pc.compliance * ih2;
        if (!(den + at > 1e-20f)) continue;
        const float dl = (-C - at * pc.lambda) / (den + at);
        pc.lambda += dl;
        const Vec3 nd = d * (dl / C);
        for (int k = 0; k < pc.n; ++k) x[pc.idx[k]] += nd * (w[pc.idx[k]] * pc.wt[k]);
    }
}

void SoftBody3D::Impl::SolveGlobalVolume(float ih2)
{
    if (tets.empty()) return;
    std::fill(grad.begin(), grad.end(), Vec3{});
    float vol = 0;
    for (const Tet& t : tets) {
        const Vec3& a = x[t.i[0]]; const Vec3& b = x[t.i[1]]; const Vec3& c = x[t.i[2]]; const Vec3& d = x[t.i[3]];
        const Vec3 g1 = Cross(c - a, d - a) * (1.0f / 6.0f);
        const Vec3 g2 = Cross(d - a, b - a) * (1.0f / 6.0f);
        const Vec3 g3 = Cross(b - a, c - a) * (1.0f / 6.0f);
        vol += Dot(g3, d - a);
        grad[t.i[0]] -= g1 + g2 + g3; grad[t.i[1]] += g1; grad[t.i[2]] += g2; grad[t.i[3]] += g3;
    }
    float wg = 0;
    for (int i = 0; i < N(); ++i) wg += w[i] * Dot(grad[i], grad[i]);
    const float at = p.volumeCompliance * ih2;
    if (wg + at > 1e-20f) {
        const float dl = (-(vol - restVolCur) - at * globalLambda) / (wg + at);
        if (!std::isfinite(dl)) return;
        globalLambda += dl;
        for (int i = 0; i < N(); ++i) x[i] += grad[i] * (w[i] * dl);
    }
}

void SoftBody3D::Impl::SolveIteration(float h, const EnvCache& c, const SoftEnvironment& e, bool last)
{
    const float ih2 = 1.0f / (h * h);
    // 거리
    {
        const float at = p.distanceCompliance * ih2;
        if (at != distAt) {
            for (Dist& d : dist) d.invDen = d.wsum + at > 0 ? 1.0f / (d.wsum + at) : 0.0f;
            distAt = at;
        }
        for (Dist& d : dist) {
            const Vec3 g = x[d.a] - x[d.b];
            const float l2 = Dot(g, g);
            if (!(l2 > 1e-18f)) continue;
            const float il = 1.0f / std::sqrt(l2);
            const float C = l2 * il - d.rest;
            const float dl = (-C - at * d.lambda) * d.invDen;
            d.lambda += dl;
            const Vec3 corr = g * (dl * il);
            x[d.a] += corr * w[d.a];
            x[d.b] -= corr * w[d.b];
        }
    }
    // 사면체별 부피 (C = V − V0, ∇ = 삼중곱 기울기 / 6)
    if (p.volumeMode == SoftVolumeMode::PerTet || p.volumeMode == SoftVolumeMode::PerTetAndGlobal) {
        const float at = p.volumeCompliance * ih2;
        for (Tet& t : tets) {
            Vec3& a = x[t.i[0]]; Vec3& b = x[t.i[1]]; Vec3& cc = x[t.i[2]]; Vec3& d = x[t.i[3]];
            const Vec3 g1 = Cross(cc - a, d - a) * (1.0f / 6.0f);
            const Vec3 g2 = Cross(d - a, b - a) * (1.0f / 6.0f);
            const Vec3 g3 = Cross(b - a, cc - a) * (1.0f / 6.0f);
            const Vec3 g0 = -(g1 + g2 + g3);
            const float wg = w[t.i[0]] * Dot(g0, g0) + w[t.i[1]] * Dot(g1, g1) + w[t.i[2]] * Dot(g2, g2) + w[t.i[3]] * Dot(g3, g3);
            if (!(wg + at > 1e-20f)) continue;
            const float C = Dot(g3, d - a) - t.rest;
            const float dl = (-C - at * t.lambda) / (wg + at);
            t.lambda += dl;
            a += g0 * (w[t.i[0]] * dl); b += g1 * (w[t.i[1]] * dl); cc += g2 * (w[t.i[2]] * dl); d += g3 * (w[t.i[3]] * dl);
        }
    } else if (p.volumeMode == SoftVolumeMode::Global && !globalFinalOnly) {
        SolveGlobalVolume(ih2);
    }
    // 뒤집힘 방지 (단방향, 순응도 0): 반대 분할 모서리 사면체의 부피가 휴지의 20% 아래면 20% 로 — 보통 변형(접촉 눌림 8~15%)에는 걸리지 않는다
    for (const Tet& t : guard) {
        Vec3& a = x[t.i[0]]; Vec3& b = x[t.i[1]]; Vec3& cc = x[t.i[2]]; Vec3& d = x[t.i[3]];
        const float sg = t.rest >= 0 ? 1.0f : -1.0f;
        const Vec3 g3 = Cross(b - a, cc - a) * (sg / 6.0f);
        const float C = Dot(g3, d - a) - 0.2f * std::fabs(t.rest);
        if (!(C < 0)) continue;
        const Vec3 g1 = Cross(cc - a, d - a) * (sg / 6.0f);
        const Vec3 g2 = Cross(d - a, b - a) * (sg / 6.0f);
        const Vec3 g0 = -(g1 + g2 + g3);
        const float wg = w[t.i[0]] * Dot(g0, g0) + w[t.i[1]] * Dot(g1, g1) + w[t.i[2]] * Dot(g2, g2) + w[t.i[3]] * Dot(g3, g3);
        if (!(wg > 1e-20f)) continue;
        const float dl = -C / wg;
        a += g0 * (w[t.i[0]] * dl); b += g1 * (w[t.i[1]] * dl); cc += g2 * (w[t.i[2]] * dl); d += g3 * (w[t.i[3]] * dl);
    }
    // 형상 맞춤: 군집 목표 g = c + R·q 쪽으로 같은 비율 s (운동량 보존). 좌표는 군집 첫 입자 기준 상대값 (절대 좌표 반올림 편향 방지),
    // 보정량의 질량 가중 평균을 빼 운동량 변화를 정확히 0 으로
    {
        const float s = std::clamp(p.shapeStiffness, 0.0f, 1.0f);
        if (s > 0) {
            for (Cluster& cl : clusters) {
                const Vec3 ref = x[clIdx[cl.begin]];
                Vec3 cm{};
                for (int j = 0; j < cl.count; ++j) { const int i = clIdx[cl.begin + j]; cm += (x[i] - ref) * mass[i]; }
                cm *= 1.0f / cl.mass;
                M3 A{};
                for (int j = 0; j < cl.count; ++j) {
                    const int i = clIdx[cl.begin + j];
                    const Vec3 d = (x[i] - ref - cm) * mass[i];
                    const Vec3& r = clRel[cl.begin + j];
                    A.c0 += d * r.x; A.c1 += d * r.y; A.c2 += d * r.z;
                }
                ExtractRotation(A, cl.q, 3);
                const M3 R = QToM3(cl.q);
                Vec3 mean{};
                for (int j = 0; j < cl.count; ++j) {
                    const int i = clIdx[cl.begin + j];
                    grad[i] = cm + Mul(R, clRel[cl.begin + j]) - (x[i] - ref);
                    mean += grad[i] * mass[i];
                }
                mean *= 1.0f / cl.mass;
                for (int j = 0; j < cl.count; ++j) {
                    const int i = clIdx[cl.begin + j];
                    x[i] += (grad[i] - mean) * s;
                }
            }
        }
    }
    SolvePins(ih2);
    if (p.volumeMode == SoftVolumeMode::PerTetAndGlobal && !globalFinalOnly) SolveGlobalVolume(ih2);
    if (collideAll || last) Collide(c, e);
    if (last) FinalProject(h, c, e);
}

// 마지막 반복 뒤: 충돌로 눌린 만큼 전체 부피를 한 번 더 맞추고 다시 충돌 (충격 순간 총 부피 오차를 줄인다)
void SoftBody3D::Impl::FinalProject(float h, const EnvCache& c, const SoftEnvironment& e)
{
    if (p.volumeMode == SoftVolumeMode::PerTetAndGlobal || p.volumeMode == SoftVolumeMode::Global) {
        SolveGlobalVolume(1.0f / (h * h));
        Collide(c, e);
    }
}

void SoftBody3D::Impl::Push(int i, const Vec3& n, float depth, const Vec3& vel, float mu, int colId)
{
    if (!(depth > 0) || !std::isfinite(depth)) return;
    x[i] += n * (depth + 1e-6f); // 경계에 딱 붙이면 다음 하위 스텝에 반올림으로 «안» 으로 판정될 수 있어 살짝 밖으로
    ec.push_back({ (static_cast<long long>(i) << 32) | static_cast<unsigned>(colId), ecSeq++, i, n, depth, vel, mu });
}

void SoftBody3D::Impl::PushEmbedded(const int* idx, const float* wt, float den, const Vec3& delta, const Vec3& vel, float mu, int colId)
{
    const float D = Length(delta);
    if (!(D > 1e-9f) || !std::isfinite(D) || !(den > 0)) return;
    const Vec3 n = delta * (1.0f / D);
    for (int k = 0; k < 8; ++k) {
        if (wt[k] <= 0) continue;
        const int i = idx[k];
        const float a = wt[k] * wc[i] / den;
        x[i] += delta * a;
        ec.push_back({ (static_cast<long long>(i) << 32) | static_cast<unsigned>(colId), ecSeq++, i, n, D * a, vel, mu });
    }
}

namespace {
// 점(이전 p0 → 현재 p1, 충돌체 로컬) 을 반지름 infl 만큼 부푼 충돌체 밖으로 내보낼 목표점 (로컬). 선분이 지나간 면도 잡는다 (얇은 장식 관통 방지)
bool ContactTargetLocal(const Shape3D& sh, const Vec3& l0, const Vec3& l1, float infl, Vec3& tl)
{
    tl = l1;
    bool hit = false;
    if (sh.type == Shape3D::Type::Box) {
        // 상자는 «부푼 상자» 가 아니라 가장 가까운 점 거리로 (모서리·꼭짓점에서 반지름보다 먼데 미는 일이 없게).
        // 선분 판정은 상자 자체(부풀리지 않음) 로: 시작이 밖인데 선분이 상자를 지나갔으면 처음 들어간 면 밖 r 로 되돌린다
        const Vec3& h = sh.halfExtents;
        const float r = infl;
        const bool in1 = std::fabs(l1.x) < h.x && std::fabs(l1.y) < h.y && std::fabs(l1.z) < h.z;
        const bool in0 = std::fabs(l0.x) < h.x && std::fabs(l0.y) < h.y && std::fabs(l0.z) < h.z;
        int axis = -1;
        float sgn = 1;
        if (!in0) {
            const Vec3 d = l1 - l0;
            float tEnter = -1e30f, tExit = 1e30f;
            bool miss = false;
            for (int k = 0; k < 3 && !miss; ++k) {
                const float pk = Comp(l0, k), dk = Comp(d, k), hk = Comp(h, k);
                if (std::fabs(dk) < 1e-12f) { if (std::fabs(pk) >= hk) miss = true; continue; }
                const float ta = (-hk - pk) / dk, tb = (hk - pk) / dk;
                if (std::min(ta, tb) > tEnter) { tEnter = std::min(ta, tb); axis = k; sgn = dk > 0 ? -1.0f : 1.0f; }
                tExit = std::min(tExit, std::max(ta, tb));
            }
            if (miss || !(tEnter <= tExit && tEnter >= 0 && tEnter <= 1)) axis = -1;
        } else {
            // 시작부터 안: 시작 위치에서 가장 얕은 면 쪽으로만 (중심을 넘은 점을 반대편으로 밀어 뚫지 않게)
            float best = 1e30f;
            for (int k = 0; k < 3; ++k) {
                const float pen = Comp(h, k) - std::fabs(Comp(l0, k));
                if (pen < best) { best = pen; axis = k; sgn = Comp(l0, k) >= 0 ? 1.0f : -1.0f; }
            }
            if (!in1 && Comp(l1, axis) * sgn >= 0) axis = -1; // 시작 쪽으로 빠져나감 = 정상 (아래 가장 가까운 점 판정으로)
        }
        if (axis >= 0) { SetComp(tl, axis, sgn * (Comp(h, axis) + r)); return true; }
        // 밖: 상자의 가장 가까운 점까지 거리 < r 일 때만, 그 방향으로
        const Vec3 q{ std::clamp(l1.x, -h.x, h.x), std::clamp(l1.y, -h.y, h.y), std::clamp(l1.z, -h.z, h.z) };
        const Vec3 d = l1 - q;
        const float dl = Length(d);
        if (!(dl < r) || dl < 1e-9f) return false;
        tl = q + d * (r / dl);
        return true;
    }
    const float hh = sh.type == Shape3D::Type::Capsule ? sh.halfHeight : 0.0f;
    const float R = sh.radius + infl;
    auto axisPt = [hh](const Vec3& l) { return Vec3{ 0, std::clamp(l.y, -hh, hh), 0 }; };
    const Vec3 a0 = l0 - axisPt(l0);
    float t;
    if (Dot(a0, a0) >= R * R && RayCapsule(l0, l1 - l0, hh, R, t)) {
        const Vec3 hp = l0 + (l1 - l0) * t;
        const Vec3 nl = Normalize(hp - axisPt(hp));
        const float depth = Dot(hp - l1, nl);
        if (depth > 0) { tl = l1 + nl * depth; hit = true; }
    }
    Vec3 d = tl - axisPt(tl);
    const float l2 = Dot(d, d);
    if (l2 < R * R) {
        float l = std::sqrt(l2);
        if (l < 1e-6f) { d = l0 - axisPt(l0); l = Length(d); if (l < 1e-6f) { d = { 1, 0, 0 }; l = 1; } }
        tl = axisPt(tl) + d * (R / l);
        hit = true;
    }
    return hit;
}
} // namespace

// 환경 충돌: 표면 표본 대 지형·컨테이너 (보이는 메시에서 멈춤), 몸 안 구 프록시 대 충돌체 (구 중심 이전→현재 선분 판정)
void SoftBody3D::Impl::Collide(const EnvCache& c, const SoftEnvironment& e)
{
    const bool doHeight = e.height && !(bbMn.y > e.heightMaxHint);
    const bool inside = bbMn.x > e.containerMin.x && bbMn.y > e.containerMin.y && bbMn.z > e.containerMin.z
                        && bbMx.x < e.containerMax.x && bbMx.y < e.containerMax.y && bbMx.z < e.containerMax.z;
    const bool doCont = e.useContainer && !inside;
    if (doHeight || doCont) {
        for (const CSample& cs : csamp) {
            Vec3 xs = EvalX(cs);
            const float den = Den(cs);
            if (doHeight) {
                const float hgt = e.height(xs.x, xs.z);
                if (std::isfinite(hgt) && xs.y < hgt) {
                    // 지형 법선 방향으로 내보내고 그 법선으로 마찰 (경사면에서 수직으로 올리면 미끄러지지 않는다)
                    const float eps = 0.01f;
                    const float dx = (e.height(xs.x + eps, xs.z) - e.height(xs.x - eps, xs.z)) / (2 * eps);
                    const float dz = (e.height(xs.x, xs.z + eps) - e.height(xs.x, xs.z - eps)) / (2 * eps);
                    const Vec3 nrm = Normalize(Vec3{ -dx, 1.0f, -dz });
                    PushEmbedded(cs.idx, cs.wt, den, nrm * ((hgt - xs.y) * nrm.y), {}, p.friction, 6);
                    xs = EvalX(cs);
                }
            }
            if (doCont) {
                const Vec3 t = Max3(e.containerMin, Min3(e.containerMax, xs));
                if (!(t == xs)) {
                    // 축마다 따로 기록 (벽마다 마찰)
                    for (int k = 0; k < 3; ++k) {
                        const float dk = Comp(t, k) - Comp(xs, k);
                        if (dk != 0.0f) PushEmbedded(cs.idx, cs.wt, den, Axis(k) * dk, {}, p.friction, dk > 0 ? 2 * k : 2 * k + 1);
                    }
                }
            }
        }
    }
    if (c.cc.empty() || proxies.empty()) return;
    liveCol.clear();
    livePrev.clear();
    for (size_t k = 0; k < c.cc.size(); ++k) {
        const EnvCache::CC& cc = c.cc[k];
        if (cc.mn.x > bbMx.x || cc.mn.y > bbMx.y || cc.mn.z > bbMx.z || cc.mx.x < bbMn.x || cc.mx.y < bbMn.y || cc.mx.z < bbMn.z) continue;
        liveCol.push_back(static_cast<int>(k));
        // 충돌체의 «이전 자세» (pos − v·h, 회전도 ω·h 만큼 되돌림) — 점의 이전 위치는 이 자세의 로컬로 본다 (빠른 작은 충돌체가 한 하위 스텝에
        // 가운데까지 들어와도 상대 경로로 지나간 것을 잡는다). 충돌체마다 한 번
        const SoftCollider& col = *cc.c;
        PrevPose pp;
        pp.P = cc.P - (col.linVel + Cross(col.angVel, cc.P - col.pos)) * curH;
        pp.Qi = cc.Qi;
        const Vec3 wv = col.angVel * curH;
        const float wl = Length(wv);
        if (wl > 1e-9f) {
            const float sh2 = std::sin(-0.5f * wl) / wl;
            const Quat dq{ wv.x * sh2, wv.y * sh2, wv.z * sh2, std::cos(-0.5f * wl) };
            pp.Qi = QConj(QNormalize(QMul(dq, cc.Q)));
        }
        livePrev.push_back(pp);
    }
    if (liveCol.empty()) return;
    for (const Proxy& pr : proxies) {
        Vec3 xs = EvalX(pr);
        const Vec3 ps = EvalP(pr);
        const float den = Den(pr);
        const float rr = pr.r * proxyScale[&pr - proxies.data()] + p.collisionMargin;
        for (size_t lq = 0; lq < liveCol.size(); ++lq) {
            const int q = liveCol[lq];
            const EnvCache::CC& cc = c.cc[q];
            const Vec3 smn = Min3(ps, xs) - Vec3{ pr.r, pr.r, pr.r }, smx = Max3(ps, xs) + Vec3{ pr.r, pr.r, pr.r };
            if (smn.x > cc.mx.x || smn.y > cc.mx.y || smn.z > cc.mx.z || smx.x < cc.mn.x || smx.y < cc.mn.y || smx.z < cc.mn.z) continue;
            const SoftCollider& col = *cc.c;
            Vec3 tl;
            if (!ContactTargetLocal(col.shape, QRot(livePrev[lq].Qi, ps - livePrev[lq].P), QRot(cc.Qi, xs - cc.P), rr, tl)) continue;
            const Vec3 tw = cc.P + QRot(cc.Q, tl);
            const float mu = col.friction >= 0 ? col.friction : p.friction;
            PushEmbedded(pr.idx, pr.wt, den, tw - xs, col.linVel + Cross(col.angVel, xs - col.pos), mu, 7 + q);
            xs = EvalX(pr); // 다음 충돌체는 옮긴 위치로 (같은 점을 두 번 밀어 힘을 더하지 않게)
        }
    }
}

// 환경 정지 마찰 (EndSubstep 앞). 몸 세계는 몸끼리 정지 마찰 전에 먼저 부르고 (환경에 붙은 꼭짓점은 몸끼리 마찰이 옮기지 않는다) staticDone 을 세운다
void SoftBody3D::Impl::EnvStaticFriction(float h)
{
    const int n = N();
    envStuck.assign(static_cast<size_t>(n), 0);
    // 환경 접촉: (입자, 충돌체) 별로 합친다
    if (!ec.empty()) std::sort(ec.begin(), ec.end(), [](const EC& a, const EC& b) { return a.key != b.key ? a.key < b.key : a.seq < b.seq; });
    // 정지 마찰 (위치 단계, Macklin 등 2014): 휴지 접촉(법선 상대 속도 < 0.1 m/s + |g|·h — 충격 순간은 운동 마찰만)의 이번 하위 스텝 접선 이동
    // (충돌체 움직임 빼고) 이 μ·법선 보정량보다 작으면 되돌린다 — 경사면에 가만히 머문다.
    // 판정은 접촉 묶음(같은 지형·벽·충돌체) 단위: 질량 가중 접선 이동 «크기» 합 < μ·질량 가중 법선 보정 합이면 묶음 전체를 붙인다 (정상 상태에서 이 비율이
    // 경사 tanθ — 입자 하나씩 보면 법선 하중이 적은 가장자리 입자가 먼저 미끄러져 몸 전체가 기어 내려갔다: μ 0.5·20° 에서 36 mm/s). 벡터 합이면 벽에 눌려
    // 사방으로 퍼지는 이동이 서로 지워져 묶음이 붙어 버려 표준 접촉이 딱딱해졌다 (두께 감소 9.9 → 7.9%). 묶음이 원뿔 밖이면 입자별 판정.
    // 한 입자가 여러 충돌체에 닿아도 한 번만 되돌린다
    if (!ec.empty()) {
        int colMax = 0;
        for (const EC& q : ec) colMax = std::max(colMax, static_cast<int>(q.key & 0xffffffffLL) + 1);
        sfT.assign(static_cast<size_t>(colMax), 0.0f);
        sfN.assign(static_cast<size_t>(colMax), 0.0f);
        sfMu.assign(static_cast<size_t>(colMax), 0.0f);
        sfDt.clear();
        const float vStick = 0.1f + Length(p.gravity) * h;
        for (size_t k = 0; k < ec.size();) {
            size_t e = k;
            float d = 0;
            while (e < ec.size() && ec[e].key == ec[k].key) d += ec[e++].d;
            const EC& last = ec[e - 1];
            const int i = last.i, col = static_cast<int>(last.key & 0xffffffffLL);
            const Vec3 disp = x[i] - prev[i] - last.vel * h;
            const Vec3 dt = disp - last.n * Dot(disp, last.n);
            const bool resting = std::fabs(Dot(v[i] - last.vel, last.n)) < vStick; // v = 이번 하위 스텝 예측 속도
            sfDt.push_back({ dt, resting ? d : -1.0f });
            if (resting) {
                sfT[col] += Length(dt) * mass[i];
                sfN[col] += d * mass[i];
                sfMu[col] = last.mu;
            }
            k = e;
        }
        size_t m2 = 0;
        int lastI = -1;
        for (size_t k = 0; k < ec.size(); ++m2) {
            size_t e = k;
            while (e < ec.size() && ec[e].key == ec[k].key) ++e;
            const EC& last = ec[e - 1];
            const int i = last.i, col = static_cast<int>(last.key & 0xffffffffLL);
            const Vec3& dt = sfDt[m2].first;
            const float d = sfDt[m2].second;
            if (i != lastI && d >= 0 && (sfT[col] < sfMu[col] * sfN[col] || Length(dt) < last.mu * d)) { x[i] -= dt; lastI = i; envStuck[i] = 1; }
            k = e;
        }
    }
}

void SoftBody3D::Impl::EndSubstep(float h)
{
    const int n = N();
    const float ih = 1.0f / h;
    // NaN·무한대: 몸 전체를 하위 스텝 시작 위치로 되돌리고 멈춘다
    bool bad = false;
    for (int i = 0; i < n && !bad; ++i) bad = !Finite(x[i]);
    if (bad) {
        for (int i = 0; i < n; ++i) { x[i] = Finite(prev[i]) ? prev[i] : rigid.com; v[i] = {}; }
        ++recovered;
        ec.clear();
        staticDone = false;
        time += h;
        return;
    }
    if (!staticDone) EnvStaticFriction(h);
    staticDone = false;
    for (int i = 0; i < n; ++i) v[i] = (x[i] - prev[i]) * ih;
    // 운동 마찰 (속도 단계 쿨롱: 법선 힘 ≈ m·보정량/h²)
    if (!ec.empty()) {
        size_t k = 0;
        while (k < ec.size()) {
            size_t e = k;
            float d = 0;
            while (e < ec.size() && ec[e].key == ec[k].key) d += ec[e++].d;
            const EC& last = ec[e - 1];
            const int i = last.i;
            Vec3 vr = v[i] - last.vel;
            const float vn = Dot(vr, last.n);
            if (vn < 0) vr -= last.n * vn;
            const Vec3 vt = vr - last.n * Dot(vr, last.n);
            const float lt = Length(vt);
            if (lt > 1e-9f) vr -= vt * (std::min(last.mu * d * ih, lt) / lt);
            v[i] = last.vel + vr;
            k = e;
        }
    }
    // 강체 성분: 무게중심·속도·각속도
    Vec3 xc{}, vc{};
    float M = 0;
    for (int i = 0; i < n; ++i) { xc += x[i] * mass[i]; vc += v[i] * mass[i]; M += mass[i]; }
    xc *= 1.0f / M; vc *= 1.0f / M;
    Vec3 L{};
    M3 I{};
    for (int i = 0; i < n; ++i) {
        const Vec3 r = x[i] - xc;
        L += Cross(r, v[i] - vc) * mass[i];
        const float rr = Dot(r, r), mi = mass[i];
        I.c0 += Vec3{ rr - r.x * r.x, -r.y * r.x, -r.z * r.x } * mi;
        I.c1 += Vec3{ -r.x * r.y, rr - r.y * r.y, -r.z * r.y } * mi;
        I.c2 += Vec3{ -r.x * r.z, -r.y * r.z, rr - r.z * r.z } * mi;
    }
    M3 Ii;
    Vec3 om{};
    if (Inverse3(I, Ii)) om = Mul(Ii, L);
    // 상대 감쇠: 강체 운동에서 벗어난 속도
    if (p.relativeDamping > 0 && n > 1) {
        const float k = 1.0f - std::exp(-p.relativeDamping * h);
        for (int i = 0; i < n; ++i) v[i] += (vc + Cross(om, x[i] - xc) - v[i]) * k;
    }
    // 강체 구동: 평균 선·각속도만 목표로 (변형 성분은 그대로). 머리 방향 구동은 각속도 목표를 정한다
    Vec3 angTarget = driveAng;
    float kA = kAng;
    if (headRegion >= 0 && headRegion < static_cast<int>(regions.size())) {
        const Region& rg = regions[headRegion];
        Vec3 c{};
        for (int i : rg.idx) c += x[i] * mass[i];
        c *= 1.0f / rg.mass;
        M3 A{};
        for (size_t k = 0; k < rg.idx.size(); ++k) {
            const Vec3 d = (x[rg.idx[k]] - c) * mass[rg.idx[k]];
            const Vec3& r = rg.rel[k];
            A.c0 += d * r.x; A.c1 += d * r.y; A.c2 += d * r.z;
        }
        ExtractRotation(A, rg.q, 2);
        const Vec3 cf = QRot(rg.q, { 1, 0, 0 }), cu = QRot(rg.q, { 0, 1, 0 });
        angTarget = (Cross(cf, headFwd) + Cross(cu, headUp)) * headK;
        if (!driveOn) kA = 10.0f;
    }
    if (driveOn || headRegion >= 0) {
        const Vec3 dv = driveOn ? (driveVel - vc) * (1.0f - std::exp(-kLin * h)) : Vec3{};
        const Vec3 dw = (angTarget - om) * (1.0f - std::exp(-kA * h));
        for (int i = 0; i < n; ++i) v[i] += dv + Cross(dw, x[i] - xc);
        vc += dv;
        om += dw;
    }
    const float g = p.damping > 0 ? std::exp(-p.damping * h) : 1.0f;
    const float vmax2 = p.maxSpeed * p.maxSpeed;
    for (int i = 0; i < n; ++i) {
        v[i] *= g;
        const float s2 = Dot(v[i], v[i]);
        if (s2 > vmax2) v[i] *= p.maxSpeed / std::sqrt(s2);
    }
    // 군집 회전 (원래 휴지 → 현재): 비등방 항력·표면 법선·부착점용
    for (Cluster& cl : clusters) {
        const Vec3 ref = x[clIdx[cl.begin]];
        Vec3 cm{};
        for (int j = 0; j < cl.count; ++j) { const int i = clIdx[cl.begin + j]; cm += (x[i] - ref) * mass[i]; }
        cm *= 1.0f / cl.mass;
        M3 A{};
        for (int j = 0; j < cl.count; ++j) {
            const int i = clIdx[cl.begin + j];
            const Vec3 d = (x[i] - ref - cm) * mass[i];
            const Vec3& r = clRelOrig[cl.begin + j];
            A.c0 += d * r.x; A.c1 += d * r.y; A.c2 += d * r.z;
        }
        ExtractRotation(A, cl.q0, 2);
    }
    // 강체 상태
    {
        M3 A{};
        for (int i = 0; i < n; ++i) {
            const Vec3 d = (x[i] - xc) * mass[i];
            const Vec3 r = restOrig[i] - restCom0;
            A.c0 += d * r.x; A.c1 += d * r.y; A.c2 += d * r.z;
        }
        ExtractRotation(A, rigid.rot, 2);
        rigid.com = xc;
        rigid.vel = vc * g;
        rigid.angVel = om * g;
    }
    time += h;
}

// 원래 휴지 공간 점의 매립 (격자 = 셀 삼선형, 사면체 = 가장 안쪽 사면체 무게중심 좌표)
bool SoftBody3D::Impl::Embed(const Vec3& r, int* id, float* wt) const
{
    bool clamped = false;
    for (int c = 0; c < 8; ++c) { id[c] = 0; wt[c] = 0.0f; }
    if (lattice) {
        const Vec3 g{ (r.x - origin.x) / spacing.x, (r.y - origin.y) / spacing.y, (r.z - origin.z) / spacing.z };
        int ci = std::clamp(static_cast<int>(std::floor(g.x)), 0, nx - 1);
        int cj = std::clamp(static_cast<int>(std::floor(g.y)), 0, ny - 1);
        int ck = std::clamp(static_cast<int>(std::floor(g.z)), 0, nz - 1);
        if (!cellKept[ci + nx * (cj + ny * ck)]) {
            float bd = 1e30f;
            for (int k = 0; k < nz; ++k)
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        if (!cellKept[i + nx * (j + ny * k)]) continue;
                        const Vec3 dd = Hadamard(Vec3{ i + 0.5f - g.x, j + 0.5f - g.y, k + 0.5f - g.z }, spacing);
                        const float d2 = Dot(dd, dd);
                        if (d2 < bd) { bd = d2; ci = i; cj = j; ck = k; }
                    }
        }
        // 셀 안으로 자른다 (외삽 없음 — 셀 밖 정점이 변형 때 튀지 않게)
        const float rx = g.x - ci, ry = g.y - cj, rz = g.z - ck;
        const float fx = std::clamp(rx, 0.0f, 1.0f), fy = std::clamp(ry, 0.0f, 1.0f), fz = std::clamp(rz, 0.0f, 1.0f);
        const float tol = 1e-3f;
        clamped = std::fabs(rx - fx) > tol || std::fabs(ry - fy) > tol || std::fabs(rz - fz) > tol;
        const int NX = nx + 1, NY = ny + 1;
        for (int c = 0; c < 8; ++c) {
            const int dx = c & 1, dy = (c >> 1) & 1, dz = (c >> 2) & 1;
            id[c] = nodeParticle[(ci + dx) + NX * ((cj + dy) + NY * (ck + dz))];
            wt[c] = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy) * (dz ? fz : 1 - fz);
        }
    } else {
        float bestMin = -1e30f;
        for (const Tet& t : tets) {
            const Vec3& a = restOrig[t.i[0]];
            const M3 E{ restOrig[t.i[1]] - a, restOrig[t.i[2]] - a, restOrig[t.i[3]] - a };
            M3 Ei;
            if (!Inverse3(E, Ei)) continue;
            const Vec3 b = Mul(Ei, r - a);
            const float b0 = 1 - b.x - b.y - b.z;
            const float mn = std::min(std::min(b0, b.x), std::min(b.y, b.z));
            if (mn > bestMin) {
                bestMin = mn;
                for (int k = 0; k < 4; ++k) id[k] = t.i[k];
                wt[0] = b0; wt[1] = b.x; wt[2] = b.y; wt[3] = b.z;
            }
        }
        // 음수 무게중심 좌표를 0 으로 자르고 다시 정규화
        if (bestMin < -1e-3f) clamped = true;
        float sum = 0;
        for (int k = 0; k < 4; ++k) { wt[k] = std::max(wt[k], 0.0f); sum += wt[k]; }
        if (sum > 1e-9f) for (int k = 0; k < 4; ++k) wt[k] /= sum;
    }
    return clamped;
}

// ─────────────────────────────────────────────────────────────────────────────
SoftBody3D::SoftBody3D() : m(std::make_unique<Impl>()) {}
SoftBody3D::~SoftBody3D() = default;
SoftBody3D::SoftBody3D(SoftBody3D&&) noexcept = default;
SoftBody3D& SoftBody3D::operator=(SoftBody3D&&) noexcept = default;

bool SoftBody3D::CreateFromMesh(const Vec3* vertsIn, int vertCount, const uint32_t* indices, int indexCount,
                                const SoftLatticeDesc& d, const SoftBodyParams& params, size_t vstride)
{
    if (!m) m = std::make_unique<Impl>();
    *m = Impl{};
    m->p = params;
    if (!vertsIn || vertCount <= 0 || !(params.totalMass > 0) || !std::isfinite(params.totalMass)) return false;
    // 정점 간격(stride) 이 다르면 모아 둔다
    std::vector<Vec3> vbuf;
    const Vec3* verts = vertsIn;
    if (vstride != sizeof(Vec3) && vstride != 0) {
        vbuf.resize(vertCount);
        for (int i = 0; i < vertCount; ++i) vbuf[i] = *reinterpret_cast<const Vec3*>(reinterpret_cast<const unsigned char*>(vertsIn) + vstride * static_cast<size_t>(i));
        verts = vbuf.data();
    }
    // 유효 삼각형
    std::vector<int> tri;
    if (indices) {
        for (int t = 0; t + 2 < indexCount; t += 3) {
            const uint32_t a = indices[t], b = indices[t + 1], c = indices[t + 2];
            if (a < static_cast<uint32_t>(vertCount) && b < static_cast<uint32_t>(vertCount) && c < static_cast<uint32_t>(vertCount))
                tri.insert(tri.end(), { static_cast<int>(a), static_cast<int>(b), static_cast<int>(c) });
        }
    }
    Vec3 mn = verts[0], mx = verts[0];
    for (int i = 1; i < vertCount; ++i) { mn = Min3(mn, verts[i]); mx = Max3(mx, verts[i]); }
    if (!Finite(mn) || !Finite(mx)) return false;
    mn -= Abs3(d.padding);
    mx += Abs3(d.padding);
    const float minT = std::max(d.minThickness, 1e-4f);
    for (int k = 0; k < 3; ++k) {
        const float ext = Comp(mx, k) - Comp(mn, k);
        if (ext < minT) { const float c = 0.5f * (Comp(mx, k) + Comp(mn, k)); SetComp(mn, k, c - 0.5f * minT); SetComp(mx, k, c + 0.5f * minT); }
    }
    Impl& s = *m;
    int n3[3] = { std::max(1, d.cellsX), std::max(1, d.cellsY), std::max(1, d.cellsZ) };
    if (d.targetCellSize > 0)
        for (int k = 0; k < 3; ++k) n3[k] = std::max(1, static_cast<int>(std::lround((Comp(mx, k) - Comp(mn, k)) / d.targetCellSize)));
    for (int k = 0; k < 3; ++k) n3[k] = std::min(n3[k], 64);
    s.lattice = true;
    s.nx = n3[0]; s.ny = n3[1]; s.nz = n3[2];
    s.origin = mn;
    s.spacing = { (mx.x - mn.x) / s.nx, (mx.y - mn.y) / s.ny, (mx.z - mn.z) / s.nz };
    const int cellCount = s.nx * s.ny * s.nz;
    auto cellId = [&](int i, int j, int k) { return i + s.nx * (j + s.ny * k); };
    auto cellCenter = [&](int i, int j, int k) { return s.origin + Hadamard(s.spacing, Vec3{ i + 0.5f, j + 0.5f, k + 0.5f }); };
    s.cellKept.assign(cellCount, 0);
    auto cellRange = [&](const Vec3& lo, const Vec3& hi, int out[6]) {
        for (int k = 0; k < 3; ++k) {
            const float sp = Comp(s.spacing, k), o = Comp(s.origin, k);
            out[k] = std::clamp(static_cast<int>(std::floor((Comp(lo, k) - o) / sp - 1e-4f)), 0, n3[k] - 1);
            out[k + 3] = std::clamp(static_cast<int>(std::floor((Comp(hi, k) - o) / sp + 1e-4f)), 0, n3[k] - 1);
        }
    };
    const Vec3 halfCell = s.spacing * 0.5f + Vec3{ 1e-6f, 1e-6f, 1e-6f };
    // 셀별 삼각형 목록 (표면 셀 판정 + 나중에 입자 근처 광선·최근접 검색을 셀 안에서만)
    std::vector<std::vector<int>> cellTris(cellCount);
    if (!tri.empty()) {
        // 삼각형과 실제로 겹치는 셀 (분리축 판정) = 1
        for (size_t t = 0; t < tri.size(); t += 3) {
            const Vec3& a = verts[tri[t]]; const Vec3& b = verts[tri[t + 1]]; const Vec3& c = verts[tri[t + 2]];
            int r[6];
            cellRange(Min3(a, Min3(b, c)), Max3(a, Max3(b, c)), r);
            for (int k = r[2]; k <= r[5]; ++k)
                for (int j = r[1]; j <= r[4]; ++j)
                    for (int i = r[0]; i <= r[3]; ++i)
                        if (TriBoxOverlap(cellCenter(i, j, k), halfCell, a, b, c)) {
                            s.cellKept[cellId(i, j, k)] = 1;
                            cellTris[cellId(i, j, k)].push_back(static_cast<int>(t));
                        }
        }
        // 삼각형 없는 셀은 중심 감김수로 안쪽(= 2, 꽉 참)
        if (d.insideTest)
            for (int k = 0; k < s.nz; ++k)
                for (int j = 0; j < s.ny; ++j)
                    for (int i = 0; i < s.nx; ++i)
                        if (!s.cellKept[cellId(i, j, k)] && std::fabs(WindingNumber(cellCenter(i, j, k), verts, tri)) > 0.5f) s.cellKept[cellId(i, j, k)] = 2;
    } else {
        for (int v = 0; v < vertCount; ++v) {
            int r[6];
            cellRange(verts[v], verts[v], r);
            s.cellKept[cellId(r[0], r[1], r[2])] = 1;
        }
    }
    // 가장 큰 연결 덩어리 (면 이웃)
    if (d.keepLargestComponent) {
        std::vector<int> comp(cellCount, -1), stack;
        int bestComp = -1, bestSize = 0, nc = 0;
        for (int c0 = 0; c0 < cellCount; ++c0) {
            if (!s.cellKept[c0] || comp[c0] >= 0) continue;
            int size = 0;
            stack.push_back(c0);
            comp[c0] = nc;
            while (!stack.empty()) {
                const int c = stack.back();
                stack.pop_back();
                ++size;
                const int i = c % s.nx, j = (c / s.nx) % s.ny, k = c / (s.nx * s.ny);
                const int nb[6][3] = { { i - 1, j, k }, { i + 1, j, k }, { i, j - 1, k }, { i, j + 1, k }, { i, j, k - 1 }, { i, j, k + 1 } };
                for (const auto& q : nb) {
                    if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[0] >= s.nx || q[1] >= s.ny || q[2] >= s.nz) continue;
                    const int cn = cellId(q[0], q[1], q[2]);
                    if (s.cellKept[cn] && comp[cn] < 0) { comp[cn] = nc; stack.push_back(cn); }
                }
            }
            if (size > bestSize) { bestSize = size; bestComp = nc; }
            ++nc;
        }
        for (int c = 0; c < cellCount; ++c) if (s.cellKept[c] && comp[c] != bestComp) s.cellKept[c] = 0;
    }
    int kept = 0;
    for (int c : s.cellKept) kept += c ? 1 : 0;
    if (kept == 0) { *m = Impl{}; return false; }
    // 셀 찬 비율 (감김수 표본, 최소 0.15 — 얇은 지느러미 셀도 질량을 조금)
    std::vector<float> frac(cellCount, 0.0f);
    float fracSum = 0;
    const int gs = std::clamp(d.fillSamples, 1, 6);
    for (int k = 0; k < s.nz; ++k)
        for (int j = 0; j < s.ny; ++j)
            for (int i = 0; i < s.nx; ++i) {
                const int c = cellId(i, j, k);
                if (!s.cellKept[c]) continue;
                float f = 1.0f;
                if (!tri.empty() && s.cellKept[c] == 1) { // 안쪽 셀(2)은 표본 없이 꽉 참
                    int in = 0;
                    for (int a = 0; a < gs; ++a)
                        for (int b = 0; b < gs; ++b)
                            for (int e = 0; e < gs; ++e) {
                                const Vec3 q = s.origin + Hadamard(s.spacing, Vec3{ i + (a + 0.5f) / gs, j + (b + 0.5f) / gs, k + (e + 0.5f) / gs });
                                if (std::fabs(WindingNumber(q, verts, tri)) > 0.5f) ++in;
                            }
                    f = std::max(0.15f, static_cast<float>(in) / static_cast<float>(gs * gs * gs));
                }
                frac[c] = f;
                fracSum += f;
            }
    // 꼭짓점 → 입자 (노드 번호 순서라 결정론적)
    const int NX = s.nx + 1, NY = s.ny + 1, NZ = s.nz + 1;
    auto nodeId = [&](int i, int j, int k) { return i + NX * (j + NY * k); };
    s.nodeParticle.assign(NX * NY * NZ, -1);
    for (int k = 0; k < s.nz; ++k)
        for (int j = 0; j < s.ny; ++j)
            for (int i = 0; i < s.nx; ++i)
                if (s.cellKept[cellId(i, j, k)])
                    for (int c = 0; c < 8; ++c) s.nodeParticle[nodeId(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1))] = 0;
    int np = 0;
    for (int k = 0; k < NZ; ++k)
        for (int j = 0; j < NY; ++j)
            for (int i = 0; i < NX; ++i) {
                int& id = s.nodeParticle[nodeId(i, j, k)];
                if (id < 0) continue;
                id = np++;
                s.x.push_back(s.origin + Hadamard(s.spacing, Vec3{ float(i), float(j), float(k) }));
            }
    s.mass.assign(np, 0.0f);
    static const int kTetEven[5][4] = { { 1, 2, 4, 7 }, { 0, 1, 2, 4 }, { 3, 1, 2, 7 }, { 5, 1, 4, 7 }, { 6, 2, 4, 7 } };
    static const int kTetOdd[5][4] = { { 0, 3, 5, 6 }, { 1, 0, 3, 5 }, { 2, 0, 3, 6 }, { 4, 0, 5, 6 }, { 7, 3, 5, 6 } };
    std::vector<long long> pairs;
    for (int k = 0; k < s.nz; ++k)
        for (int j = 0; j < s.ny; ++j)
            for (int i = 0; i < s.nx; ++i) {
                const int cid = cellId(i, j, k);
                if (!s.cellKept[cid]) continue;
                const float cellMass = params.totalMass * frac[cid] / fracSum;
                int c8[8];
                for (int c = 0; c < 8; ++c) {
                    c8[c] = s.nodeParticle[nodeId(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1))];
                    s.mass[c8[c]] += cellMass * 0.125f;
                }
                const auto& tt = ((i + j + k) & 1) ? kTetOdd : kTetEven;
                for (int t = 0; t < 5; ++t) s.tets.push_back({ { c8[tt[t][0]], c8[tt[t][1]], c8[tt[t][2]], c8[tt[t][3]] }, 0, 0 });
                // 반대 분할의 모서리 사면체 4개 = 뒤집힘 방지 (5-사면체 분할의 가운데 사면체 꼭짓점 4곳은 모서리 사면체가 없어, 그 꼭짓점이 셀을 뚫고 넘어가
                // 모서리가 뒤집힌 채 굳을 수 있었다 — 무리에서 접힌 젤리 물고기가 형상 오차 38% 로 남아 스스로 기어감)
                const auto& gt = ((i + j + k) & 1) ? kTetEven : kTetOdd;
                for (int t = 1; t < 5; ++t) s.guard.push_back({ { c8[gt[t][0]], c8[gt[t][1]], c8[gt[t][2]], c8[gt[t][3]] }, 0, 0 });
                s.cellCorners.insert(s.cellCorners.end(), c8, c8 + 8);
                for (int a = 0; a < 8; ++a)
                    for (int b = a + 1; b < 8; ++b) {
                        const int bits = ((a ^ b) & 1) + (((a ^ b) >> 1) & 1) + (((a ^ b) >> 2) & 1);
                        if (bits > 1 + std::clamp(d.diagonals, 0, 2)) continue;
                        const int lo = std::min(c8[a], c8[b]), hi = std::max(c8[a], c8[b]);
                        pairs.push_back((static_cast<long long>(lo) << 32) | static_cast<unsigned>(hi));
                    }
            }
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    for (long long pr : pairs) s.dist.push_back({ static_cast<int>(pr >> 32), static_cast<int>(pr & 0xffffffff), 0, 0, 0, 0 });
    // 겹치는 군집: 2×2×2 셀 블록
    const int bx = std::max(1, s.nx - 1), by = std::max(1, s.ny - 1), bz = std::max(1, s.nz - 1);
    std::vector<std::vector<int>> seen;
    for (int k = 0; k < bz; ++k)
        for (int j = 0; j < by; ++j)
            for (int i = 0; i < bx; ++i) {
                std::vector<int> set;
                for (int dk = 0; dk < std::min(2, s.nz); ++dk)
                    for (int dj = 0; dj < std::min(2, s.ny); ++dj)
                        for (int di = 0; di < std::min(2, s.nx); ++di) {
                            if (!s.cellKept[cellId(i + di, j + dj, k + dk)]) continue;
                            for (int c = 0; c < 8; ++c) set.push_back(s.nodeParticle[nodeId(i + di + (c & 1), j + dj + ((c >> 1) & 1), k + dk + ((c >> 2) & 1))]);
                        }
                std::sort(set.begin(), set.end());
                set.erase(std::unique(set.begin(), set.end()), set.end());
                if (set.size() < 4 || std::find(seen.begin(), seen.end(), set) != seen.end()) continue;
                seen.push_back(set);
                s.clusters.push_back({ static_cast<int>(s.clIdx.size()), static_cast<int>(set.size()), 0, {}, {} });
                s.clIdx.insert(s.clIdx.end(), set.begin(), set.end());
            }
    // 입자 → 보이는 표면 부호 거리 (안쪽 +). 꼭짓점이 표면 밖이면 음수 여유 = 그만큼 파고들어 보이는 메시가 닿는다
    s.Finalize();
    if (!params.surfaceMargins || tri.empty()) return true;
    // ── 보이는 표면 표본: 같은 위치 정점은 하나로, 많으면 고르게 솎는다 (정점 순서 기준 — 결정론) ──
    std::vector<Vec3> uniq;
    {
        std::vector<int> order(vertCount);
        for (int i = 0; i < vertCount; ++i) order[i] = i;
        const float qz = std::max(1e-7f, 1e-5f * Length(mx - mn));
        auto key = [&](int i, int k) { return std::llround(Comp(verts[i], k) / qz); };
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            for (int k = 0; k < 3; ++k) if (key(a, k) != key(b, k)) return key(a, k) < key(b, k);
            return a < b;
        });
        std::vector<char> dup(vertCount, 0);
        for (int k = 1; k < vertCount; ++k)
            if (key(order[k], 0) == key(order[k - 1], 0) && key(order[k], 1) == key(order[k - 1], 1) && key(order[k], 2) == key(order[k - 1], 2)) dup[order[k]] = 1;
        for (int i = 0; i < vertCount; ++i) if (!dup[i]) uniq.push_back(verts[i]);
    }
    if (d.contactSamples > 0) {
        const size_t want = static_cast<size_t>(d.contactSamples);
        const double stride = uniq.size() > want ? static_cast<double>(uniq.size()) / static_cast<double>(want) : 1.0;
        for (double f = 0; f < static_cast<double>(uniq.size()); f += stride) {
            Impl::CSample cs;
            s.Embed(uniq[static_cast<size_t>(f)], cs.idx, cs.wt);
            s.csamp.push_back(cs);
        }
    }
    // ── 몸 안 구 프록시 (탐욕 덮기) ──
    // 후보: 메시 경계 안 규칙 점 중 감김수로 안쪽인 것, 반지름 = 표면까지 최근접 거리 (구 전체가 보이는 메시 안).
    // 덮을 점: 고유 정점 + 삼각형 무게중심. 점 s 가 구 (c, r) 로 덮임 = |s − c| ≤ r + 허용 오차 (구 표면에서 오차 안).
    // 가장 많은 미덮음 점을 덮는 후보부터 고른다 (같으면 큰 구). 덮을 수 없는 점(얇은 지느러미 끝 등)은 남는다
    {
        Vec3 vmn = verts[0], vmx = verts[0];
        for (int i = 1; i < vertCount; ++i) { vmn = Min3(vmn, verts[i]); vmx = Max3(vmx, verts[i]); }
        const Vec3 ve = vmx - vmn;
        const float minExt = std::max(1e-5f, std::min(ve.x, std::min(ve.y, ve.z))), maxExt = std::max(ve.x, std::max(ve.y, ve.z));
        const float tol = d.proxyTolerance > 0 ? d.proxyTolerance : std::min(0.15f * minExt, 0.003f); // 자동: 3 mm 와 가장 얇은 경계의 15% 중 작은 값
        const float step = std::max(minExt / 5.0f, maxExt / 45.0f);
        std::vector<Vec3> cc;
        std::vector<float> cr;
        for (float z = vmn.z + 0.5f * step; z < vmx.z; z += step)
            for (float y = vmn.y + 0.5f * step; y < vmx.y; y += step)
                for (float xx = vmn.x + 0.5f * step; xx < vmx.x; xx += step) {
                    const Vec3 q{ xx, y, z };
                    if (std::fabs(WindingNumber(q, verts, tri)) <= 0.5f) continue;
                    float best = 1e30f;
                    for (size_t t = 0; t < tri.size(); t += 3) {
                        const Vec3 c = ClosestOnTri(q, verts[tri[t]], verts[tri[t + 1]], verts[tri[t + 2]]);
                        best = std::min(best, Dot(c - q, c - q));
                    }
                    const float r = std::sqrt(best);
                    if (r < 0.5f * tol) continue; // 아주 작은 구는 상대 몸 구 사이 틈으로 들어간다 — 반지름 하한
                    cc.push_back(q);
                    cr.push_back(r);
                }
        // 표면 점에서 안쪽 법선 방향으로 여러 깊이(허용 오차의 1·2·4·8·16배, 가장 얇은 경계의 절반까지) — 끝(코·꼬리)과 얇은 몸 가운데 면에 꼭 맞는 후보
        {
            std::vector<Vec3> vn(vertCount, Vec3{});
            double vol6 = 0;
            for (size_t t = 0; t < tri.size(); t += 3) vol6 += Dot(verts[tri[t]], Cross(verts[tri[t + 1]], verts[tri[t + 2]]));
            const float orient = vol6 >= 0 ? 1.0f : -1.0f;
            for (size_t t = 0; t < tri.size(); t += 3) {
                const Vec3 nn = Cross(verts[tri[t + 1]] - verts[tri[t]], verts[tri[t + 2]] - verts[tri[t]]) * orient;
                vn[tri[t]] += nn; vn[tri[t + 1]] += nn; vn[tri[t + 2]] += nn;
            }
            std::vector<char> used(vertCount, 0);
            const float qz = std::max(1e-7f, 1e-5f * maxExt);
            std::vector<long long> seenKey;
            for (int i = 0; i < vertCount; ++i) {
                const long long key = std::llround(verts[i].x / qz) * 73856093LL ^ std::llround(verts[i].y / qz) * 19349663LL ^ std::llround(verts[i].z / qz) * 83492791LL;
                if (std::find(seenKey.begin(), seenKey.end(), key) != seenKey.end()) continue;
                seenKey.push_back(key);
                const Vec3 nrm = Normalize(vn[i]);
                if (!(Length(nrm) > 0.5f)) continue;
                for (float dpt = tol; dpt <= 0.5f * minExt + 1e-6f; dpt *= 1.5f) {
                    const Vec3 q = verts[i] - nrm * dpt;
                    if (std::fabs(WindingNumber(q, verts, tri)) <= 0.5f) break;
                    float best = 1e30f;
                    for (size_t t = 0; t < tri.size(); t += 3) {
                        const Vec3 c = ClosestOnTri(q, verts[tri[t]], verts[tri[t + 1]], verts[tri[t + 2]]);
                        best = std::min(best, Dot(c - q, c - q));
                    }
                    const float r = std::sqrt(best);
                    if (r < 0.5f * tol) continue; // 아주 작은 구는 상대 몸 구 사이 틈으로 들어간다 — 반지름 하한
                    cc.push_back(q);
                    cr.push_back(r);
                }
                // 가운데 면 (얇은 몸): 두께 절반 깊이
                const Vec3 q = verts[i] - nrm * (0.5f * minExt);
                if (std::fabs(WindingNumber(q, verts, tri)) > 0.5f) {
                    float best = 1e30f;
                    for (size_t t = 0; t < tri.size(); t += 3) {
                        const Vec3 c = ClosestOnTri(q, verts[tri[t]], verts[tri[t + 1]], verts[tri[t + 2]]);
                        best = std::min(best, Dot(c - q, c - q));
                    }
                    if (std::sqrt(best) >= 0.5f * tol) { cc.push_back(q); cr.push_back(std::sqrt(best)); }
                }
            }
        }
        std::vector<Vec3> pts = uniq;
        // 삼각형마다 무게중심·변 중점 3·안쪽 점 3 (2/3,1/6,1/6) 도 덮어야 할 점 — 정점만 덮으면 큰 삼각형 가운데가 허용 오차를 넘었다
        for (size_t t = 0; t < tri.size(); t += 3) {
            const Vec3& a = verts[tri[t]]; const Vec3& b = verts[tri[t + 1]]; const Vec3& c = verts[tri[t + 2]];
            pts.push_back((a + b + c) * (1.0f / 3.0f));
            pts.push_back((a + b) * 0.5f); pts.push_back((b + c) * 0.5f); pts.push_back((c + a) * 0.5f);
            pts.push_back(a * (2.0f / 3.0f) + (b + c) * (1.0f / 6.0f));
            pts.push_back(b * (2.0f / 3.0f) + (c + a) * (1.0f / 6.0f));
            pts.push_back(c * (2.0f / 3.0f) + (a + b) * (1.0f / 6.0f));
        }
        // 몸 안 점(후보 자리)도 덮는다 — 표면만 덮으면 구들이 껍질처럼 놓여 속이 비고, 두 몸의 껍질이 서로 비껴 지나가면 막을 것이 없다
        pts.insert(pts.end(), cc.begin(), cc.end());
        std::vector<std::vector<int>> cover(cc.size());
        for (size_t k = 0; k < cc.size(); ++k) {
            const float lim = cr[k] + tol, lim2 = lim * lim;
            for (size_t pi = 0; pi < pts.size(); ++pi) if (Dot(pts[pi] - cc[k], pts[pi] - cc[k]) <= lim2) cover[k].push_back(static_cast<int>(pi));
        }
        std::vector<char> covered(pts.size(), 0);
        const int maxP = std::max(1, d.maxProxies);
        std::vector<int> chosen;
        while (static_cast<int>(chosen.size()) < maxP) {
            int bestK = -1, bestN = 0;
            for (size_t k = 0; k < cc.size(); ++k) {
                int nn = 0;
                for (int pi : cover[k]) nn += covered[pi] ? 0 : 1;
                if (nn > bestN || (nn == bestN && nn > 0 && cr[k] > cr[bestK])) { bestN = nn; bestK = static_cast<int>(k); }
            }
            if (bestK < 0 || bestN == 0) break;
            for (int pi : cover[bestK]) covered[pi] = 1;
            chosen.push_back(bestK);
        }
        for (int k : chosen) {
            Impl::Proxy pr;
            s.Embed(cc[k], pr.idx, pr.wt);
            pr.r = cr[k];
            s.proxies.push_back(pr);
        }
        s.proxyTol = tol;
        s.proxyMaxR = 0;
        for (const Impl::Proxy& pr : s.proxies) s.proxyMaxR = std::max(s.proxyMaxR, pr.r);
    }
    return true;
}

bool SoftBody3D::CreateFromTets(const Vec3* particles, int particleCount, const int* tetIdx, int tetCount, const SoftBodyParams& params)
{
    if (!m) m = std::make_unique<Impl>();
    *m = Impl{};
    m->p = params;
    if (!particles || particleCount < 4 || !tetIdx || tetCount <= 0 || !(params.totalMass > 0) || !std::isfinite(params.totalMass)) return false;
    Impl& s = *m;
    s.x.assign(particles, particles + particleCount);
    for (const Vec3& q : s.x) if (!Finite(q)) { *m = Impl{}; return false; }
    s.mass.assign(particleCount, 0.0f);
    float total = 0;
    std::vector<long long> pairs;
    for (int t = 0; t < tetCount; ++t) {
        Impl::Tet tt{ { tetIdx[t * 4], tetIdx[t * 4 + 1], tetIdx[t * 4 + 2], tetIdx[t * 4 + 3] }, 0, 0 };
        bool ok = true;
        for (int k = 0; k < 4; ++k) ok = ok && tt.i[k] >= 0 && tt.i[k] < particleCount;
        if (!ok) continue;
        const float vol = std::fabs(TetVolume6(s.x[tt.i[0]], s.x[tt.i[1]], s.x[tt.i[2]], s.x[tt.i[3]])) / 6.0f;
        if (vol < 1e-15f) continue;
        for (int k = 0; k < 4; ++k) s.mass[tt.i[k]] += vol * 0.25f;
        total += vol;
        s.tets.push_back(tt);
        for (int a = 0; a < 4; ++a)
            for (int b = a + 1; b < 4; ++b) {
                const int lo = std::min(tt.i[a], tt.i[b]), hi = std::max(tt.i[a], tt.i[b]);
                pairs.push_back((static_cast<long long>(lo) << 32) | static_cast<unsigned>(hi));
            }
    }
    if (s.tets.empty()) { *m = Impl{}; return false; }
    const float avg = params.totalMass / particleCount;
    for (float& mm : s.mass) mm = mm > 0 ? mm / total * params.totalMass : avg * 0.01f;
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    std::vector<std::vector<int>> adj(particleCount);
    for (long long pr : pairs) {
        const int a = static_cast<int>(pr >> 32), b = static_cast<int>(pr & 0xffffffff);
        s.dist.push_back({ a, b, 0, 0, 0, 0 });
        adj[a].push_back(b);
        adj[b].push_back(a);
    }
    for (int i = 0; i < particleCount; ++i) {
        std::vector<int> set = adj[i];
        set.push_back(i);
        std::sort(set.begin(), set.end());
        if (set.size() < 4) continue;
        s.clusters.push_back({ static_cast<int>(s.clIdx.size()), static_cast<int>(set.size()), 0, {}, {} });
        s.clIdx.insert(s.clIdx.end(), set.begin(), set.end());
    }
    s.Finalize();
    return true;
}

bool SoftBody3D::Valid() const { return m && !m->x.empty(); } // 옮겨진(빈) 몸에도 안전

// ── 틀 ──
SoftBodyTemplate::SoftBodyTemplate() = default;
SoftBodyTemplate::~SoftBodyTemplate() = default;
SoftBodyTemplate::SoftBodyTemplate(SoftBodyTemplate&&) noexcept = default;
SoftBodyTemplate& SoftBodyTemplate::operator=(SoftBodyTemplate&&) noexcept = default;
bool  SoftBodyTemplate::Valid() const { return m_body && m_body->Valid(); }
float SoftBodyTemplate::SourceLength() const { return m_srcLength; }
int   SoftBodyTemplate::ParticleCount() const { return m_body ? m_body->ParticleCount() : 0; }

SoftBodyParams SoftBodyParams::Jelly()
{
    SoftBodyParams p;
    p.distanceCompliance = 0.3f;   // 보정: 틀 납작한 물고기(셀 ≈ L/7) 등쪽 0.30 m/s 접촉에 몸 높이 8~15% 감소, 0.5 s 안에 ±5% 복원·유지
    p.shapeStiffness = 0.005f;
    p.volumeMode = SoftVolumeMode::PerTetAndGlobal;
    return p;
}

SoftWorldParams SoftWorldParams::Game()
{
    SoftWorldParams w;
    w.contactPasses = 1;
    w.maxSoftContactsPerPass = 512;
    w.collideEveryIteration = false;
    w.globalVolumeFinalOnly = true;
    return w;
}

bool BuildSoftBodyTemplate(const Vec3* verts, int vertCount, const uint32_t* indices, int indexCount, const SoftLatticeDesc& desc,
                           SoftBodyTemplate& out, size_t vstride, const Vec3* normals, size_t nstride, bool weld)
{
    out = SoftBodyTemplate{};
    if (!verts || vertCount <= 0) return false;
    if (vstride == 0) vstride = sizeof(Vec3);
    // 단위 길이로: 가장 긴 경계 = 1 (원점 기준 비례 — 렌더 메시도 같은 비율로 키우면 그대로 맞는다)
    std::vector<Vec3> v(vertCount);
    for (int i = 0; i < vertCount; ++i) v[i] = *reinterpret_cast<const Vec3*>(reinterpret_cast<const unsigned char*>(verts) + vstride * static_cast<size_t>(i));
    Vec3 mn = v[0], mx = v[0];
    for (const Vec3& q : v) { mn = Min3(mn, q); mx = Max3(mx, q); }
    const Vec3 ext = mx - mn;
    const float L = std::max(ext.x, std::max(ext.y, ext.z));
    if (!(L > 1e-9f) || !std::isfinite(L)) return false;
    const float is = 1.0f / L;
    for (Vec3& q : v) q *= is;
    SoftLatticeDesc d = desc;
    d.targetCellSize *= is;
    d.padding *= is;
    // 프록시 허용 오차 자동값은 원래 크기 기준 (3 mm 와 가장 얇은 경계의 15%) — 단위 길이로 줄이기 전에 정한다
    if (!(d.proxyTolerance > 0)) d.proxyTolerance = std::min(0.15f * std::max(1e-5f, std::min(ext.x, std::min(ext.y, ext.z))), 0.003f);
    d.minThickness *= is;
    d.proxyTolerance *= is;
    SoftBodyParams p;
    p.totalMass = 1.0f;
    auto body = std::make_unique<SoftBody3D>();
    if (!body->CreateFromMesh(v.data(), vertCount, indices, indexCount, d, p)) return false;
    if (body->BindSurface(v.data(), vertCount, indices, indexCount, weld, normals, sizeof(Vec3), nstride) != 0) return false;
    out.m_body = std::move(body);
    out.m_srcLength = L;
    return true;
}

bool SoftBody3D::CreateFromTemplate(const SoftBodyTemplate& tpl, float scale, const SoftBodyParams& params)
{
    if (!m) m = std::make_unique<Impl>(); // 옮겨진 몸도 다시 만들 수 있다
    if (!tpl.Valid() || !(scale > 0) || !(params.totalMass > 0) || !std::isfinite(params.totalMass)) return false;
    // 깊은 복사 후 길이·질량만 비례 (격자·군집·여유·표면 매립은 그대로) — O(입자 + 제약)
    *m = *tpl.m_body->m;
    Impl& s = *m;
    s.p = params;
    s.forceFn = nullptr;
    s.substepFn = nullptr;
    s.sampler = nullptr;
    s.ambMode = 0;
    s.env = SoftEnvironment{};
    for (Vec3& q : s.x) q *= scale;
    for (Impl::Proxy& pr : s.proxies) pr.r *= scale;
    s.proxyTol *= scale;
    for (float& q : s.mass) q *= params.totalMass;
    s.origin *= scale;
    s.spacing *= scale;
    s.regions.clear();
    s.attaches.clear();
    s.headRegion = -1;
    s.driveOn = false;
    s.recovered = 0;
    s.Finalize();
    return true;
}
SoftBodyParams& SoftBody3D::Params() { return m->p; }
const SoftBodyParams& SoftBody3D::Params() const { return m->p; }
SoftEnvironment& SoftBody3D::Environment() { return m->env; }

void SoftBody3D::StepExact(float h, int substeps)
{
    Impl& s = *m;
    s.lastSubsteps = 0;
    if (s.x.empty() || !(h > 0) || substeps <= 0) return;
    s.SampleAmbient();
    EnvCache& cache = s.cache;
    cache.Build(s.env);
    const int iters = std::max(1, s.p.iterations);
    for (int k = 0; k < substeps; ++k) {
        s.BeginSubstep(*this, h, cache, s.env);
        for (int it = 0; it < iters; ++it) s.SolveIteration(h, cache, s.env, it == iters - 1);
        s.EndSubstep(h);
    }
    s.lastSubsteps = substeps;
}

void SoftBody3D::Step(float dt)
{
    Impl& s = *m;
    s.lastSubsteps = 0;
    if (s.x.empty() || !(dt > 0)) return;
    const float h = s.p.substep > 1e-5f ? s.p.substep : 1.0f / 120.0f;
    s.accum += dt;
    int n = static_cast<int>(std::floor(s.accum / h + 1e-3f));
    if (n > s.p.maxSubsteps) { n = s.p.maxSubsteps; s.accum = 0; }
    else s.accum = std::max(0.0f, s.accum - n * h);
    if (n > 0) StepExact(h, n);
}

void SoftBody3D::SetPose(const Vec3& pos, const Quat& rot)
{
    if (!Valid()) return;
    Impl& s = *m;
    const Quat q = QNormalize(rot);
    Vec3 c{};
    float M = 0;
    for (int i = 0; i < s.N(); ++i) { c += s.rest[i] * s.mass[i]; M += s.mass[i]; }
    if (M > 0) c *= 1.0f / M;
    for (int i = 0; i < s.N(); ++i) { s.x[i] = pos + QRot(q, s.rest[i] - c); s.prev[i] = s.x[i]; s.v[i] = {}; }
    for (Impl::Cluster& cl : s.clusters) { cl.q = q; cl.q0 = q; }
    for (Impl::Region& r : s.regions) r.q = q;
    s.fitQ = q;
    s.rigid = {};
    s.rigid.com = pos;
    s.rigid.rot = q;
    s.pins.clear();
}
void SoftBody3D::AddVelocity(const Vec3& dv) { for (Vec3& v : m->v) v += dv; }
void SoftBody3D::SetVelocity(const Vec3& vel) { for (Vec3& v : m->v) v = vel; }

void SoftBody3D::SetForceCallback(ForceFn fn) { m->forceFn = std::move(fn); }
void SoftBody3D::SetAmbientField(const SoftAmbientField& f) { m->field = f; m->ambMode = 1; m->sampler = nullptr; }
void SoftBody3D::SetAmbientSampler(AmbientFn fn) { m->sampler = std::move(fn); m->ambMode = m->sampler ? 2 : 0; std::fill(m->clAmb.begin(), m->clAmb.end(), Vec3{}); }
void SoftBody3D::ClearAmbient() { m->ambMode = 0; m->sampler = nullptr; }
void SoftBody3D::SetSubstepCallback(SubstepFn fn) { m->substepFn = std::move(fn); }

void SoftBody3D::SetRestShapeBend(const SoftBend& b)
{
    Impl& s = *m;
    if (s.x.empty()) return;
    // 같은 굽힘이면 다시 만들지 않는다
    const SoftBend& o = s.lastBend;
    if (s.lastBendValid && o.lengthAxis == b.lengthAxis && o.lateralAxis == b.lateralAxis && o.headAtMax == b.headAtMax && o.amplitude == b.amplitude
        && o.wavelength == b.wavelength && o.phase == b.phase && o.startFrac == b.startFrac && o.bias == b.bias && o.standing == b.standing) return;
    s.lastBend = b;
    s.lastBendValid = true;
    const int la = std::clamp(b.lengthAxis, 0, 2), ta = std::clamp(b.lateralAxis, 0, 2);
    if (la == ta) return;
    float smin = 1e30f, smax = -1e30f, tmin = 1e30f, tmax = -1e30f;
    for (const Vec3& r : s.restOrig) {
        smin = std::min(smin, Comp(r, la)); smax = std::max(smax, Comp(r, la));
        tmin = std::min(tmin, Comp(r, ta)); tmax = std::max(tmax, Comp(r, ta));
    }
    const float L = smax - smin;
    if (!(L > 1e-6f)) return;
    const float tc = 0.5f * (tmin + tmax);
    float ang[kBendSeg + 1], cx[kBendSeg + 1], cy[kBendSeg + 1];
    BendCenterline(b, L, ang, cx, cy);
    // 머리가 큰 쪽이면 길이 방향이 −라 옆 방향도 뒤집어야 «+ 곡률 = +lateral 쪽» 이 유지된다
    const float dirS = b.headAtMax ? -1.0f : 1.0f;
    for (int i = 0; i < s.N(); ++i) {
        const Vec3& r = s.restOrig[i];
        const float u = b.headAtMax ? (smax - Comp(r, la)) / L : (Comp(r, la) - smin) / L;
        const float f = std::clamp(u, 0.0f, 1.0f) * kBendSeg;
        const int k = std::min(kBendSeg - 1, static_cast<int>(f));
        const float t = f - k;
        const float a = ang[k] + (ang[k + 1] - ang[k]) * t;
        const float px = cx[k] + (cx[k + 1] - cx[k]) * t, py = cy[k] + (cy[k + 1] - cy[k]) * t;
        const float off = (Comp(r, ta) - tc) * dirS;
        Vec3 q = r;
        SetComp(q, la, (b.headAtMax ? smax : smin) + dirS * (px - off * std::sin(a)));
        SetComp(q, ta, tc + dirS * (py + off * std::cos(a)));
        s.rest[i] = q;
        // 항력 축용 굽힘 회전: 길이 축을 옆 축 쪽으로 a 만큼 (축 = e_길이 × e_옆)
        const float sh = std::sin(0.5f * a);
        const Vec3 bax = Cross(Axis(la), Axis(ta));
        s.bendQ[i] = Quat{ bax.x * sh, bax.y * sh, bax.z * sh, std::cos(0.5f * a) };
    }
    s.RebuildRest();
}

void SoftBody3D::SetRestPositions(const Vec3* r)
{
    if (!r) return;
    std::copy(r, r + m->N(), m->rest.begin());
    std::fill(m->bendQ.begin(), m->bendQ.end(), Quat{});
    m->lastBendValid = false;
    m->RebuildRest();
}

void SoftBody3D::ResetRestShape()
{
    m->rest = m->restOrig;
    std::fill(m->bendQ.begin(), m->bendQ.end(), Quat{});
    m->lastBendValid = false;
    m->RebuildRest();
}

void SoftBody3D::SetRigidDrive(const Vec3& targetVel, const Vec3& targetAngVel, float kLin, float kAng)
{
    m->driveOn = true;
    m->driveVel = targetVel;
    m->driveAng = targetAngVel;
    m->kLin = std::max(0.0f, kLin);
    m->kAng = std::max(0.0f, kAng);
}
void SoftBody3D::ClearRigidDrive() { m->driveOn = false; }
void SoftBody3D::SetHeadingDrive(int region, const Vec3& fwd, const Vec3& up, float k)
{
    if (region < 0 || region >= static_cast<int>(m->regions.size())) { m->headRegion = -1; return; }
    m->headRegion = region;
    m->headFwd = Normalize(fwd);
    m->headUp = Normalize(up - m->headFwd * Dot(up, m->headFwd));
    m->headK = std::max(0.0f, k);
}
void SoftBody3D::ClearHeadingDrive() { m->headRegion = -1; }
const SoftRigidState& SoftBody3D::RigidState() const { return m->rigid; }

int SoftBody3D::DefineRegion(int axis, float fromFrac, float toFrac)
{
    Impl& s = *m;
    if (s.x.empty()) return -1;
    const int ax = std::clamp(axis, 0, 2);
    float lo = 1e30f, hi = -1e30f;
    for (const Vec3& r : s.restOrig) { lo = std::min(lo, Comp(r, ax)); hi = std::max(hi, Comp(r, ax)); }
    const float L = std::max(hi - lo, 1e-9f);
    Impl::Region rg;
    Vec3 c{};
    for (int i = 0; i < s.N(); ++i) {
        const float u = (Comp(s.restOrig[i], ax) - lo) / L;
        if (u >= fromFrac - 1e-5f && u <= toFrac + 1e-5f) { rg.idx.push_back(i); c += s.restOrig[i] * s.mass[i]; rg.mass += s.mass[i]; }
    }
    if (rg.idx.size() < 3) return -1;
    c *= 1.0f / rg.mass;
    for (int i : rg.idx) rg.rel.push_back(s.restOrig[i] - c);
    rg.q = s.rigid.rot;
    s.regions.push_back(std::move(rg));
    return static_cast<int>(s.regions.size()) - 1;
}

SoftFrame SoftBody3D::RegionFrame(int region) const
{
    const Impl& s = *m;
    if (region < 0 || region >= static_cast<int>(s.regions.size())) return {};
    const Impl::Region& rg = s.regions[region];
    Vec3 c{};
    for (int i : rg.idx) c += s.x[i] * s.mass[i];
    c *= 1.0f / rg.mass;
    M3 A{};
    for (size_t k = 0; k < rg.idx.size(); ++k) {
        const Vec3 d = (s.x[rg.idx[k]] - c) * s.mass[rg.idx[k]];
        const Vec3& r = rg.rel[k];
        A.c0 += d * r.x; A.c1 += d * r.y; A.c2 += d * r.z;
    }
    ExtractRotation(A, rg.q, 6);
    return { c, rg.q };
}

namespace {
// 핀 주 입자에서 원래 휴지 형상으로 가장 먼 입자 (늘임 상한 기준)
void PinFar(const std::vector<Vec3>& restOrig, int dom, int& far, float& farRest)
{
    far = -1;
    farRest = 0;
    for (int i = 0; i < static_cast<int>(restOrig.size()); ++i) {
        const float d = Length(restOrig[i] - restOrig[dom]);
        if (d > farRest) { farRest = d; far = i; }
    }
}
} // namespace

int SoftBody3D::Impl::AddPin(const PinC& pc)
{
    for (int i = 0; i < static_cast<int>(pins.size()); ++i)
        if (pins[i].n <= 0) { pins[i] = pc; return i; }
    pins.push_back(pc);
    return static_cast<int>(pins.size()) - 1;
}

int SoftBody3D::Pin(int particle, const Vec3& target, float compliance)
{
    Impl& s = *m;
    if (particle < 0 || particle >= s.N() || !Finite(target)) return -1;
    Impl::PinC pc;
    pc.n = 1;
    pc.idx[0] = particle;
    pc.wt[0] = 1.0f;
    pc.target = target;
    pc.compliance = std::max(0.0f, compliance);
    PinFar(s.restOrig, particle, pc.far, pc.farRest);
    return s.AddPin(pc);
}

int SoftBody3D::PinNearest(const Vec3& point, float compliance)
{
    const Impl& s = *m;
    int best = -1;
    float bd = std::numeric_limits<float>::max();
    for (int i = 0; i < s.N(); ++i) {
        const float d = Dot(s.x[i] - point, s.x[i] - point);
        if (d < bd) { bd = d; best = i; }
    }
    return best < 0 ? -1 : Pin(best, point, compliance);
}

int SoftBody3D::PinEmbedded(int surface, int vertex, const Vec3& target, float compliance)
{
    Impl& s = *m;
    if (surface < 0 || surface >= static_cast<int>(s.surfaces.size()) || !Finite(target)) return -1;
    const Impl::Surface& sf = s.surfaces[surface];
    if (vertex < 0 || vertex >= sf.count) return -1;
    Impl::PinC pc;
    int dom = -1;
    float dw = -1e30f;
    for (int k = 0; k < 8; ++k) {
        const float wv = sf.wt[static_cast<size_t>(vertex) * 8 + k];
        if (wv == 0.0f) continue;
        pc.idx[pc.n] = sf.idx[static_cast<size_t>(vertex) * 8 + k];
        pc.wt[pc.n] = wv;
        if (wv > dw) { dw = wv; dom = pc.idx[pc.n]; }
        ++pc.n;
    }
    if (pc.n == 0) return -1;
    pc.target = target;
    pc.compliance = std::max(0.0f, compliance);
    PinFar(s.restOrig, dom, pc.far, pc.farRest);
    return s.AddPin(pc);
}

void SoftBody3D::SetPinTarget(int pin, const Vec3& target)
{
    if (pin >= 0 && pin < static_cast<int>(m->pins.size()) && Finite(target)) m->pins[pin].target = target;
}
void SoftBody3D::Release(int pin)
{
    if (pin >= 0 && pin < static_cast<int>(m->pins.size())) m->pins[pin].n = 0;
}
void SoftBody3D::ReleaseAll() { m->pins.clear(); }
int  SoftBody3D::PinParticle(int pin) const
{
    if (pin < 0 || pin >= static_cast<int>(m->pins.size()) || m->pins[pin].n <= 0) return -1;
    const Impl::PinC& pc = m->pins[pin];
    int best = 0;
    for (int k = 1; k < pc.n; ++k) if (pc.wt[k] > pc.wt[best]) best = k;
    return pc.idx[best];
}

int          SoftBody3D::ParticleCount() const { return m->N(); }
const Vec3*  SoftBody3D::Positions() const { return m->x.data(); }
const Vec3*  SoftBody3D::Velocities() const { return m->v.data(); }
const Vec3*  SoftBody3D::RestPositions() const { return m->rest.data(); }
const Vec3*  SoftBody3D::OrigRestPositions() const { return m->restOrig.data(); }
const float* SoftBody3D::Immersion() const { return m->imm.data(); }
float        SoftBody3D::ParticleMass(int i) const { return m->mass[i]; }
int  SoftBody3D::ProxyCount() const { return static_cast<int>(m->proxies.size()); }
void SoftBody3D::GetProxy(int k, Vec3& center, float& radius) const
{
    const Impl::Proxy& pr = m->proxies[k];
    center = m->EvalX(pr);
    radius = pr.r * (static_cast<size_t>(k) < m->proxyScale.size() ? m->proxyScale[k] : 1.0f);
}
float SoftBody3D::ProxyTolerance() const { return m->proxyTol; }
int  SoftBody3D::SurfaceSampleCount() const { return static_cast<int>(m->csamp.size()); }
float SoftBody3D::RestLength() const { return m->restLength; }
float SoftBody3D::Time() const { return m->time; }
int   SoftBody3D::LastSubsteps() const { return m->lastSubsteps; }
int   SoftBody3D::RecoveredCount() const { return m->recovered; }

// ── 표면 ──
int SoftBody3D::BindSurface(const Vec3* rvIn, int count, const uint32_t* indices, int indexCount, bool weld, const Vec3* restNormalsIn,
                            size_t vstride, size_t nstride)
{
    Impl& s = *m;
    if (!rvIn || count <= 0 || s.x.empty()) return -1;
    // 간격(stride) 이 다르면 모아 둔다 (만들 때 한 번)
    auto gather = [count](const Vec3* src, size_t stride, std::vector<Vec3>& buf) -> const Vec3* {
        if (!src || stride == sizeof(Vec3) || stride == 0) return src;
        buf.resize(count);
        for (int i = 0; i < count; ++i) buf[i] = *reinterpret_cast<const Vec3*>(reinterpret_cast<const unsigned char*>(src) + stride * static_cast<size_t>(i));
        return buf.data();
    };
    std::vector<Vec3> vb, nb;
    const Vec3* rv = gather(rvIn, vstride, vb);
    const Vec3* restNormals = gather(restNormalsIn, nstride, nb);
    Impl::Surface sf;
    sf.count = count;
    sf.idx.assign(static_cast<size_t>(count) * 8, 0);
    sf.wt.assign(static_cast<size_t>(count) * 8, 0.0f);
    for (int v = 0; v < count; ++v) if (s.Embed(rv[v], &sf.idx[static_cast<size_t>(v) * 8], &sf.wt[static_cast<size_t>(v) * 8])) ++sf.clamped;
    if (indices && indexCount >= 3) {
        for (int i = 0; i + 2 < indexCount; i += 3)
            if (indices[i] < static_cast<uint32_t>(count) && indices[i + 1] < static_cast<uint32_t>(count) && indices[i + 2] < static_cast<uint32_t>(count))
                sf.tris.insert(sf.tris.end(), { indices[i], indices[i + 1], indices[i + 2] });
    }
    sf.weld.resize(count);
    for (int i = 0; i < count; ++i) sf.weld[i] = i;
    if (weld) {
        // 같은 위치 정점 묶기 (UV 이음매·극점): 경계 크기 1e-5 격자로 양자화해 정렬
        Vec3 bmn = rv[0], bmx = rv[0];
        for (int i = 1; i < count; ++i) { bmn = Min3(bmn, rv[i]); bmx = Max3(bmx, rv[i]); }
        const float q = std::max(1e-7f, 1e-5f * Length(bmx - bmn));
        std::vector<long long> key(static_cast<size_t>(count) * 3);
        for (int i = 0; i < count; ++i)
            for (int k = 0; k < 3; ++k) key[static_cast<size_t>(i) * 3 + k] = std::llround((Comp(rv[i], k) - Comp(bmn, k)) / q);
        auto same = [&](int a, int b) { return key[a * 3] == key[b * 3] && key[a * 3 + 1] == key[b * 3 + 1] && key[a * 3 + 2] == key[b * 3 + 2]; };
        std::vector<int> order(count);
        for (int i = 0; i < count; ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            for (int k = 0; k < 3; ++k)
                if (key[a * 3 + k] != key[b * 3 + k]) return key[a * 3 + k] < key[b * 3 + k];
            return a < b;
        });
        for (int k = 0; k < count; ++k)
            sf.weld[order[k]] = (k > 0 && same(order[k], order[k - 1])) ? sf.weld[order[k - 1]] : order[k];
    }
    // 원래 법선 (RotateRest 모드)
    sf.restN.assign(count, {});
    if (restNormals) {
        for (int i = 0; i < count; ++i) sf.restN[i] = Normalize(restNormals[i]);
    } else {
        std::vector<Vec3> acc(count, Vec3{});
        for (size_t t = 0; t + 2 < sf.tris.size(); t += 3) {
            const int a = static_cast<int>(sf.tris[t]), b = static_cast<int>(sf.tris[t + 1]), c = static_cast<int>(sf.tris[t + 2]);
            const Vec3 n = Cross(rv[b] - rv[a], rv[c] - rv[a]);
            acc[sf.weld[a]] += n; acc[sf.weld[b]] += n; acc[sf.weld[c]] += n;
        }
        for (int i = 0; i < count; ++i) sf.restN[i] = Normalize(acc[sf.weld[i]]);
    }
    sf.accum.assign(count, {});
    s.surfaces.push_back(std::move(sf));
    return static_cast<int>(s.surfaces.size()) - 1;
}

void SoftBody3D::SkinSurface(int surface, Vec3* outPos, Vec3* outNrm, size_t stride, SoftNormalMode mode) const
{
    const Impl& s = *m;
    if (surface < 0 || surface >= static_cast<int>(s.surfaces.size()) || !outPos) return;
    const Impl::Surface& sf = s.surfaces[surface];
    auto at = [stride](Vec3* base, int i) { return reinterpret_cast<Vec3*>(reinterpret_cast<unsigned char*>(base) + stride * static_cast<size_t>(i)); };
    for (int v = 0; v < sf.count; ++v) {
        const int* id = &sf.idx[static_cast<size_t>(v) * 8];
        const float* wt = &sf.wt[static_cast<size_t>(v) * 8];
        Vec3 p{};
        for (int c = 0; c < 8; ++c) if (wt[c] != 0.0f) p += s.x[id[c]] * wt[c];
        *at(outPos, v) = p;
    }
    if (!outNrm) return;
    if (mode == SoftNormalMode::RotateRest) {
        for (size_t c = 0; c < s.clusters.size(); ++c) s.clRot[c] = QToM3(s.clusters[c].q0);
        for (int v = 0; v < sf.count; ++v) {
            const int* id = &sf.idx[static_cast<size_t>(v) * 8];
            const float* wt = &sf.wt[static_cast<size_t>(v) * 8];
            Vec3 n{};
            for (int c = 0; c < 8; ++c) {
                if (wt[c] == 0.0f) continue;
                const int pc = s.primaryCluster[id[c]];
                n += (pc >= 0 ? Mul(s.clRot[pc], sf.restN[v]) : sf.restN[v]) * wt[c];
            }
            *at(outNrm, v) = Normalize(n);
        }
        return;
    }
    std::fill(sf.accum.begin(), sf.accum.end(), Vec3{});
    for (size_t t = 0; t + 2 < sf.tris.size(); t += 3) {
        const int a = static_cast<int>(sf.tris[t]), b = static_cast<int>(sf.tris[t + 1]), c = static_cast<int>(sf.tris[t + 2]);
        const Vec3 pa = *at(outPos, a);
        const Vec3 n = Cross(*at(outPos, b) - pa, *at(outPos, c) - pa);
        sf.accum[sf.weld[a]] += n; sf.accum[sf.weld[b]] += n; sf.accum[sf.weld[c]] += n;
    }
    for (int v = 0; v < sf.count; ++v) *at(outNrm, v) = Normalize(sf.accum[sf.weld[v]]);
}

int SoftBody3D::SurfaceClampedCount(int surface) const
{
    return surface >= 0 && surface < static_cast<int>(m->surfaces.size()) ? m->surfaces[surface].clamped : 0;
}

int SoftBody3D::SurfaceVertexCount(int surface) const
{
    return surface >= 0 && surface < static_cast<int>(m->surfaces.size()) ? m->surfaces[surface].count : 0;
}

int SoftBody3D::BindPoint(const Vec3& restPos, const Quat& restRot)
{
    Impl& s = *m;
    if (s.x.empty() || !Finite(restPos)) return -1;
    Impl::Attach a;
    s.Embed(restPos, a.idx, a.wt);
    a.restRot = QNormalize(restRot);
    s.attaches.push_back(a);
    return static_cast<int>(s.attaches.size()) - 1;
}

void SoftBody3D::EvalPoint(int point, Vec3& pos, Quat& rot) const
{
    const Impl& s = *m;
    if (point < 0 || point >= static_cast<int>(s.attaches.size())) { pos = {}; rot = {}; return; }
    const Impl::Attach& a = s.attaches[point];
    pos = {};
    Quat qs{ 0, 0, 0, 0 };
    Quat ref{};
    bool haveRef = false;
    for (int c = 0; c < 8; ++c) {
        if (a.wt[c] == 0.0f) continue;
        pos += s.x[a.idx[c]] * a.wt[c];
        const int pc = s.primaryCluster[a.idx[c]];
        Quat q = pc >= 0 ? s.clusters[pc].q0 : s.rigid.rot;
        if (!haveRef) { ref = q; haveRef = true; }
        if (q.x * ref.x + q.y * ref.y + q.z * ref.z + q.w * ref.w < 0) q = { -q.x, -q.y, -q.z, -q.w };
        qs = { qs.x + q.x * a.wt[c], qs.y + q.y * a.wt[c], qs.z + q.z * a.wt[c], qs.w + q.w * a.wt[c] };
    }
    rot = QMul(QNormalize(qs), a.restRot);
}

// ── 진단 ──
float SoftBody3D::Volume() const
{
    float v = 0;
    for (const Impl::Tet& t : m->tets) v += TetVolume6(m->x[t.i[0]], m->x[t.i[1]], m->x[t.i[2]], m->x[t.i[3]]);
    return v / 6.0f;
}
float SoftBody3D::RestVolume() const { return m->restVolOrig; }
float SoftBody3D::KineticEnergy() const
{
    double e = 0;
    for (int i = 0; i < m->N(); ++i) e += 0.5 * m->mass[i] * Dot(m->v[i], m->v[i]);
    return static_cast<float>(e);
}
float SoftBody3D::MaxStrain() const
{
    float s = 0;
    for (const Impl::Dist& d : m->dist)
        if (d.rest > 1e-9f) s = std::max(s, std::fabs(Length(m->x[d.a] - m->x[d.b]) / d.rest - 1.0f));
    return s;
}
Vec3 SoftBody3D::CenterOfMass() const
{
    Vec3 c{};
    float M = 0;
    for (int i = 0; i < m->N(); ++i) { c += m->x[i] * m->mass[i]; M += m->mass[i]; }
    return M > 0 ? c * (1.0f / M) : c;
}
Vec3 SoftBody3D::AverageVelocity() const
{
    Vec3 c{};
    float M = 0;
    for (int i = 0; i < m->N(); ++i) { c += m->v[i] * m->mass[i]; M += m->mass[i]; }
    return M > 0 ? c * (1.0f / M) : c;
}
float SoftBody3D::MaxSpeed() const
{
    float s = 0;
    for (const Vec3& v : m->v) s = std::max(s, Length(v));
    return s;
}
int SoftBody3D::InvertedTetCount() const
{
    int c = 0;
    for (const Impl::Tet& t : m->tets) if (TetVolume6(m->x[t.i[0]], m->x[t.i[1]], m->x[t.i[2]], m->x[t.i[3]]) <= 0) ++c;
    return c;
}

Quat SoftBody3D::BestFitRotation() const
{
    const Impl& s = *m;
    if (s.x.empty()) return {};
    const Vec3 c = CenterOfMass();
    Vec3 c0{};
    float M = 0;
    for (int i = 0; i < s.N(); ++i) { c0 += s.rest[i] * s.mass[i]; M += s.mass[i]; }
    c0 *= 1.0f / M;
    M3 A{};
    for (int i = 0; i < s.N(); ++i) {
        const Vec3 d = (s.x[i] - c) * s.mass[i], r = s.rest[i] - c0;
        A.c0 += d * r.x; A.c1 += d * r.y; A.c2 += d * r.z;
    }
    ExtractRotation(A, s.fitQ, 40);
    return s.fitQ;
}
float SoftBody3D::ShapeError() const
{
    const Impl& s = *m;
    if (s.x.empty()) return 0;
    const Quat q = BestFitRotation();
    const Vec3 c = CenterOfMass();
    Vec3 c0{};
    float M = 0;
    for (int i = 0; i < s.N(); ++i) { c0 += s.rest[i] * s.mass[i]; M += s.mass[i]; }
    c0 *= 1.0f / M;
    float e = 0;
    for (int i = 0; i < s.N(); ++i) e = std::max(e, Length(s.x[i] - (c + QRot(q, s.rest[i] - c0))));
    return e;
}

// ─────────────────────────────────────────────────────────────────────────────
struct SoftBodyWorld::EnvCacheHolder : EnvCache {};

struct SoftBodyWorld::SoftContact
{
    uint32_t a, b;  // 밀집 인덱스 (a < b)
    int      i, j;
    Vec3     n;     // b → a
    float    depth;
    uint32_t seq;
};
// 몸끼리 정지 마찰: 합친 접촉 하나 (m_contacts 의 마지막 항목 위치, 상대 이동, 보정량 합 — 충격 접촉이면 d < 0, 몸 쌍 묶음)
struct SoftBodyWorld::SoftStick
{
    size_t ci;
    Vec3   rel;
    float  d;
    size_t g;
};

SoftBodyWorld::SoftBodyWorld() = default;
SoftBodyWorld::~SoftBodyWorld() = default;

namespace {
inline uint32_t NextGen(uint32_t g)
{
    g = (g + 1) & 0xffff;
    return g == 0 ? 1 : g;
}
} // namespace

SoftHandle SoftBodyWorld::Add(SoftBody3D&& body)
{
    // 한계: 밀집 인덱스는 접촉 격자에 12비트(<< 20), 입자 인덱스 20비트, 슬롯 16비트
    if (!body.m || !body.Valid() || m_dense.size() + m_pendingAdd.size() >= 4095 || body.ParticleCount() >= (1 << 20)) return kInvalidSoftHandle; // 옮겨진(빈) 몸은 거절
    uint32_t slot;
    if (!m_free.empty()) { slot = m_free.back(); m_free.pop_back(); }
    else {
        if (m_slots.size() >= 0xffff) return kInvalidSoftHandle;
        slot = static_cast<uint32_t>(m_slots.size());
        m_slots.emplace_back();
    }
    Slot& s = m_slots[slot];
    s.body = std::make_unique<SoftBody3D>(std::move(body));
    if (m_stepping) m_pendingAdd.push_back(slot); // Step 중(콜백) 이면 끝난 뒤 순회에 넣는다
    else m_dense.push_back(slot);
    return (s.gen << 16) | (slot + 1);
}

bool SoftBodyWorld::Valid(SoftHandle h) const
{
    const uint32_t slot = (h & 0xffff) - 1, gen = h >> 16;
    return h != kInvalidSoftHandle && slot < m_slots.size() && m_slots[slot].body && m_slots[slot].gen == gen;
}

bool SoftBodyWorld::Remove(SoftHandle h)
{
    if (!Valid(h)) return false;
    const uint32_t slot = (h & 0xffff) - 1;
    if (m_stepping) {
        // Step 중에는 몸을 지우지 않고 대기열에 (콜백이 지금 그 몸을 쓰고 있을 수 있다)
        (void)slot;
        if (std::find(m_pendingRemove.begin(), m_pendingRemove.end(), h) == m_pendingRemove.end()) m_pendingRemove.push_back(h); // 세대까지 담은 핸들
        return true;
    }
    m_slots[slot].body.reset();
    const bool wrapped = m_slots[slot].gen == 0xffff; // 세대가 한 바퀴 돌면 슬롯을 은퇴시킨다 (옛 핸들이 다시 맞지 않게)
    m_slots[slot].gen = NextGen(m_slots[slot].gen);
    auto it = std::find(m_dense.begin(), m_dense.end(), slot);
    if (it != m_dense.end()) m_dense.erase(it);
    auto ip = std::find(m_pendingAdd.begin(), m_pendingAdd.end(), slot);
    if (ip != m_pendingAdd.end()) m_pendingAdd.erase(ip);
    if (!wrapped) m_free.push_back(slot);
    return true;
}

SoftBody3D* SoftBodyWorld::Get(SoftHandle h) { return Valid(h) ? m_slots[(h & 0xffff) - 1].body.get() : nullptr; }

void SoftBodyWorld::Clear()
{
    if (m_stepping) {
        // 이 Step 에서 앞서 대기열에 넣은 추가는 Clear 에 포함 (아직 순회에 안 들어가 지금 지워도 안전), Clear 뒤 Add 는 남는다
        for (uint32_t slot : m_pendingAdd) { m_slots[slot].body.reset(); m_slots[slot].gen = NextGen(m_slots[slot].gen); m_free.push_back(slot); }
        m_pendingAdd.clear();
        m_pendingRemove.clear();
        m_pendingClear = true;
        return;
    }
    // 슬롯은 남기고 세대를 올린다 — 옛 핸들이 다시 유효해지지 않게
    m_free.clear();
    for (uint32_t s = 0; s < m_slots.size(); ++s) {
        const uint32_t slot = static_cast<uint32_t>(m_slots.size()) - 1 - s; // 낮은 슬롯부터 재사용
        bool retired = false;
        if (m_slots[slot].body) { m_slots[slot].body.reset(); retired = m_slots[slot].gen == 0xffff; m_slots[slot].gen = NextGen(m_slots[slot].gen); }
        if (!retired) m_free.push_back(slot);
    }
    m_dense.clear();
    m_pendingAdd.clear();
    m_pendingRemove.clear();
    m_pendingClear = false;
    m_accum = 0;
}

void SoftBodyWorld::ApplyPending()
{
    if (m_pendingClear) {
        // 순회 중이던 몸만 지우고, Clear 뒤에 대기열에 들어온 추가는 남긴다
        std::vector<uint32_t> keep;
        keep.swap(m_pendingAdd);
        m_pendingClear = false;
        for (uint32_t slot : m_dense) { const bool wrap = m_slots[slot].gen == 0xffff; m_slots[slot].body.reset(); m_slots[slot].gen = NextGen(m_slots[slot].gen); if (!wrap) m_free.push_back(slot); }
        m_dense.clear();
        m_accum = 0;
        for (uint32_t slot : keep) if (m_slots[slot].body) m_dense.push_back(slot);
        // Clear 뒤에 부른 Remove 만 남은 몸에 적용 (지운 몸의 핸들은 세대가 바뀌어 무효라 무시된다)
        std::vector<uint32_t> rem;
        rem.swap(m_pendingRemove);
        for (uint32_t hh : rem) Remove(hh);
        return;
    }
    std::vector<uint32_t> rem;
    rem.swap(m_pendingRemove);
    for (uint32_t hh : rem) Remove(hh);
    for (uint32_t slot : m_pendingAdd) if (m_slots[slot].body) m_dense.push_back(slot);
    m_pendingAdd.clear();
}

int  SoftBodyWorld::BodyCount() const { return static_cast<int>(m_dense.size()); }
SoftBody3D& SoftBodyWorld::BodyAt(int dense) { return *m_slots[m_dense[dense]].body; }
SoftHandle SoftBodyWorld::HandleAt(int dense) const
{
    const uint32_t slot = m_dense[dense];
    return (m_slots[slot].gen << 16) | (slot + 1);
}

void SoftBodyWorld::SetFrameAccel(const Quat& rot, const Vec3& linAcc, const Vec3& angVel, const Vec3& angAcc)
{
    m_env.frameRot = rot;
    m_env.frameLinAcc = linAcc;
    m_env.frameAngVel = angVel;
    m_env.frameAngAcc = angAcc;
}

void SoftBodyWorld::SetFrame(const Vec3& pos, const Quat& rot, const Vec3& linVel, const Vec3& angVel)
{
    (void)pos; // 몸·충돌체는 컨테이너 로컬 좌표라 위치 자체는 쓰지 않는다 (Physics3D 와 같음)
    // 누적 시간이 0 이면(같은 프레임에 두 번 부름) 이전 가속도를 유지한다
    Vec3 aLin = m_env.frameLinAcc, alpha = m_env.frameAngAcc;
    if (!m_frameHave) { aLin = {}; alpha = {}; }
    else if (m_frameAccum > 1e-6f) {
        aLin = (linVel - m_frameLin) * (1.0f / m_frameAccum);
        alpha = (angVel - m_frameAng) * (1.0f / m_frameAccum);
    } else { m_frameLin = linVel; m_frameAng = angVel; SetFrameAccel(rot, aLin, angVel, alpha); return; } // 속도·자세는 갱신, 가속도만 유지 (Physics3D 와 같음)
    m_frameHave = true;
    m_frameLin = linVel;
    m_frameAng = angVel;
    m_frameAccum = 0;
    SetFrameAccel(rot, aLin, angVel, alpha);
}

// 몸끼리: 몸 안 구 프록시끼리 (구–구). 프록시는 늘 자기 몸 안이라 떨어진 몸을 미리 미는 일이 없다.
// 균등 해시 격자(다른 몸 상자 근처 프록시만), 쌍마다 두 중심을 지금 입자 위치로 다시 계산해 민다 (앞 쌍이 옮긴 것을 반영 — 에너지 주입 방지)
void SoftBodyWorld::SolveSoftContacts(bool rebuild)
{
    const int nb = BodyCount();
    if (nb < 2) return;
    m_sBodyOff.resize(nb + 1);
    m_sPos.clear(); m_sDen.clear(); m_sOwner.clear(); m_sMot.clear();
    float maxR = 0;
    m_bodyBox.resize(static_cast<size_t>(nb) * 6);
    for (int b = 0; b < nb; ++b) {
        const SoftBody3D::Impl& s = *m_slots[m_dense[b]].body->m;
        m_sBodyOff[b] = static_cast<int>(m_sPos.size());
        Vec3 mn{ 1e30f, 1e30f, 1e30f }, mx{ -1e30f, -1e30f, -1e30f };
        for (const SoftBody3D::Impl::Proxy& pr : s.proxies) {
            const Vec3 c = s.EvalX(pr);
            const float r = pr.r * (s.proxyScale.empty() ? 1.0f : s.proxyScale[&pr - s.proxies.data()]) + s.p.collisionMargin;
            const float mot = Length(c - s.EvalP(pr));
            m_sPos.push_back(c);
            m_sDen.push_back(r);
            m_sMot.push_back(mot);
            m_sOwner.push_back(static_cast<uint32_t>(b));
            maxR = std::max(maxR, r + mot);
            mn = Min3(mn, c - Vec3{ r + mot, r + mot, r + mot });
            mx = Max3(mx, c + Vec3{ r + mot, r + mot, r + mot });
        }
        float* bx = &m_bodyBox[static_cast<size_t>(b) * 6];
        bx[0] = mn.x; bx[1] = mn.y; bx[2] = mn.z; bx[3] = mx.x; bx[4] = mx.y; bx[5] = mx.z;
    }
    m_sBodyOff[nb] = static_cast<int>(m_sPos.size());
    const int total = static_cast<int>(m_sPos.size());
    if (total == 0 || !(maxR > 0)) return;
    // 어느 두 몸 상자도 안 겹치면 끝
    {
        bool any = false;
        for (int a = 0; a < nb && !any; ++a)
            for (int b = a + 1; b < nb && !any; ++b) {
                const float* A = &m_bodyBox[static_cast<size_t>(a) * 6];
                const float* B = &m_bodyBox[static_cast<size_t>(b) * 6];
                any = !(A[0] > B[3] || B[0] > A[3] || A[1] > B[4] || B[1] > A[4] || A[2] > B[5] || B[2] > A[5]);
            }
        if (!any) return;
    }
    auto nearOther = [&](uint32_t b, const Vec3& q, float r) {
        for (int o = 0; o < nb; ++o) {
            if (static_cast<uint32_t>(o) == b) continue;
            const float* bx = &m_bodyBox[static_cast<size_t>(o) * 6];
            if (q.x + r >= bx[0] && q.y + r >= bx[1] && q.z + r >= bx[2] && q.x - r <= bx[3] && q.y - r <= bx[4] && q.z - r <= bx[5]) return true;
        }
        return false;
    };
    const float cs = 2.0f * maxR, ics = 1.0f / cs;
    uint32_t T = 64;
    while (T < static_cast<uint32_t>(total) * 2) T <<= 1;
    auto cellOf = [ics](const Vec3& q, int& cx, int& cy, int& cz) {
        cx = static_cast<int>(std::floor(q.x * ics)); cy = static_cast<int>(std::floor(q.y * ics)); cz = static_cast<int>(std::floor(q.z * ics));
    };
    auto hash = [T](int cx, int cy, int cz) {
        return (static_cast<uint32_t>(cx) * 73856093u ^ static_cast<uint32_t>(cy) * 19349663u ^ static_cast<uint32_t>(cz) * 83492791u) & (T - 1);
    };
    // 격자는 하위 스텝의 첫 패스에서만 만들고 뒤 패스는 다시 쓴다 (패스 사이 이동은 칸보다 훨씬 작고, 후보는 거리로 다시 확인)
    if (rebuild || m_sStart.size() != T + 1 || m_sKey.size() != static_cast<size_t>(total)) {
        m_sStart.assign(T + 1, 0);
        m_sKey.resize(total);
        m_sItems.resize(total);
        for (int k = 0; k < total; ++k) {
            if (!Finite(m_sPos[k]) || !nearOther(m_sOwner[k], m_sPos[k], m_sDen[k] + m_sMot[k])) { m_sKey[k] = T; continue; }
            int cx, cy, cz;
            cellOf(m_sPos[k], cx, cy, cz);
            m_sKey[k] = hash(cx, cy, cz);
            ++m_sStart[m_sKey[k] + 1];
        }
        // 뒤 번호 몸 상자와 겹치는 프록시만 쌍을 찾는다 (쌍은 a < b 로 한 번만 — 몸이 몰리면 훑는 칸 수가 거의 반)
        m_sLater.assign(static_cast<size_t>(total), 0);
        for (int k = 0; k < total; ++k) {
            if (m_sKey[k] >= T) continue;
            const float r = m_sDen[k] + m_sMot[k];
            const Vec3& q = m_sPos[k];
            for (int o = static_cast<int>(m_sOwner[k]) + 1; o < nb && !m_sLater[k]; ++o) {
                const float* bx = &m_bodyBox[static_cast<size_t>(o) * 6];
                m_sLater[k] = q.x + r >= bx[0] && q.y + r >= bx[1] && q.z + r >= bx[2] && q.x - r <= bx[3] && q.y - r <= bx[4] && q.z - r <= bx[5];
            }
        }
        for (uint32_t k = 0; k < T; ++k) m_sStart[k + 1] += m_sStart[k];
        m_sCur.assign(m_sStart.begin(), m_sStart.end() - 1);
        for (int k = 0; k < total; ++k) if (m_sKey[k] < T) m_sItems[m_sCur[m_sKey[k]]++] = static_cast<uint32_t>(k); // 칸 안은 전역 순서 (몸 순서)
    }
    int processed = 0;
    const int cap = std::max(1, m_params.maxSoftContactsPerPass);
    bool capHit = false;
    // 시작 몸을 하위 스텝마다 돌린다 — 상한에 걸려도 늘 같은 몸만 빠지지 않게
    const int start = static_cast<int>(m_substepCounter % static_cast<uint32_t>(nb));
    for (int ka = 0; ka < nb; ++ka) {
        const int a = (start + ka) % nb;
        SoftBody3D::Impl& sa = *m_slots[m_dense[a]].body->m;
        for (int ga = m_sBodyOff[a]; ga < m_sBodyOff[a + 1]; ++ga) {
            if (m_sKey[ga] >= T || !m_sLater[ga]) continue; // 뒤 번호 몸 상자와 안 겹치면 이 프록시가 찾을 쌍이 없다 (앞 몸 쌍은 앞 몸이 찾는다)
            if (capHit) { ++m_lastDropped; continue; }
            const SoftBody3D::Impl::Proxy& pa = sa.proxies[ga - m_sBodyOff[a]];
            int cx, cy, cz;
            cellOf(m_sPos[ga], cx, cy, cz);
            for (int dz = -1; dz <= 1 && !capHit; ++dz)
                for (int dy = -1; dy <= 1 && !capHit; ++dy)
                    for (int dx = -1; dx <= 1 && !capHit; ++dx) {
                        const uint32_t bk = hash(cx + dx, cy + dy, cz + dz);
                        // 뒤 몸 항목부터 (같은 몸·앞 몸 건너뜀)
                        const uint32_t* beg = m_sItems.data() + m_sStart[bk];
                        const uint32_t* end = m_sItems.data() + m_sStart[bk + 1];
                        const uint32_t* first = std::upper_bound(beg, end, static_cast<uint32_t>(m_sBodyOff[a + 1] - 1));
                        for (const uint32_t* it = first; it < end; ++it) {
                            const int gb = static_cast<int>(*it);
                            const int b = static_cast<int>(m_sOwner[gb]);
                            if (b <= a) continue;
                            SoftBody3D::Impl& sb = *m_slots[m_dense[b]].body->m;
                            const SoftBody3D::Impl::Proxy& pb = sb.proxies[gb - m_sBodyOff[b]];
                            const float R = m_sDen[ga] + m_sDen[gb];
                            // 거르기는 패스 시작에 모은 중심으로 (여유 25%), 통과한 쌍만 지금 입자 위치로 다시 계산해 민다
                            {
                                const Vec3 dc = m_sPos[ga] - m_sPos[gb];
                                const float Rs = 1.25f * R + m_sMot[ga] + m_sMot[gb]; // 이번 하위 스텝 이동까지 (선분 판정)
                                if (!(Dot(dc, dc) < Rs * Rs)) continue;
                            }
                            const Vec3 ca = sa.EvalX(pa), cb = sb.EvalX(pb);
                            const Vec3 d = ca - cb;
                            const float l2 = Dot(d, d);
                            Vec3 n;
                            float pen;
                            if (l2 < R * R) {
                                if (processed >= cap) { capHit = true; break; }
                                float l = std::sqrt(l2);
                                if (l > 1e-7f) n = d * (1.0f / l);
                                else { n = Normalize(sa.EvalP(pa) - sb.EvalP(pb)); if (Length(n) < 0.5f) n = { 0, 1, 0 }; l = 0; }
                                pen = R - l;
                            } else {
                                // 선분 판정: 상대 중심이 하위 스텝 동안 반지름 합 구를 지나쳤나 (빠른 작은 구끼리 건너뛰기 방지) → 처음 닿은 법선의 접평면으로 되돌린다
                                const Vec3 r0 = sa.EvalP(pa) - sb.EvalP(pb);
                                float t;
                                if (!RaySphere(r0, d - r0, Vec3{}, R, t)) continue;
                                if (processed >= cap) { capHit = true; break; }
                                n = Normalize(r0 + (d - r0) * t);
                                pen = R - Dot(d, n);
                            }
                            const float da = sa.Den(pa), db = sb.Den(pb);
                            if (!(pen > 0) || !std::isfinite(pen) || !(da + db > 0)) continue;
                            const float fa = pen * da / (da + db), fb = pen * db / (da + db);
                            for (int k = 0; k < 8; ++k) if (pa.wt[k] > 0) sa.x[pa.idx[k]] += n * (fa * pa.wt[k] * sa.wc[pa.idx[k]] / da);
                            for (int k = 0; k < 8; ++k) if (pb.wt[k] > 0) sb.x[pb.idx[k]] -= n * (fb * pb.wt[k] * sb.wc[pb.idx[k]] / db);
                            m_contacts.push_back({ static_cast<uint32_t>(a), static_cast<uint32_t>(b), ga - m_sBodyOff[a], gb - m_sBodyOff[b], n, pen, static_cast<uint32_t>(m_contacts.size()) });
                            ++processed;
                        }
                    }
        }
    }
}

void SoftBodyWorld::Substep(float h)
{
    const int nb = BodyCount();
    const EnvCache& cache = *m_cache;
    ++m_substepCounter;
    for (int b = 0; b < nb; ++b) {
        SoftBody3D& body = BodyAt(b);
        body.m->collideAll = m_params.collideEveryIteration;
        body.m->globalFinalOnly = m_params.globalVolumeFinalOnly;
        body.m->BeginSubstep(body, h, cache, m_env);
    }
    m_contacts.clear();
    const bool soft = m_params.softContacts && nb > 1;
    const int iters = std::max(1, m_params.iterations);
    for (int it = 0; it < iters; ++it) {
        for (int b = 0; b < nb; ++b) BodyAt(b).m->SolveIteration(h, cache, m_env, !soft && it == iters - 1);
        if (soft && it == iters - 1) SolveSoftContacts(true); // 몸끼리는 마지막 반복 + 아래 추가 패스
    }
    if (soft) {
        // 끝 투영(전체 부피·환경 충돌) 뒤에 추가 패스 — 투영이 다시 겹치게 한 것까지 푼다
        for (int b = 0; b < nb; ++b) {
            SoftBody3D::Impl& s = *BodyAt(b).m;
            if (s.p.volumeMode == SoftVolumeMode::PerTetAndGlobal || s.p.volumeMode == SoftVolumeMode::Global) s.FinalProject(h, cache, m_env);
            else s.Collide(cache, m_env);
        }
        for (int k = 0; k < m_params.contactPasses; ++k) SolveSoftContacts(false);
    }
    // 몸끼리 접촉: (몸·프록시 쌍) 으로 합친다
    auto sameKey = [](const SoftContact& x, const SoftContact& y) { return x.a == y.a && x.i == y.i && x.b == y.b && x.j == y.j; };
    if (!m_contacts.empty()) {
        std::sort(m_contacts.begin(), m_contacts.end(), [](const SoftContact& x, const SoftContact& y) {
            if (x.a != y.a) return x.a < y.a;
            if (x.i != y.i) return x.i < y.i;
            if (x.b != y.b) return x.b < y.b;
            if (x.j != y.j) return x.j < y.j;
            return x.seq < y.seq;
        });
        // 정지 마찰 (위치 단계, Macklin 등 2014): 휴지 접촉(법선 상대 속도 < 0.1 m/s + |g|·h — 충격 순간은 운동 마찰만)의 이번 하위 스텝
        // 상대 접선 이동이 μ·법선 보정량보다 작으면 되돌린다. 판정은 몸 쌍 묶음 단위: 접선 이동 크기 합 < μ·보정량 합이면 묶음을 붙인다.
        // 붙인 묶음은 꼭짓점 단위로: 두 몸의 접촉 프록시가 매립된 꼭짓점의 접선 이동을 두 접촉 조각의 질량 가중 평균 이동으로 맞춘다
        //  · 접선은 «묶음 법선»(보정량 가중 평균) 기준 — 구–구 접촉 법선은 울퉁불퉁한 구 표면을 따라 기울어 접촉별 법선으로 되돌리면 법선 보정의 비탈
        //    성분이 남아 쌓였다. 프록시 단위로 되돌리면 성긴 격자 꼭짓점을 여러 프록시가 나눠 가져 서로 덜·더 되돌려 몸이 기어갔다 (10° 에서 μ 와 무관하게
        //    20~40 mm/s) — 꼭짓점마다 한 번만, 경사면에 붙는 환경 정지 마찰과 같은 입자 단위로 한다.
        // 묶음이 원뿔 밖(미끄러짐)이면 접촉별 판정으로 그 접촉만 프록시 단위로 되돌린다 (한 프록시의 여러 접촉은 접촉 수로 나눔).
        // 환경 정지 마찰을 먼저 한다: 거기서 붙은 입자는 고정으로 본다 (아니면 몸끼리 마찰이 옮긴 바닥 몸 꼭짓점을 환경 마찰이 다시 되돌려
        // 위 몸만 절반씩 계속 미끄러졌다 — 1셀 두께 판은 바닥 표본이 윗면 꼭짓점에도 매립된다)
        const float mu = m_params.softFriction;
        if (mu > 0) {
            for (int b = 0; b < nb; ++b) { SoftBody3D::Impl& s = *BodyAt(b).m; s.EnvStaticFriction(h); s.staticDone = true; }
            m_sf.clear(); m_sfKey.clear(); m_sfNrm.clear(); m_sfT.clear(); m_sfN.clear(); m_sfU.clear(); m_sfW.clear();
            for (int b = 0; b < nb; ++b) {
                SoftBody3D::Impl& s = *BodyAt(b).m;
                s.sfCnt.assign(s.proxies.size(), 0);
                s.sfMark.assign(s.x.size(), 0);
            }
            for (size_t k = 0; k < m_contacts.size();) {
                size_t e = k;
                float d = 0;
                while (e < m_contacts.size() && sameKey(m_contacts[e], m_contacts[k])) d += m_contacts[e++].depth;
                const SoftContact& c = m_contacts[e - 1];
                SoftBody3D::Impl& A = *BodyAt(static_cast<int>(c.a)).m;
                SoftBody3D::Impl& B = *BodyAt(static_cast<int>(c.b)).m;
                const SoftBody3D::Impl::Proxy& pa = A.proxies[c.i];
                const SoftBody3D::Impl::Proxy& pb = B.proxies[c.j];
                const Vec3 rel = (A.EvalX(pa) - A.EvalP(pa)) - (B.EvalX(pb) - B.EvalP(pb));
                const float vStick = 0.1f + std::max(Length(A.p.gravity), Length(B.p.gravity)) * h;
                const bool rest = std::fabs(Dot(A.EvalV(pa) - B.EvalV(pb), c.n)) < vStick; // v = 이번 하위 스텝 예측 속도
                size_t g = 0;
                if (rest) {
                    const uint64_t pk = (static_cast<uint64_t>(c.a) << 32) | static_cast<uint64_t>(c.b);
                    while (g < m_sfKey.size() && m_sfKey[g] != pk) ++g; // 닿은 몸 쌍은 보통 몇 개뿐
                    if (g == m_sfKey.size()) {
                        m_sfKey.push_back(pk); m_sfNrm.push_back({}); m_sfT.push_back(0); m_sfN.push_back(0);
                        m_sfU.push_back({}); m_sfU.push_back({}); m_sfW.push_back(0); m_sfW.push_back(0);
                    }
                    m_sfNrm[g] += c.n * d;
                    m_sfN[g] += d;
                    // 접촉 조각 평균 이동 (프록시 질량 ≈ 1/Den 가중, 환경에 붙은 꼭짓점이 있는 프록시는 사실상 고정)
                    auto anchored = [](const SoftBody3D::Impl& S, const SoftBody3D::Impl::Proxy& pr) {
                        for (int q = 0; q < 8; ++q) if (pr.wt[q] > 0 && S.envStuck[pr.idx[q]]) return true;
                        return false;
                    };
                    const float wa = anchored(A, pa) ? 1e12f : 1.0f / std::max(A.Den(pa), 1e-12f);
                    const float wb = anchored(B, pb) ? 1e12f : 1.0f / std::max(B.Den(pb), 1e-12f);
                    m_sfU[2 * g] += (A.EvalX(pa) - A.EvalP(pa)) * wa;  m_sfW[2 * g] += wa;
                    m_sfU[2 * g + 1] += (B.EvalX(pb) - B.EvalP(pb)) * wb; m_sfW[2 * g + 1] += wb;
                    ++A.sfCnt[c.i]; ++B.sfCnt[c.j];
                }
                m_sf.push_back({ e - 1, rel, rest ? d : -1.0f, g });
                k = e;
            }
            for (Vec3& nn : m_sfNrm) { const float l = Length(nn); nn = l > 1e-12f ? nn * (1.0f / l) : Vec3{}; }
            for (const SoftStick& s : m_sf) {
                if (s.d < 0) continue;
                const Vec3& nn = m_sfNrm[s.g];
                m_sfT[s.g] += Length(s.rel - nn * Dot(s.rel, nn));
            }
            for (const SoftStick& s : m_sf) {
                if (s.d < 0) continue;
                const SoftContact& c = m_contacts[s.ci];
                SoftBody3D::Impl& A = *BodyAt(static_cast<int>(c.a)).m;
                SoftBody3D::Impl& B = *BodyAt(static_cast<int>(c.b)).m;
                const SoftBody3D::Impl::Proxy& pa = A.proxies[c.i];
                const SoftBody3D::Impl::Proxy& pb = B.proxies[c.j];
                if (m_sfT[s.g] < mu * m_sfN[s.g]) {
                    // 붙음: 두 조각의 공통 이동 u (운동량 보존 가중) 로 꼭짓점 접선 이동을 맞춘다
                    const Vec3& nn = m_sfNrm[s.g];
                    const float wA = m_sfW[2 * s.g], wB = m_sfW[2 * s.g + 1];
                    const Vec3 u = (m_sfU[2 * s.g] + m_sfU[2 * s.g + 1]) * (1.0f / (wA + wB));
                    const Vec3 ut = u - nn * Dot(u, nn);
                    auto pin = [&](SoftBody3D::Impl& S, const SoftBody3D::Impl::Proxy& pr) {
                        for (int q = 0; q < 8; ++q) {
                            if (pr.wt[q] <= 0) continue;
                            const int v = pr.idx[q];
                            if (S.sfMark[v] || S.envStuck[v]) continue;
                            S.sfMark[v] = 1;
                            const Vec3 dv = S.x[v] - S.prev[v];
                            S.x[v] -= (dv - nn * Dot(dv, nn)) - ut;
                        }
                    };
                    pin(A, pa);
                    pin(B, pb);
                    continue;
                }
                const Vec3 dt = s.rel - c.n * Dot(s.rel, c.n);
                if (!(Length(dt) < mu * s.d)) continue;
                const float da = A.Den(pa), db = B.Den(pb);
                if (!(da + db > 0)) continue;
                // 각 쪽은 자기 프록시의 접촉 수로 나눈다
                const float ja = 1.0f / static_cast<float>(std::max(1, A.sfCnt[c.i])), jb = 1.0f / static_cast<float>(std::max(1, B.sfCnt[c.j]));
                const Vec3 ma = dt * (-ja * da / (da + db)), mb = dt * (jb * db / (da + db));
                for (int q = 0; q < 8; ++q) if (pa.wt[q] > 0) A.x[pa.idx[q]] += ma * (pa.wt[q] * A.wc[pa.idx[q]] / da);
                for (int q = 0; q < 8; ++q) if (pb.wt[q] > 0) B.x[pb.idx[q]] += mb * (pb.wt[q] * B.wc[pb.idx[q]] / db);
            }
        }
    }
    for (int b = 0; b < nb; ++b) BodyAt(b).m->EndSubstep(h);
    // 운동 마찰: 접촉마다 쿨롱 한 번 (보정량 합 = 법선 힘). 프록시 속도 = 매립 가중 평균, 변화는 위치와 같은 비율로 나눔
    if (!m_contacts.empty()) {
        const float mu = m_params.softFriction;
        size_t k = 0;
        while (k < m_contacts.size()) {
            size_t e = k;
            float d = 0;
            while (e < m_contacts.size() && m_contacts[e].a == m_contacts[k].a && m_contacts[e].i == m_contacts[k].i
                   && m_contacts[e].b == m_contacts[k].b && m_contacts[e].j == m_contacts[k].j) d += m_contacts[e++].depth;
            const SoftContact& c = m_contacts[e - 1];
            ++m_lastContacts;
            if (mu > 0) {
                SoftBody3D::Impl& A = *BodyAt(static_cast<int>(c.a)).m;
                SoftBody3D::Impl& B = *BodyAt(static_cast<int>(c.b)).m;
                const SoftBody3D::Impl::Proxy& pa = A.proxies[c.i];
                const SoftBody3D::Impl::Proxy& pb = B.proxies[c.j];
                const float da = A.Den(pa), db = B.Den(pb);
                Vec3 vr = A.EvalV(pa) - B.EvalV(pb);
                // 위치 보정이 만든 벌어지는 법선 속도는 없앤다 (비탄성 접촉 — 몰린 무리에서 보정·제약이 서로 밀며 떨리지 않게)
                const float vn = Dot(vr, c.n);
                if (vn > 0) {
                    const Vec3 dvn = c.n * vn;
                    const Vec3 dva = dvn * (-da / (da + db)), dvb = dvn * (db / (da + db));
                    for (int q = 0; q < 8; ++q) if (pa.wt[q] > 0) A.v[pa.idx[q]] += dva * (pa.wt[q] * A.wc[pa.idx[q]] / da);
                    for (int q = 0; q < 8; ++q) if (pb.wt[q] > 0) B.v[pb.idx[q]] += dvb * (pb.wt[q] * B.wc[pb.idx[q]] / db);
                    vr -= dvn;
                }
                const Vec3 vt = vr - c.n * Dot(vr, c.n);
                const float lt = Length(vt);
                if (da + db > 0 && lt > 1e-9f && std::isfinite(lt)) {
                    const Vec3 dv = vt * (std::min(mu * d / h, lt) / lt);
                    const Vec3 dva = dv * (-da / (da + db)), dvb = dv * (db / (da + db));
                    for (int q = 0; q < 8; ++q) if (pa.wt[q] > 0) A.v[pa.idx[q]] += dva * (pa.wt[q] * A.wc[pa.idx[q]] / da);
                    for (int q = 0; q < 8; ++q) if (pb.wt[q] > 0) B.v[pb.idx[q]] += dvb * (pb.wt[q] * B.wc[pb.idx[q]] / db);
                }
            }
            k = e;
        }
    }
}

void SoftBodyWorld::StepExact(float h, int substeps)
{
    m_lastSubsteps = 0;
    m_lastContacts = 0;
    m_lastDropped = 0;
    if (!(h > 0) || substeps <= 0) return;
    if (!m_inStep) m_frameAccum += h * static_cast<float>(substeps); // SetFrame 미분용 실제 시간 (Step 이 부르면 Step 이 dt 를 더한다)
    if (m_dense.empty()) { ApplyPending(); return; }
    m_stepping = true; // 콜백 안 Add/Remove/Clear 는 대기열로
    for (int b = 0; b < BodyCount(); ++b) BodyAt(b).m->SampleAmbient();
    if (!m_cache) m_cache = std::make_unique<EnvCacheHolder>();
    m_cache->Build(m_env);
    for (int k = 0; k < substeps; ++k) Substep(h);
    for (int b = 0; b < BodyCount(); ++b) BodyAt(b).m->lastSubsteps = substeps;
    m_lastSubsteps = substeps;
    m_stepping = false;
    ApplyPending();
}

void SoftBodyWorld::Step(float dt)
{
    m_lastSubsteps = 0;
    m_lastContacts = 0;
    m_lastDropped = 0;
    if (!(dt > 0)) return;
    m_frameAccum += dt; // 하위 스텝을 몇 번 돌든 실제 경과 시간 (144·165 Hz 에서 하위 스텝 0 번인 프레임도 센다)
    if (m_dense.empty()) return;
    const float h = m_params.substep > 1e-5f ? m_params.substep : 1.0f / 120.0f;
    m_accum += dt;
    int n = static_cast<int>(std::floor(m_accum / h + 1e-3f));
    if (n > m_params.maxSubsteps) { n = m_params.maxSubsteps; m_accum = 0; }
    else m_accum = std::max(0.0f, m_accum - n * h);
    m_inStep = true;
    if (n > 0) StepExact(h, n);
    m_inStep = false;
}

} // namespace ce
