// 엔진 유체(ce/Fluid)·3D 강체(ce/Physics3D) 헤드리스 시험 실행기. 연동 시험은 여기, 각 모듈 시험은 FluidTest.cpp·Physics3DTest.cpp
#include "TestUtil.h"

#include "ce/Fluid.h"
#include "ce/Physics3D.h"

#include <cmath>
#include <cstring>
#include <vector>

using namespace ce;
using namespace simtest;

namespace {
constexpr Vec3  kHalf{ 0.45f, 0.16f, 0.15f };
constexpr float kFill = 0.224f; // 바닥에서 물 높이 → 로컬 y = -0.16 + 0.224 = 0.064

struct Sim
{
    Fluid     fluid;
    Physics3D phys;
    float     time = 0;
    explicit Sim(int particles = 3000)
    {
        FluidParams p;
        p.targetParticles = particles;
        p.maxSubstepDt = 1.0f / 180.0f;
        fluid.Init(p, kHalf, kFill);
        phys.SetContainerHalf(kHalf);
    }
    int AddBox(float density, Vec3 pos)
    {
        Body3D b;
        b.shapes.push_back(Shape3D::MakeBox({ 0.03f, 0.03f, 0.03f }));
        b.density = density;
        b.pos = pos;
        return phys.AddBody(b);
    }
    // 컨테이너 자세: z 축 회전 angle(rad)
    void Frame(float angle)
    {
        const float s = std::sin(angle * 0.5f), c = std::cos(angle * 0.5f);
        const Quat q{ 0, 0, s, c };
        fluid.SetContainerPose({ { 0, 0, 0 }, q });
        phys.SetFrame({ 0, 0, 0 }, q, { 0, 0, 0 }, { 0, 0, 0 });
    }
    void Step(float dt)
    {
        phys.PrepareFluid(fluid);
        fluid.Step(dt);
        phys.ApplyFluid(fluid, dt);
        phys.Step(dt);
        time += dt;
    }
};
} // namespace

void CouplingTests()
{
    const float dt = 1.0f / 60.0f;
    // 부력: 밀도 0.5(물 1.0 기준) 는 뜨고, 2.5 는 가라앉는다
    {
        Sim s;
        const int floatId = s.AddBox(500.0f, { -0.2f, -0.05f, 0 });
        const int sinkId = s.AddBox(2500.0f, { 0.2f, 0.0f, 0 });
        for (int i = 0; i < 60 * 8; ++i) s.Step(dt);
        const float fy = s.phys.Get(floatId).pos.y, sy = s.phys.Get(sinkId).pos.y;
        Check(fy > 0.064f - 0.045f && fy < 0.064f + 0.04f, "연동: 밀도 0.5 는 수면에 뜬다", F("y=%.3f (수면 0.064)", fy));
        Check(sy < -0.10f, "연동: 밀도 2.5 는 바닥으로 가라앉는다", F("y=%.3f (바닥 -0.13)", sy));
        Check(s.phys.Get(floatId).submergedFraction > 0.2f && s.phys.Get(floatId).submergedFraction < 0.8f, "연동: 뜬 몸은 일부만 잠김", F("%.2f", s.phys.Get(floatId).submergedFraction));
        Check(s.fluid.CountOutside(0.0f) == 0, "연동: 몸이 있어도 물이 새지 않음");
    }
    // 변위: 가라앉은 몸이 물을 밀어내 수면이 오른다 (몸 부피만큼)
    {
        Sim a, b;
        b.AddBox(2500.0f, { 0.0f, 0.0f, 0 });
        for (int i = 0; i < 60 * 4; ++i) {
            a.Step(dt);
            b.Step(dt);
        }
        auto meanY = [](const Fluid& f) {
            double sum = 0;
            for (const Vec3& p : f.Positions()) sum += p.y;
            return static_cast<float>(sum / static_cast<double>(f.Positions().size()));
        };
        const float ha = meanY(a.fluid), hb = meanY(b.fluid); // 몸 부피 2.2e-4 m3 / 수조 바닥 0.27 m2 ≈ 0.8 mm 상승 기대 (잡음 이내만 본다)
        Check(hb >= ha - 0.0015f, "연동: 몸이 물을 밀어내도 평균 수면이 낮아지지 않음", F("몸 없음 %.4f / 있음 %.4f", ha, hb));
    }
    // 뒤집은 수조: 몸이 물과 함께 새 바닥으로, 벽 밖으로 안 나감
    {
        Sim s;
        const int id = s.AddBox(2500.0f, { 0.0f, -0.1f, 0 });
        for (int i = 0; i < 60 * 3; ++i) s.Step(dt);
        for (int i = 0; i < 60; ++i) {
            s.Frame(kPi * static_cast<float>(i + 1) / 60.0f);
            s.Step(dt);
        }
        for (int i = 0; i < 60 * 4; ++i) {
            s.Frame(kPi);
            s.Step(dt);
        }
        const Vec3 p = s.phys.Get(id).pos;
        const bool finite = std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        Check(finite && std::fabs(p.y) <= kHalf.y + 0.01f && s.fluid.CountOutside(0.0f) == 0 && p.y > 0.05f, "연동: 뒤집은 수조에서 몸은 새 바닥(로컬 위쪽)으로, 밖으로 안 나감", F("로컬 y=%.3f 밖 %.0f", p.y, static_cast<double>(s.fluid.CountOutside(0.0f))));
    }
    // 결정론: 같은 입력이면 몸 상태도 같다
    {
        Sim a, b;
        const int ia = a.AddBox(500.0f, { 0, -0.05f, 0 }), ib = b.AddBox(500.0f, { 0, -0.05f, 0 });
        for (int i = 0; i < 120; ++i) {
            a.Step(dt);
            b.Step(dt);
        }
        const Body3D &x = a.phys.Get(ia), &y = b.phys.Get(ib);
        Check(std::memcmp(&x.pos, &y.pos, sizeof(Vec3)) == 0 && std::memcmp(&x.rot, &y.rot, sizeof(Quat)) == 0, "연동: 결정론 (유체+강체 120 프레임 후 몸 상태 동일)");
    }
}

int main()
{
    FluidTests();
    Physics3DTests();
    CouplingTests();
    std::printf("\n결과: 통과 %d, 실패 %d\n", simtest::g_pass, simtest::g_fail);
    return simtest::g_fail ? 1 : 0;
}
