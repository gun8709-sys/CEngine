// 엔진 시뮬레이션 모듈 헤드리스 시험 (창·GPU 없이): 조향(ce/Steering) — 유체·3D 강체 시험도 여기에 더한다.
// 실행: build/bin/<Config>/engine_sim_test.exe → "[통과]/[실패] ..." 줄과 마지막 "결과: 통과 N, 실패 M". 실패가 있으면 종료 코드 1
#include "ce/Steering.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace ce;

namespace {
int g_pass = 0, g_fail = 0;
void Check(bool ok, const char* what, const std::string& detail = {})
{
    (ok ? g_pass : g_fail)++;
    std::printf("[%s] %s%s%s\n", ok ? "통과" : "실패", what, detail.empty() ? "" : " — ", detail.c_str());
}
std::string F(const char* f, double a, double b = 0, double c = 0)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), f, a, b, c);
    return buf;
}

void SteeringTests()
{
    // Seek: 목표로 간다
    {
        steer::Agent a{ { 0, 0, 0 }, { 0, 0, 0 }, 1.0f, 4.0f };
        for (int i = 0; i < 300; ++i) steer::Integrate(a, steer::Arrive(a, { 2, 0, 0 }, 0.5f), 1.0f / 60.0f);
        Check(std::fabs(a.pos.x - 2.0f) < 0.05f && Length(a.vel) < 0.1f, "Arrive: 목표에서 멈춤", F("x=%.3f, 속력 %.3f", a.pos.x, Length(a.vel)));
    }
    // Flee: 위협에서 멀어진다, 반경 밖이면 0
    {
        steer::Agent a{ { 0.1f, 0, 0 }, {}, 1.0f, 4.0f };
        const Vec3 f = steer::Flee(a, { 0, 0, 0 }, 0.5f);
        const Vec3 g = steer::Flee(steer::Agent{ { 2, 0, 0 }, {}, 1.0f, 4.0f }, { 0, 0, 0 }, 0.5f);
        Check(f.x > 0.0f && Length(g) == 0.0f, "Flee: 멀어지는 방향, 반경 밖 0", F("fx=%.2f |g|=%.2f", f.x, Length(g)));
    }
    // Avoid: 상자 벽(±1) 안에서 배회해도 밖으로 나가지 않는다
    {
        steer::DistanceField box = [](const Vec3& p, Vec3* away) {
            const float dx = 1.0f - std::fabs(p.x), dy = 1.0f - std::fabs(p.y), dz = 1.0f - std::fabs(p.z);
            float d = dx;
            Vec3  n{ p.x > 0 ? -1.0f : 1.0f, 0, 0 };
            if (dy < d) { d = dy; n = { 0, p.y > 0 ? -1.0f : 1.0f, 0 }; }
            if (dz < d) { d = dz; n = { 0, 0, p.z > 0 ? -1.0f : 1.0f }; }
            if (away) *away = n;
            return d;
        };
        std::mt19937 rng(7);
        steer::WanderState w;
        steer::Agent a{ { 0, 0, 0 }, { 0.3f, 0, 0 }, 0.5f, 3.0f };
        float worst = 1e9f;
        for (int i = 0; i < 60 * 60; ++i) {
            const Vec3 f = steer::Wander(a, w, 0.2f, 0.3f, 3.0f, 1.0f / 60.0f, rng) * 0.6f + steer::Avoid(a, box, 0.3f, 0.25f) * 3.0f;
            steer::Integrate(a, f, 1.0f / 60.0f);
            worst = std::min(worst, box(a.pos, nullptr));
        }
        Check(worst > 0.0f, "Avoid+Wander: 60초 동안 상자 안", F("벽까지 최소 %.3f m", worst));
    }
    // 무리: 흩어진 10마리가 Cohesion+Separation 으로 모이되 겹치지 않는다
    {
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> U(-1.0f, 1.0f);
        std::vector<steer::Agent> ag(10);
        for (auto& a : ag) a = { { U(rng), U(rng) * 0.3f, U(rng) }, {}, 0.4f, 2.0f };
        auto spread = [&] {
            Vec3 c;
            for (auto& a : ag) c += a.pos;
            c *= 0.1f;
            float s = 0;
            for (auto& a : ag) s += Length(a.pos - c);
            return s / 10.0f;
        };
        const float s0 = spread();
        float minPair = 1e9f;
        for (int step = 0; step < 600; ++step) {
            std::vector<steer::Neighbor> n;
            for (auto& a : ag) n.push_back({ a.pos, a.vel });
            for (auto& a : ag) {
                const Vec3 f = steer::Cohesion(a, n.data(), n.size(), 3.0f) * 0.8f + steer::Separation(a, n.data(), n.size(), 0.12f) * 2.0f +
                               steer::Alignment(a, n.data(), n.size(), 0.5f) * 0.5f;
                steer::Integrate(a, f, 1.0f / 60.0f);
            }
            if (step > 300)
                for (size_t i = 0; i < ag.size(); ++i)
                    for (size_t j = i + 1; j < ag.size(); ++j) minPair = std::min(minPair, Length(ag[i].pos - ag[j].pos));
        }
        const float s1 = spread();
        Check(s1 < s0 * 0.6f && minPair > 0.03f, "무리: 모이되 겹치지 않음", F("퍼짐 %.2f → %.2f m, 최소 간격 %.3f m", s0, s1, minPair));
    }
    // TurnToward: 최대 각만 돈다
    {
        const Vec3  r = steer::TurnToward({ 1, 0, 0 }, { 0, 0, 1 }, 0.1f);
        const float ang = std::acos(std::fmin(1.0f, Dot(r, Vec3{ 1, 0, 0 })));
        const Vec3  back = steer::TurnToward({ 1, 0, 0 }, { -1, 0, 0 }, 0.2f);
        Check(std::fabs(ang - 0.1f) < 1e-3f && std::fabs(Length(back) - 1.0f) < 1e-4f, "TurnToward: 최대 각 제한·반대 방향도 단위 벡터",
              F("%.4f rad", ang));
    }
}
} // namespace

int main()
{
    SteeringTests();
    std::printf("\n결과: 통과 %d, 실패 %d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
