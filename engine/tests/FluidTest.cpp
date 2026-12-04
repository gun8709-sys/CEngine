#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#include "TestUtil.h"
#include "ce/Fluid.h"
#include "ce/FluidSurface.h"
#include "ce/WaterRipple.h"
#include "ce/WaterVolume.h"

using namespace ce;
using simtest::Check;
using simtest::F;

namespace {

constexpr float kDt = 1.0f / 60.0f;
const Vec3 kTankHalf{ 0.45f, 0.16f, 0.15f };
constexpr float kTankFill = 0.224f;

FluidParams MakeParams(int n)
{
    FluidParams p;
    p.targetParticles = n;
    p.maxSubstepDt = 1.0f / 180.0f; // 60fps 한 프레임 = 3 하위 스텝
    p.solverIterations = 3;
    p.seed = 1;
    return p;
}

Quat RotZ(float rad) { return Quat{ 0, 0, std::sin(rad * 0.5f), std::cos(rad * 0.5f) }; }

FluidPose ShakePose(float t, float amp)
{
    FluidPose p;
    p.pos = { 0.05f * amp * std::sin(2.0f * kPi * 3.0f * t), 0, 0 };
    p.rot = RotZ(25.0f * kDegToRad * amp * std::sin(2.0f * kPi * 2.0f * t));
    return p;
}

Vec3 RotateInv(const Quat& q, const Vec3& v) // 켤레 회전
{
    const Vec3 u{ -q.x, -q.y, -q.z };
    const Vec3 t = Cross(u, v) * 2.0f;
    return v + t * q.w + Cross(u, t);
}

Vec3 ToLocal(const Fluid& f, const Vec3& p) { return RotateInv(f.ContainerPose().rot, p - f.ContainerPose().pos); }

void Run(Fluid& f, float seconds, const FluidPose& pose)
{
    const int frames = static_cast<int>(std::lround(seconds / kDt));
    for (int i = 0; i < frames; ++i) {
        f.SetContainerPose(pose);
        f.Step(kDt);
    }
}

float MeanSpeed(const Fluid& f)
{
    double s = 0;
    for (const Vec3& v : f.Velocities()) s += Length(v);
    return f.Velocities().empty() ? 0.0f : static_cast<float>(s / static_cast<double>(f.Velocities().size()));
}

// 컨테이너 로컬 y 를 바닥 기준 높이로 바꾼 값의 퍼센타일
float HeightPercentile(const Fluid& f, float pct)
{
    std::vector<float> h;
    for (const Vec3& p : f.Positions()) h.push_back(ToLocal(f, p).y + f.ContainerHalf().y);
    if (h.empty()) return 0;
    std::sort(h.begin(), h.end());
    return h[std::min(h.size() - 1, static_cast<size_t>(pct * static_cast<float>(h.size())))];
}

void InitTank(Fluid& f, int n)
{
    f.Init(MakeParams(n), kTankHalf, kTankFill);
    f.SetContainerPose(FluidPose{});
}

void TestVolumeAndSettle()
{
    Fluid f;
    InitTank(f, 4000);
    const float vol0 = f.WaterVolume();
    const float spacing = f.ParticleSpacing();
    std::printf("[정보] 입자 %u개, 간격 %.4f m, 입자 부피 %.3e m^3\n", f.ParticleCount(), static_cast<double>(spacing), static_cast<double>(f.ParticleVolume()));
    const int frames = 60 * 60;
    uint32_t maxOut = 0;
    float maxSpeedSeen = 0;
    double stepMs = 0;
    for (int i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) * kDt;
        const float amp = t < 59.0f ? 1.0f : std::max(0.0f, 60.0f - t); // 마지막 1초는 진폭을 줄여 멈춘다
        f.SetContainerPose(ShakePose(t, amp));
        f.Step(kDt);
        stepMs += f.LastStepMs();
        if ((i % 30) == 0) {
            maxOut = std::max(maxOut, f.CountOutside(0.0f));
            for (const Vec3& v : f.Velocities()) maxSpeedSeen = std::max(maxSpeedSeen, Length(v));
        }
    }
    maxOut = std::max(maxOut, f.CountOutside(0.0f));
    std::printf("[정보] 흔들기 60초 평균 Step %.2f ms, 최대 입자 속도 %.2f m/s\n", stepMs / frames, static_cast<double>(maxSpeedSeen));
    Check(f.CountOutside(0.0f) == 0 && maxOut == 0, "부피 보존: 60초 흔든 뒤 컨테이너 밖 입자 0", F("최대 %.0f개", maxOut));
    // WaterVolume() 은 입자 수 × 입자 부피라 입자 수가 안 변하면 항상 0% 다 (동어반복) — 입자 수 불변만 확인하고, 실제 부피 척도는 아래 안착 수면 높이로 본다
    Check(f.WaterVolume() == vol0, "부피 보존: 입자 수 불변 (WaterVolume 은 입자 수에서 나오므로 보존량 확인용)", F("변화 %.4f%%", static_cast<double>(std::fabs(f.WaterVolume() - vol0) / vol0) * 100.0));
    Check(f.AvgDensityRatio() > 0.8f && f.AvgDensityRatio() < 1.3f, "부피 보존: 평균 밀도비 0.8~1.3", F("%.3f", static_cast<double>(f.AvgDensityRatio())));

    // 안착: 흔들기를 멈추고 3초
    Run(f, 3.0f, FluidPose{});
    const float ms = MeanSpeed(f);
    Check(ms < 0.05f, "안착: 3초 뒤 평균 속도 < 0.05 m/s", F("%.4f m/s", static_cast<double>(ms)));
    std::printf("[정보] 안착 높이 중앙값 %.4f, 95퍼센타일 %.4f, 최대 %.4f m\n", static_cast<double>(HeightPercentile(f, 0.5f)),
                static_cast<double>(HeightPercentile(f, 0.95f)), static_cast<double>(HeightPercentile(f, 1.0f)));
    const float top = HeightPercentile(f, 0.95f) + 0.5f * spacing; // 입자 윗면 높이 (중심 + 반경)
    // 독립 척도: 정수 상태 수면 높이 = 95퍼센타일 + 반경. 사양 부피 ±5% (수조 단면이 일정하므로 부피 오차 = 수위 오차)
    Check(std::fabs(top - kTankFill) <= 0.05f * kTankFill, "안착(부피 보존 독립 척도): 수면 높이(95퍼센타일+반경)가 채운 높이의 ±5%",
          F("%.4f m (기준 %.3f)", static_cast<double>(top), static_cast<double>(kTankFill)));
    Check(f.CountOutside(0.0f) == 0, "안착: 컨테이너 밖 입자 0");
}

void TestFlip()
{
    Fluid f;
    InitTank(f, 4000);
    Run(f, 1.0f, FluidPose{});
    for (int i = 1; i <= 60; ++i) { // 1초에 180도
        FluidPose p;
        p.rot = RotZ(kPi * static_cast<float>(i) / 60.0f);
        f.SetContainerPose(p);
        f.Step(kDt);
    }
    FluidPose end;
    end.rot = RotZ(kPi);
    Run(f, 3.0f, end);
    double ly = 0, wy = 0;
    for (const Vec3& p : f.Positions()) { ly += ToLocal(f, p).y; wy += p.y - f.ContainerPose().pos.y; }
    const double n = static_cast<double>(f.ParticleCount());
    ly /= n; wy /= n;
    Check(f.CountOutside(0.0f) == 0, "뒤집기: 180도 뒤 컨테이너 밖 입자 0");
    Check(ly > 0.0 && wy < 0.0, "뒤집기: 물이 컨테이너 윗쪽 벽(로컬 +y) 쪽에 모임", F("로컬 평균 y %.3f, 세계 평균 y %.3f", ly, wy));
}

bool SameBits(const Fluid& a, const Fluid& b)
{
    if (a.ParticleCount() != b.ParticleCount()) return false;
    return std::memcmp(a.Positions().data(), b.Positions().data(), a.Positions().size() * sizeof(Vec3)) == 0 &&
           std::memcmp(a.Velocities().data(), b.Velocities().data(), a.Velocities().size() * sizeof(Vec3)) == 0;
}

void TestDeterminism()
{
    Fluid a, b;
    InitTank(a, 4000);
    InitTank(b, 4000);
    for (int i = 0; i < 120; ++i) {
        const FluidPose p = ShakePose(static_cast<float>(i) * kDt, 1.0f);
        a.SetContainerPose(p); b.SetContainerPose(p);
        a.Step(kDt); b.Step(kDt);
    }
    Check(SameBits(a, b), "결정론(같은 스레드 수에서의 재현만 검증 — Jobs 에 스레드 수 손잡이가 없어 스레드 수 무관은 확인하지 않음): 같은 seed·입력으로 120프레임 후 모든 입자 위치·속도가 비트 단위로 같다");
}

float BoxDepth(const Vec3& p, const Vec3& c, const Vec3& h) // 안쪽이면 양수 깊이
{
    const float dx = h.x - std::fabs(p.x - c.x), dy = h.y - std::fabs(p.y - c.y), dz = h.z - std::fabs(p.z - c.z);
    return std::min({ dx, dy, dz });
}

void TestStaticBox()
{
    const Vec3 c{ 0, -0.09f, 0 }, h{ 0.08f, 0.07f, 0.1f };
    for (int order = 0; order < 2; ++order) {
        Fluid f;
        Fluid::StaticBox b{ c, h, Quat{} };
        if (order == 0) { f.AddStaticBox(b); f.Init(MakeParams(4000), kTankHalf, kTankFill); }
        else { f.Init(MakeParams(4000), kTankHalf, kTankFill); f.AddStaticBox(b); }
        f.SetContainerPose(FluidPose{});
        const uint32_t n0 = f.ParticleCount();
        int deep = 0, deepMax = 0;
        const float r = 0.5f * f.ParticleSpacing();
        for (int i = 0; i < 240; ++i) {
            f.SetContainerPose(ShakePose(static_cast<float>(i) * kDt, 0.6f));
            f.Step(kDt);
            deep = 0;
            for (const Vec3& p : f.Positions())
                if (BoxDepth(ToLocal(f, p), c, h) > r + 1e-4f) ++deep;
            deepMax = std::max(deepMax, deep);
        }
        Check(deepMax == 0 && f.CountOutside(0.0f) == 0, order == 0 ? "정적 상자(Init 전 추가): 물이 상자 안으로 들어가지 않음" : "정적 상자(Init 후 추가): 물이 상자 안으로 들어가지 않음",
              F("입자 %.0f개, 최대 침투 입자 %.0f", n0, deepMax));
    }
}

void TestStaticMesh()
{
    // 경사진 칸막이 (x = 0.1 y): 삼각형 두 장
    const std::vector<Vec3> v = { { -0.017f, -0.17f, -0.16f }, { 0.017f, 0.17f, -0.16f }, { 0.017f, 0.17f, 0.16f }, { -0.017f, -0.17f, 0.16f } };
    const std::vector<uint32_t> idx = { 0, 1, 2, 0, 2, 3 };
    Fluid f;
    f.SetStaticMesh(v, idx);
    f.Init(MakeParams(4000), kTankHalf, kTankFill);
    f.SetContainerPose(FluidPose{});
    auto side = [](const Vec3& p) { return p.x - 0.1f * p.y; };
    std::vector<int> sgn;
    for (const Vec3& p : f.Positions()) sgn.push_back(side(p) < 0 ? -1 : 1);
    int leaked = 0;
    for (int i = 0; i < 300; ++i) {
        f.SetContainerPose(ShakePose(static_cast<float>(i) * kDt, 1.0f));
        f.Step(kDt);
    }
    f.SetContainerPose(FluidPose{});
    for (int i = 0; i < 60; ++i) f.Step(kDt);
    for (size_t i = 0; i < f.Positions().size(); ++i) {
        const Vec3 l = ToLocal(f, f.Positions()[i]);
        if ((side(l) < 0 ? -1 : 1) != sgn[i]) ++leaked;
    }
    Check(leaked == 0 && f.CountOutside(0.0f) == 0, "정적 메시: 경사 칸막이(삼각형 2장)를 넘어 새는 입자 0", F("입자 %.0f개 중 샌 입자 %.0f", f.ParticleCount(), leaked));
}

void TestExternalForce()
{
    Fluid f;
    InitTank(f, 4000);
    auto com = [&]() { double x = 0; for (const Vec3& p : f.Positions()) x += p.x; return static_cast<float>(x / f.ParticleCount()); };
    const float x0 = com();
    f.SetExternalForce([](const Vec3&, float) { return Vec3{ 3.0f, 0, 0 }; });
    Run(f, 0.5f, FluidPose{});
    double vx = 0;
    for (const Vec3& v : f.Velocities()) vx += v.x;
    vx /= f.ParticleCount();
    const float x1 = com();
    Check(vx > 0.0 && x1 > x0, "외력: +X 가속하면 평균 속도 x > 0 이고 질량 중심이 +X 로 이동", F("평균 vx %.3f m/s, 중심 x %.4f → %.4f", vx, static_cast<double>(x0), static_cast<double>(x1)));
}

FluidBodyInput BoxBody(const Vec3& pos, float half)
{
    FluidBodyInput in;
    in.pos = pos;
    in.shapes.push_back(Shape3D::MakeBox({ half, half, half }));
    return in;
}

void TestBody()
{
    {
        Fluid f;
        InitTank(f, 4000);
        const int id = f.AddBody();
        const FluidBodyInput in = BoxBody({ 0, 0.0f, 0 }, 0.05f);
        for (int i = 0; i < 240; ++i) { f.SetBody(id, in); f.SetContainerPose(FluidPose{}); f.Step(kDt); }
        const FluidBodyOutput& o = f.GetBodyOutput(id);
        const float expect = 1000.0f * 9.81f * 0.001f;
        Check(o.submergedFraction > 0.85f, "강체 출력: 물속 상자의 잠긴 비율 ≈ 1", F("%.3f", static_cast<double>(o.submergedFraction)));
        Check(std::fabs(o.force.y - expect) <= 0.25f * expect, "강체 출력: 부력 force.y ≈ ρ·g·V (±25%)",
              F("%.2f N (기대 %.2f N), 힘 x %.2f z %.2f", static_cast<double>(o.force.y), static_cast<double>(expect), static_cast<double>(o.force.x), static_cast<double>(o.force.z)));
        Check(f.CountOutside(0.0f) == 0, "강체 출력: 몸을 둔 채로도 컨테이너 밖 입자 0");
        f.RemoveBody(id);
    }
    {
        Fluid f;
        InitTank(f, 4000);
        const int id = f.AddBody();
        const FluidBodyInput in = BoxBody({ 0, 0.19f, 0 }, 0.05f);
        for (int i = 0; i < 90; ++i) { f.SetBody(id, in); f.SetContainerPose(FluidPose{}); f.Step(kDt); }
        const FluidBodyOutput& o = f.GetBodyOutput(id);
        Check(o.submergedFraction < 0.05f && std::fabs(o.force.y) < 0.5f, "강체 출력: 수면 위의 몸은 힘 ≈ 0", F("잠긴 비율 %.3f, force.y %.3f N", static_cast<double>(o.submergedFraction), static_cast<double>(o.force.y)));
    }
}

void TestQuery()
{
    Fluid f;
    InitTank(f, 4000);
    Run(f, 1.5f, FluidPose{});
    const Vec3 inW{ 0, -0.1f, 0 }, air{ 0, 0.13f, 0 };
    const float d = f.Density(inW);
    const Vec3 v = f.Velocity(inW);
    const float top = f.SurfaceHeightAlong({ 0, 0, 0 }, { 0, 1, 0 });
    Check(f.InWater(inW) && !f.InWater(air), "질의: 물속 점 InWater true, 공기 중 점 false", F("밀도비 %.3f / %.3f", static_cast<double>(d), static_cast<double>(f.Density(air))));
    Check(d > 0.8f && d < 1.3f && Length(v) < 0.3f, "질의: 물속 밀도비 0.8~1.3, 속도 합리적", F("밀도비 %.3f, 속도 %.3f m/s", static_cast<double>(d), static_cast<double>(Length(v))));
    Check(top > 0.0f && top < 0.1f, "질의: SurfaceHeightAlong 이 수면 근처", F("%.4f m (수면 약 0.064)", static_cast<double>(top)));
    Check(f.CountOutside(0.0f) == 0 && f.CountOutside(-0.5f * f.ParticleSpacing()) <= f.ParticleCount(), "질의: CountOutside 일관");
}

void TestPerf()
{
    const int counts[3] = { 3000, 4500, 6000 };
    float ms4500 = 0;
    for (int c : counts) {
        Fluid f;
        InitTank(f, c);
        Run(f, 1.5f, FluidPose{});
        double sum = 0;
        for (int i = 0; i < 60; ++i) {
            f.SetContainerPose(ShakePose(static_cast<float>(i) * kDt, 1.0f));
            f.Step(kDt);
            sum += f.LastStepMs();
        }
        const double avg = sum / 60.0;
        std::printf("[성능] 입자 %u개: 평균 Step %.2f ms (60프레임 흔드는 중) → 초당 %.0f 프레임 환산\n", f.ParticleCount(), avg, 1000.0 / avg);
        if (c == 4500) ms4500 = static_cast<float>(avg);
    }
#ifdef NDEBUG
    Check(ms4500 <= 12.0f, "성능: 4500 입자 Step(1/60) 평균 12 ms 이하", F("%.2f ms", static_cast<double>(ms4500)));
#else
    (void)ms4500;
    std::printf("[성능] Debug 빌드라 상한 검사를 건너뜁니다\n");
#endif
}

void TestSurface()
{
    Fluid f;
    InitTank(f, 4000);
    Run(f, 3.0f, FluidPose{});
    FluidSurfaceBuilder b;
    MeshAsset mesh;
    FluidSurfaceParams sp;
    double ms = 0;
    const int reps = 5;
    size_t nv = 0;
    for (int i = 0; i < reps; ++i) { nv = b.Build(f, sp, mesh); if (i > 0) ms += b.LastBuildMs(); }
    ms /= (reps - 1);
    const Vec3 h = f.ContainerHalf();
    int outside = 0;
    Vec3 nsum{ 0, 0, 0 };
    for (const SkinnedVertex& v : mesh.vertices) {
        if (std::fabs(v.pos[0]) > h.x + 0.02f || std::fabs(v.pos[1]) > h.y + 0.02f || std::fabs(v.pos[2]) > h.z + 0.02f) ++outside;
        nsum += Vec3{ v.normal[0], v.normal[1], v.normal[2] };
    }
    const float ny = nv ? nsum.y / static_cast<float>(nv) : 0.0f;
    const size_t tris = mesh.indices.size() / 3;
    std::printf("[성능] 표면 메시 빌드 %.2f ms (정점 %zu, 삼각형 %zu)\n", ms, nv, tris);
    Check(nv > 0 && tris > 100, "표면 메시: 비어 있지 않고 삼각형 > 100", F("정점 %.0f, 삼각형 %.0f", static_cast<double>(nv), static_cast<double>(tris)));
    Check(outside == 0, "표면 메시: 모든 정점이 컨테이너 상자 안(여유 0.02 m)", F("밖 정점 %.0f", outside));
    Check(ny > 0.3f, "표면 메시: 평균 법선이 위쪽", F("평균 ny %.3f", static_cast<double>(ny)));
    Check(mesh.revision > 0 && mesh.boundsMax.y > mesh.boundsMin.y, "표면 메시: 경계·revision 갱신");
    {
        // 벽 단면(capWalls): 물 부피의 옆면·바닥면이 벽 평면 위의 닫힌 면으로 나온다 (유리 없이 물 덩어리를 보일 때)
        FluidSurfaceParams cp;
        cp.capWalls = true;
        MeshAsset capMesh;
        b.Build(f, cp, capMesh);
        int onWall[3][2] = {};
        int outsideCap = 0;
        const float e = 1e-4f;
        for (const SkinnedVertex& v : capMesh.vertices)
            for (int a = 0; a < 3; ++a) {
                if (v.pos[a] >= h[a] - e) ++onWall[a][1];
                if (v.pos[a] <= -h[a] + e) ++onWall[a][0];
                if (std::fabs(v.pos[a]) > h[a] + e) ++outsideCap;
            }
        // 흔들기·기울임 없이 정지한 탱크: ±X 두 옆면과 -Y 바닥, ±Z 두 옆면 모두에 정점이 있어야 한다
        Check(onWall[0][0] > 10 && onWall[0][1] > 10 && onWall[2][0] > 10 && onWall[2][1] > 10 && onWall[1][0] > 10,
              "벽 단면: ±X·±Z 옆면과 바닥(-Y) 평면에 정점이 있다",
              F("-X %.0f +X %.0f -Z %.0f +Z %.0f", onWall[0][0], onWall[0][1], onWall[2][0], onWall[2][1]) + F(" -Y %.0f", onWall[1][0]));
        Check(outsideCap == 0, "벽 단면: 벽 밖으로 나간 정점 없음", F("밖 %.0f", outsideCap));
        // 닫힌 면이라 평면 위 삼각형이 있다 (캡 없을 때는 버려진다)
        size_t wallTris = 0;
        for (size_t t = 0; t + 2 < capMesh.indices.size(); t += 3) {
            const SkinnedVertex& a = capMesh.vertices[capMesh.indices[t]];
            const SkinnedVertex& b2 = capMesh.vertices[capMesh.indices[t + 1]];
            const SkinnedVertex& c2 = capMesh.vertices[capMesh.indices[t + 2]];
            if (std::fabs(a.pos[0] - h.x) < e && std::fabs(b2.pos[0] - h.x) < e && std::fabs(c2.pos[0] - h.x) < e) ++wallTris;
        }
        Check(wallTris > 5, "벽 단면: +X 벽 평면 위 삼각형 존재", F("%.0f 개", static_cast<double>(wallTris)));
        // 흔드는 중에도 단면이 유지된다 (물이 한쪽으로 쏠려도 벽에 닿은 쪽은 단면이 나온다)
        Run(f, 0.5f, ShakePose(0.0f, 1.0f));
        f.SetContainerPose(ShakePose(0.3f, 1.0f));
        f.Step(kDt);
        b.Build(f, cp, capMesh);
        int shakeWall = 0;
        for (const SkinnedVertex& v : capMesh.vertices)
            if (std::fabs(v.pos[0]) >= h.x - e || std::fabs(v.pos[2]) >= h.z - e || v.pos[1] <= -h.y + e) ++shakeWall;
        Check(shakeWall > 10, "벽 단면: 흔드는 중에도 벽 평면 정점 유지", F("%.0f 개", shakeWall));
    }
#ifdef NDEBUG
    Check(ms <= 20.0, "표면 메시: 빌드 20 ms 이하", F("%.2f ms", ms));
#endif
}

// ─── 적대적 리뷰 회귀 시험 ─────────────────────────────────────────────────

// 수조 전폭 수평 판(메시 삼각형 2장 또는 두께 6 mm 정적 상자)을 빠르게 회전시켜도 판을 넘는 입자가 없어야 한다.
// 이전 위치를 하위 스텝 끝 자세(B) 기준으로 로컬화하던 버그(메시)와 SDF 최근접 면 반대편 밀림(얇은 상자)의 재현 조건 그대로.
int PlateLeakMax(bool useMesh, float ampDeg, float hz, uint32_t* particles)
{
    const float py = -0.06f;
    Fluid f;
    if (useMesh) {
        const std::vector<Vec3> v = { { -0.5f, py, -0.2f }, { 0.5f, py, -0.2f }, { 0.5f, py, 0.2f }, { -0.5f, py, 0.2f } };
        f.SetStaticMesh(v, { 0, 1, 2, 0, 2, 3 });
    } else {
        f.AddStaticBox({ { 0, py, 0 }, { 0.5f, 0.003f, 0.2f }, Quat{} });
    }
    f.Init(MakeParams(4000), kTankHalf, kTankFill);
    f.SetContainerPose(FluidPose{});
    for (int i = 0; i < 60; ++i) f.Step(kDt);
    std::vector<int8_t> side;
    for (const Vec3& p : f.Positions()) side.push_back(ToLocal(f, p).y < py ? -1 : 1);
    int maxLeak = 0;
    for (int i = 0; i < 240; ++i) {
        FluidPose ps;
        ps.rot = RotZ(ampDeg * kDegToRad * std::sin(2.0f * kPi * hz * static_cast<float>(i) * kDt));
        f.SetContainerPose(ps);
        f.Step(kDt);
        int leak = 0;
        for (size_t k = 0; k < side.size(); ++k)
            if ((ToLocal(f, f.Positions()[k]).y < py ? -1 : 1) != side[k]) ++leak;
        maxLeak = std::max(maxLeak, leak);
    }
    if (particles) *particles = f.ParticleCount();
    return maxLeak;
}

void TestFastRotationPlate()
{
    struct Case { bool mesh; float amp, hz; const char* name; } cases[] = {
        { true, 40.0f, 3.0f, "정적 메시 판 40도 3Hz (이전 2065개 샘)" },
        { true, 25.0f, 2.0f, "정적 메시 판 25도 2Hz (이전 952개 샘)" },
        { false, 40.0f, 3.0f, "두께 6mm 정적 상자 판 40도 3Hz (이전 2431개 샘)" },
    };
    for (const Case& c : cases) {
        uint32_t n = 0;
        const int leak = PlateLeakMax(c.mesh, c.amp, c.hz, &n);
        Check(leak == 0, c.name, F("입자 %.0f개 중 판을 넘은 입자 최대 %.0f", n, leak));
    }
}

// 얇은 정적 상자·메시가 있어도 채운 입자 수가 목표(4000)에 가까워야 한다 (Refill 이 배치와 같은 기준으로 막힘 비율을 센다)
void TestRefillCountWithThinStatics()
{
    for (int variant = 0; variant < 2; ++variant) {
        Fluid f;
        if (variant == 0) f.AddStaticBox({ { 0, -0.06f, 0 }, { 0.5f, 0.003f, 0.2f }, Quat{} });
        else f.AddStaticBox({ { 0, -0.09f, 0 }, { 0.08f, 0.07f, 0.1f }, Quat{} });
        f.Init(MakeParams(4000), kTankHalf, kTankFill);
        const double err = (static_cast<double>(f.ParticleCount()) - 4000.0) / 4000.0;
        Check(std::fabs(err) <= 0.05, variant == 0 ? "채움: 얇은 정적 상자(6mm) 있어도 입자 수 목표 ±5%" : "채움: 정적 상자(16x14x20cm) 있어도 입자 수 목표 ±5%",
              F("%.0f개 (목표 4000, 오차 %.1f%%)", f.ParticleCount(), err * 100.0));
    }
}

// 벽 마찰은 벽에 대한 상대 변위 기준: 컨테이너가 일정 속도로 평행 이동할 때 바닥 층 물이 같이 간다 (세계 변위 기준이면 바닥 층이 뒤처짐)
void TestWallFrictionRelative()
{
    Fluid f;
    InitTank(f, 4000);
    Run(f, 1.0f, FluidPose{});
    const float speed = 1.0f;
    FluidPose p;
    for (int i = 1; i <= 60; ++i) { // 1초 동안 일정 속도 (처음 0.3초는 벽이 물을 쓸어 가속)
        p.pos = { speed * static_cast<float>(i) * kDt, 0, 0 };
        f.SetContainerPose(p);
        f.Step(kDt);
    }
    std::vector<std::pair<float, float>> byY; // (바닥 기준 높이, vx)
    for (size_t i = 0; i < f.Positions().size(); ++i) byY.push_back({ f.Positions()[i].y, f.Velocities()[i].x });
    std::sort(byY.begin(), byY.end());
    double mean = 0;
    const size_t k = byY.size() / 10;
    for (size_t i = 0; i < k; ++i) mean += byY[i].second;
    mean /= static_cast<double>(k);
    Check(mean > 0.8 * speed && mean < 1.2 * speed, "벽 마찰: 일정 속도로 평행 이동하는 컨테이너에서 바닥 층 물이 컨테이너와 같은 속도", F("바닥 10%% 평균 vx %.3f m/s (컨테이너 1.0)", mean));
}

// 비유한(NaN) 입력은 예외·입자 오염 없이 무시돼야 한다
void TestNonFiniteInput()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Fluid f;
    f.Init(MakeParams(2000), kTankHalf, kTankFill);
    f.SetContainerPose(FluidPose{});
    const int id = f.AddBody();
    FluidBodyInput in = BoxBody({ 0, -0.1f, 0 }, 0.03f);
    f.SetBody(id, in);
    for (int i = 0; i < 20; ++i) f.Step(kDt);
    bool threw = false;
    try {
        in.linVel = { nan, 0, 0 };
        f.SetBody(id, in); // 무시 (이전 값 유지)
        FluidPose bad;
        bad.pos = { inf, 0, 0 };
        f.SetContainerPose(bad);
        f.ApplyImpulse({ nan, 0, 0 }, 0.1f, { 1, 0, 0 });
        f.ApplyImpulse({ 0, 0, 0 }, 0.1f, { nan, 0, 0 });
        f.SetExternalForce([nan](const Vec3&, float) { return Vec3{ nan, 0, 0 }; });
        for (int i = 0; i < 20; ++i) f.Step(kDt);
        f.SetExternalForce(nullptr);
        const float d = f.Density({ nan, 0, 0 });
        (void)d;
        for (int i = 0; i < 20; ++i) f.Step(kDt);
    } catch (...) { threw = true; }
    bool finite = true;
    for (const Vec3& p : f.Positions()) finite = finite && std::isfinite(p.x + p.y + p.z);
    for (const Vec3& v : f.Velocities()) finite = finite && std::isfinite(v.x + v.y + v.z);
    Check(!threw && finite && f.CountOutside(0.0f) == 0, "비유한 입력: NaN 몸 속도·NaN 자세·NaN 충격·NaN 외력에도 예외 없고 입자 유한·밖 0", F("밖 입자 %.0f", f.CountOutside(0.0f)));
}

// 바닥에 납작하게 놓인 큰 판도 잠긴 것으로 센다 (샘플 아래에 물 입자가 없어도): 밀도 500 판 0.40x0.02x0.24 → 부력 ≈ ρ·g·V
void TestFlatBodyBuoyancy()
{
    Fluid f;
    InitTank(f, 4000);
    Run(f, 1.0f, FluidPose{});
    const int id = f.AddBody();
    FluidBodyInput in;
    in.pos = { 0, -0.15f, 0 };
    in.shapes.push_back(Shape3D::MakeBox({ 0.2f, 0.01f, 0.12f }));
    for (int i = 0; i < 60; ++i) { f.SetBody(id, in); f.SetContainerPose(FluidPose{}); f.Step(kDt); }
    const FluidBodyOutput& o = f.GetBodyOutput(id);
    const float expect = 1000.0f * 9.81f * (0.4f * 0.02f * 0.24f);
    Check(o.submergedFraction > 0.85f && o.force.y > 0.7f * expect && o.force.y < 1.3f * expect, "부력: 바닥에 납작한 큰 판(0.40x0.02x0.24)도 잠김·부력 ≈ ρgV",
          F("잠김 %.2f, 부력 %.2f N (기대 %.2f N)", static_cast<double>(o.submergedFraction), static_cast<double>(o.force.y), static_cast<double>(expect)));
}

// 몸이 많아도 Step 이 몸 수에 선형으로 크게 늘지 않는다 (높이장 O(1) 조회 + 몸 병렬 + 형상 격자). 몸 24개(형상 48): 몸 0개 + 6 ms 이내 (Release)
double BodyScalingMs(int bodies)
{
    Fluid f;
    InitTank(f, 4500);
    Run(f, 0.5f, FluidPose{});
    for (int k = 0; k < bodies; ++k) {
        const int id = f.AddBody();
        FluidBodyInput in;
        in.pos = { -0.4f + 0.8f * (static_cast<float>(k % 8) + 0.5f) / 8.0f, -0.12f + 0.06f * static_cast<float>((k / 8) % 3), -0.1f + 0.2f * static_cast<float>((k / 24) % 2) };
        in.shapes.push_back(Shape3D::MakeBox({ 0.02f, 0.02f, 0.02f }));
        in.shapes.push_back(Shape3D::MakeSphere(0.015f, { 0.03f, 0, 0 }));
        f.SetBody(id, in);
    }
    Run(f, 0.25f, FluidPose{});
    double ms = 0;
    for (int i = 0; i < 60; ++i) { f.Step(kDt); ms += f.LastStepMs(); }
    return ms / 60.0;
}

void TestBodyScaling()
{
    const double m0 = BodyScalingMs(0), m8 = BodyScalingMs(8), m24 = BodyScalingMs(24), m48 = BodyScalingMs(48);
    std::printf("[성능] 몸 0/8/24/48개(형상 2개씩) 평균 Step %.2f / %.2f / %.2f / %.2f ms (이전 4.84 / 17.1 / 41.2 / 80.5)\n", m0, m8, m24, m48);
#ifdef NDEBUG
    Check(m24 <= m0 + 6.0, "성능: 몸 24개 Step ≤ 몸 0개 + 6 ms", F("%.2f ms (몸 0개 %.2f ms)", m24, m0));
    Check(m48 <= m0 + 12.0, "성능: 몸 48개 Step ≤ 몸 0개 + 12 ms", F("%.2f ms (몸 0개 %.2f ms)", m48, m0));
#endif
}

// 물 부피 메시 (WaterVolumeBuilder): 입자 높이장 → 닫힌 겉껍질. 정지·기울임·흔들기·잔물결
void TestWaterVolume()
{
    auto buildFrom = [&](const Fluid& f, WaterVolumeBuilder& wb, MeshAsset& mesh, WaterShading& sh, const WaterRipple* rp, float rest) {
        WaterVolumeParams p;
        p.boxHalf = f.ContainerHalf();
        p.particleSpacing = f.ParticleSpacing();
        p.restLevel = rest;
        p.meshCell = 0.02f;
        Mat4 m = f.ContainerPose().rot.ToMatrix();
        m.m[12] = f.ContainerPose().pos.x;
        m.m[13] = f.ContainerPose().pos.y;
        m.m[14] = f.ContainerPose().pos.z;
        return wb.Build(f.Positions(), m, p, nullptr, rp, mesh, &sh);
    };
    auto checkMesh = [&](const MeshAsset& mesh, const Vec3& h, const char* tag) {
        int outside = 0, badIdx = 0, nonFinite = 0, badNormal = 0;
        for (const SkinnedVertex& v : mesh.vertices) {
            if (!std::isfinite(v.pos[0] + v.pos[1] + v.pos[2] + v.normal[0] + v.normal[1] + v.normal[2])) { ++nonFinite; continue; }
            if (std::fabs(v.pos[0]) > h.x + 1e-4f || std::fabs(v.pos[1]) > h.y + 1e-4f || std::fabs(v.pos[2]) > h.z + 1e-4f) ++outside;
            const float l = std::sqrt(v.normal[0] * v.normal[0] + v.normal[1] * v.normal[1] + v.normal[2] * v.normal[2]);
            if (std::fabs(l - 1.0f) > 1e-3f) ++badNormal;
        }
        for (uint32_t i : mesh.indices) if (i >= mesh.vertices.size()) ++badIdx;
        Check(!mesh.vertices.empty() && mesh.indices.size() % 3 == 0 && badIdx == 0, (std::string("물 부피 ") + tag + ": 인덱스가 정점 범위 안, 삼각형 단위").c_str(),
              F("정점 %.0f, 삼각형 %.0f", static_cast<double>(mesh.vertices.size()), static_cast<double>(mesh.indices.size() / 3)));
        Check(outside == 0 && nonFinite == 0 && badNormal == 0, (std::string("물 부피 ") + tag + ": 모든 정점이 컨테이너 상자 안·유한·법선 단위").c_str(),
              F("밖 %.0f, 비유한 %.0f, 법선 불량 %.0f", outside, nonFinite, badNormal));
    };
    // 1) 정지: 윗면 높이 = 채운 높이 (입자 간격 이내), 윗면 법선 위쪽, 옆면 4 + 바닥이 닫힌다
    {
        Fluid f;
        InitTank(f, 4000);
        Run(f, 3.0f, FluidPose{});
        WaterVolumeBuilder wb;
        MeshAsset mesh;
        WaterShading sh;
        const float rest = -kTankHalf.y + kTankFill;
        const size_t nv = buildFrom(f, wb, mesh, sh, nullptr, rest);
        checkMesh(mesh, f.ContainerHalf(), "정지");
        const float ySurf = wb.SurfaceY(0.0f, 0.0f);
        Check(std::fabs(ySurf - rest) < 0.025f, "물 부피(정지): 윗면 높이 ≈ 채운 높이 (2.5 cm 이내)", F("윗면 %.3f, 채운 높이 %.3f", static_cast<double>(ySurf), static_cast<double>(rest)));
        int top = 0, wallN = 0, floorN = 0;
        double ny = 0;
        for (const SkinnedVertex& v : mesh.vertices) {
            if (v.uv[0] > 0.5f) { ++top; ny += v.normal[1]; }
            else if (v.normal[1] < -0.9f) ++floorN;
            else ++wallN;
        }
        Check(top > 100 && wallN > 50 && floorN > 4, "물 부피(정지): 윗면·옆면·바닥 정점이 모두 있음 (닫힌 부피)", F("윗면 %.0f, 옆면 %.0f, 바닥 %.0f", top, wallN, floorN));
        Check(top > 0 && ny / top > 0.97, "물 부피(정지): 윗면 평균 법선이 거의 위쪽", F("%.3f", ny / std::max(top, 1)));
        Check(std::fabs(sh.planeN.y - 1.0f) < 0.02f && std::fabs(sh.planeD - rest) < 0.03f, "물 부피(정지): 셰이더 수면 평면 = 수평 + 채운 높이",
              F("n.y %.3f, d %.3f", static_cast<double>(sh.planeN.y), static_cast<double>(sh.planeD)));
        std::printf("[성능] 물 부피 메시 빌드 %.2f ms (정점 %zu)\n", static_cast<double>(wb.LastBuildMs()), nv);
        // 잔물결: 탭한 자리가 눌리고 메시에 반영된다
        WaterRipple rp;
        WaterRippleParams rpp;
        rpp.sizeX = f.ContainerHalf().x * 2.0f;
        rpp.sizeZ = f.ContainerHalf().z * 2.0f;
        rpp.cell = 0.01f;
        rp.Init(rpp);
        rp.AddDrop(0.1f, 0.0f, 0.04f, 0.012f);
        rp.Step(0.05f);
        buildFrom(f, wb, mesh, sh, &rp, rest);
        Check(wb.SurfaceY(0.1f, 0.0f) < ySurf - 0.004f || wb.SurfaceY(0.1f, 0.0f) < wb.SurfaceY(0.3f, 0.0f) - 0.004f, "물 부피: 잔물결 탭이 윗면 높이에 반영됨",
              F("탭 자리 %.1f mm, 먼 자리 %.1f mm", static_cast<double>(wb.SurfaceY(0.1f, 0.0f)) * 1000.0, static_cast<double>(wb.SurfaceY(0.3f, 0.0f)) * 1000.0));
    }
    // 2) 기울임 20°: 수면은 월드 수평 — 컨테이너 로컬 평면 법선이 월드 위를 따라가고, 윗면 월드 높이가 입자 수면과 맞는다
    {
        Fluid f;
        InitTank(f, 4000);
        FluidPose tilt;
        tilt.rot = RotZ(20.0f * kDegToRad);
        Run(f, 3.0f, tilt);
        WaterVolumeBuilder wb;
        MeshAsset mesh;
        WaterShading sh;
        buildFrom(f, wb, mesh, sh, nullptr, 0.0f);
        checkMesh(mesh, f.ContainerHalf(), "기울임 20°");
        const Vec3 upL = RotateInv(f.ContainerPose().rot, { 0, 1, 0 });
        Check(Dot(Normalize(sh.planeN), upL) > 0.995f, "물 부피(기울임): 셰이더 수면 평면 법선이 월드 위를 따라감", F("내적 %.4f", static_cast<double>(Dot(Normalize(sh.planeN), upL))));
        // 월드 수면 높이 비교 (중앙 근처 입자 상단 vs 메시)
        const float yw = f.SurfaceHeightAlong({ 0, 0, 0 }, { 0, 1, 0 });
        const Quat q = f.ContainerPose().rot;
        auto toWorld = [&](const Vec3& l) { const Vec3 u{ q.x, q.y, q.z }; const Vec3 t = Cross(u, l) * 2.0f; return l + t * q.w + Cross(u, t); };
        float yMesh = 0;
        {
            // 로컬 (0,y,0) 에서 월드 y 가 0 이 되는 y — 이 선 위 윗면 y 를 찾는다 (x 는 월드 0 근처로 맞춘다)
            const float yl = wb.SurfaceY(0.0f, 0.0f);
            yMesh = toWorld({ 0.0f, yl, 0.0f }).y;
        }
        Check(std::fabs(yMesh - yw) < 0.03f, "물 부피(기울임): 윗면 월드 높이 ≈ 입자 수면 높이 (3 cm 이내)", F("메시 %.3f, 입자 %.3f", static_cast<double>(yMesh), static_cast<double>(yw)));
    }
    // 3) 흔들기: 출렁이는 입자·물보라에도 메시가 안정 (유한·상자 안), 윗면이 찢어지지 않음 (이웃 칸 높이 차 제한)
    {
        Fluid f;
        InitTank(f, 4000);
        Run(f, 1.0f, FluidPose{});
        WaterVolumeBuilder wb;
        MeshAsset mesh;
        WaterShading sh;
        float worstStep = 0;
        for (int i = 0; i < 90; ++i) {
            f.SetContainerPose(ShakePose(static_cast<float>(i) * kDt, 1.0f));
            f.Step(kDt);
            if (i % 6 == 5) {
                buildFrom(f, wb, mesh, sh, nullptr, 0.0f);
                for (float x = -0.4f; x < 0.4f; x += 0.02f) worstStep = std::max(worstStep, std::fabs(wb.SurfaceY(x + 0.02f, 0.0f) - wb.SurfaceY(x, 0.0f)));
            }
        }
        checkMesh(mesh, f.ContainerHalf(), "흔들기");
        Check(worstStep < 0.03f, "물 부피(흔들기): 이웃 격자(2 cm) 윗면 높이 차 3 cm 미만 — 찢어지지 않음", F("최대 %.1f mm", static_cast<double>(worstStep) * 1000.0));
    }
    // 4) 큰 기울임·뒤집힘 (0°·20°·90°·135°·180°): 합성 입자(상자 안 월드 수위 아래를 격자로 채움)로 만든 메시의 닫힌 부피가
    //    상자 전체가 아니라 채운 부피(≈40%)와 맞는지. 부호 있는 사면체 합 = 닫힌 겉껍질의 부피 (감김 방향이 바깥이면 양수)
    {
        const Vec3 hb{ 0.45f, 0.16f, 0.15f };
        const float sp = 0.02f;
        const float boxVol = 8.0f * hb.x * hb.y * hb.z;
        for (const float deg : { 0.0f, 20.0f, 90.0f, 135.0f, 180.0f }) {
            const Quat q = RotZ(deg * kDegToRad);
            auto toWorld = [&](const Vec3& l) { const Vec3 u{ q.x, q.y, q.z }; const Vec3 t = Cross(u, l) * 2.0f; return l + t * q.w + Cross(u, t); };
            const float hw = std::fabs(toWorld({ 1, 0, 0 }).y) * hb.x + std::fabs(toWorld({ 0, 1, 0 }).y) * hb.y + std::fabs(toWorld({ 0, 0, 1 }).y) * hb.z; // 월드 반높이
            const Vec3 org{ 0.0f, 1.0f, 0.0f };
            const float level = org.y - hw + 0.4f * 2.0f * hw;
            std::vector<Vec3> pts;
            for (float x = -hb.x + sp * 0.5f; x < hb.x; x += sp)
                for (float y = -hb.y + sp * 0.5f; y < hb.y; y += sp)
                    for (float z = -hb.z + sp * 0.5f; z < hb.z; z += sp) {
                        const Vec3 w = toWorld({ x, y, z }) + org;
                        if (w.y < level) pts.push_back(w);
                    }
            Mat4 m = q.ToMatrix();
            m.m[12] = org.x; m.m[13] = org.y; m.m[14] = org.z;
            WaterVolumeParams p;
            p.boxHalf = hb;
            p.particleSpacing = sp;
            p.meshCell = 0.02f;
            WaterVolumeBuilder wb;
            MeshAsset mesh;
            WaterShading sh;
            wb.Build(pts, m, p, nullptr, nullptr, mesh, &sh);
            const std::string tag = "큰 기울임 " + std::to_string(static_cast<int>(deg)) + "°";
            checkMesh(mesh, hb, tag.c_str());
            double vol = 0;
            for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
                const SkinnedVertex &a = mesh.vertices[mesh.indices[t]], &b = mesh.vertices[mesh.indices[t + 1]], &c = mesh.vertices[mesh.indices[t + 2]];
                const Vec3 pa{ a.pos[0], a.pos[1], a.pos[2] }, pb{ b.pos[0], b.pos[1], b.pos[2] }, pc{ c.pos[0], c.pos[1], c.pos[2] };
                vol += static_cast<double>(Dot(pa, Cross(pb, pc))) / 6.0;
            }
            const double expect = static_cast<double>(pts.size()) * static_cast<double>(sp * sp * sp);
            Check(vol > 0.0 && std::fabs(vol - expect) < 0.15 * expect && vol < 0.6 * static_cast<double>(boxVol),
                  (std::string("물 부피(") + tag + "): 닫힌 부피 ≈ 채운 부피(±15%), 상자 전체가 아님").c_str(),
                  F("메시 %.4f, 채운 %.4f, 상자 %.4f m³", vol, expect, static_cast<double>(boxVol)));
        }
    }
}

} // namespace

void FluidTests()
{
    std::printf("=== 유체 시험 ===\n");
    TestVolumeAndSettle();
    TestFlip();
    TestDeterminism();
    TestStaticBox();
    TestStaticMesh();
    TestExternalForce();
    TestBody();
    TestQuery();
    TestSurface();
    TestWaterVolume();
    TestPerf();
    TestFastRotationPlate();
    TestRefillCountWithThinStatics();
    TestWallFrictionRelative();
    TestNonFiniteInput();
    TestFlatBodyBuoyancy();
    TestBodyScaling();
}
