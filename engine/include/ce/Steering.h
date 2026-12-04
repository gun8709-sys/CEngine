#pragma once
#include <cstddef>
#include <functional>
#include <random>

#include "ce/Math.h"

// 조향 행동 (Craig Reynolds 식 steering behaviors). 물고기·새·군중처럼 "스스로 움직이는 개체" 의 기본 동작을 힘(가속도) 벡터로 돌려준다.
// 호출하는 쪽이 여러 힘에 가중치를 곱해 더한 뒤 Integrate 로 속도·위치를 갱신한다. 렌더·물리와 무관한 순수 함수 (스레드 안전).
//
//   steer::Agent a{ pos, vel, maxSpeed, maxForce };
//   Vec3 f = steer::Wander(a, wander, rng) * 0.6f + steer::Separation(a, near, n, 0.1f) * 1.5f + steer::Avoid(a, distField, 0.2f, 0.05f) * 3.0f;
//   steer::Integrate(a, f, dt);
namespace ce::steer {

struct Agent
{
    Vec3  pos;
    Vec3  vel;
    float maxSpeed = 1.0f; // m/s
    float maxForce = 2.0f; // m/s² (한 프레임 힘의 상한)
};

struct Neighbor
{
    Vec3 pos;
    Vec3 vel;
};

// 길이를 max 이하로 자른다
Vec3 Truncate(const Vec3& v, float max);

// 목표로 최고 속력으로 (원하는 속도 - 현재 속도)
Vec3 Seek(const Agent& a, const Vec3& target);
// 목표 근처에서 slowRadius 안으로 들어오면 느려지며 멈춘다
Vec3 Arrive(const Agent& a, const Vec3& target, float slowRadius);
// 위협에서 멀어진다 (panicRadius 밖이면 0). 가까울수록 세다
Vec3 Flee(const Agent& a, const Vec3& threat, float panicRadius);

// 배회: 앞쪽 원 위의 점을 조금씩 흔들며 따라간다 (부드러운 무작위 경로)
struct WanderState
{
    Vec3 local{ 1, 0, 0 }; // 원 위의 점 (단위 방향, 에이전트 진행 방향 기준이 아니라 월드 기준)
};
// radius: 원 반지름, distance: 앞으로 떨어진 거리, jitter: 초당 흔들림(라디안 비슷한 크기), verticalScale: 위아래 흔들림 비율 (0 = 수평만), up: 위 방향(단위, 기운 수조면 중력 반대)
Vec3 Wander(const Agent& a, WanderState& s, float radius, float distance, float jitter, float dt, std::mt19937& rng, float verticalScale = 0.3f, const Vec3& up = Vec3{ 0, 1, 0 });

// 무리 (neighbors 중 radius 안만 본다, 자기 자신이 섞여 있어도 거리 0 은 건너뛴다)
Vec3 Separation(const Agent& a, const Neighbor* n, size_t count, float radius);
Vec3 Alignment(const Agent& a, const Neighbor* n, size_t count, float radius);
Vec3 Cohesion(const Agent& a, const Neighbor* n, size_t count, float radius);

// 거리장 피하기: dist(p, &away) = p 에서 가장 가까운 장애물까지 거리, away = 멀어지는 방향(단위).
// 지금 위치와 진행 방향 lookAhead 앞 두 곳을 보고, margin 안으로 들어올수록 세게 밀어낸다. away 가 0 이면 up 쪽으로
using DistanceField = std::function<float(const Vec3& p, Vec3* away)>;
Vec3 Avoid(const Agent& a, const DistanceField& dist, float lookAhead, float margin, const Vec3& up = Vec3{ 0, 1, 0 });

// 힘을 maxForce 로 자르고 속도(maxSpeed 이하)·위치를 dt 만큼 진행
void Integrate(Agent& a, const Vec3& force, float dt);

// 방향 from 을 to 쪽으로 최대 maxRadians 만 돌린다 (둘 다 단위 벡터, 결과도 단위)
Vec3 TurnToward(const Vec3& from, const Vec3& to, float maxRadians);

} // namespace ce::steer
