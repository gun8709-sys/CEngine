#include "ce/Steering.h"

#include <algorithm>
#include <cmath>

namespace ce::steer {

namespace {
float Len(const Vec3& v) { return std::sqrt(Dot(v, v)); }
Vec3  Unit(const Vec3& v, const Vec3& fallback = { 1, 0, 0 })
{
    const float l = Len(v);
    return l > 1e-6f ? v * (1.0f / l) : fallback;
}
} // namespace

Vec3 Truncate(const Vec3& v, float max)
{
    const float l = Len(v);
    return (l > max && l > 0.0f) ? v * (max / l) : v;
}

Vec3 Seek(const Agent& a, const Vec3& target)
{
    return Unit(target - a.pos, Unit(a.vel)) * a.maxSpeed - a.vel;
}

Vec3 Arrive(const Agent& a, const Vec3& target, float slowRadius)
{
    const Vec3  d = target - a.pos;
    const float dist = Len(d);
    if (dist < 1e-5f) return a.vel * -1.0f;
    const float speed = slowRadius > 0.0f ? a.maxSpeed * std::min(1.0f, dist / slowRadius) : a.maxSpeed;
    return (d * (speed / dist) - a.vel) * 10.0f; // 0.1 초 안에 원하는 속도로 (감쇠가 커서 목표를 지나치지 않는다)
}

Vec3 Flee(const Agent& a, const Vec3& threat, float panicRadius)
{
    const Vec3  d = a.pos - threat;
    const float dist = Len(d);
    if (panicRadius > 0.0f && dist > panicRadius) return {};
    const float k = panicRadius > 0.0f ? 1.0f - dist / panicRadius : 1.0f;
    return (Unit(d, Unit(a.vel * -1.0f)) * a.maxSpeed - a.vel) * (0.5f + k);
}

Vec3 Wander(const Agent& a, WanderState& s, float radius, float distance, float jitter, float dt, std::mt19937& rng, float verticalScale, const Vec3& upIn)
{
    std::uniform_real_distribution<float> U(-1.0f, 1.0f);
    const Vec3  up = Unit(upIn, { 0, 1, 0 });
    const float j = jitter * std::max(dt, 0.0f);
    Vec3        r{ U(rng) * j, U(rng) * j, U(rng) * j };
    r = r - up * (Dot(r, up) * (1.0f - verticalScale)); // up 방향 흔들림만 줄인다
    s.local = Unit(s.local + r, s.local);
    // 위아래로 너무 기울지 않게 (물고기는 대체로 수평으로 다닌다)
    if (verticalScale < 1.0f) {
        const float v = Dot(s.local, up);
        const float c = std::clamp(v, -verticalScale, verticalScale);
        s.local = Unit(s.local - up * (v - c), s.local);
    }
    const Vec3 fwd = Unit(a.vel, s.local);
    const Vec3 target = a.pos + fwd * distance + s.local * radius;
    return Seek(a, target);
}

Vec3 Separation(const Agent& a, const Neighbor* n, size_t count, float radius)
{
    Vec3 f;
    for (size_t i = 0; i < count; ++i) {
        const Vec3  d = a.pos - n[i].pos;
        const float dist = Len(d);
        if (dist < 1e-5f || dist > radius) continue;
        f += d * ((radius - dist) / (radius * dist)); // 가까울수록 세게
    }
    return Len(f) > 0.0f ? Unit(f) * a.maxSpeed - a.vel : Vec3{};
}

Vec3 Alignment(const Agent& a, const Neighbor* n, size_t count, float radius)
{
    Vec3 sum;
    int  k = 0;
    for (size_t i = 0; i < count; ++i) {
        const float dist = Len(a.pos - n[i].pos);
        if (dist < 1e-5f || dist > radius) continue;
        sum += n[i].vel;
        ++k;
    }
    if (!k || Len(sum) < 1e-5f) return {};
    return Unit(sum) * a.maxSpeed - a.vel;
}

Vec3 Cohesion(const Agent& a, const Neighbor* n, size_t count, float radius)
{
    Vec3 c;
    int  k = 0;
    for (size_t i = 0; i < count; ++i) {
        const float dist = Len(a.pos - n[i].pos);
        if (dist < 1e-5f || dist > radius) continue;
        c += n[i].pos;
        ++k;
    }
    if (!k) return {};
    return Seek(a, c * (1.0f / static_cast<float>(k)));
}

Vec3 Avoid(const Agent& a, const DistanceField& dist, float lookAhead, float margin, const Vec3& up)
{
    if (!dist || margin <= 0.0f) return {};
    Vec3 f;
    const Vec3 fwd = Unit(a.vel, { 0, 0, 0 });
    const Vec3 probes[2] = { a.pos, a.pos + fwd * lookAhead };
    for (int i = 0; i < 2; ++i) {
        Vec3        away;
        const float d = dist(probes[i], &away);
        if (d >= margin) continue;
        const float k = std::clamp(1.0f - d / margin, 0.0f, 1.0f);
        f += Unit(away, Unit(up, { 0, 1, 0 })) * (a.maxSpeed * (1.0f + 2.0f * k) * k);
    }
    return f;
}

void Integrate(Agent& a, const Vec3& force, float dt)
{
    a.vel = Truncate(a.vel + Truncate(force, a.maxForce) * dt, a.maxSpeed);
    a.pos += a.vel * dt;
}

Vec3 TurnToward(const Vec3& from, const Vec3& to, float maxRadians)
{
    const Vec3  f = Unit(from), t = Unit(to, f);
    const float c = std::clamp(Dot(f, t), -1.0f, 1.0f);
    const float ang = std::acos(c);
    if (ang <= maxRadians || ang < 1e-5f) return t;
    // f 와 t 가 이루는 평면에서 maxRadians 만큼 (반대 방향이면 임의의 수직축)
    Vec3 axis = Cross(f, t);
    if (Len(axis) < 1e-6f) axis = std::fabs(f.y) < 0.9f ? Cross(f, Vec3{ 0, 1, 0 }) : Cross(f, Vec3{ 1, 0, 0 });
    axis = Unit(axis);
    const Vec3 perp = Cross(axis, f); // f 에서 t 쪽으로 90°
    return Unit(f * std::cos(maxRadians) + perp * std::sin(maxRadians), f);
}

} // namespace ce::steer
