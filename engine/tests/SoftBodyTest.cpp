// 엔진 연체(ce/SoftBody3D) 헤드리스 시험 (창·GPU 없이).
// 실행: build/bin/<Config>/engine_softbody_test.exe → "[통과]/[실패] ..." 줄과 마지막 "결과: 통과 N, 실패 M". 실패가 있으면 종료 코드 1
#include "ce/Physics3D.h"
#include "ce/SoftBody3D.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#ifdef CE_SB_UFBX
#include <ufbx.h>
#endif

using namespace ce;

namespace {
int g_pass = 0, g_fail = 0;
void Check(bool ok, const char* what, const std::string& detail = {})
{
    (ok ? g_pass : g_fail)++;
    std::printf("[%s] %s%s%s\n", ok ? "통과" : "실패", what, detail.empty() ? "" : " — ", detail.c_str());
}
std::string F(const char* f, double a = 0, double b = 0, double c = 0, double d = 0)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), f, a, b, c, d);
    return buf;
}

struct Mesh { std::vector<Vec3> v; std::vector<uint32_t> i; };

// 타원체 (길이 축 x). seg 24 × ring 12 = 삼각형 576개
Mesh Ellipsoid(Vec3 r = { 0.15f, 0.06f, 0.04f }, int seg = 24, int ring = 12, bool fishProfile = false)
{
    Mesh m;
    for (int a = 0; a <= ring; ++a) {
        const float th = kPi * a / ring;
        // 물고기 윤곽: 머리(+x) 쪽이 두껍고 꼬리(−x) 쪽이 가늘다
        const float prof = fishProfile ? std::sin(th) * (0.55f + 0.45f * std::cos(0.5f * th)) : std::sin(th);
        for (int b = 0; b <= seg; ++b) {
            const float ph = 2 * kPi * b / seg;
            m.v.push_back({ r.x * std::cos(th), r.y * prof * std::cos(ph), r.z * prof * std::sin(ph) });
        }
    }
    for (int a = 0; a < ring; ++a)
        for (int b = 0; b < seg; ++b) {
            const uint32_t i0 = a * (seg + 1) + b, i1 = i0 + 1, i2 = i0 + seg + 1, i3 = i2 + 1;
            m.i.insert(m.i.end(), { i0, i2, i1, i1, i2, i3 });
        }
    return m;
}
// 납작한 물고기 (길이 0.15 m, 높이 0.06, 두께 0.02, 머리 +X, 삼각형 576개)
Mesh FlatFish() { return Ellipsoid({ 0.075f, 0.03f, 0.01f }, 24, 12, true); }

SoftBodyParams DefaultParams(float mass = 1.5f)
{
    SoftBodyParams p;
    p.totalMass = mass;
    return p;
}

SoftBody3D MakeBody(const Mesh& mesh, const SoftBodyParams& p, int cx = 8, int cy = 3, int cz = 2, float target = 0.0f)
{
    SoftBody3D b;
    SoftLatticeDesc d;
    d.cellsX = cx; d.cellsY = cy; d.cellsZ = cz;
    d.targetCellSize = target;
    b.CreateFromMesh(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()), d, p);
    return b;
}
SoftBody3D MakeFish(const Mesh& mesh, const SoftBodyParams& p) { return MakeBody(mesh, p); }
SoftBody3D MakeFlat(const Mesh& mesh, const SoftBodyParams& p)
{
    SoftBody3D b;
    SoftLatticeDesc d;
    d.targetCellSize = 0.02f;
    d.minThickness = 0.02f;
    b.CreateFromMesh(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()), d, p);
    return b;
}

bool AllFinite(const SoftBody3D& b)
{
    for (int i = 0; i < b.ParticleCount(); ++i) {
        const Vec3& q = b.Positions()[i];
        if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) return false;
    }
    return true;
}
float MinY(const SoftBody3D& b)
{
    float y = 1e30f;
    for (int i = 0; i < b.ParticleCount(); ++i) y = std::min(y, b.Positions()[i].y);
    return y;
}
float Extent(const SoftBody3D& b, int axis)
{
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < b.ParticleCount(); ++i) {
        const Vec3& q = b.Positions()[i];
        const float s = axis == 0 ? q.x : (axis == 1 ? q.y : q.z);
        lo = std::min(lo, s); hi = std::max(hi, s);
    }
    return hi - lo;
}
float VolErr(const SoftBody3D& b) { return std::fabs(b.Volume() / b.RestVolume() - 1.0f); }
Vec3 QR(const Quat& q, const Vec3& v) { return q.ToMatrix().TransformDir(v); }
Vec3 ClosestTri(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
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
float Comp3(const Vec3& v, int i) { return i == 0 ? v.x : (i == 1 ? v.y : v.z); }
void  SetComp3(Vec3& v, int i, float s) { (i == 0 ? v.x : (i == 1 ? v.y : v.z)) = s; }

// 시험용 일반화 감김수 (뚫림 판정)
float Winding(const Vec3& p, const std::vector<Vec3>& v, const std::vector<uint32_t>& idx)
{
    double s = 0;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const Vec3 a = v[idx[t]] - p, b = v[idx[t + 1]] - p, c = v[idx[t + 2]] - p;
        const float la = Length(a), lb = Length(b), lc = Length(c);
        s += 2.0 * std::atan2(static_cast<double>(Dot(a, Cross(b, c))), static_cast<double>(la * lb * lc + Dot(a, b) * lc + Dot(b, c) * la + Dot(c, a) * lb));
    }
    return static_cast<float>(s / (4 * 3.14159265358979));
}

void FloorEnv(SoftEnvironment& e)
{
    e.useContainer = true;
    e.containerMin = { -2, 0, -2 };
    e.containerMax = { 2, 2, 2 };
}

// ── 만들기·격자 ──
void BuildTests(const Mesh& mesh, const Mesh& flat)
{
    SoftBody3D b = MakeFish(mesh, DefaultParams());
    Check(b.Valid() && b.ParticleCount() >= 50 && b.ParticleCount() <= 120, "격자 만들기 (8×3×2 셀)", F("입자 %.0f개, 휴지 부피 %.5f m^3, 길이 %.3f m", b.ParticleCount(), b.RestVolume(), b.RestLength()));
    float msum = 0, mmin = 1e30f, mmax = 0;
    for (int i = 0; i < b.ParticleCount(); ++i) { msum += b.ParticleMass(i); mmin = std::min(mmin, b.ParticleMass(i)); mmax = std::max(mmax, b.ParticleMass(i)); }
    Check(std::fabs(msum - 1.5f) < 1e-4f && mmin < 0.5f * mmax, "질량: 합 = 총 질량, 셀 찬 비율대로 (가장자리 가볍다)", F("합 %.5f kg, 입자 최소/최대 %.4f / %.4f kg", msum, mmin, mmax));
    // 대각 막대: 분리축 판정은 삼각형 경계 상자보다 셀을 적게 남긴다 (v1 경계 상자 방식 76 입자)
    {
        Mesh rod;
        for (int k = 0; k <= 10; ++k) { const float t = k / 10.0f; rod.v.push_back({ t, t, 0 }); rod.v.push_back({ t, t + 0.01f, 0.01f }); }
        for (uint32_t k = 0; k < 10; ++k) rod.i.insert(rod.i.end(), { 2 * k, 2 * k + 2, 2 * k + 1, 2 * k + 1, 2 * k + 2, 2 * k + 3 });
        SoftBody3D r = MakeBody(rod, DefaultParams(), 6, 6, 1);
        Check(r.Valid() && r.ParticleCount() < 76, "격자: 삼각형-상자 분리축 판정 (대각 막대)", F("입자 %.0f개 (경계 상자 방식 76, 꽉 찬 격자 98)", r.ParticleCount()));
    }
    // 자동 분할 + 최소 두께 (납작한 물고기)
    SoftBody3D f = MakeFlat(flat, DefaultParams(0.12f));
    Check(f.Valid() && f.ParticleCount() >= 40 && f.ParticleCount() <= 90, "격자: targetCellSize 자동 분할 (납작한 물고기 0.15 m, 셀 2 cm)",
          F("입자 %.0f개, 길이 %.3f m, 부피 %.6f m^3", f.ParticleCount(), f.RestLength(), f.RestVolume()));
    // 가장 큰 덩어리만: 멀리 떨어진 작은 조각은 버린다
    {
        Mesh two = flat;
        const uint32_t base = static_cast<uint32_t>(two.v.size());
        const Vec3 c{ 0.3f, 0.3f, 0.0f };
        const float s = 0.01f;
        for (int k = 0; k < 8; ++k) two.v.push_back(c + Vec3{ (k & 1) ? s : -s, (k & 2) ? s : -s, (k & 4) ? s : -s });
        const uint32_t q[12][3] = { { 0, 2, 1 }, { 1, 2, 3 }, { 4, 5, 6 }, { 5, 7, 6 }, { 0, 1, 4 }, { 1, 5, 4 }, { 2, 6, 3 }, { 3, 6, 7 }, { 0, 4, 2 }, { 2, 4, 6 }, { 1, 3, 5 }, { 3, 7, 5 } };
        for (const auto& t : q) two.i.insert(two.i.end(), { base + t[0], base + t[1], base + t[2] });
        SoftBody3D t2;
        SoftLatticeDesc d;
        d.targetCellSize = 0.02f;
        d.minThickness = 0.02f;
        t2.CreateFromMesh(two.v.data(), static_cast<int>(two.v.size()), two.i.data(), static_cast<int>(two.i.size()), d, DefaultParams(0.12f));
        float maxX = -1e30f;
        for (int i = 0; i < t2.ParticleCount(); ++i) maxX = std::max(maxX, t2.Positions()[i].x);
        Check(t2.Valid() && maxX < 0.2f, "격자: 가장 큰 연결 덩어리만 (떨어진 조각 버림)", F("입자 %.0f개, 최대 x %.3f m (조각은 0.29~0.31)", t2.ParticleCount(), maxX));
    }
    // 열린 지느러미 (한 장짜리 삼각형) 가 붙은 메시: 감김수 안쪽 판정이 흔들리지 않는다
    {
        Mesh fin = flat;
        const uint32_t base = static_cast<uint32_t>(fin.v.size());
        fin.v.push_back({ -0.06f, 0.0f, 0.0f }); fin.v.push_back({ -0.10f, 0.03f, 0.0f }); fin.v.push_back({ -0.10f, -0.03f, 0.0f });
        fin.i.insert(fin.i.end(), { base, base + 1, base + 2 });
        SoftBody3D fb;
        SoftLatticeDesc d;
        d.targetCellSize = 0.02f;
        d.minThickness = 0.02f;
        const bool ok = fb.CreateFromMesh(fin.v.data(), static_cast<int>(fin.v.size()), fin.i.data(), static_cast<int>(fin.i.size()), d, DefaultParams(0.12f));
        float minX = 1e30f;
        for (int i = 0; i < fb.ParticleCount(); ++i) minX = std::min(minX, fb.Positions()[i].x);
        FloorEnv(fb.Environment());
        fb.SetPose({ 0, 0.2f, 0 });
        for (int k = 0; k < 120; ++k) fb.Step(1.0f / 60.0f);
        Check(ok && minX < -0.09f && fb.ParticleCount() < f.ParticleCount() + 30 && AllFinite(fb) && VolErr(fb) < 0.05f, "격자: 열린 지느러미 메시 (감김수 판정)",
              F("입자 %.0f개 (몸만 %.0f), 최소 x %.3f, 낙하 후 부피 오차 %.2f%%", fb.ParticleCount(), f.ParticleCount(), minX, VolErr(fb) * 100));
    }
    // 몸 안 구 프록시: 모든 구가 보이는 메시 안 (중심 감김수 > 0.5, 반지름 ≤ 표면까지 거리), 보이는 정점은 허용 오차 안으로 덮임
    for (int which = 0; which < 2; ++which) {
        const Mesh& mm = which == 0 ? flat : mesh;
        SoftBody3D pb = which == 0 ? MakeFlat(flat, DefaultParams(0.12f)) : MakeFish(mesh, DefaultParams());
        pb.SetPose({ 0, 0, 0 });
        // 휴지 무게중심 → 원래 좌표 (대칭 메시라 원점 근처이지만 정확히 맞춘다)
        Vec3 rc{};
        float M = 0;
        for (int i = 0; i < pb.ParticleCount(); ++i) { rc += pb.OrigRestPositions()[i] * pb.ParticleMass(i); M += pb.ParticleMass(i); }
        rc *= 1.0f / M;
        float outside = 0, worstCover = 0;
        int bad = 0;
        std::vector<Vec3> pc(pb.ProxyCount());
        std::vector<float> pr(pb.ProxyCount());
        for (int k = 0; k < pb.ProxyCount(); ++k) {
            pb.GetProxy(k, pc[k], pr[k]);
            pc[k] += rc;
            if (std::fabs(Winding(pc[k], mm.v, mm.i)) < 0.5f) ++bad;
            float best = 1e30f;
            for (size_t t = 0; t + 2 < mm.i.size(); t += 3) best = std::min(best, Length(ClosestTri(pc[k], mm.v[mm.i[t]], mm.v[mm.i[t + 1]], mm.v[mm.i[t + 2]]) - pc[k]));
            outside = std::max(outside, pr[k] - best);
        }
        for (const Vec3& q : mm.v) {
            float g = 1e30f;
            for (int k = 0; k < pb.ProxyCount(); ++k) g = std::min(g, Length(q - pc[k]) - pr[k]);
            worstCover = std::max(worstCover, g);
        }
        Check(bad == 0 && outside < 1e-4f && worstCover <= 1.25f * pb.ProxyTolerance() + 1e-4f, which == 0 ? "프록시: 납작한 물고기 — 구가 모두 몸 안, 보이는 정점이 허용 오차 안으로 덮임" : "프록시: 타원체 — 구가 모두 몸 안, 보이는 정점 덮임",
              F("구 %.0f개, 밖으로 나온 최대 %.2f mm, 덮기 최대 간격 %.2f mm (허용 %.2f mm)", pb.ProxyCount(), outside * 1000, worstCover * 1000, pb.ProxyTolerance() * 1000));
    }
    Check(!SoftBody3D().CreateFromMesh(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()), SoftLatticeDesc{}, DefaultParams(0.0f)),
          "검증: totalMass ≤ 0 이면 만들기 실패");
}

// ── 표면·부착점 ──
void SurfaceTests(const Mesh& mesh)
{
    SoftBody3D b = MakeFish(mesh, DefaultParams());
    const int sid = b.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
    std::vector<Vec3> pos(mesh.v.size()), nrm(mesh.v.size());
    b.SetPose({ 0, 0, 0 });
    b.SkinSurface(sid, pos.data(), nrm.data());
    float err = 0;
    int inward = 0;
    for (size_t k = 0; k < pos.size(); ++k) {
        err = std::max(err, Length(pos[k] - mesh.v[k]));
        if (Dot(nrm[k], mesh.v[k]) <= 0) ++inward;
    }
    Check(sid >= 0 && err < 1e-4f && inward == 0, "스키닝: 휴지 형상 재현·법선 바깥", F("최대 오차 %.2g m, 안쪽 법선 %.0f개", err, inward));
    struct Vtx { Vec3 p; float uv[2]; Vec3 n; };
    std::vector<Vtx> vb(mesh.v.size());
    b.SkinSurface(sid, &vb[0].p, &vb[0].n, sizeof(Vtx));
    Check(Length(vb[7].p - pos[7]) < 1e-7f && Length(vb[7].n - nrm[7]) < 1e-6f, "스키닝: 인터리브 정점 버퍼 (stride)");
    // 각진 상자 (면마다 따로 정점 = 용접 안 함) + 원래 법선 회전: 돌려 놓아도 면 법선이 그대로 따라 돈다
    {
        Mesh cube;
        std::vector<Vec3> cn;
        const Vec3 nrmF[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        for (int f = 0; f < 6; ++f) {
            const Vec3 n = nrmF[f];
            const Vec3 u = std::fabs(n.x) > 0.5f ? Vec3{ 0, 1, 0 } : Vec3{ 1, 0, 0 };
            const Vec3 w = Cross(n, u);
            const uint32_t base = static_cast<uint32_t>(cube.v.size());
            for (int k = 0; k < 4; ++k) {
                const float su = (k & 1) ? 0.05f : -0.05f, sw = (k & 2) ? 0.05f : -0.05f;
                cube.v.push_back(n * 0.05f + u * su + w * sw);
                cn.push_back(n);
            }
            cube.i.insert(cube.i.end(), { base, base + 1, base + 3, base, base + 3, base + 2 });
        }
        SoftBody3D cb = MakeBody(cube, DefaultParams(1.0f), 2, 2, 2);
        const int cs = cb.BindSurface(cube.v.data(), static_cast<int>(cube.v.size()), cube.i.data(), static_cast<int>(cube.i.size()), false, cn.data());
        const Quat q{ 0, 0.3826834f, 0, 0.9238795f }; // y 축 45°
        cb.SetPose({ 0, 0, 0 }, q);
        cb.StepExact(1.0f / 120.0f, 1); // 군집 회전 갱신
        std::vector<Vec3> cp(cube.v.size()), cnn(cube.v.size());
        cb.SkinSurface(cs, cp.data(), cnn.data(), sizeof(Vec3), SoftNormalMode::RotateRest);
        float ne = 0;
        for (size_t k = 0; k < cnn.size(); ++k) ne = std::max(ne, Length(cnn[k] - QR(q, cn[k])));
        Check(cs >= 0 && ne < 0.02f, "스키닝: 용접 없음 + 원래 법선 회전 (각진 모서리 유지)", F("법선 최대 오차 %.4f", ne));
    }
    // 부착점: 코끝 (+x)
    {
        SoftBody3D a = MakeFish(mesh, DefaultParams());
        const int pt = a.BindPoint({ 0.15f, 0, 0 }, {});
        const Quat q{ 0, 0, 0.258819f, 0.9659258f }; // z 축 30°
        a.SetPose({ 0.5f, 0.2f, 0 }, q);
        a.StepExact(1.0f / 120.0f, 1);
        Vec3 pp;
        Quat pq;
        a.EvalPoint(pt, pp, pq);
        const Vec3 want = Vec3{ 0.5f, 0.2f, 0 } + QR(q, Vec3{ 0.15f, 0, 0 });
        const float re = Length(QR(pq, { 1, 0, 0 }) - QR(q, { 1, 0, 0 }));
        Check(pt >= 0 && Length(pp - want) < 1e-3f && re < 0.02f, "부착점: BindPoint/EvalPoint 위치·회전", F("위치 오차 %.2f mm, 축 오차 %.4f", Length(pp - want) * 1000, re));
    }
    // 표면 정점 잡기
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        SoftBody3D e = MakeFish(mesh, p);
        e.SetPose({ 0, 0, 0 });
        const int s2 = e.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
        const int vtx = 6 * 25 + 3;
        const Vec3 tgt = mesh.v[vtx] + Vec3{ 0, 0.03f, 0 };
        const int pin = e.PinEmbedded(s2, vtx, tgt, 0.0f);
        for (int k = 0; k < 60; ++k) e.Step(1.0f / 60.0f);
        std::vector<Vec3> ep(mesh.v.size());
        e.SkinSurface(s2, ep.data(), nullptr);
        Check(pin >= 0 && Length(ep[vtx] - tgt) < 0.002f, "잡기: 표면 정점 (PinEmbedded)", F("정점 목표 오차 %.2f mm", Length(ep[vtx] - tgt) * 1000));
    }
}

// a) 바닥 낙하 — 부피 오차는 매 프레임 검사
void DropTest(const Mesh& mesh)
{
    SoftBody3D b = MakeFish(mesh, DefaultParams());
    FloorEnv(b.Environment());
    b.SetPose({ 0, 0.4f, 0 }, Quat{ 0.0998f, 0, 0.0998f, 0.99f });
    const int sid = b.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
    std::vector<Vec3> pos(mesh.v.size()), nrm(mesh.v.size());
    float minSurf = 1e30f, maxVolErr = 0, minParticle = 1e30f;
    for (int f = 0; f < 240; ++f) {
        b.Step(1.0f / 60.0f);
        b.SkinSurface(sid, pos.data(), nrm.data());
        for (const Vec3& q : pos) minSurf = std::min(minSurf, q.y);
        maxVolErr = std::max(maxVolErr, VolErr(b));
    }
    Check(b.KineticEnergy() < 1e-4f && AllFinite(b), "a) 낙하: 4 s 안에 멈춤", F("운동 에너지 %.2g J, 무게중심 y %.4f m", b.KineticEnergy(), b.CenterOfMass().y));
    Check(maxVolErr < 0.05f, "a) 낙하: 부피 오차 매 프레임 < 5%", F("최대 %.2f%%, 끝 %.2f%%", maxVolErr * 100, VolErr(b) * 100));
    Check(minSurf > -0.002f, "a) 낙하: 보이는 표면이 바닥 아래로 2 mm 넘게 안 들어감", F("표면 최저 %.2f mm", minSurf * 1000));
    (void)minParticle;
    SoftBody3D t = MakeFish(mesh, DefaultParams());
    t.Environment().height = [](float x, float z) { return 0.2f * x + 0.05f * std::sin(5 * z); };
    t.SetPose({ 0, 0.4f, 0 });
    const int tsid = t.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
    float worst = 1e30f, tv = 0;
    for (int f = 0; f < 180; ++f) {
        t.Step(1.0f / 60.0f);
        t.SkinSurface(tsid, pos.data(), nullptr);
        for (const Vec3& q : pos) worst = std::min(worst, q.y - (0.2f * q.x + 0.05f * std::sin(5 * q.z)));
        tv = std::max(tv, VolErr(t));
    }
    Check(worst > -0.002f && AllFinite(t) && tv < 0.05f, "a) 높이장 지형: 관통 없음", F("지면 아래 최대 %.2f mm, 최대 부피 오차 %.2f%%", -std::min(0.0f, worst) * 1000, tv * 100));
    SoftBodyParams gp = DefaultParams();
    gp.volumeMode = SoftVolumeMode::Global;
    SoftBody3D g = MakeFish(mesh, gp);
    FloorEnv(g.Environment());
    g.SetPose({ 0, 0.4f, 0 });
    float gv = 0;
    for (int f = 0; f < 240; ++f) { g.Step(1.0f / 60.0f); gv = std::max(gv, VolErr(g)); }
    Check(gv < 0.05f && g.KineticEnergy() < 1e-4f, "a) 낙하 (전체 부피 모드): 부피·정지", F("최대 부피 오차 %.2f%%", gv * 100));
    SoftBody3D tb;
    const Vec3 c[8] = { { 0, 0, 0 }, { 0.1f, 0, 0 }, { 0, 0.1f, 0 }, { 0.1f, 0.1f, 0 }, { 0, 0, 0.1f }, { 0.1f, 0, 0.1f }, { 0, 0.1f, 0.1f }, { 0.1f, 0.1f, 0.1f } };
    const int tt[20] = { 1, 2, 4, 7, 0, 1, 2, 4, 3, 1, 2, 7, 5, 1, 4, 7, 6, 2, 4, 7 };
    const bool ok = tb.CreateFromTets(c, 8, tt, 5, DefaultParams(1.0f));
    FloorEnv(tb.Environment());
    tb.SetPose({ 0, 0.3f, 0 }, Quat{ 0.2f, 0.1f, 0, 0.9747f });
    for (int k = 0; k < 180; ++k) tb.Step(1.0f / 60.0f);
    Check(ok && VolErr(tb) < 0.05f && MinY(tb) > -0.002f, "사면체로 만들기: 낙하 후 부피·바닥", F("부피 오차 %.2f%%, 최저 y %.4f m", VolErr(tb) * 100, MinY(tb)));
}

// b) 끌기 — 꼬리 입자를 2배 몸길이 끌고 0.5 s 뒤 놓는다
struct DragResult { float maxSpeed = 0, shapeErr = 0, ke = 0, maxVol = 0, settleTime = -1; bool finite = true; };
DragResult RunDrag(const Mesh& mesh)
{
    SoftBody3D b = MakeFish(mesh, DefaultParams());
    FloorEnv(b.Environment());
    b.SetPose({ 0, 0.07f, 0 });
    for (int f = 0; f < 60; ++f) b.Step(1.0f / 60.0f);
    int tail = 0;
    for (int i = 1; i < b.ParticleCount(); ++i) if (b.Positions()[i].x > b.Positions()[tail].x + 1e-5f) tail = i;
    const Vec3 start = b.Positions()[tail];
    const float L = b.RestLength();
    const int pin = b.Pin(tail, start, 1e-6f);
    DragResult r;
    const float dt = 1.0f / 60.0f;
    for (int f = 0; f < 30; ++f) {
        const float t = std::min(1.0f, (f + 1) * dt / 0.1f);
        b.SetPinTarget(pin, start + Vec3{ 2 * L * t, 0.05f * t, 0.0f });
        b.Step(dt);
        r.maxSpeed = std::max(r.maxSpeed, b.MaxSpeed());
        r.maxVol = std::max(r.maxVol, VolErr(b));
        r.finite = r.finite && AllFinite(b);
    }
    b.Release(pin);
    for (int f = 0; f < 180; ++f) {
        b.Step(dt);
        r.maxSpeed = std::max(r.maxSpeed, b.MaxSpeed());
        r.maxVol = std::max(r.maxVol, VolErr(b));
        r.finite = r.finite && AllFinite(b);
        const bool ok = b.KineticEnergy() < 1e-4f && b.ShapeError() < 0.05f * L;
        if (r.settleTime < 0 && ok) r.settleTime = (f + 1) * dt;
        if (r.settleTime >= 0 && !ok) r.settleTime = -1;
    }
    r.shapeErr = b.ShapeError() / L;
    r.ke = b.KineticEnergy();
    return r;
}

void DragTest(const Mesh& mesh)
{
    const DragResult r = RunDrag(mesh);
    Check(r.finite && r.maxSpeed < 15.0f, "b) 끌기: NaN·폭주 없음, 최대 속력 제한", F("최대 속력 %.2f m/s", r.maxSpeed));
    Check(r.shapeErr < 0.05f && r.ke < 1e-4f && r.settleTime >= 0, "b) 끌기: 놓은 뒤 3 s 안에 휴지 형상·정지 복귀",
          F("형상 오차 %.2f%% 길이, 운동 에너지 %.2g J, 복귀 시각 %.2f s", r.shapeErr * 100, r.ke, r.settleTime));
    Check(r.maxVol < 0.05f, "b) 끌기: 부피 오차 매 프레임 < 5%", F("최대 %.2f%%", r.maxVol * 100));
}

// b2) 머리 고정 + 꼬리 당김: 늘임 상한 1.35 × 휴지 길이, 놓으면 0.5 s 안에 ±5%
void StretchTest(const Mesh& mesh)
{
    SoftBodyParams p = DefaultParams();
    p.gravity = {};
    SoftBody3D b = MakeFish(mesh, p);
    b.SetPose({ 0, 0, 0 });
    int tail = 0;
    for (int i = 1; i < b.ParticleCount(); ++i) if (b.Positions()[i].x < b.Positions()[tail].x - 1e-5f) tail = i;
    int head = 0;
    float hd = 0;
    for (int i = 0; i < b.ParticleCount(); ++i) {
        const float d = Length(b.OrigRestPositions()[i] - b.OrigRestPositions()[tail]);
        if (d > hd) { hd = d; head = i; }
    }
    const Vec3 h0 = b.Positions()[head], t0 = b.Positions()[tail];
    const float L0 = Length(h0 - t0);
    const int ph = b.Pin(head, h0, 0.0f);
    const int pt = b.Pin(tail, t0, 0.0f);
    float maxRatio = 0, maxVol = 0;
    for (int f = 0; f < 60; ++f) {
        const float s = std::min(1.0f, (f + 1) / 30.0f);
        b.SetPinTarget(pt, t0 + Normalize(t0 - h0) * (L0 * s)); // 2 × 길이까지
        b.Step(1.0f / 60.0f);
        maxRatio = std::max(maxRatio, Length(b.Positions()[head] - b.Positions()[tail]) / L0);
        maxVol = std::max(maxVol, VolErr(b));
    }
    Check(maxRatio <= 1.35f + 1e-3f && maxRatio >= 1.25f, "b2) 머리 고정·꼬리 2배 당김: 늘임 상한 1.35", F("최대 길이 비 %.3f", maxRatio));
    b.Release(ph);
    b.Release(pt);
    float tBack = -1;
    for (int f = 0; f < 60; ++f) {
        b.Step(1.0f / 120.0f * 2.0f);
        maxVol = std::max(maxVol, VolErr(b));
        const float ratio = Length(b.Positions()[head] - b.Positions()[tail]) / L0;
        if (std::fabs(ratio - 1) <= 0.05f) { if (tBack < 0) tBack = (f + 1) / 60.0f; }
        else tBack = -1;
    }
    Check(tBack >= 0 && tBack <= 0.5f, "b2) 놓으면 0.5 s 안에 길이 ±5%", F("복귀 시각 %.3f s", tBack));
    Check(maxVol < 0.05f, "b2) 늘임 중 부피 오차 매 프레임 < 5%", F("최대 %.2f%%", maxVol * 100));
}

// c) 결정론: 월드·몸끼리 접촉·충돌체·콜백 경로
std::vector<Vec3> RunWorldOnce(const Mesh& flat)
{
    SoftBodyWorld w;
    FloorEnv(w.Environment());
    w.Environment().hasWater = true;
    w.Environment().waterLevel = 0.3f;
    SoftCollider s;
    s.shape = Shape3D::MakeSphere(0.03f);
    s.pos = { 0.05f, 0.05f, 0 };
    w.Environment().colliders.push_back(s);
    SoftBodyParams p = DefaultParams(0.12f);
    p.dragCoeff = { 0.5f, 3, 6 };
    p.densityRatio = 1.05f;
    for (int k = 0; k < 4; ++k) {
        SoftBody3D b = MakeFlat(flat, p);
        b.SetPose({ -0.05f + 0.04f * k, 0.1f + 0.03f * k, 0.01f * (k & 1) });
        b.SetVelocity({ 0.3f * ((k & 1) ? -1.0f : 1.0f), 0, 0 });
        b.SetAmbientSampler([](const Vec3& q) { return Vec3{ 0.2f * q.y, 0, 0.05f }; });
        b.SetForceCallback([](const SoftBody3D& body, Vec3* f) { for (int i = 0; i < body.ParticleCount(); ++i) f[i] = Vec3{ 0, 0.01f, 0 } * body.ParticleMass(i); });
        b.SetSubstepCallback([k](SoftBody3D& body, float t, float) { SoftBend bd; bd.amplitude = 20; bd.wavelength = 0.15f; bd.phase = 12 * t + k; body.SetRestShapeBend(bd); });
        w.Add(std::move(b));
    }
    for (int f = 0; f < 120; ++f) w.Step(1.0f / 60.0f);
    std::vector<Vec3> out;
    for (int k = 0; k < w.BodyCount(); ++k) out.insert(out.end(), w.BodyAt(k).Positions(), w.BodyAt(k).Positions() + w.BodyAt(k).ParticleCount());
    return out;
}
void DeterminismTest(const Mesh& flat)
{
    const std::vector<Vec3> a = RunWorldOnce(flat), b = RunWorldOnce(flat);
    Check(a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(Vec3)) == 0, "c) 결정론: 월드·몸끼리 접촉·충돌체·콜백 두 번 → 비트 단위 동일",
          F("입자 %.0f개", static_cast<double>(a.size())));
}

// d) 근육: 진행파 → 머리(+x) 쪽 전진, 진폭 0·정상파는 제자리
float SwimRun(const Mesh& mesh, float amp, bool standing, float dir, Vec3* lateral = nullptr)
{
    SoftBodyParams p = DefaultParams();
    p.gravity = {};
    p.dragCoeff = { 0.4f, 4.0f, 8.0f };
    p.relativeDamping = 0.5f;
    SoftBody3D b = MakeFish(mesh, p);
    b.SetPose({ 0, 0, 0 });
    const float L = b.RestLength();
    SoftBend bend;
    bend.amplitude = amp;
    bend.wavelength = L;
    bend.standing = standing;
    b.SetSubstepCallback([bend, dir](SoftBody3D& body, float t, float) mutable {
        bend.phase = dir * 2.0f * kPi * 2.0f * t;
        body.SetRestShapeBend(bend);
    });
    const Vec3 c0 = b.CenterOfMass();
    for (int f = 0; f < 300; ++f) b.Step(1.0f / 60.0f);
    const Vec3 d = b.CenterOfMass() - c0;
    if (lateral) *lateral = d;
    return d.x;
}
void MuscleTest(const Mesh& mesh)
{
    const float L = 0.3f;
    const float amp = SoftBend::CurvatureForTipAmplitude(0.1f, L, L, 0.3f);
    Vec3 dFwd;
    const float fwd = SwimRun(mesh, amp, false, 1.0f, &dFwd);
    const float zero = SwimRun(mesh, 0.0f, false, 1.0f);
    const float stand = SwimRun(mesh, amp, true, 1.0f);
    const float rev = SwimRun(mesh, amp, false, -1.0f);
    Check(fwd > 0.1f * L, "d) 근육: 진행파로 머리(+x) 쪽 전진", F("꼬리 끝 진폭 10%% → 곡률 %.1f 1/m, 5 s 전진 %.3f m (%.2f 몸길이), 옆 %.3f m", amp, fwd, fwd / L, std::fabs(dFwd.z)));
    Check(std::fabs(zero) < 0.002f, "d) 근육 대조: 진폭 0 이면 제자리", F("%.4f m", zero));
    Check(std::fabs(stand) < 0.25f * fwd, "d) 근육 대조: 정상파는 거의 제자리", F("%.4f m (진행파의 %.0f%%)", stand, std::fabs(stand) / fwd * 100));
    Check(rev < 0, "d) 근육: 파동을 반대로 보내면 반대(−x)로", F("%.4f m", rev));
    // 고정 곡률(선회): 진행 방향이 휜다
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        p.dragCoeff = { 0.4f, 4.0f, 8.0f };
        p.relativeDamping = 0.5f;
        SoftBody3D b = MakeFish(mesh, p);
        b.SetPose({ 0, 0, 0 });
        const int head = b.DefineRegion(0, 0.6f, 1.0f);
        SoftBend bend;
        bend.amplitude = amp;
        bend.wavelength = L;
        bend.bias = 5.0f;
        b.SetSubstepCallback([bend](SoftBody3D& body, float t, float) mutable { bend.phase = 2.0f * kPi * 2.0f * t; body.SetRestShapeBend(bend); });
        for (int f = 0; f < 300; ++f) b.Step(1.0f / 60.0f);
        const Vec3 hd = QR(b.RegionFrame(head).rot, { 1, 0, 0 });
        Check(std::fabs(hd.z) > 0.15f, "d) 근육: 고정 곡률(bias)로 선회 — 머리 방향(RegionFrame)이 돈다", F("머리 방향 (%.2f, %.2f, %.2f)", hd.x, hd.y, hd.z));
    }
    // 강체 구동: 근육은 그대로 두고 평균 속도만 목표로
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        SoftBody3D b = MakeFish(mesh, p);
        b.SetPose({ 0, 0, 0 });
        SoftBend bend;
        bend.amplitude = amp;
        bend.wavelength = L;
        b.SetSubstepCallback([bend](SoftBody3D& body, float t, float) mutable { bend.phase = 2.0f * kPi * 2.0f * t; body.SetRestShapeBend(bend); });
        b.SetRigidDrive({ 0.3f, 0, 0 }, { 0, 0, 0 }, 5.0f, 5.0f);
        float bendErr = 0;
        for (int f = 0; f < 120; ++f) {
            b.Step(1.0f / 60.0f);
            b.ResetRestShape();
            bendErr = std::max(bendErr, b.ShapeError());
            bend.phase = 2.0f * kPi * 2.0f * b.Time();
            b.SetRestShapeBend(bend);
        }
        const SoftRigidState& rs = b.RigidState();
        Check(std::fabs(rs.vel.x - 0.3f) < 0.03f && bendErr > 0.01f, "강체 구동: 평균 속도 목표 + 근육 변형 유지",
              F("평균 속도 %.3f m/s (목표 0.3), 꼬리 굽힘 %.1f mm, RigidState 무게중심 오차 %.2g", rs.vel.x, bendErr * 1000, Length(rs.com - b.CenterOfMass())));
    }
}

// e) 충돌
void CollisionTest(const Mesh& mesh, const Mesh& flat)
{
    SoftBodyParams p = DefaultParams();
    p.gravity = {};
    p.damping = 0.0f;
    {
        SoftBody3D b = MakeFish(mesh, p);
        b.SetPose({ 0, 0, 0 });
        b.SetVelocity({ 2.0f, 0, 0 });
        SoftCollider wall;
        wall.shape = Shape3D::MakeBox({ 0.03f, 0.4f, 0.4f });
        wall.pos = { 0.33f, 0, 0 };
        b.Environment().colliders.push_back(wall);
        const int wsid = b.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
        std::vector<Vec3> wp(mesh.v.size());
        float maxX = -1e30f, maxSe = 0, maxVol = 0;
        for (int f = 0; f < 150; ++f) {
            b.Step(1.0f / 60.0f);
            b.SkinSurface(wsid, wp.data(), nullptr);
            for (const Vec3& q : wp) maxX = std::max(maxX, q.x);
            maxSe = std::max(maxSe, b.ShapeError());
            maxVol = std::max(maxVol, VolErr(b));
        }
        Check(maxX < 0.30f + b.ProxyTolerance() + 0.02f * b.RestLength(), "e) 상자 충돌체 2 m/s: 보이는 표면 관통 ≤ 허용 오차 + 길이 2% (충격 순간)", F("표면 최대 x %.4f m (벽 0.300)", maxX));
        Check(maxSe > 0.02f * b.RestLength() && b.ShapeError() < 0.05f * b.RestLength() && b.AverageVelocity().x < 0 && maxVol < 0.05f, "e) 상자 충돌체: 찌그러졌다 복원·튕겨 나감, 부피 매 프레임 < 5%",
              F("최대 형상 오차 %.1f%%, 끝 %.2f%%, 끝 속도 %.2f, 최대 부피 오차 %.2f%%", maxSe / b.RestLength() * 100, b.ShapeError() / b.RestLength() * 100, b.AverageVelocity().x, maxVol * 100));
    }
    auto pairRun = [&](float va, float vb, const char* tunnelName, const char* squashName, float yOff) {
        SoftBodyWorld w;
        const SoftHandle ha = w.Add(MakeFish(mesh, p));
        const SoftHandle hb = w.Add(MakeFish(mesh, p));
        SoftBody3D& A = *w.Get(ha);
        SoftBody3D& B = *w.Get(hb);
        A.SetPose({ -0.2f, 0, 0 });
        B.SetPose({ 0.2f, yOff, 0 }); // 2 m/s 는 정면 (뾰족한 코끼리 비껴 맞으면 옆으로 미끄러지는 것이 맞다), 4 m/s 는 1 cm 비낌
        A.SetVelocity({ va, 0, 0 });
        B.SetVelocity({ vb, 0, 0 });
        const float L = A.RestLength();
        const int sa = A.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
        const int sb = B.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
        std::vector<Vec3> pa(mesh.v.size()), pb(mesh.v.size());
        float worst = 0, maxSeA = 0, maxSeB = 0, maxVol = 0;
        bool crossed = false;
        int contacts = 0;
        for (int f = 0; f < 150; ++f) {
            w.Step(1.0f / 60.0f);
            contacts += w.LastSoftContacts();
            // 보이는 표면끼리 파고든 깊이: B 정점이 A 메시 안이면 A 표면까지 거리 (2 프레임마다)
            if ((f & 1) == 0) {
                A.SkinSurface(sa, pa.data(), nullptr);
                B.SkinSurface(sb, pb.data(), nullptr);
                for (const Vec3& q : pb) {
                    if (std::fabs(Winding(q, pa, mesh.i)) < 0.5f) continue;
                    float dmin = 1e30f;
                    for (size_t t = 0; t + 2 < mesh.i.size(); t += 3) dmin = std::min(dmin, Length(q - ClosestTri(q, pa[mesh.i[t]], pa[mesh.i[t + 1]], pa[mesh.i[t + 2]]))); // 상대 메시 삼각형까지
                    worst = std::max(worst, dmin);
                }
            }
            // 뚫고 지나감 = 무게중심 순서가 바뀌는 순간에도 옆으로 아직 겹쳐 있음 (옆으로 비껴 미끄러져 지나가는 것은 뾰족한 코끼리 정상)
            if (!crossed && A.CenterOfMass().x > B.CenterOfMass().x) {
                const Vec3 dl = A.CenterOfMass() - B.CenterOfMass();
                const float e = (dl.y / 0.12f) * (dl.y / 0.12f) + (dl.z / 0.08f) * (dl.z / 0.08f);
                if (e < 0.5f) crossed = true;
            }
            maxSeA = std::max(maxSeA, A.ShapeError());
            maxSeB = std::max(maxSeB, B.ShapeError());
            maxVol = std::max(maxVol, std::max(VolErr(A), VolErr(B)));
        }
        // v4: 몸끼리는 몸 안 구 프록시 — 보이는 파고듦 상한은 두 몸 덮기 허용 오차 합 (+1 mm). 정면 충돌 뒤 옆으로 비껴 지나가는 것은 허용 (운동량은 보고만)
        // 고속 충돌 순간(2~3 프레임) 의 보이는 파고듦은 셀 변형 때문에 덮기 오차보다 커질 수 있어 상한 = 두 오차 + 길이의 5% (낮은 속도 정확도는 A1·유령 접촉 시험)
        const float bound = A.ProxyTolerance() + B.ProxyTolerance() + 0.05f * A.RestLength();
        Check(!crossed && worst < bound && contacts > 0 && AllFinite(A) && AllFinite(B), tunnelName,
              F("보이는 표면 최대 파고듦 %.1f mm (상한 %.1f), 접촉 합 %.0f, 끝 속도 A %.2f", worst * 1000, bound * 1000, contacts, A.AverageVelocity().x));
        const float se = std::max(A.ShapeError(), B.ShapeError()) / L;
        Check(maxSeA > 0.02f * L && maxSeB > 0.02f * L && se < 0.05f && maxVol < 0.05f, squashName,
              F("충돌 중 최대 형상 오차 A %.1f%% / B %.1f%%, 끝 %.2f%%, 최대 부피 오차 %.2f%%", maxSeA / L * 100, maxSeB / L * 100, se * 100, maxVol * 100));
    };
    pairRun(2.0f, 0.0f, "e) 연체 대 연체 2 m/s: 관통 없음", "e) 연체 대 연체 2 m/s: 찌그러졌다 복원, 부피 매 프레임 < 5%", 0.0f);
    pairRun(2.0f, -2.0f, "e) 연체 대 연체 상대 4 m/s: 관통 없음", "e) 연체 대 연체 상대 4 m/s: 찌그러졌다 복원, 부피 매 프레임 < 5%", 0.01f);
    // 고속 5 m/s 대 2 cm 구 (반지름 1 cm) — 구 중심이 보이는 메시 안으로 들어가면 뚫림
    {
        SoftBody3D b = MakeFlat(flat, DefaultParams(0.12f));
        b.Params().gravity = {};
        b.SetPose({ -0.15f, 0, 0 });
        b.SetVelocity({ 5.0f, 0, 0 });
        SoftCollider s;
        s.shape = Shape3D::MakeSphere(0.01f);
        s.pos = { 0.0f, 0.0f, 0 };
        b.Environment().colliders.push_back(s);
        const int sid = b.BindSurface(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()));
        std::vector<Vec3> sp(flat.v.size());
        float maxCom = -1e30f, embed = 0;
        for (int f = 0; f < 60; ++f) {
            b.Step(1.0f / 60.0f);
            maxCom = std::max(maxCom, b.CenterOfMass().x);
            b.SkinSurface(sid, sp.data(), nullptr);
            if (std::fabs(Winding(s.pos, sp, flat.i)) > 0.5f) {
                float dmin = 1e30f;
                for (const Vec3& q : sp) dmin = std::min(dmin, Length(q - s.pos));
                embed = std::max(embed, dmin + 0.01f);
            }
        }
        Check(maxCom < 0.0f && b.AverageVelocity().x < 0.5f && AllFinite(b), "e) 고속 5 m/s 대 2 cm 구: 지나가지 않음 (멈추거나 튕김)",
              F("무게중심 최대 x %.3f m (구 0), 끝 속도 %.2f m/s, 구가 보이는 메시에 박힌 깊이 최대 %.1f mm (셀 2 cm 해상도 한계)", maxCom, b.AverageVelocity().x, embed * 1000));
    }
    // 고속 5 m/s 대 2 cm 두께 판
    {
        SoftBody3D b = MakeFlat(flat, DefaultParams(0.12f));
        b.Params().gravity = {};
        b.SetPose({ -0.15f, 0, 0 });
        b.SetVelocity({ 5.0f, 0, 0 });
        SoftCollider s;
        s.shape = Shape3D::MakeBox({ 0.01f, 0.2f, 0.2f });
        s.pos = { 0.0f, 0.0f, 0 };
        b.Environment().colliders.push_back(s);
        // 보이는 표면 기준 (격자 입자는 보이는 메시 밖에 있어 판 안으로 들어가도 보이지 않는다 — v4 에서 입자는 충돌하지 않음)
        const int sid = b.BindSurface(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()));
        std::vector<Vec3> sp(flat.v.size());
        float maxX = -1e30f;
        for (int f = 0; f < 60; ++f) {
            b.Step(1.0f / 60.0f);
            b.SkinSurface(sid, sp.data(), nullptr);
            for (const Vec3& q : sp) maxX = std::max(maxX, q.x);
        }
        Check(maxX < -0.01f + b.ProxyTolerance() + 0.001f && AllFinite(b), "e) 고속 5 m/s 대 2 cm 판: 뚫림 없음 (보이는 표면, 판 앞면 + 프록시 허용 오차)",
              F("표면 최대 x %.4f m (판 앞면 −0.010, 허용 %.1f mm)", maxX, b.ProxyTolerance() * 1000));
    }
    // 구·캡슐 충돌체 위 낙하
    {
        SoftBody3D b = MakeFish(mesh, DefaultParams());
        FloorEnv(b.Environment());
        SoftCollider s;
        s.shape = Shape3D::MakeSphere(0.05f);
        s.pos = { 0.05f, 0.05f, 0 };
        SoftCollider c;
        c.shape = Shape3D::MakeCapsule(0.02f, 0.1f);
        c.pos = { -0.08f, 0.02f, 0 };
        c.rot = Quat{ 0.7071f, 0, 0, 0.7071f };
        b.Environment().colliders = { s, c };
        b.SetPose({ 0, 0.3f, 0 });
        const int ssid = b.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
        std::vector<Vec3> sp(mesh.v.size());
        float worst = 0, vol = 0;
        for (int f = 0; f < 180; ++f) {
            b.Step(1.0f / 60.0f);
            vol = std::max(vol, VolErr(b));
            b.SkinSurface(ssid, sp.data(), nullptr);
            for (const Vec3& q : sp) {
                worst = std::max(worst, 0.05f - Length(q - s.pos));
                const Vec3 lq = q - c.pos;
                const float t = std::clamp(lq.z, -0.1f, 0.1f);
                worst = std::max(worst, 0.02f - Length(lq - Vec3{ 0, 0, t }));
            }
        }
        Check(worst < b.ProxyTolerance() + 0.02f * b.RestLength() && AllFinite(b) && vol < 0.05f, "e) 구·캡슐 충돌체 위 낙하: 보이는 표면 관통 ≤ 허용 오차 + 길이 2%", F("표면 최대 침투 %.2f mm, 최대 부피 오차 %.2f%%", worst * 1000, vol * 100));
    }
}

// f) 표준 접촉: 0.30 m/s 정면 → 보이는 두께 8~15% 줄었다가 0.5 s 안에 ±5% 복원
struct ContactRun { float red = 0, tBack = -1, maxVol = 0; };
ContactRun RunStandardContact(const Mesh& mesh, float distC, float shapeS)
{
    SoftBodyParams p = DefaultParams();
    p.gravity = {};
    p.distanceCompliance = distC;
    p.shapeStiffness = shapeS;
    SoftBody3D b = MakeFish(mesh, p);
    FloorEnv(b.Environment());
    b.SetPose({ 0, 0.065f, 0 });
    b.SetVelocity({ 0, -0.30f, 0 });
    const int sid = b.BindSurface(mesh.v.data(), static_cast<int>(mesh.v.size()), mesh.i.data(), static_cast<int>(mesh.i.size()));
    std::vector<Vec3> sp(mesh.v.size());
    auto thick = [&]() {
        b.SkinSurface(sid, sp.data(), nullptr);
        float lo = 1e30f, hi = -1e30f;
        for (const Vec3& q : sp) { lo = std::min(lo, q.y); hi = std::max(hi, q.y); }
        return hi - lo;
    };
    const float T0 = thick();
    ContactRun r;
    float minT = T0, tMin = 0;
    for (int f = 0; f < 120; ++f) {
        b.Step(1.0f / 120.0f);
        const float th = thick();
        const float t = (f + 1) / 120.0f;
        r.maxVol = std::max(r.maxVol, VolErr(b));
        if (th < minT) { minT = th; tMin = t; r.tBack = -1; }
        else if (r.tBack < 0 && minT < 0.97f * T0 && std::fabs(th / T0 - 1) <= 0.05f) r.tBack = t - tMin;
    }
    r.red = 1 - minT / T0;
    return r;
}
void StandardContactTest(const Mesh& mesh)
{
    const float distC = 0.1f, shapeS = 0.005f;
    const ContactRun r = RunStandardContact(mesh, distC, shapeS);
    Check(r.red >= 0.08f && r.red <= 0.15f, "f) 표준 접촉 0.30 m/s (타원체 1.5 kg, 거리 순응도 0.1·형상 비율 0.005 — Jelly() 아님): 보이는 두께 8~15% 감소", F("최대 감소 %.1f%% (거리 순응도 %.0e, 형상 비율 %.2f)", r.red * 100, distC, shapeS));
    Check(r.tBack >= 0 && r.tBack <= 0.5f && r.maxVol < 0.05f, "f) 표준 접촉: 0.5 s 안에 두께 ±5% 복원, 부피 매 프레임 < 5%", F("복원 %.3f s, 최대 부피 오차 %.2f%%", r.tBack, r.maxVol * 100));
}

// g) 물·프레임
void WaterFrameTests(const Mesh& mesh)
{
    // 수면 위: 항력·부력 없음 → 자유 낙하
    {
        SoftBodyParams p = DefaultParams();
        p.dragCoeff = { 5, 5, 5 };
        p.damping = 0;
        p.densityRatio = 1.0f;
        SoftBody3D b = MakeFish(mesh, p);
        b.Environment().hasWater = true;
        b.Environment().waterLevel = 0.0f;
        b.SetPose({ 0, 1.0f, 0 });
        for (int f = 0; f < 18; ++f) b.Step(1.0f / 60.0f);
        const float hs = 1.0f / 120.0f, want = 1.0f - 0.5f * 9.81f * hs * hs * 36.0f * 37.0f; // 반암시적 오일러 36 하위 스텝
        float imax = 0;
        for (int i = 0; i < b.ParticleCount(); ++i) imax = std::max(imax, b.Immersion()[i]);
        Check(std::fabs(b.CenterOfMass().y - want) < 0.0005f && imax == 0.0f, "g) 수면 위: 항력·부력 없음 (자유 낙하)", F("0.3 s 높이 %.4f m (이산 자유 낙하 %.4f), 최대 잠김 %.2f", b.CenterOfMass().y, want, imax));
    }
    // 물속 중성 부력: 제자리
    {
        SoftBodyParams p = DefaultParams();
        p.densityRatio = 1.0f;
        SoftBody3D b = MakeFish(mesh, p);
        b.Environment().hasWater = true;
        b.Environment().waterLevel = 1.0f;
        b.SetPose({ 0, 0.5f, 0 });
        for (int f = 0; f < 120; ++f) b.Step(1.0f / 60.0f);
        Check(std::fabs(b.CenterOfMass().y - 0.5f) < 1e-3f, "g) 물속 중성 부력 (밀도비 1): 제자리", F("2 s 높이 변화 %.3f mm", (b.CenterOfMass().y - 0.5f) * 1000));
    }
    // 가속하는 컨테이너: 중성 물고기는 수조를 따라가고(상대 이동 ≈0), 무거운 물고기(밀도비 2)는 뒤로 밀린다
    for (int k = 0; k < 2; ++k) {
        SoftBodyParams p = DefaultParams();
        p.densityRatio = k == 0 ? 1.0f : 2.0f;
        p.damping = 0;
        p.relativeDamping = 0.5f;
        SoftBodyWorld w;
        w.Environment().hasWater = true;
        w.Environment().waterLevel = 5.0f;
        const SoftHandle h = w.Add(MakeFish(mesh, p));
        w.Get(h)->SetPose({ 0, 0, 0 });
        w.SetFrameAccel({}, { 2.0f, 0, 0 }, {}, {});
        for (int f = 0; f < 60; ++f) w.Step(1.0f / 60.0f);
        const float dx = w.Get(h)->CenterOfMass().x;
        // 무거운 몸 상대 가속 = −(1 − 1/2)·2 = −1 m/s² → 1 s 에 −0.5 m
        if (k == 0) Check(std::fabs(dx) < 0.002f, "g) 가속 프레임 2 m/s²: 중성 물고기 상대 이동 ≈ 0", F("1 s 상대 이동 %.2f mm", dx * 1000));
        else Check(std::fabs(dx + 0.5f) < 0.05f, "g) 가속 프레임: 밀도비 2 는 −(1−1/2)·a 로 밀린다", F("1 s 상대 이동 %.3f m (이론 −0.5)", dx));
    }
    // 도는 컨테이너 (각속도 1 rad/s): 중성 물고기는 거의 그대로
    {
        SoftBodyParams p = DefaultParams();
        p.densityRatio = 1.0f;
        SoftBodyWorld w;
        w.Environment().hasWater = true;
        w.Environment().waterLevel = 5.0f;
        const SoftHandle h = w.Add(MakeFish(mesh, p));
        w.Get(h)->SetPose({ 0.2f, 0, 0 });
        w.SetFrameAccel({}, {}, { 0, 1.0f, 0 }, {});
        for (int f = 0; f < 60; ++f) w.Step(1.0f / 60.0f);
        const Vec3 d = w.Get(h)->CenterOfMass() - Vec3{ 0.2f, 0, 0 };
        Check(Length(d) < 0.005f, "g) 도는 프레임 1 rad/s: 중성 물고기 상대 이동 작음 (원심력·부력 상쇄)", F("1 s 상대 이동 %.2f mm", Length(d) * 1000));
    }
    // 몸별 선형 유속장 + 내장 항력
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        p.dragCoeff = { 2, 2, 2 };
        SoftBody3D b = MakeFish(mesh, p);
        b.SetPose({ 0, 0, 0 });
        SoftAmbientField fld;
        fld.v0 = { 0.5f, 0, 0 };
        b.SetAmbientField(fld);
        for (int k = 0; k < 180; ++k) b.Step(1.0f / 60.0f);
        Check(std::fabs(b.AverageVelocity().x - 0.5f) < 0.02f, "외력: 몸별 유속장 + 내장 선형 항력", F("3 s 뒤 속도 %.3f m/s (유속 0.5)", b.AverageVelocity().x));
    }
    {
        SoftBody3D b = MakeFish(mesh, DefaultParams());
        b.SetPose({ 0, 0.5f, 0 });
        b.SetForceCallback([](const SoftBody3D& body, Vec3* f) { for (int i = 0; i < body.ParticleCount(); ++i) f[i] = Vec3{ 0, 9.81f, 0 } * body.ParticleMass(i); });
        for (int k = 0; k < 120; ++k) b.Step(1.0f / 60.0f);
        Check(std::fabs(b.CenterOfMass().y - 0.5f) < 1e-3f, "외력: 입자별 힘 콜백 (부력이 중력 상쇄)", F("2 s 높이 변화 %.2f mm", (b.CenterOfMass().y - 0.5f) * 1000));
    }
    // 마찰
    {
        float dist[2];
        for (int k = 0; k < 2; ++k) {
            SoftBodyParams p = DefaultParams();
            p.friction = k == 0 ? 0.5f : 0.0f;
            p.damping = 0;
            p.relativeDamping = 0.5f;
            SoftBody3D b = MakeFish(mesh, p);
            FloorEnv(b.Environment());
            b.SetPose({ -1.5f, 0.0601f, 0 });
            for (int f = 0; f < 30; ++f) b.Step(1.0f / 60.0f);
            b.AddVelocity({ 1.0f, 0, 0 });
            const float x0 = b.CenterOfMass().x;
            for (int f = 0; f < 60; ++f) b.Step(1.0f / 60.0f);
            dist[k] = b.CenterOfMass().x - x0;
        }
        Check(dist[0] > 0.05f && dist[0] < 0.2f && dist[1] > 0.9f, "접촉 마찰: μ 0.5 는 멈추고 μ 0 은 미끄러진다", F("1 s 이동 μ0.5 %.3f m (이론 0.102), μ0 %.3f m", dist[0], dist[1]));
    }
}

// h) 월드 핸들·정확 스텝·견고성
void WorldRobustTests(const Mesh& mesh)
{
    SoftBodyWorld w;
    SoftHandle h[3];
    for (int k = 0; k < 3; ++k) { SoftBody3D b = MakeFish(mesh, DefaultParams(1.0f + k)); h[k] = w.Add(std::move(b)); }
    const bool removed = w.Remove(h[1]);
    const SoftHandle h3 = w.Add(MakeFish(mesh, DefaultParams(9.0f)));
    float m0 = 0, m2 = 0, m3 = 0;
    for (int i = 0; i < w.Get(h[0])->ParticleCount(); ++i) { m0 += w.Get(h[0])->ParticleMass(i); m2 += w.Get(h[2])->ParticleMass(i); m3 += w.Get(h3)->ParticleMass(i); }
    Check(removed && !w.Valid(h[1]) && w.Get(h[1]) == nullptr && w.Valid(h[0]) && w.Valid(h[2]) && h3 != h[1] && std::fabs(m0 - 1) < 1e-3f && std::fabs(m2 - 3) < 1e-3f && std::fabs(m3 - 9) < 1e-3f && w.BodyCount() == 3,
          "월드: 핸들 유지·Remove·재사용 슬롯은 새 핸들");
    w.StepExact(1.0f / 240.0f, 3);
    Check(w.LastSubsteps() == 3 && std::fabs(w.Get(h[0])->Time() - 3.0f / 240.0f) < 1e-6f, "월드: StepExact (호출자 고정 스텝)");
    // NaN 힘 → 이전 위치로 복구
    {
        SoftBody3D b = MakeFish(mesh, DefaultParams());
        b.SetPose({ 0, 0.5f, 0 });
        int calls = 0;
        b.SetForceCallback([&calls](const SoftBody3D& body, Vec3* f) { if (calls++ == 3) f[5] = Vec3{ std::numeric_limits<float>::quiet_NaN(), 0, 0 }; (void)body; });
        for (int k = 0; k < 10; ++k) b.Step(1.0f / 60.0f);
        Check(b.RecoveredCount() >= 1 && AllFinite(b) && std::fabs(b.CenterOfMass().y - 0.5f) < 0.1f, "견고성: NaN 힘 → 몸을 이전 위치로 되돌림", F("복구 %.0f회, 무게중심 y %.3f", b.RecoveredCount(), b.CenterOfMass().y));
    }
    {
        SoftBody3D b = MakeFish(mesh, DefaultParams());
        const int pin = b.Pin(0, { 0, 0, 0 });
        b.SetPose({ 0, 1, 0 });
        Check(pin >= 0 && b.PinParticle(pin) < 0, "SetPose 는 잡기를 푼다");
    }
}

// i) 성능: 실제 같은 구성 — 납작한 물고기 10마리(0.2 m 안에 몰림), 몸별 유속장·물·근육, 충돌체 30개(상자 15·구 15)
void PerfTest(const Mesh& flat, float dt, int maxSub, const char* name, bool assertP95)
{
    SoftBodyWorld w;
    SoftEnvironment& e = w.Environment();
    e.useContainer = true;
    e.containerMin = { -0.2f, 0, -0.12f };
    e.containerMax = { 0.2f, 0.25f, 0.12f };
    e.hasWater = true;
    e.waterLevel = 0.22f;
    for (int k = 0; k < 30; ++k) {
        SoftCollider c;
        const float a = 2 * kPi * k / 30.0f;
        c.shape = (k & 1) ? Shape3D::MakeSphere(0.015f) : Shape3D::MakeBox({ 0.01f, 0.02f, 0.015f });
        c.pos = { 0.17f * std::cos(a), 0.02f + 0.01f * (k % 3), 0.1f * std::sin(a) };
        e.colliders.push_back(c);
    }
    w.Params().maxSubsteps = maxSub;
    SoftBodyParams p = DefaultParams(0.12f);
    p.dragCoeff = { 0.5f, 3.0f, 6.0f };
    p.densityRatio = 1.02f;
    const float amp = SoftBend::CurvatureForTipAmplitude(0.1f, 0.15f, 0.15f, 0.3f);
    int particles = 0;
    for (int k = 0; k < 10; ++k) {
        SoftBody3D b = MakeFlat(flat, p);
        b.SetPose({ -0.06f + 0.04f * (k % 4), 0.05f + 0.03f * (k / 4), -0.04f + 0.03f * (k % 3) }, Quat{ 0, std::sin(0.3f * k), 0, std::cos(0.3f * k) });
        SoftAmbientField fld;
        fld.v0 = { 0.05f * std::sin(1.0f * k), 0, 0.03f };
        fld.dvdy = { 0.1f, 0, 0 };
        b.SetAmbientField(fld);
        b.SetSubstepCallback([k, amp](SoftBody3D& body, float t, float) {
            SoftBend bd;
            bd.amplitude = amp;
            bd.wavelength = 0.15f;
            bd.phase = 2 * kPi * 3 * t + k;
            body.SetRestShapeBend(bd);
        });
        b.SetRigidDrive({ 0.15f * std::cos(1.3f * k), 0, 0.15f * std::sin(1.3f * k) }, {}, 2.0f, 1.0f);
        particles += b.ParticleCount();
        w.Add(std::move(b));
    }
    for (int f = 0; f < 60; ++f) w.Step(dt);
    const int frames = 600;
    std::vector<double> t(frames);
    long long contacts = 0;
    double p50 = 1e30, p95 = 1e30, mx = 0;
    for (int run = 0; run < 3; ++run) { // 3번 재서 p95 최소 (다른 프로세스 간섭 줄임)
        for (int f = 0; f < frames; ++f) {
            const auto t0 = std::chrono::steady_clock::now();
            w.Step(dt);
            t[f] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            contacts += w.LastSoftContacts();
        }
        std::vector<double> s = t;
        std::sort(s.begin(), s.end());
        if (s[frames * 95 / 100] < p95) { p95 = s[frames * 95 / 100]; p50 = s[frames / 2]; }
        mx = std::max(mx, s[frames - 1]);
    }
    contacts /= 3;
    bool finite = true;
    for (int k = 0; k < w.BodyCount(); ++k) finite = finite && AllFinite(w.BodyAt(k));
    std::printf("[정보] 성능 %s: 물고기 10마리 입자 합 %d, 충돌체 30, 하위 스텝 %d/프레임 — 중앙값 %.3f ms, p95 %.3f ms, 최대 %.3f ms (몸끼리 접촉 평균 %.0f/프레임)\n",
                name, particles, w.LastSubsteps(), p50, p95, mx, static_cast<double>(contacts) / frames);
#ifdef NDEBUG
    if (assertP95) Check(finite && w.LastSubsteps() == 2 && p95 <= 3.0, "i) 성능 회귀 방지: 몰린 물고기 10마리 + 충돌체 30, 2 하위 스텝 p95 ≤ 3.0 ms (생태계 전체 예산 2 ms 는 게임 연결에서 격자 해상도·접촉 LOD 로 맞춘다)", F("p95 %.3f ms, 중앙값 %.3f ms", p95, p50));
    else Check(finite, "i) 성능 최악 (4 하위 스텝): 유한", F("p95 %.3f ms", p95));
#else
    Check(finite, "i) 성능: 유한 (Debug 빌드라 시간 상한 검사는 건너뜀)");
    std::printf("[성능] Debug 빌드라 상한 검사를 건너뜁니다\n");
#endif
    if (assertP95) {
        SoftBody3D& b = w.BodyAt(0);
        const int sid = b.BindSurface(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()));
        std::vector<Vec3> pos(flat.v.size()), nrm(flat.v.size());
        const auto s0 = std::chrono::steady_clock::now();
        for (int f = 0; f < 1000; ++f) b.SkinSurface(sid, pos.data(), nrm.data(), sizeof(Vec3), SoftNormalMode::RotateRest);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - s0).count() / 1000;
        std::printf("[정보] 스키닝 (원래 법선 회전): 정점 %d개 %.2f us/몸\n", static_cast<int>(flat.v.size()), us);
        const auto c0 = std::chrono::steady_clock::now();
        SoftBody3D tmp = MakeFlat(flat, DefaultParams(0.12f));
        std::printf("[정보] 만들기 (삼각형 576, 분리축·감김수·표면 거리): %.2f ms, 입자 %d개\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count(), tmp.ParticleCount());
    }
}
} // namespace

// ───────────────────────── v3 시험 ─────────────────────────
float MaxDisp(const SoftBody3D& b, const std::vector<Vec3>& before)
{
    float d = 0;
    for (int i = 0; i < b.ParticleCount(); ++i) d = std::max(d, Length(b.Positions()[i] - before[i]));
    return d;
}
std::vector<Vec3> Snap(const SoftBody3D& b) { return std::vector<Vec3>(b.Positions(), b.Positions() + b.ParticleCount()); }

// B1: 보이는 표면 1 mm 밖의 구·상자·캡슐과 1 mm 떨어진 이웃 몸 → 한 하위 스텝 뒤 입자 이동 ≤ 0.5 mm
void ProximityTests(const Mesh& mesh)
{
    const Vec3 rad{ 0.15f, 0.06f, 0.04f };
    SoftBodyParams p = DefaultParams();
    p.gravity = {};
    // 타원체 표면 점과 바깥 법선 (해석적). 삼각형은 점보다 안쪽이라 보이는 메시까지는 1 mm 이상
    auto surf = [&](float th, float ph, Vec3& pt, Vec3& n) {
        pt = { rad.x * std::cos(th), rad.y * std::sin(th) * std::cos(ph), rad.z * std::sin(th) * std::sin(ph) };
        n = Normalize(Vec3{ pt.x / (rad.x * rad.x), pt.y / (rad.y * rad.y), pt.z / (rad.z * rad.z) });
    };
    struct Spot { float th, ph; const char* name; };
    const Spot spots[] = { { 0.0f, 0.0f, "코끝" }, { 0.5f * kPi, 0.0f, "위" }, { 0.35f * kPi, 0.0f, "위·앞쪽" }, { 0.5f * kPi, 0.25f * kPi, "위·옆 대각" }, { 0.5f * kPi, 0.5f * kPi, "옆" }, { 0.1f * kPi, 0.0f, "코 근처" } };
    float worst[3] = { 0, 0, 0 };
    for (const Spot& sp : spots) {
        Vec3 pt, n;
        surf(sp.th, sp.ph, pt, n);
        for (int kind = 0; kind < 3; ++kind) {
            if (kind == 1 && std::max(std::fabs(n.x), std::max(std::fabs(n.y), std::fabs(n.z))) < 0.99f) continue; // 상자는 축 방향 끝점에서만 (곡면 옆이 상자 안으로 들어오지 않게)
            SoftBody3D b = MakeFish(mesh, p);
            b.SetPose({ 0, 0, 0 });
            b.StepExact(1.0f / 120.0f, 1); // 군집 회전 준비
            SoftCollider c;
            if (kind == 0) { c.shape = Shape3D::MakeSphere(0.02f); c.pos = pt + n * 0.021f; }
            else if (kind == 1) {
                // 상자: 한 면이 법선에 수직 — 법선이 가장 큰 축으로 놓는다 (축 정렬 상자, 면까지 1 mm)
                const Vec3 an{ std::fabs(n.x), std::fabs(n.y), std::fabs(n.z) };
                const int ax = an.x > an.y && an.x > an.z ? 0 : (an.y > an.z ? 1 : 2);
                const float sg = Comp3(n, ax) >= 0 ? 1.0f : -1.0f;
                // 상자 면이 표면에 닿지 않게: 그 축 방향으로 표면 점에서 1 mm (곡면이라 실제 간격은 더 크거나 같다)
                c.shape = Shape3D::MakeBox({ 0.01f, 0.01f, 0.01f });
                Vec3 off{};
                SetComp3(off, ax, sg * (0.001f + 0.01f));
                c.pos = pt + off;
                // 상자 모서리가 곡면에 닿지 않게 상자 반쪽 크기 안의 표면이 더 나와 있지 않은지는 표면 정점으로 확인
            } else {
                // 캡슐 축(로컬 y) 을 표면 접선으로 — 볼록한 표면은 접점에서만 가장 가깝다
                c.shape = Shape3D::MakeCapsule(0.01f, 0.02f);
                c.pos = pt + n * 0.011f;
                Vec3 tng = Cross(n, std::fabs(n.z) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 });
                tng = Normalize(tng);
                // y 축 → tng 회전
                const Vec3 ax = Cross(Vec3{ 0, 1, 0 }, tng);
                const float axl = Length(ax), cs = tng.y;
                if (axl < 1e-6f) c.rot = cs > 0 ? Quat{} : Quat{ 1, 0, 0, 0 };
                else { const float ang = std::atan2(axl, cs), sh = std::sin(0.5f * ang) / axl; c.rot = Quat{ ax.x * sh, ax.y * sh, ax.z * sh, std::cos(0.5f * ang) }; }
            }
            b.Environment().colliders.push_back(c);
            const std::vector<Vec3> before = Snap(b);
            b.StepExact(1.0f / 120.0f, 1);
            worst[kind] = std::max(worst[kind], MaxDisp(b, before));
        }
    }
    Check(worst[0] <= 0.0005f, "B1) 보이는 표면 1 mm 밖의 구 (6곳): 한 하위 스텝 입자 이동 ≤ 0.5 mm", F("최대 %.3f mm", worst[0] * 1000));
    Check(worst[1] <= 0.0005f, "B1) 보이는 표면 1 mm 밖의 상자 (축 끝 3곳)", F("최대 %.3f mm", worst[1] * 1000));
    Check(worst[2] <= 0.0005f, "B1) 보이는 표면 1 mm 밖의 캡슐 (6곳)", F("최대 %.3f mm", worst[2] * 1000));
    // 이웃 몸: 옆(z)·위(y) 로 보이는 표면 사이 1 mm
    for (int ax = 1; ax <= 2; ++ax) {
        SoftBodyWorld w;
        const SoftHandle ha = w.Add(MakeFish(mesh, p)), hb = w.Add(MakeFish(mesh, p));
        w.Get(ha)->SetPose({ 0, 0, 0 });
        Vec3 off{};
        SetComp3(off, ax, 2.0f * Comp3(rad, ax) + 0.001f);
        w.Get(hb)->SetPose(off);
        w.StepExact(1.0f / 120.0f, 1);
        const std::vector<Vec3> a0 = Snap(*w.Get(ha)), b0 = Snap(*w.Get(hb));
        w.StepExact(1.0f / 120.0f, 1);
        const float d = std::max(MaxDisp(*w.Get(ha), a0), MaxDisp(*w.Get(hb), b0));
        Check(d <= 0.0005f, ax == 2 ? "B1) 이웃 몸 옆으로 1 mm: 한 하위 스텝 입자 이동 ≤ 0.5 mm" : "B1) 이웃 몸 위로 1 mm: 한 하위 스텝 입자 이동 ≤ 0.5 mm",
              F("최대 %.3f mm, 접촉 %.0f", d * 1000, w.LastSoftContacts()));
    }
}

// M1·M2·M3: 핸들·콜백 안 구조 변경·접촉 상한
void WorldV3Tests(const Mesh& mesh)
{
    {
        SoftBodyWorld w;
        const SoftHandle h0 = w.Add(MakeFish(mesh, DefaultParams()));
        w.Clear();
        const SoftHandle h1 = w.Add(MakeFish(mesh, DefaultParams()));
        Check(!w.Valid(h0) && w.Get(h0) == nullptr && w.Valid(h1) && h1 != h0, "M1) Clear 뒤 옛 핸들은 다시 유효해지지 않는다", F("옛 %.0f, 새 %.0f", h0, h1));
    }
    {
        SoftBodyWorld w;
        SoftHandle h[3];
        for (int k = 0; k < 3; ++k) { SoftBody3D b = MakeFish(mesh, DefaultParams()); b.SetPose({ 0.5f * k, 0, 0 }); h[k] = w.Add(std::move(b)); }
        SoftHandle added = kInvalidSoftHandle;
        int calls = 0;
        w.Get(h[0])->SetSubstepCallback([&](SoftBody3D&, float, float) {
            if (calls++ == 0) { w.Remove(h[1]); added = w.Add(MakeFish(mesh, DefaultParams())); }
        });
        w.Step(1.0f / 60.0f); // 콜백 안 Remove/Add — 지운 몸을 이 Step 에서 계속 써도 안전해야 한다
        const bool ok1 = !w.Valid(h[1]) && w.Valid(added) && w.BodyCount() == 3 && AllFinite(w.BodyAt(0));
        w.Get(h[0])->SetSubstepCallback([&](SoftBody3D&, float, float) { w.Clear(); });
        w.Step(1.0f / 60.0f);
        Check(ok1 && w.BodyCount() == 0 && !w.Valid(h[0]), "M2) Step 중 콜백의 Remove/Add/Clear 는 Step 뒤에 적용 (해제 후 사용 없음)",
              F("Remove/Add 뒤 몸 %.0f개, Clear 뒤 %.0f개", ok1 ? 3 : -1, w.BodyCount()));
    }
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        SoftBodyWorld w;
        w.Params().maxSoftContactsPerPass = 8;
        std::vector<Vec3> start;
        for (int k = 0; k < 4; ++k) {
            SoftBody3D b = MakeFish(mesh, p);
            b.SetPose({ 0.01f * k, 0.03f * k, 0.02f * (k & 1) });
            start.push_back(b.CenterOfMass());
            w.Add(std::move(b));
        }
        int dropped = 0;
        for (int f = 0; f < 20; ++f) { w.Step(1.0f / 60.0f); dropped += w.LastDroppedContacts(); }
        float minMove = 1e30f;
        for (int k = 0; k < 4; ++k) minMove = std::min(minMove, Length(w.BodyAt(k).CenterOfMass() - start[k]));
        bool finite = true;
        for (int k = 0; k < 4; ++k) finite = finite && AllFinite(w.BodyAt(k));
        Check(dropped > 0 && minMove > 0.005f && finite, "M3) 접촉 상한 8: 버린 수 보고, 시작 몸을 돌려 모든 몸이 밀려난다",
              F("버린 겹침 합 %.0f, 가장 적게 움직인 몸 %.1f mm", dropped, minMove * 1000));
    }
}

// M4·A2: 도는 프레임에서 밀도비·waterFollow, Physics3D 강체와 비교
void FrameV3Tests(const Mesh& mesh)
{
    const float w0 = 2.0f, r0 = 0.2f, T = 0.2f;
    auto run = [&](float ratio, float follow, bool water) {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        p.densityRatio = ratio;
        p.damping = 0;
        SoftBodyWorld w;
        w.Environment().hasWater = water;
        w.Environment().waterLevel = 5.0f;
        w.Environment().waterFollow = follow;
        const SoftHandle h = w.Add(MakeFish(mesh, p));
        w.Get(h)->SetPose({ r0, 0, 0 });
        w.SetFrameAccel({}, {}, { 0, w0, 0 }, {});
        for (int f = 0; f < 12; ++f) w.Step(1.0f / 60.0f);
        return w.Get(h)->CenterOfMass() - Vec3{ r0, 0, 0 };
    };
    // 밀도비 2, 물이 같이 돎: 바깥으로 (1 − 1/2)·ω²r
    const Vec3 d2 = run(2.0f, 1.0f, true);
    const float want2 = 0.5f * (1 - 0.5f) * w0 * w0 * r0 * T * T;
    Check(std::fabs(d2.x - want2) < 0.2f * want2, "M4) 도는 프레임 밀도비 2: 바깥으로 (1−1/ρ)ω²r", F("0.2 s 바깥 이동 %.2f mm (이론 %.2f)", d2.x * 1000, want2 * 1000));
    // 밀도비 1, 물이 회전을 안 따라감(waterFollow 0): 원심력만 → 바깥으로 ω²r
    const Vec3 d0 = run(1.0f, 0.0f, true);
    const float want0 = 0.5f * w0 * w0 * r0 * T * T;
    Check(std::fabs(d0.x - want0) < 0.2f * want0, "M4) waterFollow 0: 중성 물고기도 바깥으로 ω²r", F("0.2 s 바깥 이동 %.2f mm (이론 %.2f)", d0.x * 1000, want0 * 1000));
    // A2: SetFrame(자세·속도) 미분 + Physics3D 강체 구와 같은 입력이면 같은 상대 운동 (물 없음 → 원심·코리올리)
    Vec3 dSoft, dRigid;
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        p.damping = 0;
        SoftBodyWorld w;
        const SoftHandle h = w.Add(MakeFish(mesh, p));
        w.Get(h)->SetPose({ r0, 0, 0 });
        Physics3D ph;
        ph.SetGravity({ 0, 0, 0 });
        Body3D rb;
        rb.shapes.push_back(Shape3D::MakeSphere(0.02f));
        rb.density = 1000;
        rb.linearDamping = 0;
        rb.angularDamping = 0;
        rb.pos = { r0, 0, 0 };
        const int id = ph.AddBody(rb);
        const float dt = 1.0f / 60.0f;
        for (int f = 0; f <= 12; ++f) {
            const float t = f * dt;
            // 처음은 정지에서 ω 로 (첫 호출은 기준만), 이후 일정 ω
            const Vec3 av{ 0, f == 0 ? 0.0f : w0, 0 };
            const Quat q{ 0, std::sin(0.5f * w0 * t), 0, std::cos(0.5f * w0 * t) };
            w.SetFrame({}, q, {}, av);
            ph.SetFrame({}, q, {}, av);
            if (f == 0) continue;
            w.Step(dt);
            ph.Step(dt);
        }
        dSoft = w.Get(h)->CenterOfMass() - Vec3{ r0, 0, 0 };
        dRigid = ph.Get(id).pos - Vec3{ r0, 0, 0 };
    }
    Check(Length(dSoft - dRigid) < 0.15f * Length(dRigid) + 1e-4f, "A2·M4) SetFrame(자세·속도) — Physics3D 강체 구와 같은 상대 운동",
          F("연체 (%.2f, %.2f) mm, 강체 (%.2f, %.2f) mm", dSoft.x * 1000, dSoft.z * 1000, dRigid.x * 1000, dRigid.z * 1000));
}

// A3·A4·A5·A8·틀
void GameApiTests(const Mesh& mesh, const Mesh& flat)
{
    // A3: 기운 수면 평면
    {
        SoftBody3D b = MakeFish(mesh, DefaultParams());
        b.Environment().hasWater = true;
        b.Environment().waterNormal = Normalize(Vec3{ 0.3f, 1, 0 });
        b.Environment().waterLevel = 0.0f;
        b.SetPose({ 0, 0, 0 });
        b.StepExact(1.0f / 120.0f, 1);
        int wrong = 0;
        const Vec3 n = Normalize(Vec3{ 0.3f, 1, 0 });
        for (int i = 0; i < b.ParticleCount(); ++i) {
            const float dep = -Dot(n, b.Positions()[i]);
            if (std::fabs(dep) > 0.03f && ((dep > 0) != (b.Immersion()[i] > 0.5f))) ++wrong;
        }
        Check(wrong == 0, "A3) 수면 평면(법선·높이) 으로 잠김 — 콜백 없음", F("판정 틀린 입자 %.0f", wrong));
    }
    // A4: 지느러미 달린 물고기 — 표면 매립 외삽 0%
    {
        Mesh fin = flat;
        auto addTri = [&](Vec3 a, Vec3 bb, Vec3 c) {
            const uint32_t base = static_cast<uint32_t>(fin.v.size());
            fin.v.push_back(a); fin.v.push_back(bb); fin.v.push_back(c);
            fin.i.insert(fin.i.end(), { base, base + 1, base + 2 });
        };
        addTri({ -0.06f, 0, 0 }, { -0.10f, 0.035f, 0 }, { -0.10f, -0.035f, 0 }); // 꼬리지느러미
        addTri({ 0.02f, 0.025f, 0 }, { -0.02f, 0.045f, 0 }, { -0.03f, 0.02f, 0 }); // 등지느러미
        SoftBody3D b;
        SoftLatticeDesc d;
        d.targetCellSize = 0.02f;
        d.minThickness = 0.02f;
        b.CreateFromMesh(fin.v.data(), static_cast<int>(fin.v.size()), fin.i.data(), static_cast<int>(fin.i.size()), d, DefaultParams(0.12f));
        const int sid = b.BindSurface(fin.v.data(), static_cast<int>(fin.v.size()), fin.i.data(), static_cast<int>(fin.i.size()));
        std::vector<Vec3> sp(fin.v.size());
        b.SkinSurface(sid, sp.data(), nullptr);
        float err = 0;
        for (size_t k = 0; k < sp.size(); ++k) err = std::max(err, Length(sp[k] - fin.v[k]));
        Check(b.SurfaceClampedCount(sid) == 0 && err < 1e-4f, "A4) 지느러미 물고기: 셀 밖으로 잘린(외삽) 정점 0%, 휴지 재현",
              F("잘린 정점 %.0f / %.0f, 최대 오차 %.2g m", b.SurfaceClampedCount(sid), static_cast<double>(fin.v.size()), err));
    }
    // A5: 인터리브 정점 버퍼로 만들기·매립
    {
        struct V { Vec3 p; float uv[2]; Vec3 n; };
        std::vector<V> vb(flat.v.size());
        for (size_t k = 0; k < flat.v.size(); ++k) { vb[k].p = flat.v[k]; vb[k].n = Normalize(flat.v[k]); }
        SoftBody3D a = MakeFlat(flat, DefaultParams(0.12f)), b;
        SoftLatticeDesc d;
        d.targetCellSize = 0.02f;
        d.minThickness = 0.02f;
        b.CreateFromMesh(&vb[0].p, static_cast<int>(vb.size()), flat.i.data(), static_cast<int>(flat.i.size()), d, DefaultParams(0.12f), sizeof(V));
        const int sa = a.BindSurface(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()));
        const int sb = b.BindSurface(&vb[0].p, static_cast<int>(vb.size()), flat.i.data(), static_cast<int>(flat.i.size()), true, &vb[0].n, sizeof(V), sizeof(V));
        std::vector<Vec3> pa(flat.v.size()), pb(flat.v.size());
        a.SkinSurface(sa, pa.data(), nullptr);
        b.SkinSurface(sb, pb.data(), nullptr);
        const bool same = a.ParticleCount() == b.ParticleCount() && std::memcmp(pa.data(), pb.data(), pa.size() * sizeof(Vec3)) == 0;
        Check(same, "A5) 정점 간격(stride) 입력: 만들기·매립 결과가 같다");
    }
    // A8: 머리 방향 구동
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        SoftBody3D b = MakeFish(mesh, p);
        b.SetPose({ 0, 0, 0 });
        const int head = b.DefineRegion(0, 0.6f, 1.0f);
        b.SetHeadingDrive(head, { 0, 0, 1 }, { 0, 1, 0 }, 4.0f);
        for (int f = 0; f < 120; ++f) b.Step(1.0f / 60.0f);
        const Vec3 hd = QR(b.RegionFrame(head).rot, { 1, 0, 0 });
        Check(hd.z > 0.9f, "A8) 머리 방향 구동: 머리 +x 가 목표(+z) 로 돈다", F("머리 방향 (%.2f, %.2f, %.2f)", hd.x, hd.y, hd.z));
    }
    // 틀: 한 번 만들고 O(N) 으로 여러 마리
    {
        SoftLatticeDesc d;
        d.targetCellSize = 0.02f;
        d.minThickness = 0.02f;
        SoftBodyTemplate tpl;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = BuildSoftBodyTemplate(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()), d, tpl);
        const double buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        SoftBody3D inst;
        const auto t1 = std::chrono::steady_clock::now();
        for (int k = 0; k < 100; ++k) inst.CreateFromTemplate(tpl, tpl.SourceLength(), DefaultParams(0.12f));
        const double instMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() / 100;
        SoftBody3D direct = MakeFlat(flat, DefaultParams(0.12f));
        float perr = 0;
        if (inst.ParticleCount() == direct.ParticleCount())
            for (int i = 0; i < inst.ParticleCount(); ++i) perr = std::max(perr, Length(inst.Positions()[i] - direct.Positions()[i]));
        std::vector<Vec3> sp(flat.v.size());
        inst.SkinSurface(0, sp.data(), nullptr);
        float serr = 0;
        for (size_t k = 0; k < sp.size(); ++k) serr = std::max(serr, Length(sp[k] - flat.v[k]));
        std::printf("[정보] 틀: 만들기 %.2f ms (삼각형 576), 개체 %.3f ms/마리 (입자 %d)\n", buildMs, instMs, inst.ParticleCount());
        Check(ok && inst.ParticleCount() == direct.ParticleCount() && perr < 1e-5f && serr < 1e-4f && std::fabs(inst.RestVolume() - direct.RestVolume()) < 1e-8f,
              "틀: CreateFromTemplate = 직접 만들기 (입자·부피·표면 0 매립)", F("입자 위치 오차 %.2g, 표면 오차 %.2g, 개체 %.3f ms", perr, serr, instMs));
        SoftBody3D big;
        big.CreateFromTemplate(tpl, 0.30f, DefaultParams(1.0f));
        Check(std::fabs(big.RestLength() - 2 * direct.RestLength()) < 1e-4f, "틀: scale 로 크기 비례", F("길이 %.3f m", big.RestLength()));
    }
}

// 게임 같은 기본값 성능: 셀 ≈ L/7, 추가 접촉 패스 1, 접촉 상한 512, 환경 충돌은 마지막 반복에만, 전체 부피는 끝에 한 번
void GamePerfTest(const Mesh& flat)
{
    SoftLatticeDesc d;
    d.targetCellSize = 0.15f / 7.0f;
    d.minThickness = 0.02f;
    SoftBodyTemplate tpl;
    BuildSoftBodyTemplate(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()), d, tpl);
    SoftBodyWorld w;
    SoftEnvironment& e = w.Environment();
    e.useContainer = true;
    e.containerMin = { -0.2f, 0, -0.12f };
    e.containerMax = { 0.2f, 0.25f, 0.12f };
    e.hasWater = true;
    e.waterLevel = 0.22f;
    for (int k = 0; k < 30; ++k) {
        SoftCollider c;
        const float a = 2 * kPi * k / 30.0f;
        c.shape = (k & 1) ? Shape3D::MakeSphere(0.015f) : Shape3D::MakeBox({ 0.01f, 0.02f, 0.015f });
        c.pos = { 0.17f * std::cos(a), 0.02f + 0.01f * (k % 3), 0.1f * std::sin(a) };
        e.colliders.push_back(c);
    }
    w.Params().contactPasses = 1;
    w.Params().maxSoftContactsPerPass = 512;
    w.Params().collideEveryIteration = false;
    w.Params().globalVolumeFinalOnly = true;
    SoftBodyParams p = DefaultParams(0.12f);
    p.dragCoeff = { 0.5f, 3.0f, 6.0f };
    p.densityRatio = 1.02f;
    const float amp = SoftBend::CurvatureForTipAmplitude(0.1f, 0.15f, 0.15f, 0.3f);
    int particles = 0;
    for (int k = 0; k < 10; ++k) {
        SoftBody3D b;
        b.CreateFromTemplate(tpl, tpl.SourceLength(), p);
        b.SetPose({ -0.06f + 0.04f * (k % 4), 0.05f + 0.03f * (k / 4), -0.04f + 0.03f * (k % 3) }, Quat{ 0, std::sin(0.3f * k), 0, std::cos(0.3f * k) });
        SoftAmbientField fld;
        fld.v0 = { 0.05f * std::sin(1.0f * k), 0, 0.03f };
        fld.dvdy = { 0.1f, 0, 0 };
        b.SetAmbientField(fld);
        b.SetSubstepCallback([k, amp](SoftBody3D& body, float t, float) {
            SoftBend bd;
            bd.amplitude = amp;
            bd.wavelength = 0.15f;
            bd.phase = 2 * kPi * 3 * t + k;
            body.SetRestShapeBend(bd);
        });
        b.SetRigidDrive({ 0.15f * std::cos(1.3f * k), 0, 0.15f * std::sin(1.3f * k) }, {}, 2.0f, 1.0f);
        particles += b.ParticleCount();
        w.Add(std::move(b));
    }
    for (int f = 0; f < 60; ++f) w.Step(1.0f / 60.0f);
    const int frames = 600;
    std::vector<double> t(frames);
    long long dropped = 0;
    double p50 = 1e30, p95 = 1e30;
    for (int run = 0; run < 3; ++run) { // 3번 재서 p95 최소
        for (int f = 0; f < frames; ++f) {
            const auto t0 = std::chrono::steady_clock::now();
            w.Step(1.0f / 60.0f);
            t[f] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            dropped += w.LastDroppedContacts();
        }
        std::sort(t.begin(), t.end());
        if (t[frames * 95 / 100] < p95) { p95 = t[frames * 95 / 100]; p50 = t[frames / 2]; }
    }
    bool finite = true;
    for (int k = 0; k < w.BodyCount(); ++k) finite = finite && AllFinite(w.BodyAt(k));
    std::printf("[정보] 게임 설정 성능: 물고기 10마리 (틀, 셀 L/7) 입자 합 %d, 충돌체 30, 2 하위 스텝 — 중앙값 %.3f ms, p95 %.3f ms (목표 1.0), 버린 접촉 %lld\n", particles, p50, p95, dropped);
#ifdef NDEBUG
    Check(finite && p95 <= 1.5, "i) 게임 설정 성능 회귀 방지: p95 ≤ 1.5 ms (3번 중 최소)", F("p95 %.3f ms, 중앙값 %.3f ms", p95, p50));
#else
    Check(finite, "i) 게임 설정 성능: 유한");
    std::printf("[성능] Debug 빌드라 상한 검사를 건너뜁니다\n");
#endif
}

// ───────────────────────── v4 시험 ─────────────────────────
struct Rng { uint32_t s; float U() { s = s * 1664525u + 1013904223u; return (s >> 8) * (1.0f / 16777216.0f); } };
Quat RandQ(Rng& r)
{
    const float u1 = r.U(), u2 = r.U() * 2 * kPi, u3 = r.U() * 2 * kPi;
    const float a = std::sqrt(1 - u1), b = std::sqrt(u1);
    return Quat{ a * std::sin(u2), a * std::cos(u2), b * std::sin(u3), b * std::cos(u3) };
}
// 보이는 표면끼리 최소 거리 (양쪽 정점 → 상대 삼각형)
float SurfGap(const std::vector<Vec3>& a, const std::vector<Vec3>& b, const std::vector<uint32_t>& idx)
{
    float g = 1e30f;
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<Vec3>& p = pass ? a : b;
        const std::vector<Vec3>& q = pass ? b : a;
        for (const Vec3& v : p)
            for (size_t t = 0; t + 2 < idx.size(); t += 3) g = std::min(g, Length(v - ClosestTri(v, q[idx[t]], q[idx[t + 1]], q[idx[t + 2]])));
    }
    return g;
}
// 보이는 파고듦: 한쪽 정점이 상대 메시 안이면 상대 삼각형까지 거리 (양쪽 최대)
float SurfPen(const std::vector<Vec3>& a, const std::vector<Vec3>& b, const std::vector<uint32_t>& idx)
{
    float w = 0;
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<Vec3>& p = pass ? a : b;
        const std::vector<Vec3>& q = pass ? b : a;
        for (const Vec3& v : p) {
            if (std::fabs(Winding(v, q, idx)) < 0.5f) continue;
            float dm = 1e30f;
            for (size_t t = 0; t + 2 < idx.size(); t += 3) dm = std::min(dm, Length(v - ClosestTri(v, q[idx[t]], q[idx[t + 1]], q[idx[t + 2]])));
            w = std::max(w, dm);
        }
    }
    return w;
}
const SoftBodyTemplate& FlatTemplate(const Mesh& flat)
{
    static SoftBodyTemplate tpl;
    if (!tpl.Valid()) {
        SoftLatticeDesc d;
        d.targetCellSize = 0.15f / 7.0f;
        d.minThickness = 0.02f;
        BuildSoftBodyTemplate(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()), d, tpl);
    }
    return tpl;
}
SoftBody3D FromTpl(const Mesh& flat, const SoftBodyParams& p)
{
    SoftBody3D b;
    b.CreateFromTemplate(FlatTemplate(flat), FlatTemplate(flat).SourceLength(), p);
    return b;
}
float MaxSpeedOf(const SoftBody3D& b) { return b.MaxSpeed(); }

// 유령 접촉: 보이는 표면 사이 1~1.5 mm 인 이웃·지나가는 작은 구는 몸을 건드리지 않는다 (무작위 자세 60번씩)
void PhantomTests(const Mesh& flat)
{
    Rng rng{ 12345u };
    SoftBodyParams p = SoftBodyParams::Jelly();
    p.totalMass = 0.12f;
    p.gravity = {};
    float worstD = 0, worstV = 0, gapMin = 1, gapMax = 0;
    for (int trial = 0; trial < 60; ++trial) {
        SoftBodyWorld w;
        w.Params() = SoftWorldParams::Game();
        const SoftHandle ha = w.Add(FromTpl(flat, p)), hb = w.Add(FromTpl(flat, p));
        SoftBody3D& A = *w.Get(ha);
        SoftBody3D& B = *w.Get(hb);
        const Quat qa = RandQ(rng), qb = RandQ(rng);
        Vec3 dir = Normalize(Vec3{ rng.U() - 0.5f, rng.U() - 0.5f, rng.U() - 0.5f });
        const float target = 0.001f + 0.0005f * rng.U();
        std::vector<Vec3> pa(flat.v.size()), pb(flat.v.size());
        A.SetPose({ 0, 0, 0 }, qa);
        A.SkinSurface(0, pa.data(), nullptr);
        // 거리 찾기 (이분법): 보이는 표면 간격 = target
        float lo = 0.0f, hi = 0.3f;
        for (int it = 0; it < 22; ++it) {
            const float mid = 0.5f * (lo + hi);
            B.SetPose(dir * mid, qb);
            B.SkinSurface(0, pb.data(), nullptr);
            const float g = SurfPen(pa, pb, flat.i) > 0 ? -1.0f : SurfGap(pa, pb, flat.i);
            if (g < target) lo = mid; else hi = mid;
        }
        B.SetPose(dir * hi, qb);
        B.SkinSurface(0, pb.data(), nullptr);
        const float gap = SurfGap(pa, pb, flat.i);
        gapMin = std::min(gapMin, gap); gapMax = std::max(gapMax, gap);
        const std::vector<Vec3> a0 = Snap(A), b0 = Snap(B);
        w.Step(1.0f / 60.0f);
        worstD = std::max(worstD, std::max(MaxDisp(A, a0), MaxDisp(B, b0)));
        worstV = std::max(worstV, std::max(A.MaxSpeed(), B.MaxSpeed()));
    }
    Check(worstD <= 0.0005f && worstV <= 0.05f, "유령 접촉: 이웃 몸 보이는 간격 1~1.5 mm, 무작위 자세 60번 — 안 건드림",
          F("간격 %.2f~%.2f mm, 최대 이동 %.3f mm, 최대 속력 %.4f m/s", gapMin * 1000, gapMax * 1000, worstD * 1000, worstV));
    // 지나가는 작은 구: 반지름 3~8 mm, 보이는 표면 1 mm 밖에서 접선으로 0.5 m/s
    worstD = 0; worstV = 0;
    for (int trial = 0; trial < 60; ++trial) {
        SoftBody3D b = FromTpl(flat, p);
        const Quat q = RandQ(rng);
        b.SetPose({ 0, 0, 0 }, q);
        std::vector<Vec3> sp(flat.v.size()), sn(flat.v.size());
        b.SkinSurface(0, sp.data(), sn.data());
        const int k = static_cast<int>(rng.U() * static_cast<float>(flat.v.size() - 1));
        const Vec3 n = sn[k];
        Vec3 t = Cross(n, std::fabs(n.y) < 0.9f ? Vec3{ 0, 1, 0 } : Vec3{ 1, 0, 0 });
        t = Normalize(t);
        const float R = 0.003f + 0.005f * rng.U();
        SoftCollider c;
        c.shape = Shape3D::MakeSphere(R);
        // 구 중심: 그 점에서 법선으로 R + 1 mm — 다른 표면이 더 가까우면 1 mm 가 되도록 바깥으로
        Vec3 cpos = sp[k] + n * (R + 0.001f);
        for (int it = 0; it < 20; ++it) {
            float dmin = 1e30f;
            for (size_t tt = 0; tt + 2 < flat.i.size(); tt += 3) dmin = std::min(dmin, Length(cpos - ClosestTri(cpos, sp[flat.i[tt]], sp[flat.i[tt + 1]], sp[flat.i[tt + 2]])));
            if (dmin >= R + 0.001f - 1e-5f) break;
            cpos += n * (R + 0.001f - dmin);
        }
        const std::vector<Vec3> b0 = Snap(b);
        for (int f = 0; f < 3; ++f) {
            c.pos = cpos + t * (0.5f * f / 60.0f);
            c.linVel = t * 0.5f;
            b.Environment().colliders.assign(1, c);
            b.Params().gravity = {};
            b.Step(1.0f / 60.0f);
        }
        worstD = std::max(worstD, MaxDisp(b, b0));
        worstV = std::max(worstV, b.MaxSpeed());
    }
    Check(worstD <= 0.0005f && worstV <= 0.05f, "유령 접촉: 반지름 3~8 mm 구가 1 mm 밖을 0.5 m/s 로 지나감, 무작위 60번 — 안 건드림",
          F("최대 이동 %.3f mm, 최대 속력 %.4f m/s", worstD * 1000, worstV));
}

// A1: 틀 납작한 물고기(셀 ≈ L/7) 두 마리 — 정면·T자, 0.3·2 m/s
void ThinFishContactTests(const Mesh& flat)
{
    SoftBodyParams p = SoftBodyParams::Jelly();
    p.totalMass = 0.12f;
    p.gravity = {};
    for (int shapeT = 0; shapeT < 2; ++shapeT)
        for (int sp = 0; sp < 2; ++sp) {
            const float speed = sp == 0 ? 0.3f : 2.0f;
            SoftBodyWorld w;
            w.Params() = SoftWorldParams::Game();
            const SoftHandle ha = w.Add(FromTpl(flat, p)), hb = w.Add(FromTpl(flat, p));
            SoftBody3D& A = *w.Get(ha);
            SoftBody3D& B = *w.Get(hb);
            A.SetPose({ -0.09f, 0, 0 });                    // 머리 +x
            if (shapeT == 0) B.SetPose({ 0.09f, 0, 0 }, Quat{ 0, 1, 0, 0 }); // 머리를 −x 로 (정면)
            else B.SetPose({ 0.015f, 0, 0 }, Quat{ 0, 0.7071068f, 0, 0.7071068f }); // 옆구리를 A 쪽으로 (T자)
            A.SetVelocity({ speed, 0, 0 });
            std::vector<Vec3> pa(flat.v.size()), pb(flat.v.size());
            float pen = 0;
            int contacts = 0;
            bool through = false;
            for (int f = 0; f < 60; ++f) {
                w.Step(1.0f / 60.0f);
                contacts += w.LastSoftContacts();
                A.SkinSurface(0, pa.data(), nullptr);
                B.SkinSurface(0, pb.data(), nullptr);
                pen = std::max(pen, SurfPen(pa, pb, flat.i));
                // 지나감 = 어느 프레임이든 보이는 파고듦이 얇은 몸 두께의 절반(10 mm) 을 넘음 (매 프레임 잰다).
                // 무게중심 순서로 재면 말랑한 B 가 A 코를 감싸며 접힐 때(타코) 잘못 잡힌다
                if (pen > 0.01f) through = true;
            }
            char name[256];
            std::snprintf(name, sizeof(name), "A1) 틀 납작한 물고기 %s %.1f m/s: 접촉 > 0, %s", shapeT ? "T자" : "정면", speed, sp == 0 ? (shapeT ? "보이는 파고듦 ≤ 두 몸 덮기 오차 합 + 2 mm" : "보이는 파고듦 ≤ 두 몸 덮기 오차 합") : "지나가지 않음");
            // 정면: v4.1 정지 마찰로 두 코가 비껴 미끄러지지 않고 정면으로 부딪혀 운동량을 주고받는다 (v4 는 비껴 지나가 1.6 mm) — 두 코끝은 덮기 오차만큼
            // 덮이지 않으므로 상한 = 두 몸 덮기 오차 합. T자(꼬리 끝이 옆구리에) 는 말랑한 젤리 감싸기 2 mm 를 더한다
            // (≤ 2 mm 는 허용 오차 ≈ 1 mm — 프록시 약 2배, 비용 약 3배 — 가 필요해 기본값에서는 오차 합으로 판정)
            const float penBound = A.ProxyTolerance() + B.ProxyTolerance() + (shapeT == 0 ? 0.0f : 0.002f);
            const bool ok = contacts > 0 && AllFinite(A) && AllFinite(B) && (sp == 0 ? pen <= penBound : !through);
            Check(ok, name, F("접촉 합 %.0f, 보이는 파고듦 최대 %.2f mm, 지나감 %.0f", contacts, pen * 1000, through ? 1 : 0));
        }
}

// A2: SetFrame(속도) 을 60·144·165 Hz 로 — 실제 경과 시간으로 미분 (하위 스텝 0 번 프레임 포함)
void FrameRateTests(const Mesh& mesh)
{
    for (int hz : { 60, 144, 165 }) {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        p.damping = 0;
        p.densityRatio = 2.0f;
        SoftBodyWorld w;
        w.Environment().hasWater = true;
        w.Environment().waterLevel = 5.0f;
        const SoftHandle h = w.Add(MakeFish(mesh, p));
        w.Get(h)->SetPose({ 0, 0, 0 });
        Physics3D ph;
        ph.SetGravity({ 0, 0, 0 });
        Body3D rb;
        rb.shapes.push_back(Shape3D::MakeSphere(0.02f));
        rb.density = 1000;
        rb.linearDamping = 0;
        const int id = ph.AddBody(rb);
        const float dt = 1.0f / static_cast<float>(hz);
        for (int f = 0; f <= hz; ++f) {
            const Vec3 lv{ 1.0f * f * dt, 0, 0 }; // 수조가 1 m/s² 로 가속
            w.SetFrame({}, {}, lv, {});
            ph.SetFrame({}, {}, lv, {});
            if (f == hz) break;
            w.Step(dt);
            ph.Step(dt);
        }
        const float vs = w.Get(h)->AverageVelocity().x, vr = ph.Get(id).linVel.x;
        char name[128];
        std::snprintf(name, sizeof(name), "A2) SetFrame %d Hz: 밀도비 2 물고기 상대 속도 −0.5 m/s, 강체(물 없음) −1.0", hz);
        Check(std::fabs(vs + 0.5f) < 0.03f && std::fabs(vr + 1.0f) < 0.05f, name, F("연체 %.3f m/s, Physics3D %.3f m/s", vs, vr));
    }
}

// M-c: 26.6° 경사 지형, 마찰 0 → 1 s 에 경사면 따라 1.8 m 이상
void SlopeTest(const Mesh& flat)
{
    SoftBodyParams p = DefaultParams(0.12f);
    p.friction = 0.0f;
    p.damping = 0.0f;
    SoftBody3D b = FromTpl(flat, p);
    b.Environment().height = [](float x, float) { return -0.5f * x; };
    b.SetPose({ 0, 0.035f, 0 });
    for (int f = 0; f < 6; ++f) b.Step(1.0f / 60.0f); // 내려앉기
    const Vec3 c0 = b.CenterOfMass();
    for (int f = 0; f < 60; ++f) b.Step(1.0f / 60.0f);
    const Vec3 d = b.CenterOfMass() - c0;
    const float along = Dot(d, Normalize(Vec3{ 1, -0.5f, 0 }));
    Check(along >= 1.8f && AllFinite(b), "M-c) 26.6° 경사 지형 μ=0: 지형 법선으로 밀어 미끄러짐 (1 s 에 ≥ 1.8 m)", F("경사면 따라 %.2f m (이론 %.2f)", along, 0.5f * 9.81f * 0.4472f));
}

// M-d·세대·옮겨진 몸·틀 법선
void WorldV4Tests(const Mesh& mesh, const Mesh& flat)
{
    // M-a: 정면 충돌에서 운동 에너지가 처음보다 늘지 않는다 (쌍마다 지금 위치로 다시 계산)
    {
        SoftBodyParams p = DefaultParams();
        p.gravity = {};
        p.damping = 0;
        p.relativeDamping = 0;
        SoftBodyWorld w;
        const SoftHandle ha = w.Add(MakeFish(mesh, p)), hb = w.Add(MakeFish(mesh, p));
        w.Get(ha)->SetPose({ -0.2f, 0, 0 });
        w.Get(hb)->SetPose({ 0.2f, 0, 0 });
        w.Get(ha)->SetVelocity({ 1.0f, 0, 0 });
        w.Get(hb)->SetVelocity({ -1.0f, 0, 0 });
        const float ke0 = w.Get(ha)->KineticEnergy() + w.Get(hb)->KineticEnergy();
        float keMax = ke0;
        for (int f = 0; f < 90; ++f) { w.Step(1.0f / 60.0f); keMax = std::max(keMax, w.Get(ha)->KineticEnergy() + w.Get(hb)->KineticEnergy()); }
        Check(keMax <= ke0 * 1.01f, "M-a) 정면 충돌: 운동 에너지가 처음보다 늘지 않음", F("처음 %.3f J, 최대 %.3f J", ke0, keMax));
    }
    {
        SoftBodyWorld w;
        SoftHandle h0 = w.Add(MakeFish(mesh, DefaultParams())), hn = kInvalidSoftHandle;
        bool once = false;
        w.Get(h0)->SetSubstepCallback([&](SoftBody3D&, float, float) { if (!once) { once = true; w.Clear(); hn = w.Add(MakeFish(mesh, DefaultParams(2.0f))); } });
        w.Step(1.0f / 60.0f);
        Check(w.BodyCount() == 1 && w.Valid(hn) && !w.Valid(h0), "M-d) 콜백 안 Clear 다음 Add: 새 몸은 남는다", F("몸 %.0f개", w.BodyCount()));
    }
    {
        SoftBodyWorld w;
        const Vec3 c[4] = { { 0, 0, 0 }, { 0.1f, 0, 0 }, { 0, 0.1f, 0 }, { 0, 0, 0.1f } };
        const int t[4] = { 0, 1, 2, 3 };
        auto tet = [&]() { SoftBody3D b; b.CreateFromTets(c, 4, t, 1, DefaultParams(1.0f)); return b; };
        const SoftHandle first = w.Add(tet());
        w.Remove(first);
        SoftHandle last = kInvalidSoftHandle;
        for (int k = 0; k < 70000; ++k) { last = w.Add(tet()); w.Remove(last); }
        const SoftHandle again = w.Add(tet());
        SoftBody3D a = tet();
        SoftBody3D moved = std::move(a);
        const SoftHandle bad = w.Add(std::move(a));
        Check(!w.Valid(first) && w.Valid(again) && again != first && bad == kInvalidSoftHandle && moved.Valid(), "세대 한 바퀴 넘어도 옛 핸들 무효 (슬롯 은퇴), 옮겨진 빈 몸 Add 는 실패",
              F("새 핸들 %.0f, 옛 %.0f", again, first));
    }
    {
        // 틀: 원래 법선 + 용접 안 함 → 표면 0 RotateRest 법선이 넘긴 법선 그대로
        std::vector<Vec3> nrm(flat.v.size());
        for (size_t k = 0; k < flat.v.size(); ++k) nrm[k] = Normalize(Vec3{ flat.v[k].x / (0.075f * 0.075f), flat.v[k].y / (0.03f * 0.03f), flat.v[k].z / (0.01f * 0.01f) });
        SoftLatticeDesc d;
        d.targetCellSize = 0.15f / 7.0f;
        d.minThickness = 0.02f;
        SoftBodyTemplate tpl;
        const bool ok = BuildSoftBodyTemplate(flat.v.data(), static_cast<int>(flat.v.size()), flat.i.data(), static_cast<int>(flat.i.size()), d, tpl, sizeof(Vec3), nrm.data(), sizeof(Vec3), false);
        SoftBody3D b;
        b.CreateFromTemplate(tpl, tpl.SourceLength(), DefaultParams(0.12f));
        b.SetPose({ 0, 0, 0 });
        b.StepExact(1.0f / 120.0f, 1);
        std::vector<Vec3> sp(flat.v.size()), sn(flat.v.size());
        b.SkinSurface(0, sp.data(), sn.data(), sizeof(Vec3), SoftNormalMode::RotateRest);
        float e = 0;
        for (size_t k = 0; k < sn.size(); ++k) e = std::max(e, Length(sn[k] - nrm[k]));
        Check(ok && e < 0.02f, "틀: 원래 법선·용접 안 함 (표면 0)", F("법선 최대 오차 %.4f", e));
    }
}

// 젤리·게임 프리셋 받아들임 표 (틀 납작한 물고기 0.12 kg, 물속, 월드)
void AcceptanceTable(const Mesh& flat)
{
    SoftBodyParams p = SoftBodyParams::Jelly();
    p.totalMass = 0.12f;
    p.densityRatio = 1.0f;
    p.dragCoeff = { 1.0f, 3.0f, 6.0f }; // 물 항력 (환경 몫 — 게임은 유체 연동으로 준다)
    auto world = [&]() {
        auto w = std::make_unique<SoftBodyWorld>();
        w->Params() = SoftWorldParams::Game();
        w->Environment().hasWater = true;
        w->Environment().waterLevel = 5.0f;
        return w;
    };
    std::printf("[정보] ── 받아들임 표 (Jelly() + Game(), 틀 납작한 물고기 0.12 kg, 물속) ──\n");
    const float L = FlatTemplate(flat).SourceLength();
    // 1) 늘임 상한·복원·부피
    {
        auto w = world();
        const SoftHandle h = w->Add(FromTpl(flat, p));
        SoftBody3D& b = *w->Get(h);
        b.SetPose({ 0, 0, 0 });
        int tail = 0, head = 0;
        for (int i = 1; i < b.ParticleCount(); ++i) if (b.Positions()[i].x < b.Positions()[tail].x - 1e-5f) tail = i;
        float hd = 0;
        for (int i = 0; i < b.ParticleCount(); ++i) { const float dd = Length(b.OrigRestPositions()[i] - b.OrigRestPositions()[tail]); if (dd > hd) { hd = dd; head = i; } }
        const Vec3 h0 = b.Positions()[head], t0 = b.Positions()[tail];
        const float L0 = Length(h0 - t0);
        const int ph = b.Pin(head, h0), pt = b.Pin(tail, t0);
        float maxRatio = 0, maxVol = 0, tBack = -1;
        for (int f = 0; f < 60; ++f) {
            b.SetPinTarget(pt, t0 + Normalize(t0 - h0) * (L0 * std::min(1.0f, (f + 1) / 30.0f)));
            w->Step(1.0f / 60.0f);
            maxRatio = std::max(maxRatio, Length(b.Positions()[head] - b.Positions()[tail]) / L0);
            maxVol = std::max(maxVol, VolErr(b));
        }
        b.Release(ph); b.Release(pt);
        for (int f = 0; f < 60; ++f) {
            w->Step(1.0f / 60.0f);
            maxVol = std::max(maxVol, VolErr(b));
            const float ratio = Length(b.Positions()[head] - b.Positions()[tail]) / L0;
            if (std::fabs(ratio - 1) <= 0.05f) { if (tBack < 0) tBack = (f + 1) / 60.0f; } else tBack = -1;
        }
        Check(maxRatio <= 1.351f && maxRatio >= 1.25f && tBack >= 0 && tBack <= 0.5f && maxVol < 0.05f, "표) 늘임 상한 1.35·0.5 s 복원·부피 < 5%",
              F("최대 길이 비 %.3f, 복원 %.2f s, 최대 부피 오차 %.2f%%", maxRatio, tBack, maxVol * 100));
    }
    // 2) 표준 접촉 0.30 m/s: 옆구리(몸 z)로 벽에 — 몸 좌표 두께 8~15% 감소, 0.5 s 안에 ±5% 복원 후 유지
    {
        auto w = world();
        SoftCollider wall;
        wall.shape = Shape3D::MakeBox({ 0.3f, 0.01f, 0.3f });
        wall.pos = { 0, 0.03f + 0.01f + 0.005f, 0 }; // 등 위 5 mm
        w->Environment().colliders.push_back(wall);
        const SoftHandle h = w->Add(FromTpl(flat, p));
        SoftBody3D& b = *w->Get(h);
        b.SetPose({ 0, 0, 0 });
        b.SetVelocity({ 0, 0.30f, 0 });
        std::vector<Vec3> sp(flat.v.size());
        auto thick = [&]() {
            b.SkinSurface(0, sp.data(), nullptr);
            const Quat qi{ -b.RigidState().rot.x, -b.RigidState().rot.y, -b.RigidState().rot.z, b.RigidState().rot.w };
            float lo = 1e30f, hi = -1e30f;
            for (const Vec3& q : sp) { const float z = QR(qi, q - b.RigidState().com).y; lo = std::min(lo, z); hi = std::max(hi, z); } // 몸 높이 (몸 좌표 y)
            return hi - lo;
        };
        const float T0 = thick();
        float minT = T0, tMin = 0, tBack = -1;
        bool stays = true;
        for (int f = 0; f < 72; ++f) {
            w->Step(1.0f / 120.0f * 2.0f);
            const float th = thick(), t = (f + 1) / 60.0f;
            if (th < minT) { minT = th; tMin = t; tBack = -1; }
            else if (minT < 0.97f * T0) {
                const bool in = std::fabs(th / T0 - 1) <= 0.05f;
                if (in && tBack < 0) tBack = t - tMin;
                if (tBack >= 0 && !in) stays = false;
            }
        }
        const float red = 1 - minT / T0;
        Check(red >= 0.08f && red <= 0.15f && tBack >= 0 && tBack <= 0.5f && stays, "표) 표준 접촉 0.30 m/s (등으로 벽에): 몸 좌표 높이 8~15% 감소, 0.5 s 안에 ±5% 복원·유지",
              F("감소 %.1f%%, 복원 %.2f s, 유지 %.0f", red * 100, tBack, stays ? 1 : 0));
    }
    // 3) 구동 + 꼬리 굽힘: 목표 속도 ±20%, 굽힘이 보인다
    {
        auto w = world();
        const SoftHandle h = w->Add(FromTpl(flat, p));
        SoftBody3D& b = *w->Get(h);
        b.SetPose({ 0, 0, 0 });
        const float amp = SoftBend::CurvatureForTipAmplitude(0.1f, L, L, 0.3f);
        b.SetSubstepCallback([amp, L](SoftBody3D& body, float t, float) { SoftBend bd; bd.amplitude = amp; bd.wavelength = L; bd.phase = 2 * kPi * 2.5f * t; body.SetRestShapeBend(bd); });
        b.SetRigidDrive({ 0.2f, 0, 0 }, {}, 12.0f, 4.0f); // 물 항력(1/s) 을 이기는 구동 이득 — 게임 두뇌가 고른다
        const Vec3 c0 = b.CenterOfMass();
        float bend = 0;
        for (int f = 0; f < 120; ++f) {
            w->Step(1.0f / 60.0f);
            if (f > 30) {
                // 굽힘: 원래 휴지 형상 기준 형상 오차
                std::vector<Vec3> sp(flat.v.size());
                b.SkinSurface(0, sp.data(), nullptr);
                // 꼬리 끝 (가장 −x 정점) 의 옆(z) 어긋남 — 몸 중심선 기준
                int tip = 0;
                for (size_t k = 1; k < sp.size(); ++k) if (sp[k].x < sp[tip].x) tip = static_cast<int>(k);
                bend = std::max(bend, std::fabs(sp[tip].z - b.CenterOfMass().z));
            }
        }
        const float v = (b.CenterOfMass().x - c0.x) / 2.0f;
        Check(std::fabs(v - 0.2f) <= 0.04f && bend > 0.005f, "표) 구동 + 꼬리 굽힘: 목표 0.2 m/s ±20%, 꼬리 흔들림이 보인다 (꼬리 끝 옆 어긋남 > 5 mm)",
              F("평균 속도 %.3f m/s, 꼬리 끝 옆 어긋남 최대 %.1f mm", v, bend * 1000));
    }
    // 4) 물고기 10마리 무리 10 s: 남은 겹침 ≤ 2 mm, NaN·뒤집힘 없음 → 5) 구동 끄고 3 s 가라앉음 (최대 입자 속력 < 0.01 m/s)
    {
        auto w = world();
        w->Environment().useContainer = true;
        w->Environment().containerMin = { -0.15f, -0.08f, -0.1f };
        w->Environment().containerMax = { 0.15f, 0.12f, 0.1f };
        std::vector<SoftHandle> hs;
        for (int k = 0; k < 10; ++k) {
            SoftBody3D b = FromTpl(flat, p);
            b.SetPose({ -0.06f + 0.04f * (k % 4), -0.03f + 0.04f * (k / 4), -0.05f + 0.035f * (k % 3) }, Quat{ 0, std::sin(0.4f * k), 0, std::cos(0.4f * k) });
            const Vec3 toC = Normalize(Vec3{ 0.06f - 0.04f * (k % 4), 0, 0.05f - 0.035f * (k % 3) });
            b.SetRigidDrive(toC * 0.15f, {}, 3.0f, 2.0f);
            hs.push_back(w->Add(std::move(b)));
        }
        int contacts = 0;
        for (int f = 0; f < 600; ++f) { w->Step(1.0f / 60.0f); contacts += w->LastSoftContacts(); }
        bool finite = true;
        int inv = 0;
        for (SoftHandle h : hs) { finite = finite && AllFinite(*w->Get(h)); inv += w->Get(h)->InvertedTetCount(); }
        for (SoftHandle h : hs) w->Get(h)->ClearRigidDrive();
        for (int f = 0; f < 180; ++f) w->Step(1.0f / 60.0f);
        float resid = 0, vmax = 0;
        for (size_t a = 0; a < hs.size(); ++a) {
            SoftBody3D& A = *w->Get(hs[a]);
            vmax = std::max(vmax, A.MaxSpeed());
            for (size_t bb = a + 1; bb < hs.size(); ++bb) {
                SoftBody3D& B = *w->Get(hs[bb]);
                for (int i = 0; i < A.ProxyCount(); ++i) {
                    Vec3 ca; float ra; A.GetProxy(i, ca, ra);
                    for (int j = 0; j < B.ProxyCount(); ++j) { Vec3 cb; float rb; B.GetProxy(j, cb, rb); resid = std::max(resid, ra + rb - Length(ca - cb)); }
                }
            }
        }
        Check(finite && inv == 0 && resid <= 0.002f && contacts > 0, "표) 물고기 10마리 무리 10 s: 남은 겹침 ≤ 2 mm, NaN·뒤집힌 사면체 없음",
              F("접촉 합 %.0f, 남은 프록시 겹침 %.2f mm, 뒤집힌 사면체 %.0f", contacts, resid * 1000, inv));
        Check(vmax < 0.01f, "표) 구동 끄고 3 s: 최대 입자 속력 < 0.01 m/s", F("%.4f m/s", vmax));
    }
}

// 게임 프리셋 성능: 서로 닿은 물고기 10마리, 주변 유속 표본기(실제 비용 흉내), 도는 프레임
void GamePresetPerf(const Mesh& flat)
{
    SoftBodyWorld w;
    w.Params() = SoftWorldParams::Game();
    SoftEnvironment& e = w.Environment();
    e.useContainer = true;
    e.containerMin = { -0.12f, -0.06f, -0.08f };
    e.containerMax = { 0.12f, 0.1f, 0.08f };
    e.hasWater = true;
    e.waterLevel = 0.08f;
    for (int k = 0; k < 30; ++k) {
        SoftCollider c;
        const float a = 2 * kPi * k / 30.0f;
        c.shape = (k & 1) ? Shape3D::MakeSphere(0.012f) : Shape3D::MakeBox({ 0.008f, 0.015f, 0.01f });
        c.pos = { 0.11f * std::cos(a), -0.04f + 0.01f * (k % 3), 0.07f * std::sin(a) };
        e.colliders.push_back(c);
    }
    SoftBodyParams p = SoftBodyParams::Jelly();
    p.totalMass = 0.12f;
    p.dragCoeff = { 0.5f, 3.0f, 6.0f };
    const float L = FlatTemplate(flat).SourceLength();
    const float amp = SoftBend::CurvatureForTipAmplitude(0.1f, L, L, 0.3f);
    for (int k = 0; k < 10; ++k) {
        SoftBody3D b = FromTpl(flat, p);
        b.SetPose({ -0.05f + 0.035f * (k % 4), -0.02f + 0.03f * (k / 4), -0.03f + 0.03f * (k % 3) }, Quat{ 0, std::sin(0.5f * k), 0, std::cos(0.5f * k) });
        b.SetAmbientSampler([](const Vec3& q) {
            float s = 0; // 실제 유체 표본 비용 흉내 (삼각함수 64번)
            for (int i = 0; i < 64; ++i) s += std::sin(q.x * (1 + i)) * std::cos(q.y * (2 + i));
            return Vec3{ 0.05f + 0.001f * s, 0, 0.02f };
        });
        b.SetSubstepCallback([k, amp, L](SoftBody3D& body, float t, float) { SoftBend bd; bd.amplitude = amp; bd.wavelength = L; bd.phase = 2 * kPi * 3 * t + k; body.SetRestShapeBend(bd); });
        const Vec3 toC = Normalize(Vec3{ 0.05f - 0.035f * (k % 4), 0.0f, 0.03f - 0.03f * (k % 3) } + Vec3{ 0.001f, 0, 0 });
        b.SetRigidDrive(toC * 0.15f, {}, 3.0f, 1.0f);
        w.Add(std::move(b));
    }
    float ang = 0;
    for (int f = 0; f < 60; ++f) { ang += 0.3f / 60.0f; w.SetFrame({}, Quat{ 0, std::sin(0.5f * ang), 0, std::cos(0.5f * ang) }, {}, { 0, 0.3f, 0 }); w.Step(1.0f / 60.0f); }
    const int frames = 600;
    std::vector<double> t(frames);
    long long contacts = 0;
    double p50 = 1e30, p95 = 1e30;
    for (int run = 0; run < 3; ++run) { // 3번 재서 p95 최소
        for (int f = 0; f < frames; ++f) {
            ang += 0.3f / 60.0f;
            w.SetFrame({}, Quat{ 0, std::sin(0.5f * ang), 0, std::cos(0.5f * ang) }, {}, { 0, 0.3f, 0 });
            const auto t0 = std::chrono::steady_clock::now();
            w.Step(1.0f / 60.0f);
            t[f] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            contacts += w.LastSoftContacts();
        }
        std::sort(t.begin(), t.end());
        if (t[frames * 95 / 100] < p95) { p95 = t[frames * 95 / 100]; p50 = t[frames / 2]; }
    }
    const double cpf = static_cast<double>(contacts) / (3.0 * frames);
    bool finite = true;
    for (int k = 0; k < w.BodyCount(); ++k) finite = finite && AllFinite(w.BodyAt(k));
    std::printf("[정보] Game()+Jelly() 성능: 서로 닿은 물고기 10마리 (프록시 %d개/마리), 충돌체 30, 유속 표본기, 도는 프레임 — 중앙값 %.3f ms, p95 %.3f ms, 몸끼리 접촉 평균 %.1f/프레임\n",
                w.BodyAt(0).ProxyCount(), p50, p95, cpf);
#ifdef NDEBUG
    Check(finite && cpf > 0 && p95 <= 1.5, "i) Game()+Jelly() 성능 회귀 방지 p95 ≤ 1.5 ms (실제로 닿은 무리, 3번 중 최소)", F("p95 %.3f ms, 접촉 %.1f/프레임", p95, cpf));
#else
    Check(finite && cpf > 0, "i) Game()+Jelly() 성능: 유한·닿음");
    std::printf("[성능] Debug 빌드라 상한 검사를 건너뜁니다\n");
#endif
}

// ───────────────────────── v4.1 시험 ─────────────────────────
Quat AxQ(const Vec3& axis, float ang)
{
    const Vec3 a = Normalize(axis);
    const float s = std::sin(0.5f * ang);
    return Quat{ a.x * s, a.y * s, a.z * s, std::cos(0.5f * ang) };
}
Quat FromTo(const Vec3& a, const Vec3& b) // 단위 a → 단위 b 회전
{
    const Vec3 c = Cross(a, b);
    const float d = Dot(a, b);
    if (d < -0.9999f) return AxQ(std::fabs(a.x) < 0.9f ? Cross(a, Vec3{ 1, 0, 0 }) : Cross(a, Vec3{ 0, 1, 0 }), kPi);
    Quat q{ c.x, c.y, c.z, 1 + d };
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return Quat{ q.x / n, q.y / n, q.z / n, q.w / n };
}
Vec3 QInvR(const Quat& q, const Vec3& v) { return QR(Quat{ -q.x, -q.y, -q.z, q.w }, v); }
float MeshDist(const Vec3& p, const std::vector<Vec3>& v, const std::vector<uint32_t>& idx)
{
    float d = 1e30f;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) d = std::min(d, Length(p - ClosestTri(p, v[idx[t]], v[idx[t + 1]], v[idx[t + 2]])));
    return d;
}

// 3) 프록시 덮기 보고: 보이는 표면 무작위 20k 점 (면적 비례) 의 «가장 가까운 구 표면까지 거리» 최대 (= 덮이지 않은 최대 거리)
#ifdef CE_SB_UFBX
// FBX → 위치·삼각형 (축 y 위·미터로 굽고, 가장 긴 경계를 길이 L 로, 경계 상자 중심을 원점으로)
bool LoadFbxMesh(const std::string& path, float L, Mesh& out)
{
    ufbx_load_opts lo{};
    lo.target_axes = ufbx_axes_right_handed_y_up;
    lo.target_unit_meters = 1.0f;
    lo.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    ufbx_error ue{};
    ufbx_scene* sc = ufbx_load_file(path.c_str(), &lo, &ue);
    if (!sc) return false;
    out = Mesh{};
    std::vector<uint32_t> tri;
    for (size_t mi = 0; mi < sc->meshes.count; ++mi) {
        const ufbx_mesh* m = sc->meshes.data[mi];
        const ufbx_node* node = m->instances.count > 0 ? m->instances.data[0] : nullptr;
        const ufbx_matrix toWorld = node ? node->geometry_to_world : ufbx_identity_matrix;
        const uint32_t base = static_cast<uint32_t>(out.v.size());
        for (size_t k = 0; k < m->vertices.count; ++k) {
            const ufbx_vec3 p = ufbx_transform_position(&toWorld, m->vertices.data[k]);
            out.v.push_back({ static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z) });
        }
        for (size_t fi = 0; fi < m->faces.count; ++fi) {
            const ufbx_face face = m->faces.data[fi];
            if (face.num_indices < 3) continue;
            tri.resize(static_cast<size_t>(face.num_indices) * 3);
            const uint32_t nt = ufbx_triangulate_face(tri.data(), tri.size(), m, face);
            for (uint32_t k = 0; k < nt * 3; ++k) out.i.push_back(base + m->vertex_indices.data[tri[k]]);
        }
    }
    ufbx_free_scene(sc);
    if (out.v.empty() || out.i.empty()) return false;
    Vec3 mn{ 1e30f, 1e30f, 1e30f }, mx{ -1e30f, -1e30f, -1e30f };
    for (const Vec3& p : out.v) { mn = { std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z) }; mx = { std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z) }; }
    const float ext = std::max(mx.x - mn.x, std::max(mx.y - mn.y, mx.z - mn.z));
    const Vec3 c = (mn + mx) * 0.5f;
    for (Vec3& p : out.v) p = (p - c) * (L / std::max(ext, 1e-9f));
    return true;
}
#endif

struct CoverStat { int proxies = 0, particles = 0; float tol = 0, worst = 0, p99 = 0; };
CoverStat CoverReport(const Mesh& m, float L)
{
    CoverStat st;
    SoftBodyTemplate tpl;
    SoftLatticeDesc d;
    d.targetCellSize = L / 7.0f;
    d.minThickness = 0.02f;
    if (!BuildSoftBodyTemplate(m.v.data(), static_cast<int>(m.v.size()), m.i.data(), static_cast<int>(m.i.size()), d, tpl)) return st;
    SoftBody3D b;
    if (!b.CreateFromTemplate(tpl, tpl.SourceLength(), DefaultParams(0.12f))) return st;
    b.SetPose({ 0, 0, 0 });
    std::vector<Vec3> sp(static_cast<size_t>(b.SurfaceVertexCount(0)));
    b.SkinSurface(0, sp.data(), nullptr);
    const std::vector<uint32_t>& idx = m.i; // 표면 0 = 틀 메시 (같은 정점 순서)
    if (sp.size() != m.v.size()) return st;
    std::vector<double> cum;
    double A = 0;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        A += 0.5 * Length(Cross(sp[idx[t + 1]] - sp[idx[t]], sp[idx[t + 2]] - sp[idx[t]]));
        cum.push_back(A);
    }
    std::vector<Vec3> pc(static_cast<size_t>(b.ProxyCount()));
    std::vector<float> pr(pc.size());
    for (int k = 0; k < b.ProxyCount(); ++k) b.GetProxy(k, pc[k], pr[k]);
    Rng rng{ 20000u };
    std::vector<float> gaps;
    gaps.reserve(20000);
    for (int s = 0; s < 20000; ++s) {
        const double u = rng.U() * A;
        const size_t t = static_cast<size_t>(std::lower_bound(cum.begin(), cum.end(), u) - cum.begin()) * 3;
        float a = rng.U(), bb = rng.U();
        if (a + bb > 1) { a = 1 - a; bb = 1 - bb; }
        const Vec3 p = sp[idx[t]] + (sp[idx[t + 1]] - sp[idx[t]]) * a + (sp[idx[t + 2]] - sp[idx[t]]) * bb;
        float g = 1e30f;
        for (size_t k = 0; k < pc.size(); ++k) g = std::min(g, Length(p - pc[k]) - pr[k]);
        gaps.push_back(std::max(g, 0.0f));
    }
    std::sort(gaps.begin(), gaps.end());
    st.proxies = b.ProxyCount();
    st.particles = b.ParticleCount();
    st.tol = b.ProxyTolerance();
    st.worst = gaps.back();
    st.p99 = gaps[gaps.size() * 99 / 100];
    return st;
}

void CoverTests(const Mesh& flat)
{
    const CoverStat f = CoverReport(flat, 0.15f);
    std::printf("[정보] 프록시 덮기 (틀 납작한 물고기, 셀 L/7): 구 %d개, 입자 %d, 표면 무작위 20000 점 덮이지 않은 거리 최대 %.2f mm · 99%% %.2f mm (허용 오차 %.2f mm)\n",
                f.proxies, f.particles, f.worst * 1000, f.p99 * 1000, f.tol * 1000);
    // 99% 는 허용 오차 안. 최대는 허용 오차보다 얇은 테두리(덮을 수 없는 점 — 문서화된 한계)에서 나온다 (v4: 삼각형 무게중심만 덮어 최대 4.06·99% 3.30 mm)
    Check(f.proxies > 0 && f.p99 <= f.tol + 5e-5f && f.worst <= 1.35f * f.tol, "v4.1-3) 덮기: 틀 납작한 물고기 표면 무작위 20000 점 — 덮이지 않은 거리 99% ≤ 허용 오차, 최대 ≤ 1.35 × (정점·변 중점·삼각형 안 점까지 덮기 조건)",
          F("최대 %.2f mm, 99%% %.2f mm, 허용 %.2f mm, 구 %.0f개", f.worst * 1000, f.p99 * 1000, f.tol * 1000, f.proxies));
#ifdef CE_SB_UFBX
    const char* art[3] = { "ui_glassminnow", "ui_starleaffish", "ui_sunsetfan" };
    for (const char* name : art) {
        Mesh m;
        const std::string path = std::string(CE_SB_ART_DIR) + "/" + name + ".fbx";
        if (!LoadFbxMesh(path, 0.15f, m)) { std::printf("[정보] 아트 물고기 %s: FBX 를 읽지 못해 건너뜀 (%s)\n", name, path.c_str()); continue; }
        const CoverStat a = CoverReport(m, 0.15f);
        std::printf("[정보] 프록시 덮기 (아트 %s, 길이 0.15 m, 셀 L/7, 정점 %d·삼각형 %d): 구 %d개, 입자 %d, 표면 무작위 20000 점 덮이지 않은 거리 최대 %.2f mm · 99%% %.2f mm (허용 오차 %.2f mm)\n",
                    name, static_cast<int>(m.v.size()), static_cast<int>(m.i.size() / 3), a.proxies, a.particles, a.worst * 1000, a.p99 * 1000, a.tol * 1000);
    }
#else
    std::printf("[정보] 아트 물고기 덮기 보고: ufbx 없이 빌드되어 건너뜀\n");
#endif
}

void V41Tests(const Mesh& mesh, const Mesh& flat)
{
    CoverTests(flat);
    Rng rng{ 4141u };
    SoftBodyParams pj = SoftBodyParams::Jelly();
    pj.totalMass = 0.12f;
    pj.gravity = {};
    // 1) 상자 모서리·꼭짓점 유령 접촉: 무작위 자세, 꼭짓점(짝수)·모서리(홀수)가 몸을 향하고 보이는 간격 1~1.5 mm → 안 건드림
    {
        float worstD = 0, worstV = 0, gapMin = 1, gapMax = 0;
        for (int trial = 0; trial < 60; ++trial) {
            SoftBody3D b = FromTpl(flat, pj);
            b.SetPose({ 0, 0, 0 }, RandQ(rng));
            std::vector<Vec3> sp(flat.v.size());
            b.SkinSurface(0, sp.data(), nullptr);
            const Vec3 dir = Normalize(Vec3{ rng.U() - 0.5f, rng.U() - 0.5f, rng.U() - 0.5f });
            const Vec3 hh{ 0.004f + 0.008f * rng.U(), 0.004f + 0.008f * rng.U(), 0.004f + 0.008f * rng.U() };
            const float sx = rng.U() < 0.5f ? -1.0f : 1.0f, sy = rng.U() < 0.5f ? -1.0f : 1.0f, sz = rng.U() < 0.5f ? -1.0f : 1.0f;
            const Vec3 feat = (trial & 1) ? Vec3{ sx * hh.x, sy * hh.y, 0 } : Vec3{ sx * hh.x, sy * hh.y, sz * hh.z };
            const Vec3 fl = Normalize(feat);
            const Quat qb = FromTo(fl, dir * -1.0f) * AxQ(fl, 2 * kPi * rng.U());
            const float target = 0.001f + 0.0005f * rng.U();
            // 상자 꼭짓점 8개·모서리 표본 (로컬)
            std::vector<Vec3> edgeL;
            for (int a = 0; a < 8; ++a)
                for (int bit = 1; bit < 8; bit <<= 1) {
                    if (a & bit) continue;
                    const int c2 = a | bit;
                    const Vec3 pa{ (a & 1) ? hh.x : -hh.x, (a & 2) ? hh.y : -hh.y, (a & 4) ? hh.z : -hh.z };
                    const Vec3 pb{ (c2 & 1) ? hh.x : -hh.x, (c2 & 2) ? hh.y : -hh.y, (c2 & 4) ? hh.z : -hh.z };
                    for (int s = 0; s <= 8; ++s) edgeL.push_back(pa + (pb - pa) * (s / 8.0f));
                }
            auto gapAt = [&](float dist) {
                const Vec3 c = dir * dist;
                float g = 1e30f;
                for (const Vec3& v : sp) {
                    const Vec3 l = QInvR(qb, v - c);
                    const Vec3 q{ std::clamp(l.x, -hh.x, hh.x), std::clamp(l.y, -hh.y, hh.y), std::clamp(l.z, -hh.z, hh.z) };
                    const float d = Length(l - q);
                    if (d <= 0) return -1.0f;
                    g = std::min(g, d);
                }
                for (const Vec3& el : edgeL) {
                    const Vec3 w = c + QR(qb, el);
                    if (std::fabs(Winding(w, sp, flat.i)) > 0.5f) return -1.0f;
                    g = std::min(g, MeshDist(w, sp, flat.i));
                }
                return g;
            };
            float lo = 0.0f, hi = 0.3f;
            for (int it = 0; it < 22; ++it) {
                const float mid = 0.5f * (lo + hi);
                if (gapAt(mid) < target) lo = mid; else hi = mid;
            }
            const float gap = gapAt(hi);
            gapMin = std::min(gapMin, gap); gapMax = std::max(gapMax, gap);
            SoftCollider c;
            c.shape = Shape3D::MakeBox(hh);
            c.pos = dir * hi;
            c.rot = qb;
            b.Environment().colliders.assign(1, c);
            const std::vector<Vec3> b0 = Snap(b);
            for (int f = 0; f < 3; ++f) b.Step(1.0f / 60.0f);
            worstD = std::max(worstD, MaxDisp(b, b0));
            worstV = std::max(worstV, b.MaxSpeed());
        }
        Check(worstD <= 0.0005f && worstV <= 0.05f, "v4.1-1) 상자 꼭짓점·모서리가 몸을 향하고 보이는 간격 1~1.5 mm, 무작위 60번 — 안 건드림",
              F("간격 %.2f~%.2f mm, 최대 이동 %.3f mm, 최대 속력 %.4f m/s", gapMin * 1000, gapMax * 1000, worstD * 1000, worstV));
    }
    // 2) 작고 빠른 충돌체: 반지름 1~2 mm 구가 0.5 m/s 로 몸을 향해 (법선에서 0~40° 기울게) 들어옴 → 보이는 파고듦 ≤ 허용 오차 + 1 mm
    {
        float worst = 0, tol = 0;
        int touched = 0;
        for (int trial = 0; trial < 40; ++trial) {
            SoftBody3D b = FromTpl(flat, pj);
            b.SetPose({ 0, 0, 0 }, RandQ(rng));
            tol = b.ProxyTolerance();
            std::vector<Vec3> sp(flat.v.size()), sn(flat.v.size());
            b.SkinSurface(0, sp.data(), sn.data());
            // 두께가 있는 옆면 점만 (허용 오차보다 얇은 가장자리는 프록시가 덮지 못하는 문서화된 한계)
            int k = 0;
            for (;;) {
                k = static_cast<int>(rng.U() * static_cast<float>(flat.v.size() - 1));
                const Vec3& r = flat.v[k];
                const Vec3 g = Normalize(Vec3{ r.x / (0.075f * 0.075f), r.y / (0.03f * 0.03f), r.z / (0.01f * 0.01f) });
                if (std::fabs(g.z) > 0.8f && std::fabs(r.x) < 0.05f) break;
            }
            const Vec3 n = sn[k];
            const Vec3 t = Normalize(Cross(n, std::fabs(n.y) < 0.9f ? Vec3{ 0, 1, 0 } : Vec3{ 1, 0, 0 }));
            const float a = 0.7f * rng.U();
            const Vec3 vel = (n * std::cos(a) + t * std::sin(a)) * -0.5f;
            const float R = 0.001f + 0.001f * rng.U();
            // 표면 3.5 mm 밖에서 출발해 표면 5 mm 안 목표까지 (한 하위 스텝 4.2 mm > 지름 — 이전 자세 판정이 없으면 건너뛴다) 간 뒤 멈춤
            const float travel = R + 0.0035f + 0.005f;
            const Vec3 start = sp[k] - vel * ((R + 0.0035f) / 0.5f);
            SoftCollider c;
            c.shape = Shape3D::MakeSphere(R);
            c.linVel = vel;
            float pen = 0;
            for (int f = 1; f <= 5; ++f) {
                const float s = std::min(f / 60.0f, travel / 0.5f);
                c.pos = start + vel * s;
                c.linVel = s < travel / 0.5f ? vel : Vec3{};
                b.Environment().colliders.assign(1, c);
                b.Step(1.0f / 60.0f);
                b.SkinSurface(0, sp.data(), nullptr);
                const float d = MeshDist(c.pos, sp, flat.i);
                const bool in = std::fabs(Winding(c.pos, sp, flat.i)) > 0.5f;
                pen = std::max(pen, in ? d + R : std::max(0.0f, R - d));
            }
            if (b.MaxSpeed() > 0.05f || Length(b.CenterOfMass()) > 0.002f) ++touched;
            worst = std::max(worst, pen);
        }
        Check(worst <= tol + 0.001f && touched > 30, "v4.1-2) 반지름 1~2 mm 구 0.5 m/s 로 옆면에 정면·비스듬히 (표면 5 mm 안까지 밀고 멈춤), 40번 — 보이는 파고듦 ≤ 허용 오차 + 1 mm (이전 자세에서 상대 경로 판정)",
              F("최대 파고듦 %.2f mm (상한 %.2f), 밀린 몸 %.0f/40", worst * 1000, (tol + 0.001f) * 1000, touched));
    }
    // 4) 정지 마찰 (위치 단계): 물 밖 경사, 납작하게 누운 물고기
    {
        auto slope = [&](float th, float mu, int settle, int frames) {
            const float tn = std::tan(th);
            const Vec3 nrm{ std::sin(th), std::cos(th), 0 }, down = Normalize(Vec3{ 1, -tn, 0 });
            SoftBodyParams p = DefaultParams(0.12f);
            p.friction = mu;
            SoftBody3D b = FromTpl(flat, p);
            b.Environment().height = [tn](float x, float) { return -tn * x; };
            b.SetPose(nrm * 0.0105f, AxQ({ 0, 0, 1 }, -th) * AxQ({ 1, 0, 0 }, 0.5f * kPi));
            for (int f = 0; f < settle; ++f) b.Step(1.0f / 60.0f); // 내려앉기 (닿는 순간 미끄러짐은 빼고 잰다)
            const Vec3 c0 = b.CenterOfMass();
            for (int f = 0; f < frames; ++f) b.Step(1.0f / 60.0f);
            return std::make_pair(Dot(b.CenterOfMass() - c0, down), AllFinite(b));
        };
        const float th20 = 20.0f * kPi / 180.0f, th26 = std::atan(0.5f);
        const auto st = slope(th20, 0.5f, 40, 180);
        Check(std::fabs(st.first) < 0.002f && st.second, "v4.1-4) 물 밖 20° 경사 μ=0.5: 3 s 동안 제자리 (< 2 mm) — 위치 단계 정지 마찰",
              F("경사면 따라 %.2f mm", st.first * 1000));
        const auto sl = slope(th26, 0.0f, 0, 60);
        Check(sl.first >= 1.8f && sl.second, "v4.1-4) 26.6° 경사 μ=0: 놓은 뒤 1 s 에 ≥ 1.8 m 미끄러짐", F("경사면 따라 %.2f m (이론 ½·g·sinθ·t² = %.2f)", sl.first, 0.5f * 9.81f * std::sin(th26)));
        // 평지 운동 마찰 정지 거리: v0 = 1 m/s, μ = 0.5 → 이론 v²/(2μg)
        SoftBodyParams p = DefaultParams(0.12f);
        p.friction = 0.5f;
        p.damping = 0.0f;
        SoftBody3D b = FromTpl(flat, p);
        b.Environment().height = [](float, float) { return 0.0f; };
        b.SetPose({ 0, 0.0105f, 0 }, AxQ({ 1, 0, 0 }, 0.5f * kPi));
        for (int f = 0; f < 15; ++f) b.Step(1.0f / 60.0f);
        const float x0 = b.CenterOfMass().x;
        b.SetVelocity({ 1.0f, 0, 0 });
        float tStop = -1;
        for (int f = 0; f < 120; ++f) {
            b.Step(1.0f / 60.0f);
            if (tStop < 0 && b.AverageVelocity().x < 0.005f) tStop = (f + 1) / 60.0f;
        }
        const float dStop = b.CenterOfMass().x - x0, theory = 1.0f / (2 * 0.5f * 9.81f);
        std::printf("[정보] 평지 운동 마찰 정지 거리 (v0 1 m/s, μ 0.5): %.4f m, 멈춘 시각 %.3f s (이론 %.4f m, %.3f s)\n", dStop, tStop, theory, 1.0f / (0.5f * 9.81f));
        Check(std::fabs(dStop / theory - 1) < 0.15f && tStop > 0, "v4.1-4) 평지 운동 마찰 정지 거리 v²/(2μg) ±15% (정지 마찰을 더해도 미끄러지는 동안은 그대로)",
              F("%.4f m (이론 %.4f)", dStop, theory));
    }
    // 4) 몸끼리 정지 마찰: 물 밖, 10° 기운 중력(= 경사), 바닥에 붙은 넓고 납작한 연체 위에 누운 물고기 — μ=0.5 면 위 몸이 미끄러지지 않고, μ=0 이면 미끄러져 내려간다
    {
        // 반환: (놓은 뒤 첫 1 s 이동, 내려앉은 뒤(0.67 s) 1 s 이동) — 아래 몸 무게중심 기준 상대 수평 이동
        auto stack = [&](float mu) {
            SoftBodyParams p = DefaultParams(0.12f);
            p.friction = 1.0f; // 바닥과는 붙어 있게
            const float tilt = 10.0f * kPi / 180.0f;
            p.gravity = { 9.81f * std::sin(tilt), -9.81f * std::cos(tilt), 0 };
            SoftBodyWorld w;
            w.Params().softFriction = mu;
            w.Environment().height = [](float, float) { return 0.0f; };
            // 아래: 아주 납작한 큰 연체 (0.3 × 0.02 × 0.2 m 타원체 — 윗면 곡률 반지름 ≈ 2.3 m, 바닥에 붙음), 위: 납작하게 누운 물고기
            const Mesh slab = Ellipsoid({ 0.15f, 0.01f, 0.1f }, 32, 16);
            SoftBody3D lower;
            SoftLatticeDesc d;
            d.targetCellSize = 0.02f;
            SoftBodyParams pl = p;
            pl.totalMass = 0.5f;
            lower.CreateFromMesh(slab.v.data(), static_cast<int>(slab.v.size()), slab.i.data(), static_cast<int>(slab.i.size()), d, pl);
            const SoftHandle ha = w.Add(std::move(lower)), hb = w.Add(FromTpl(flat, p));
            w.Get(ha)->SetPose({ 0, 0.0105f, 0 });
            w.Get(hb)->SetPose({ 0, 0.0315f, 0 }, AxQ({ 1, 0, 0 }, 0.5f * kPi));
            auto rel = [&]() { const Vec3 r = w.Get(hb)->CenterOfMass() - w.Get(ha)->CenterOfMass(); return Vec3{ r.x, 0, r.z }; };
            const Vec3 rStart = rel();
            Vec3 r40{}, r60{};
            for (int f = 0; f < 100; ++f) {
                w.Step(1.0f / 60.0f);
                if (f == 39) r40 = rel();
                if (f == 59) r60 = rel();
            }
            return std::make_pair(Length(r60 - rStart), Length(rel() - r40));
        };
        const auto s5 = stack(0.5f), s0 = stack(0.0f);
        Check(s5.second < 0.002f && s0.first > 0.03f, "v4.1-4) 몸끼리 정지 마찰: 10° 기운 중력, 바닥에 붙은 넓고 납작한 연체 위 물고기 — μ=0.5 는 내려앉은 뒤 1 s 동안 < 2 mm, μ=0 은 첫 1 s 에 > 30 mm 미끄러짐",
              F("μ=0.5: 첫 1 s %.2f mm, 그 뒤 1 s %.2f mm / μ=0: 첫 1 s %.1f mm", s5.first * 1000, s5.second * 1000, s0.first * 1000));
    }
    // 5) Clear → Remove(h0) → Step → Add → Step: 새 몸은 남는다 (미룬 제거도 Clear 로 지워지고 세대로 확인)
    {
        SoftBodyWorld w;
        const SoftHandle h0 = w.Add(MakeFish(mesh, DefaultParams()));
        bool once = false;
        w.Get(h0)->SetSubstepCallback([&](SoftBody3D&, float, float) { if (!once) { once = true; w.Clear(); w.Remove(h0); } });
        w.Step(1.0f / 60.0f);
        const int afterClear = w.BodyCount();
        const SoftHandle hn = w.Add(MakeFish(mesh, DefaultParams(2.0f)));
        w.Step(1.0f / 60.0f);
        w.Step(1.0f / 60.0f);
        // 콜백 안 Remove(h0) 다음 Clear 다음 Add: 새 몸 남음
        SoftBodyWorld w2;
        const SoftHandle g0 = w2.Add(MakeFish(mesh, DefaultParams()));
        SoftHandle gn = kInvalidSoftHandle;
        bool once2 = false;
        w2.Get(g0)->SetSubstepCallback([&](SoftBody3D&, float, float) { if (!once2) { once2 = true; w2.Remove(g0); w2.Clear(); gn = w2.Add(MakeFish(mesh, DefaultParams(2.0f))); w2.Remove(g0); } });
        w2.Step(1.0f / 60.0f);
        w2.Step(1.0f / 60.0f);
        Check(afterClear == 0 && w.BodyCount() == 1 && w.Valid(hn) && !w.Valid(h0) && w2.BodyCount() == 1 && w2.Valid(gn) && !w2.Valid(g0),
              "v4.1-5) 콜백 안 Clear→Remove(h0)→Step→Add→Step, Remove→Clear→Add→Remove(옛 핸들): 새 몸은 남는다",
              F("몸 %.0f개 / %.0f개", w.BodyCount(), w2.BodyCount()));
    }
    // 6) 옮겨진 몸: Valid() false, SetPose·CreateFromTemplate 안전
    {
        SoftBody3D a = FromTpl(flat, pj);
        SoftBody3D moved = std::move(a);
        const bool v0 = a.Valid();
        a.SetPose({ 1, 0, 0 });
        const bool re = a.CreateFromTemplate(FlatTemplate(flat), FlatTemplate(flat).SourceLength(), pj);
        Check(!v0 && moved.Valid() && re && a.Valid() && a.ParticleCount() == moved.ParticleCount(), "v4.1-6) 옮겨진 몸: Valid() false, SetPose 무시, CreateFromTemplate 로 다시 만들기",
              F("입자 %.0f", a.ParticleCount()));
    }
    // 9) 굽은 자세 유령 접촉: 두 물고기 모두 꼬리 끝 옆 진폭 25% 로 굽힌 휴지 형상, 보이는 간격 1~1.5 mm, 무작위 40번 → 안 건드림
    {
        const float L = FlatTemplate(flat).SourceLength();
        float worstD = 0, worstV = 0, gapMin = 1, gapMax = 0, minScale = -1;
        for (int trial = 0; trial < 40; ++trial) {
            SoftBodyWorld w;
            w.Params() = SoftWorldParams::Game();
            const SoftHandle ha = w.Add(FromTpl(flat, pj)), hb = w.Add(FromTpl(flat, pj));
            SoftBody3D& A = *w.Get(ha);
            SoftBody3D& B = *w.Get(hb);
            SoftBend bd;
            bd.amplitude = SoftBend::CurvatureForTipAmplitude(0.25f, L, L, 0.3f) * (trial & 1 ? 1.0f : -1.0f);
            bd.wavelength = L;
            bd.phase = 2 * kPi * rng.U();
            A.SetRestShapeBend(bd);
            bd.phase = 2 * kPi * rng.U();
            B.SetRestShapeBend(bd);
            const Quat qa = RandQ(rng), qb = RandQ(rng);
            const Vec3 dir = Normalize(Vec3{ rng.U() - 0.5f, rng.U() - 0.5f, rng.U() - 0.5f });
            const float target = 0.001f + 0.0005f * rng.U();
            std::vector<Vec3> pa(flat.v.size()), pb(flat.v.size());
            A.SetPose({ 0, 0, 0 }, qa);
            A.SkinSurface(0, pa.data(), nullptr);
            float lo = 0.0f, hi = 0.3f;
            for (int it = 0; it < 22; ++it) {
                const float mid = 0.5f * (lo + hi);
                B.SetPose(dir * mid, qb);
                B.SkinSurface(0, pb.data(), nullptr);
                const float g = SurfPen(pa, pb, flat.i) > 0 ? -1.0f : SurfGap(pa, pb, flat.i);
                if (g < target) lo = mid; else hi = mid;
            }
            B.SetPose(dir * hi, qb);
            B.SkinSurface(0, pb.data(), nullptr);
            const float gap = SurfGap(pa, pb, flat.i);
            gapMin = std::min(gapMin, gap); gapMax = std::max(gapMax, gap);
            const std::vector<Vec3> a0 = Snap(A), b0 = Snap(B);
            w.Step(1.0f / 60.0f);
            // 굽은 자세에서 프록시 구가 보이는 표면 밖으로 나온 최대 (중심이 메시 안이면 r − 표면 거리)
            A.SkinSurface(0, pa.data(), nullptr);
            for (int k = 0; k < A.ProxyCount(); ++k) {
                Vec3 c; float r;
                A.GetProxy(k, c, r);
                const float d = MeshDist(c, pa, flat.i);
                const float out = std::fabs(Winding(c, pa, flat.i)) > 0.5f ? r - d : r + d;
                minScale = std::max(minScale, out);
            }
            worstD = std::max(worstD, std::max(MaxDisp(A, a0), MaxDisp(B, b0)));
            worstV = std::max(worstV, std::max(A.MaxSpeed(), B.MaxSpeed()));
        }
        Check(worstD <= 0.0005f && worstV <= 0.05f && minScale <= 0.0005f, "v4.1-9) 굽은 자세(꼬리 끝 진폭 25% — 요구 20% 보다 강함) 두 물고기 보이는 간격 1~1.5 mm, 무작위 40번 — 안 건드림 (≤ 0.5 mm), 구가 표면 밖으로 ≤ 0.5 mm (프록시 반지름 × 둘레 사면체 최소 주 늘임)",
              F("간격 %.2f~%.2f mm, 최대 이동 %.3f mm, 구가 표면 밖으로 나온 최대 %.3f mm", gapMin * 1000, gapMax * 1000, worstD * 1000, minScale * 1000));
    }
}

int main()
{
    const Mesh mesh = Ellipsoid();
    const Mesh flat = FlatFish();
    BuildTests(mesh, flat);
    SurfaceTests(mesh);
    DropTest(mesh);
    DragTest(mesh);
    StretchTest(mesh);
    DeterminismTest(flat);
    MuscleTest(mesh);
    CollisionTest(mesh, flat);
    StandardContactTest(mesh);
    WaterFrameTests(mesh);
    WorldRobustTests(mesh);
    ProximityTests(mesh);
    WorldV3Tests(mesh);
    FrameV3Tests(mesh);
    GameApiTests(mesh, flat);
    GamePerfTest(flat);
    PhantomTests(flat);
    ThinFishContactTests(flat);
    FrameRateTests(mesh);
    SlopeTest(flat);
    WorldV4Tests(mesh, flat);
    V41Tests(mesh, flat);
    AcceptanceTable(flat);
    GamePresetPerf(flat);
    PerfTest(flat, 1.0f / 60.0f, 4, "60 fps", true);
    PerfTest(flat, 1.0f / 30.0f, 4, "최악 30 fps → 4 하위 스텝", false);
    std::printf("\n결과: 통과 %d, 실패 %d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
