#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "TestUtil.h"
#include "ce/Fluid.h"
#include "ce/FluidSurface.h"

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
    const float dv = std::fabs(f.WaterVolume() - vol0) / vol0;
    Check(dv <= 0.05f, "부피 보존: 물 부피 변화 ±5%", F("변화 %.4f%%", static_cast<double>(dv) * 100.0));
    Check(f.AvgDensityRatio() > 0.8f && f.AvgDensityRatio() < 1.3f, "부피 보존: 평균 밀도비 0.8~1.3", F("%.3f", static_cast<double>(f.AvgDensityRatio())));

    // 안착: 흔들기를 멈추고 3초
    Run(f, 3.0f, FluidPose{});
    const float ms = MeanSpeed(f);
    Check(ms < 0.05f, "안착: 3초 뒤 평균 속도 < 0.05 m/s", F("%.4f m/s", static_cast<double>(ms)));
    std::printf("[정보] 안착 높이 중앙값 %.4f, 95퍼센타일 %.4f, 최대 %.4f m\n", static_cast<double>(HeightPercentile(f, 0.5f)),
                static_cast<double>(HeightPercentile(f, 0.95f)), static_cast<double>(HeightPercentile(f, 1.0f)));
    const float top = HeightPercentile(f, 0.95f) + 0.5f * spacing; // 입자 윗면 높이 (중심 + 반경)
    Check(std::fabs(top - kTankFill) <= 0.08f * kTankFill, "안착: 수면 높이(95퍼센타일+반경)가 채운 높이의 ±8%",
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
    Check(SameBits(a, b), "결정론: 같은 seed·입력으로 120프레임 후 모든 입자 위치·속도가 비트 단위로 같다");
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
#ifdef NDEBUG
    Check(ms <= 20.0, "표면 메시: 빌드 20 ms 이하", F("%.2f ms", ms));
#endif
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
    TestPerf();
}
