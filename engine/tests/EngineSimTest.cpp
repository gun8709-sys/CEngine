// 엔진 시뮬레이션 모듈 헤드리스 시험 (창·GPU 없이): 조향(ce/Steering)·수면 잔물결(ce/WaterRipple) — 유체·3D 강체 시험도 여기에 더한다.
// 실행: build/bin/<Config>/engine_sim_test.exe → "[통과]/[실패] ..." 줄과 마지막 "결과: 통과 N, 실패 M". 실패가 있으면 종료 코드 1
#include "ce/Steering.h"
#include "ce/WaterRipple.h"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <limits>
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
void RippleTests()
{
    WaterRippleParams p;
    p.sizeX = 4.5f;
    p.sizeZ = 1.5f;
    // 탭: 동심원이 파동 속력으로 퍼진다 (0.5 초 뒤 가장 높은 고리 반지름 ≈ 0.3 m)
    {
        WaterRipple r;
        r.Init(p);
        r.AddDrop(0, 0, 0.04f, 0.015f);
        r.Step(1.0f / 60.0f); // 누름은 다음 Step 동안 적용된다
        const float dip = r.Height(0, 0);
        for (int i = 0; i < 29; ++i) r.Step(1.0f / 60.0f);
        float best = 0, bestR = 0;
        for (float d = 0.05f; d < 0.7f; d += 0.005f)
            if (const float h = std::fabs(r.Height(d, 0)); h > best) { best = h; bestR = d; }
        // 같은 반지름이면 방향과 무관 (등방)
        const float hx = r.Height(bestR, 0), hz = r.Height(0, bestR), hd = r.Height(bestR * 0.7071f, bestR * 0.7071f);
        Check(dip < -0.01f && std::fabs(bestR - 0.3f) < 0.1f && std::fabs(hx - hz) < 0.25f * std::fabs(hx) + 1e-5f && std::fabs(hx - hd) < 0.35f * std::fabs(hx) + 1e-5f,
              "잔물결: 탭 → 동심원이 파동 속력으로 퍼짐", F("가운데 %.4f m, 0.5초 뒤 고리 반지름 %.3f m (기대 0.30), 방향차 %.5f", dip, bestR, std::fabs(hx - hd)));
    }
    // 감쇠: 3 초 뒤 에너지 10% 미만, 평균 높이 0
    {
        WaterRipple r;
        r.Init(p);
        r.AddDrop(1.0f, 0.2f, 0.04f, 0.015f);
        r.Step(0.1f);
        const float e0 = r.Energy();
        for (int i = 0; i < 180; ++i) r.Step(1.0f / 60.0f);
        double sum = 0;
        for (int i = 0; i < r.ResX() * r.ResZ(); ++i) sum += r.Data()[i];
        const double mean = sum / (r.ResX() * r.ResZ());
        Check(r.Energy() < e0 * 0.1f && std::fabs(mean) < 1e-6, "잔물결: 약 3초 안에 잔잔해지고 평균 높이 0", F("에너지 %.3g → %.3g, 평균 %.2g", e0, r.Energy(), mean));
    }
    // 벽 반사: 벽 가까이 탭 → 반사파가 돌아와 탭 지점 안쪽에 다시 물결
    {
        WaterRipple r;
        r.Init(p);
        const float wallX = p.sizeX * 0.5f;
        r.AddDrop(wallX - 0.3f, 0, 0.04f, 0.015f);
        // 0.3 m 가서 반사, 돌아와 탭 지점에서 0.3 m 안쪽(벽에서 0.6 m)까지 = 0.9 m ≈ 1.5 초. 벽이 없다면 이 시각 그 점은 고리 밖이라 거의 0
        float probe = 0;
        for (int i = 0; i < 120; ++i) {
            r.Step(1.0f / 60.0f);
            if (i > 75) probe = std::max(probe, std::fabs(r.Height(wallX - 0.6f, 0)));
        }
        WaterRipple open; // 비교: 수조 가운데에서 같은 탭 — 같은 거리·시각
        open.Init(p);
        open.AddDrop(0, 0, 0.04f, 0.015f);
        float ref = 0;
        for (int i = 0; i < 120; ++i) {
            open.Step(1.0f / 60.0f);
            if (i > 75) ref = std::max(ref, std::fabs(open.Height(-0.3f, 0)));
        }
        Check(probe > ref * 1.5f, "잔물결: 벽에서 반사", F("벽 쪽 %.5f vs 가운데 %.5f m", probe, ref));
    }
    // 드래그: 선분을 따라 항적이 남고, 겹친 도장은 깊이를 넘지 않는다
    {
        WaterRipple r;
        r.Init(p);
        float minH = 0;
        for (int f = 0; f < 20; ++f) { // 0.33 초 동안 x -0.6 → 0.6 (3.6 m/s 는 아님: 프레임당 6 cm)
            const float x0 = -0.6f + 0.06f * f, x1 = x0 + 0.06f;
            r.AddStroke(x0, 0, x1, 0, 0.03f, 0.01f);
            r.Step(1.0f / 60.0f);
            for (int i = 0; i < r.ResX() * r.ResZ(); ++i) minH = std::min(minH, r.Data()[i]);
        }
        float along = 0, far = 0;
        for (float x = -0.5f; x <= 0.5f; x += 0.1f) along += std::fabs(r.Height(x, 0.05f)) + std::fabs(r.Height(x, -0.05f));
        for (float x = -0.5f; x <= 0.5f; x += 0.1f) far += std::fabs(r.Height(x, 0.6f));
        Check(along > far * 3.0f && minH >= -0.0101f - 1e-4f, "잔물결: 드래그 경로를 따라 항적, 겹쳐도 깊이 상한", F("경로 옆 %.4f vs 먼 곳 %.4f, 최저 %.4f m", along, far, minH));
    }
    // 강건성: 연타·큰 dt·NaN·범위 밖 좌표에도 유한하고 상한 안
    {
        WaterRipple r;
        r.Init(p);
        for (int i = 0; i < 200; ++i) r.AddDrop(0.01f * (i % 7), 0, 0.05f, 0.05f);
        r.AddDrop(100.0f, -100.0f, 0.05f, 0.05f);
        r.AddStroke(-10, -10, 10, 10, 0.05f, 0.02f);
        r.AddDrop(std::nanf(""), 0, 0.05f, 0.05f);
        r.AddDrop(1e12f, -1e12f, std::numeric_limits<float>::infinity(), 0.05f);
        r.AddStroke(-1e12f, 0, 1e12f, 0, 0.05f, -0.02f); // 먼 교점·음수 깊이
        WaterRipple bad;
        bad.Init({ std::nanf(""), 1.0f, std::nanf(""), 100.0f, -5.0f, 0.04f }); // 잘못된 매개변수도 안전한 값으로
        bad.AddDrop(0, 0, 0.05f, 0.02f);
        bad.Step(1.0f / 60.0f);
        bool badOk = bad.ResX() > 1 && bad.ResZ() > 1;
        for (int i = 0; i < bad.ResX() * bad.ResZ(); ++i) badOk &= std::isfinite(bad.Data()[i]);
        for (float dt : { 0.0f, -1.0f, std::nanf(""), 5.0f, 1.0f / 60.0f }) r.Step(dt);
        bool ok = true;
        for (int i = 0; i < r.ResX() * r.ResZ(); ++i) ok &= std::isfinite(r.Data()[i]) && std::fabs(r.Data()[i]) <= p.maxHeight + 1e-6f;
        const Vec3 n = r.Normal(0.02f, 0);
        Check(ok && badOk && std::fabs(Length(n) - 1) < 1e-4f && n.y > 0, "잔물결: 연타·큰 dt·NaN·무한·먼 좌표·잘못된 매개변수에도 유한, 높이 상한");
    }
    // 손가락을 대고 있기: 2 초 동안 같은 자리를 누르면 그 깊이에 머물고(솟지 않음), 떼어도 누른 깊이보다 크게 튀지 않는다
    {
        WaterRipple r;
        r.Init(p);
        float holdMax = -1;
        for (int i = 0; i < 120; ++i) {
            r.AddDrop(0, 0, 0.04f, 0.015f);
            r.Step(1.0f / 60.0f);
            holdMax = std::max(holdMax, r.Height(0, 0));
        }
        const float eHold = r.Energy();
        float after = 0;
        for (int i = 0; i < 120; ++i) {
            r.Step(1.0f / 60.0f);
            after = std::max(after, std::fabs(r.Height(0, 0)));
        }
        WaterRipple tap;
        tap.Init(p);
        tap.AddDrop(0, 0, 0.04f, 0.015f);
        tap.Step(1.0f / 60.0f);
        Check(holdMax <= -0.9f * 0.015f && after <= 0.015f + 1e-4f && eHold < tap.Energy() * 3.0f, "잔물결: 누르고 있으면 그 깊이 유지, 떼도 과하게 튀지 않음",
              F("누르는 동안 최고 %.4f m, 뗀 뒤 최대 %.4f m, 에너지 %.2f 배", holdMax, after, eHold / tap.Energy()));
    }
    // 프레임레이트 무관: 30·60·144 fps 에서 탭 1 초 뒤 에너지 차이 10% 이내
    {
        float e[3];
        const int fps[3] = { 30, 60, 144 };
        for (int j = 0; j < 3; ++j) {
            WaterRipple r;
            r.Init(p);
            r.AddDrop(0, 0, 0.04f, 0.015f);
            for (int i = 0; i < fps[j]; ++i) r.Step(1.0f / fps[j]);
            e[j] = r.Energy();
        }
        const float lo = std::min({ e[0], e[1], e[2] }), hi = std::max({ e[0], e[1], e[2] });
        Check(hi < lo * 1.1f, "잔물결: 프레임레이트와 무관 (30·60·144 fps)", F("에너지 %.3g / %.3g / %.3g", e[0], e[1], e[2]));
    }
    // 비용: 4.5 × 1.5 m, 1 cm 격자 한 프레임
    {
        WaterRipple r;
        r.Init(p);
        r.AddDrop(0, 0, 0.04f, 0.015f);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 60; ++i) r.Step(1.0f / 60.0f);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 60.0;
        std::printf("[정보] 잔물결 %d×%d 격자 한 프레임 %.2f ms\n", r.ResX(), r.ResZ(), ms);
    }
}
} // namespace

int main()
{
    SteeringTests();
    RippleTests();
    std::printf("\n결과: 통과 %d, 실패 %d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
