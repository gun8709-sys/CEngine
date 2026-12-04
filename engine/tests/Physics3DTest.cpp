#include "ce/Physics3D.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "TestUtil.h"

// 3D 강체 월드 시험 (창·GPU 없음). 컨테이너 로컬 좌표, 바닥 윗면 y = 0
using namespace ce;
using simtest::Check;
using simtest::F;

namespace {

Quat AxisAngle(const Vec3& axis, float rad)
{
    const Vec3 a = Normalize(axis);
    const float s = std::sin(rad * 0.5f);
    return Quat{ a.x * s, a.y * s, a.z * s, std::cos(rad * 0.5f) };
}

bool FiniteBody(const Body3D& b)
{
    return std::isfinite(b.pos.x) && std::isfinite(b.pos.y) && std::isfinite(b.pos.z) && std::isfinite(b.linVel.x) && std::isfinite(b.linVel.y)
        && std::isfinite(b.linVel.z) && std::isfinite(b.rot.x) && std::isfinite(b.rot.w);
}

void AddFloor(Physics3D& w)
{
    w.AddStaticBox({ 0, -0.5f, 0 }, { 5, 0.5f, 5 }, Quat{});
}

Body3D MakeBody(const Shape3D& sh, Vec3 pos, float density = 500.0f)
{
    Body3D b;
    b.shapes.push_back(sh);
    b.pos = pos;
    b.density = density;
    return b;
}

void RunSteps(Physics3D& w, int n, float dt = 1.0f / 60.0f)
{
    for (int i = 0; i < n; ++i) w.Step(dt);
}

void TestDrop()
{
    struct Case { const char* name; Shape3D sh; float y0; float restY; } cases[] = {
        { "구", Shape3D::MakeSphere(0.2f), 1.0f, 0.2f },
        { "상자", Shape3D::MakeBox({ 0.2f, 0.2f, 0.2f }), 1.0f, 0.2f },
        { "캡슐", Shape3D::MakeCapsule(0.15f, 0.25f), 1.2f, 0.4f },
    };
    for (const Case& c : cases)
    {
        Physics3D w;
        AddFloor(w);
        const int id = w.AddBody(MakeBody(c.sh, { 0, c.y0, 0 }));
        RunSteps(w, 60 * 4);
        const Body3D& b = w.Get(id);
        char name[128];
        std::snprintf(name, sizeof(name), "낙하 안착: %s", c.name);
        Check(std::fabs(b.pos.y - c.restY) < 0.01f, name, F("높이 %.4f (기대 %.2f)", b.pos.y, c.restY));
        std::snprintf(name, sizeof(name), "낙하 수면: %s", c.name);
        Check(b.sleeping, name);
    }
}

void TestStack()
{
    Physics3D w;
    AddFloor(w);
    int ids[3];
    for (int i = 0; i < 3; ++i)
    {
        Body3D b = MakeBody(Shape3D::MakeBox({ 0.25f, 0.25f, 0.25f }), { 0.005f * static_cast<float>(i), 0.25f + 0.5f * static_cast<float>(i) + 0.002f * static_cast<float>(i), 0 });
        ids[i] = w.AddBody(b);
    }
    float minTop = 1e9f, maxTop = -1e9f;
    for (int i = 0; i < 300; ++i)
    {
        w.Step(1.0f / 60.0f);
        const float y = w.Get(ids[2]).pos.y;
        minTop = std::min(minTop, y); maxTop = std::max(maxTop, y);
    }
    const float topY = w.Get(ids[2]).pos.y;
    Check(std::fabs(topY - 1.25f) < 0.02f, "상자 3개 쌓기 5초 후 상단 높이", F("상단 %.4f (기대 1.25), 범위 %.4f~%.4f", topY, minTop, maxTop));
    Check(std::fabs(w.Get(ids[2]).pos.x) < 0.1f && std::fabs(w.Get(ids[1]).pos.x) < 0.1f, "쌓기 탑이 옆으로 무너지지 않음");
    Check(w.Get(ids[0]).sleeping && w.Get(ids[1]).sleeping && w.Get(ids[2]).sleeping, "쌓기 모두 수면");
}

void TestSlope()
{
    const float ang = 20.0f * kDegToRad;
    const float frictions[2] = { 0.6f, 0.05f };
    float moved[2] = { 0, 0 };
    for (int k = 0; k < 2; ++k)
    {
        Physics3D w;
        const Quat q = AxisAngle({ 0, 0, 1 }, ang);
        w.AddStaticBox({ 0, -0.5f, 0 }, { 6, 0.5f, 3 }, q);
        const Vec3 n{ -std::sin(ang), std::cos(ang), 0 };
        const Vec3 pos = Vec3{ 0, -0.5f, 0 } + n * (0.5f + 0.2f + 0.001f);
        Body3D b = MakeBody(Shape3D::MakeBox({ 0.2f, 0.2f, 0.2f }), pos);
        b.rot = q; b.friction = frictions[k];
        const int id = w.AddBody(b);
        RunSteps(w, 60);
        moved[k] = Length(w.Get(id).pos - pos);
    }
    Check(moved[0] < 0.02f, "경사 20도: 마찰 0.6 상자 정지", F("이동 %.4f m", moved[0]));
    Check(moved[1] > 0.5f, "경사 20도: 마찰 0.05 상자 미끄러짐", F("이동 %.3f m", moved[1]));
}

void TestMeshGroove()
{
    Physics3D w;
    std::vector<Vec3> v = { { -2, 1, -1.5f }, { 0, 0, -1.5f }, { 0, 0, 1.5f }, { -2, 1, 1.5f }, { 2, 1, -1.5f }, { 2, 1, 1.5f } };
    std::vector<uint32_t> idx = { 0, 1, 2, 0, 2, 3, 1, 4, 5, 1, 5, 2 };
    w.SetStaticMesh(v, idx);
    w.SetContainerHalf({ 2.5f, 3.0f, 1.5f });
    const int s0 = w.AddBody(MakeBody(Shape3D::MakeSphere(0.2f), { -0.8f, 1.8f, 0.2f }, 800));
    const int s1 = w.AddBody(MakeBody(Shape3D::MakeSphere(0.15f), { 0.9f, 2.0f, -0.3f }, 800));
    Body3D bb = MakeBody(Shape3D::MakeBox({ 0.15f, 0.1f, 0.15f }), { 0.3f, 1.5f, 0.0f });
    bb.rot = AxisAngle({ 0.3f, 1, 0.2f }, 0.5f);
    const int b0 = w.AddBody(bb);
    float minY = 1e9f;
    for (int i = 0; i < 60 * 6; ++i)
    {
        w.Step(1.0f / 60.0f);
        for (int id : { s0, s1, b0 }) minY = std::min(minY, w.Get(id).pos.y);
    }
    Check(minY > 0.05f, "V 홈 메시: 구·상자가 구멍으로 새지 않음", F("최저 높이 %.3f (새면 -2.8 부근)", minY));
    const float sy = w.Get(s0).pos.y;
    Check(sy > 0.17f && sy < 0.30f && std::fabs(w.Get(s0).pos.x) < 0.5f, "V 홈 메시: 구가 홈 바닥에 안착", F("구 y %.3f, x %.3f", sy, w.Get(s0).pos.x));
    Check(w.Get(b0).pos.y > 0.05f && w.Get(b0).pos.y < 0.5f, "V 홈 메시: 상자가 홈 위에 안착", F("상자 y %.3f", w.Get(b0).pos.y));
}

void TestAnchor()
{
    Physics3D w;
    Body3D b = MakeBody(Shape3D::MakeCapsule(0.05f, 0.3f), { 0, 0.35f, 0 }, 300);
    b.anchored = true;
    b.anchorPoint = { 0, -0.35f, 0 };
    b.anchorRoot = { 0, 0, 0 };
    b.anchorStiffness = 40; b.anchorDamping = 4; b.anchorAngularStiffness = 20;
    const int id = w.AddBody(b);
    RunSteps(w, 30);
    w.Get(id).linVel = { 1.5f, 0, 0.5f };
    w.Get(id).angVel = { 0, 0, 3.0f };
    float maxTilt = 0; bool ok = true;
    float maxDisp = 0;
    for (int i = 0; i < 120; ++i)
    {
        w.Step(1.0f / 60.0f);
        const Body3D& c = w.Get(id);
        const Quat r = c.rot;
        const float tilt = 2.0f * std::acos(std::min(1.0f, std::fabs(r.w)));
        maxTilt = std::max(maxTilt, tilt);
        maxDisp = std::max(maxDisp, Length(c.pos - Vec3{ 0, 0.35f, 0 }));
        ok = ok && FiniteBody(c);
    }
    const Body3D& c = w.Get(id);
    const Mat4 M = c.rot.ToMatrix();
    const Vec3 pa = c.pos + M.TransformDir(b.anchorPoint);
    const float err = Length(pa - b.anchorRoot);
    const float tilt = 2.0f * std::acos(std::min(1.0f, std::fabs(c.rot.w))) * kRadToDeg;
    Check(maxDisp > 0.05f, "앵커: 밀면 실제로 흔들림", F("최대 변위 %.3f m", maxDisp));
    Check(err < 0.02f, "앵커: 2초 안에 앵커 아래로 복귀", F("오차 %.4f m", err));
    Check(tilt < 5.0f, "앵커: 자세 복귀", F("기울기 %.2f 도", tilt));
    Check(maxTilt * kRadToDeg < 80.0f && ok, "앵커: 수초가 쓰러지지 않음", F("최대 기울기 %.1f 도", maxTilt * kRadToDeg));
}

void TestFlip()
{
    Physics3D w;
    const Vec3 half{ 1, 1, 1 };
    w.SetContainerHalf(half);
    w.AddStaticBox({ 0, -1.1f, 0 }, { 1.2f, 0.1f, 1.2f }, Quat{}); // 컨테이너 바닥 (벽과 같은 위치에 겹쳐도 무방)
    const int id = w.AddBody(MakeBody(Shape3D::MakeBox({ 0.1f, 0.1f, 0.1f }), { 0.2f, -0.8f, 0 }));
    w.SetFrame({ 0, 0, 0 }, Quat{}, { 0, 0, 0 }, { 0, 0, 0 });
    RunSteps(w, 30);
    const float y0 = w.Get(id).pos.y;
    bool inside = true; float maxOut = 0;
    const float dt = 1.0f / 60.0f;
    const int flipSteps = 60;
    float prevAngle = 0;
    for (int i = 1; i <= flipSteps + 180; ++i)
    {
        const float t = std::min(1.0f, static_cast<float>(i) / static_cast<float>(flipSteps));
        const float s = t * t * (3 - 2 * t);
        const float angle = kPi * s;
        const float omega = (i <= flipSteps) ? (angle - prevAngle) / dt : 0.0f;
        prevAngle = angle;
        w.SetFrame({ 0, 0, 0 }, AxisAngle({ 0, 0, 1 }, angle), { 0, 0, 0 }, { 0, 0, omega });
        w.Step(dt);
        const Body3D& b = w.Get(id);
        inside = inside && FiniteBody(b);
        for (int k = 0; k < 3; ++k)
            maxOut = std::max(maxOut, std::fabs(b.pos[k]) + 0.1f - half[k]);
    }
    const Body3D& b = w.Get(id);
    Check(std::fabs(y0 + 0.9f) < 0.01f, "컨테이너 뒤집기 전: 바닥에 안착", F("y %.4f", y0));
    Check(std::fabs(b.pos.y - 0.9f) < 0.015f, "컨테이너 뒤집기: 반대쪽 벽(천장)에 안착", F("로컬 y %.4f (기대 0.9)", b.pos.y));
    Check(inside && maxOut < 0.01f, "컨테이너 뒤집기: 밖으로 안 나감", F("최대 이탈 %.4f m", maxOut));
}

void TestShake()
{
    Physics3D w;
    const Vec3 half{ 1, 1, 1 };
    w.SetContainerHalf(half);
    std::vector<int> ids;
    for (int i = 0; i < 3; ++i)
        ids.push_back(w.AddBody(MakeBody(Shape3D::MakeBox({ 0.12f, 0.12f, 0.12f }), { -0.5f + 0.5f * static_cast<float>(i), -0.8f, 0.1f * static_cast<float>(i) })));
    ids.push_back(w.AddBody(MakeBody(Shape3D::MakeSphere(0.15f), { 0.1f, -0.2f, 0.0f })));
    ids.push_back(w.AddBody(MakeBody(Shape3D::MakeCapsule(0.08f, 0.2f), { -0.3f, 0.3f, 0.2f })));
    const float dt = 1.0f / 60.0f;
    bool fin = true; float maxOut = -1e9f;
    for (int i = 0; i < 300; ++i)
    {
        const float t = static_cast<float>(i) * dt;
        const float wv = 2.0f * kPi * 5.0f;
        const Vec3 pos{ 0.1f * std::sin(wv * t), 0.05f * std::sin(wv * t * 1.3f), 0 };
        const Vec3 vel{ 0.1f * wv * std::cos(wv * t), 0.05f * wv * 1.3f * std::cos(wv * t * 1.3f), 0 };
        const float th = 0.15f * std::sin(wv * 0.7f * t);
        const float om = 0.15f * wv * 0.7f * std::cos(wv * 0.7f * t);
        w.SetFrame(pos, AxisAngle({ 0, 0, 1 }, th), vel, { 0, 0, om });
        w.Step(dt);
        for (int id : ids)
        {
            const Body3D& b = w.Get(id);
            fin = fin && FiniteBody(b);
            { const Shape3D& sh = b.shapes[0]; const float mind = sh.type == Shape3D::Type::Box ? std::min(sh.halfExtents.x, std::min(sh.halfExtents.y, sh.halfExtents.z)) : sh.radius;
              for (int k = 0; k < 3; ++k) maxOut = std::max(maxOut, std::fabs(b.pos[k]) - (half[k] - mind)); }
        }
    }
    Check(fin, "컨테이너 흔들기 5초: NaN 없음");
    Check(maxOut < 0.005f, "컨테이너 흔들기 5초: 몸이 컨테이너 밖으로 안 나감", F("최대 초과 %.4f m", maxOut));
}

void BuildDetWorld(Physics3D& w, std::vector<int>& ids)
{
    AddFloor(w);
    w.SetContainerHalf({ 3, 3, 3 });
    ids.clear();
    for (int i = 0; i < 4; ++i)
    {
        Body3D b = MakeBody(Shape3D::MakeBox({ 0.2f, 0.15f, 0.2f }), { 0.05f * static_cast<float>(i), 0.5f + 0.5f * static_cast<float>(i), 0.02f * static_cast<float>(i) });
        b.rot = AxisAngle({ 1, 0.5f, 0.2f }, 0.3f * static_cast<float>(i));
        ids.push_back(w.AddBody(b));
    }
    ids.push_back(w.AddBody(MakeBody(Shape3D::MakeSphere(0.2f), { 0.1f, 3.0f, 0.0f })));
    ids.push_back(w.AddBody(MakeBody(Shape3D::MakeCapsule(0.1f, 0.2f), { -0.1f, 2.5f, 0.1f })));
}

void TestDeterminism()
{
    Physics3D w1, w2;
    std::vector<int> i1, i2;
    BuildDetWorld(w1, i1);
    BuildDetWorld(w2, i2);
    for (int i = 0; i < 300; ++i) { w1.Step(1.0f / 60.0f); w2.Step(1.0f / 60.0f); }
    bool same = i1.size() == i2.size();
    for (size_t i = 0; same && i < i1.size(); ++i)
    {
        const Body3D& a = w1.Get(i1[i]); const Body3D& b = w2.Get(i2[i]);
        same = std::memcmp(&a.pos, &b.pos, sizeof(Vec3)) == 0 && std::memcmp(&a.rot, &b.rot, sizeof(Quat)) == 0;
    }
    Check(same, "결정론: 같은 입력 300스텝 후 위치·자세 완전 동일");
}

void TestSleep()
{
    Physics3D w;
    AddFloor(w);
    const int box = w.AddBody(MakeBody(Shape3D::MakeBox({ 0.3f, 0.3f, 0.3f }), { 0, 0.3f, 0 }));
    RunSteps(w, 90);
    Check(w.Get(box).sleeping, "수면: 정지한 몸이 sleeping");
    const int ball = w.AddBody(MakeBody(Shape3D::MakeSphere(0.15f), { 0.05f, 1.2f, 0 }, 1000));
    bool woke = false;
    for (int i = 0; i < 90; ++i) { w.Step(1.0f / 60.0f); woke = woke || !w.Get(box).sleeping; }
    Check(woke, "수면: 충돌로 잠든 몸이 깨어남");
    RunSteps(w, 240);
    Check(w.Get(box).sleeping && w.Get(ball).sleeping, "수면: 다시 모두 잠듦", F("공 y %.3f", w.Get(ball).pos.y));
}

// 얇은 정적 평면 메시(삼각형 2장, 두께 0)에 작은 몸(1 cm)이 빠르게 떨어져도 뚫지 못한다 (투기 거리를 속도에 비례해 늘림).
// 이전: kMargin 4mm 고정이라 2 m/s 이상이면 관통 (최종 y -6.8)
void TestThinMeshTunnel()
{
    const std::vector<Vec3> v = { { -1, 0, -1 }, { 1, 0, -1 }, { 1, 0, 1 }, { -1, 0, 1 } };
    const std::vector<uint32_t> idx = { 0, 2, 1, 0, 3, 2 };
    float worst = 1e9f;
    int through = 0;
    for (float speed : { 1.0f, 2.0f, 3.0f, 6.0f })
        for (int shape = 0; shape < 3; ++shape) {
            Physics3D w;
            w.SetStaticMesh(v, idx);
            const Shape3D sh = shape == 0 ? Shape3D::MakeSphere(0.01f) : (shape == 1 ? Shape3D::MakeBox({ 0.01f, 0.01f, 0.01f }) : Shape3D::MakeCapsule(0.005f, 0.01f));
            Body3D b = MakeBody(sh, { 0, 0.05f, 0 }, 1000);
            b.linVel = { 0, -speed, 0 };
            const int id = w.AddBody(b);
            float minY = 1e9f;
            for (int i = 0; i < 90; ++i) { w.Step(1.0f / 60.0f); minY = std::min(minY, w.Get(id).pos.y); }
            worst = std::min(worst, minY);
            if (minY < -0.001f) ++through;
        }
    Check(through == 0, "정적 얇은 메시: 1cm 구·상자·캡슐이 1~6 m/s 로 떨어져도 관통하지 않음 (12조합)", F("관통 %.0f개, 최저 y %.4f (이전 최종 -6.8)", through, static_cast<double>(worst)));
}

void TestMass()
{
    Physics3D w;
    const int s = w.AddBody(MakeBody(Shape3D::MakeSphere(0.1f), {}, 1000));
    Check(std::fabs(w.Get(s).mass - 4.18879f) < 0.01f, "질량: 구 density 1000 r 0.1 ≈ 4.19 kg", F("%.4f", w.Get(s).mass));
    Body3D b;
    b.density = 200;
    b.shapes.push_back(Shape3D::MakeBox({ 0.1f, 0.2f, 0.3f }, { 0, 0, 0 }));
    b.shapes.push_back(Shape3D::MakeBox({ 0.05f, 0.05f, 0.05f }, { 1, 0, 0 }));
    const float expect = 200.0f * (8 * 0.1f * 0.2f * 0.3f + 8 * 0.05f * 0.05f * 0.05f);
    const int bi = w.AddBody(b);
    Check(std::fabs(w.Get(bi).mass - expect) < 1e-3f, "질량: 상자 부피 합", F("%.4f (기대 %.4f)", w.Get(bi).mass, expect));
    // 관성: 구 위에서 정지한 몸의 운동에너지 = 1/2 I w^2, I = 2/5 m r^2
    Body3D sp = MakeBody(Shape3D::MakeSphere(0.1f), {}, 1000);
    sp.angVel = { 0, 5, 0 };
    Physics3D w2;
    const int si = w2.AddBody(sp);
    (void)si;
    const float expectE = 0.5f * (0.4f * 4.18879f * 0.01f) * 25.0f;
    Check(std::fabs(w2.TotalKineticEnergy() - expectE) < 0.01f * expectE + 1e-4f, "관성: 구 회전 운동에너지", F("%.5f (기대 %.5f)", w2.TotalKineticEnergy(), expectE));
}

void TestRaycast()
{
    Physics3D w;
    const int sp = w.AddBody(MakeBody(Shape3D::MakeSphere(0.5f), { 0, 0.5f, 0 }));
    const int bx = w.AddBody(MakeBody(Shape3D::MakeBox({ 0.5f, 0.5f, 0.5f }), { 3, 0.5f, 0 }));
    const int cp = w.AddBody(MakeBody(Shape3D::MakeCapsule(0.2f, 0.5f), { -3, 0.7f, 0 }));
    int id = -1; float d = 0;
    bool h = w.Raycast({ 0, 0.5f, -5 }, { 0, 0, 1 }, 100.0f, id, d);
    Check(h && id == sp && std::fabs(d - 4.5f) < 1e-3f, "Raycast: 구", F("거리 %.4f (기대 4.5)", d));
    h = w.Raycast({ 3, 0.5f, -5 }, { 0, 0, 2 }, 100.0f, id, d);
    Check(h && id == bx && std::fabs(d - 4.5f) < 1e-3f, "Raycast: 상자", F("거리 %.4f (기대 4.5)", d));
    h = w.Raycast({ -3, 0.7f, -5 }, { 0, 0, 1 }, 100.0f, id, d);
    Check(h && id == cp && std::fabs(d - 4.8f) < 1e-3f, "Raycast: 캡슐", F("거리 %.4f (기대 4.8)", d));
    h = w.Raycast({ -6, 0.5f, 0 }, { 1, 0, 0 }, 100.0f, id, d);
    Check(h && id == cp && std::fabs(d - 2.8f) < 1e-3f, "Raycast: 가장 가까운 몸 (캡슐이 먼저)", F("거리 %.4f (기대 2.8)", d));
    h = w.Raycast({ 0, 5, -5 }, { 0, 0, 1 }, 100.0f, id, d);
    Check(!h, "Raycast: 빗나감");
    h = w.Raycast({ 0, 0.5f, -5 }, { 0, 0, 1 }, 2.0f, id, d);
    Check(!h, "Raycast: 최대 거리 밖");
}

} // namespace

void Physics3DTests()
{
    std::printf("\n== Physics3D ==\n");
    TestDrop();
    TestStack();
    TestSlope();
    TestMeshGroove();
    TestAnchor();
    TestFlip();
    TestShake();
    TestDeterminism();
    TestSleep();
    TestThinMeshTunnel();
    TestMass();
    TestRaycast();
}
