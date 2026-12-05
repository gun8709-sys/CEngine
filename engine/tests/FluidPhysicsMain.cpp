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


namespace {
// 몸 하나(3 cm 상자)를 컨테이너 안에서 굴린다 — 적대적 리뷰 회귀 시험 공용
float MeanSurfaceY(const Fluid& f)
{
    double sum = 0;
    for (const Vec3& p : f.Positions()) sum += p.y;
    return static_cast<float>(sum / static_cast<double>(f.Positions().size()));
}

void ReviewCouplingTests()
{
    const float dt = 1.0f / 60.0f;
    // 정적 몸도 물을 밀어낸다 (반길이 5 cm 상자 안 입자 수: 동적과 정적이 둘 다 작아야 한다. 이전: 동적 9개 / 정적 56개)
    {
        Sim s(4000);
        Body3D d;
        d.shapes.push_back(Shape3D::MakeBox({ 0.05f, 0.05f, 0.05f }));
        d.density = 2500;
        d.pos = { -0.2f, -0.11f, 0 };
        s.phys.AddBody(d);
        Body3D st = d;
        st.isStatic = true;
        st.pos = { 0.2f, -0.11f, 0 };
        const int sid = s.phys.AddBody(st);
        for (int i = 0; i < 120; ++i) s.Step(dt);
        int inside[2] = { 0, 0 };
        for (const Vec3& p : s.fluid.Positions())
            for (int k = 0; k < 2; ++k) {
                const Vec3 c{ k ? 0.2f : -0.2f, -0.11f, 0 };
                if (std::fabs(p.x - c.x) < 0.045f && std::fabs(p.y - c.y) < 0.045f && std::fabs(p.z - c.z) < 0.045f) ++inside[k];
            }
        Check(inside[1] <= 15 && inside[1] <= inside[0] + 5, "연동: 정적 몸도 물을 밀어냄 (반길이 5cm 상자 안 입자 수)", F("동적 %.0f개 / 정적 %.0f개 (이전 9 / 56)", inside[0], inside[1]));
        Check(s.phys.Get(sid).submergedFraction == 0.0f && s.phys.Get(sid).pos.y == -0.11f, "연동: 정적 몸은 힘을 받지 않음 (위치 불변)");
    }
    // 바닥에 가라앉은 몸이 잠든다 (유체 힘의 변화량으로만 깨움). 이전: 마지막 3초 중 6/180 프레임만 잠듦
    {
        Sim s(3000);
        const int id = s.AddBox(2500.0f, { 0, -0.13f, 0 });
        int slept = 0;
        for (int i = 0; i < 360; ++i) {
            s.Step(dt);
            if (i >= 180) slept += s.phys.Get(id).sleeping ? 1 : 0;
        }
        Check(slept >= 150, "연동: 물속 바닥에 가라앉은 몸이 잠든다 (마지막 3초)", F("sleeping %.0f/180 프레임 (이전 6/180)", slept));
        // 잠든 몸 옆 물이 크게 움직이면(밀도 변화) 깨어난다
        s.fluid.ApplyImpulse({ 0, -0.13f, 0 }, 0.3f, { 3.0f, 0, 0 });
        bool woke = false;
        for (int i = 0; i < 60; ++i) { s.Step(dt); woke = woke || !s.phys.Get(id).sleeping; }
        Check(woke, "연동: 잠든 몸이 물의 큰 교란에는 다시 깨어난다");
    }
    // 앵커 몸: 부력은 주지 않고 항력만 (중력을 안 받으므로) — 물과 밀도가 같은 앵커 캡슐이 뿌리에서 늘어나지 않는다. 이전: 0.157 m
    {
        Sim s(3000);
        Body3D b;
        b.shapes.push_back(Shape3D::MakeCapsule(0.01f, 0.04f));
        b.density = 1000;
        b.pos = { 0, -0.16f + 0.05f + 0.001f, 0 };
        b.anchored = true;
        b.anchorPoint = { 0, -0.05f, 0 };
        b.anchorRoot = { 0, -0.159f, 0 };
        const int id = s.phys.AddBody(b);
        for (int i = 0; i < 180; ++i) s.Step(dt);
        const float dy = s.phys.Get(id).pos.y - b.pos.y;
        Check(std::fabs(dy) < 0.01f, "연동: 앵커 캡슐(밀도 = 물)이 부력으로 뿌리에서 늘어나지 않음", F("늘어남 %.4f m (이전 0.157)", static_cast<double>(dy)));
    }
    // 밀도 0.5 인 6 cm 상자: 바닥에서 떠올라 수면 위로 튀지 않고 수면 부근(±3 cm)에 정착 (선형 약한 항력·관성 무시로 천장까지 솟구치던 문제)
    {
        Sim s(4000);
        Body3D b;
        b.shapes.push_back(Shape3D::MakeBox({ 0.03f, 0.03f, 0.03f }));
        b.density = 500;
        b.pos = { 0, -0.13f, 0 };
        const int id = s.phys.AddBody(b);
        float maxY = -1;
        double lastMean = 0;
        int lastN = 0;
        for (int i = 0; i < 60 * 8; ++i) {
            s.Step(dt);
            maxY = std::max(maxY, s.phys.Get(id).pos.y);
            if (i >= 60 * 6) { lastMean += s.phys.Get(id).pos.y; ++lastN; }
        }
        lastMean /= lastN;
        const float surf = MeanSurfaceY(s.fluid); // 평균 입자 높이 (참고용)
        (void)surf;
        Check(maxY < 0.064f + 0.06f && std::fabs(lastMean - 0.064) < 0.03, "연동: 밀도 0.5 상자는 바닥에서 떠올라도 천장까지 솟구치지 않고(최고 y < 수면+6cm) 수면 부근(±3cm)에 정착", F("최고 y %.3f, 마지막 2초 평균 y %.3f (수면 0.064)", static_cast<double>(maxY), lastMean));
    }
    // 가속하는 컨테이너: 물과 같은 밀도의 몸은 컨테이너가 가속해도(관성력) 같은 조건의 가속 없는 대조와 같은 곳에 머문다 (관성력에 의한 부력 보정)
    {
        auto run = [&](bool accel, Vec3& out) {
            Sim s(3000);
            const int id = s.AddBox(1000.0f, { 0, -0.02f, 0 });
            for (int i = 0; i < 90; ++i) s.Step(dt);
            float vy = 0;
            Vec3 pc{ 0, 0, 0 };
            for (int i = 0; i < 30; ++i) {
                if (accel) { vy += 2.0f * dt; pc.y += vy * dt; }
                s.fluid.SetContainerPose({ pc, Quat{} });
                s.phys.SetFrame(pc, Quat{}, { 0, vy, 0 }, { 0, 0, 0 });
                s.Step(dt);
            }
            out = s.phys.Get(id).pos;
        };
        Vec3 a, c;
        run(true, a);
        run(false, c);
        Check(std::fabs(a.y - c.y) < 0.02f && std::fabs(a.x - c.x) < 0.02f, "연동: 위로 2 m/s^2 가속하는 컨테이너에서 물과 같은 밀도의 몸이 가속 없는 대조와 같은 곳에 머문다 (관성력 부력 보정)",
              F("가속 y %.4f / 대조 y %.4f (차 %.4f m)", static_cast<double>(a.y), static_cast<double>(c.y), static_cast<double>(a.y - c.y)));
    }
    // 수평 병진 가속: 옆으로 2 m/s^2 가속하는 컨테이너에서 물과 같은 밀도의 몸은 병진 관성력 부력 보정(ρV·aLin)으로 컨테이너를 따라간다.
    // 수직과 달리 수평 가속은 수면을 기울여 물 자체가 뒤로 출렁이므로(몸 없는 물 추적점도 약 14 cm) 대조와 같은 곳에 머물지는 않는다 —
    // 물을 무시한 몸이 밀릴 0.5·a·t² = 25 cm 의 절반 안이면 통과 (실측 약 7.6 cm, 병진 보정을 빼면 약 19 cm 로 실패).
    // SetWaterFollow(물이 수조 «회전» 을 따르는 비율)를 0.15 로 줄여도 병진 가속은 물이 100% 따르므로 결과가 같아야 한다
    {
        // withBody = false: 몸 없이 같은 자리에서 출발한 물 추적점(근처 입자 평균 속도로 옮긴다)의 컨테이너 상대 x 이동 = «몸이 없을 때 그 자리 물» 의 이동
        auto run = [&](bool accel, float follow, bool withBody) {
            Sim s(3000);
            s.phys.SetWaterFollow(follow);
            const Vec3 start{ 0, -0.02f, 0 };
            const int id = withBody ? s.AddBox(1000.0f, start) : -1;
            for (int i = 0; i < 90; ++i) s.Step(dt);
            const float x0 = withBody ? s.phys.Get(id).pos.x : start.x;
            Vec3 tracer = start;
            float vx = 0;
            Vec3 pc{ 0, 0, 0 };
            for (int i = 0; i < 30; ++i) {
                if (accel) { vx += 2.0f * dt; pc.x += vx * dt; }
                s.fluid.SetContainerPose({ pc, Quat{} });
                s.phys.SetFrame(pc, Quat{}, { vx, 0, 0 }, { 0, 0, 0 });
                s.Step(dt);
                if (!withBody) tracer += (s.fluid.Velocity(pc + tracer) - Vec3{ vx, 0, 0 }) * dt;
            }
            return (withBody ? s.phys.Get(id).pos.x : tracer.x) - x0;
        };
        const float water = run(true, 1.0f, false) - run(false, 1.0f, false);
        const float ctrl = run(false, 1.0f, true);
        float prevX = 0;
        for (float follow : { 1.0f, 0.15f }) {
            const float body = run(true, follow, true) - ctrl;
            const bool same = follow >= 1.0f || std::fabs(body - prevX) < 1e-4f;
            prevX = body;
            Check(std::fabs(body) < 0.125f && same,
                  follow < 1.0f ? "연동: 옆으로 2 m/s^2 가속 — 물 회전 추종 0.15 여도 병진은 100% 따라 몸이 컨테이너를 따라가고 추종 1 과 결과가 같다"
                                : "연동: 옆으로 2 m/s^2 가속하는 컨테이너에서 물과 같은 밀도의 몸이 컨테이너를 따라간다 (병진 관성력 부력 보정)",
                  F("몸 x 이동 %.4f m (한계 ±0.125 = 물을 무시한 0.5·a·t² 0.25 m 의 절반, 병진 보정을 빼면 약 -0.19 m) / 참고: 몸 없는 물 추적점 %.4f m", static_cast<double>(body), static_cast<double>(water)));
        }
    }
}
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
    ReviewCouplingTests();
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
