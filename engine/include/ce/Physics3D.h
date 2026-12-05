#pragma once
#include <cstdint>
#include <vector>

#include "ce/Fluid.h"
#include "ce/Math.h"
#include "ce/Shapes3D.h"

// 작은 3D 강체 월드 (게임 이름 없는 범용). 일반 물리 엔진이 아니라 "작고 안정적인" 것이 목표:
//   형상: 구·상자·캡슐 (몸 하나에 최대 8개). 충돌: 동적끼리 + 정적 상자·삼각형 메시. 마찰·반발 있는 순차 임펄스, 수면(sleep).
//   고정 앵커: 몸의 한 점(로컬)을 루트 월드 점에 스프링으로 붙인다 (수초) — 흔들리고 되돌아온다.
//   부력: StepWithFluid 가 Fluid 에 몸을 등록·갱신하고 Step 후 부력·항력(FluidBodyOutput)을 몸에 가한다.
//     정책: 정적 몸(isStatic)도 Fluid 에 등록돼 물을 밀어내지만 힘은 받지 않는다. 앵커 몸은 중력을 받지 않으므로(스프링이 지탱)
//     중력과 짝인 부력은 주지 않고 항력(선·각)만 받는다. 일반 몸은 부력 + 이차 항력 + 부가 질량(0.5ρV) 을 받고,
//     압력 기울기(ρV·a_물)와 부가 질량의 물 가속도 a_물 = 수조 점의 강체 가속도 중 병진(SetFrame 선속도 변화) 성분과 회전 성분(α×r, ω×(ω×r))의 중력 방향 성분은 전부, 회전 성분의 수평 성분은 WaterFollow 배
//     (SetWaterFollow, 기본 1 = 물이 수조와 같이 강체 운동). 물속에서 잠든 몸은 유체 가속도가 잠들 때와 달라질 때만 깨어난다.
//   고속 몸: 투기 접촉 거리는 몸마다 max(4mm, (|v|+|ω|·크기)·h) 라 얇은 정적 메시·상자도 한 하위 스텝에 뚫지 못한다.
//   컨테이너 프레임: 월드 전체가 움직이는 컨테이너 안이면 SetFrame 으로 컨테이너 자세·속도·각속도를 주어 가짜 힘(관성력)을 몸에 가한다
//   (몸·정적 충돌체는 컨테이너 로컬 좌표로 푼다 — 뒤집어도 정적 충돌체와 같이 움직임).
//   결정론: 같은 입력·같은 순서면 같은 결과 (단일 스레드).
namespace ce {

struct Body3D
{
    // 입력 (설정)
    std::vector<Shape3D> shapes;
    float density = 500.0f;       // kg/m^3 → 질량 = density × 형상 부피 합, 관성은 형상에서 계산
    float buoyancyScale = 1.0f;   // 부력·부력 토크·부가 질량·관성력 부력에 곱하는 배율 (기본 1). 형상이 실제 부피보다 큰 «대체 상자» 일 때 질량(density)은 따로 정하고 부력 부피만 줄이는 데 쓴다
    float friction = 0.5f;
    float restitution = 0.1f;
    float linearDamping = 0.05f;
    float angularDamping = 0.1f;
    bool  isStatic = false;
    // 앵커: anchored 면 몸의 로컬 anchorPoint 를 anchorRoot(월드)에 스프링으로 묶는다
    bool  anchored = false;
    Vec3  anchorPoint{ 0, 0, 0 };
    Vec3  anchorRoot{ 0, 0, 0 };
    float anchorStiffness = 40.0f;    // 복원 가속 계수 (1/s^2)
    float anchorDamping = 4.0f;
    float anchorAngularStiffness = 20.0f; // 몸이 서 있던 자세(rotRest)로 돌아가려는 정도
    Quat  rotRest;                    // 앵커 기준 자세
    void* userData = nullptr;

    // 상태 (월드, 읽기·쓰기 가능: 꾸미기에서 끌어 놓을 때 직접 쓴다)
    Vec3 pos{ 0, 0, 0 };
    Quat rot;
    Vec3 linVel{ 0, 0, 0 };
    Vec3 angVel{ 0, 0, 0 };

    // 읽기 전용 결과
    float mass = 0;       // kg
    bool  sleeping = false;
    float submergedFraction = 0; // 마지막 StepWithFluid 결과
};

struct ContactInfo { int a = -1, b = -1; Vec3 point, normal; float depth = 0; };

class Physics3D
{
public:
    Physics3D();
    ~Physics3D();
    Physics3D(const Physics3D&) = delete;
    Physics3D& operator=(const Physics3D&) = delete;

    void SetGravity(const Vec3& g) { m_gravity = g; } // 컨테이너 로컬 기준이 아니라 "월드" 가속도 (기본 0,-9.81,0)
    // 컨테이너(월드에서 움직이는 상자) 프레임. 안 부르면 단위 프레임. 몸·정적 충돌체의 pos/rot 는 항상 컨테이너 로컬 좌표다.
    void SetFrame(const Vec3& pos, const Quat& rot, const Vec3& linVel, const Vec3& angVel);
    // 물이 수조의 «회전» 을 따라가는 비율 [0,1] (ApplyFluid 의 압력 기울기·부가 질량에 쓰는 물 가속도). 1(기본) = 물이 수조와 같이 강체 회전.
    // 병진 가속과 회전 가속의 중력 방향 성분은 늘 100% 따른다 (닫힌 수조의 물은 벽에 밀려 같이 가속하고, 바닥·수면 사이 물 기둥은 수직으로 따라간다). 정사각에 가까운 단면을 도는 수조 안의 물은 대부분 회전하지 않으므로(이상 유체) 1 보다 작게 둔다
    void  SetWaterFollow(float follow) { m_waterFollow = !(follow > 0.0f) ? 0.0f : (follow > 1.0f ? 1.0f : follow); }
    float WaterFollow() const { return m_waterFollow; }

    int  AddBody(const Body3D& b);          // id 반환
    void RemoveBody(int id);
    Body3D&       Get(int id);
    const Body3D& Get(int id) const;
    bool  Valid(int id) const;
    int   BodyCount() const;
    int   IdAt(int dense) const;            // 0..BodyCount-1 순회 (id 목록)

    // 정적 충돌체 (컨테이너 로컬). 몸 id 와 별개
    void ClearStatics();
    void AddStaticBox(const Vec3& center, const Vec3& half, const Quat& rot);
    void SetStaticMesh(const std::vector<Vec3>& verts, const std::vector<uint32_t>& indices);
    // 정적 상자 안쪽 한계 (컨테이너 벽): 이 상자 밖으로 몸이 못 나간다. 안 부르면 한계 없음
    void SetContainerHalf(const Vec3& half);

    void Step(float dt);                    // 고정 하위 스텝(1/120 s 이하)으로 나눠 푼다
    // 유체 연동: 몸을 fluid 에 등록·갱신하고 fluid.Step 은 호출자가 한다 — 아래 두 함수로 나눠 부른다
    //   1) PrepareFluid(fluid)   : 몸 상태를 fluid.SetBody 로 넣는다 (월드 좌표로 변환)
    //   2) fluid.Step(dt)
    //   3) ApplyFluid(fluid, dt) : fluid.GetBodyOutput 의 부력·항력을 몸에 속도로 적용하고 Step(dt) 로 적분한다
    void PrepareFluid(Fluid& fluid);
    void ApplyFluid(Fluid& fluid, float dt);

    // 질의
    float TotalKineticEnergy() const;
    const std::vector<ContactInfo>& LastContacts() const { return m_contacts; }
    // 광선: 가장 가까운 몸에 맞으면 true (컨테이너 로컬)
    bool Raycast(const Vec3& origin, const Vec3& dir, float maxDist, int& bodyId, float& dist) const;

private:
    struct Impl;
    Impl* m = nullptr;
    Vec3 m_gravity{ 0, -9.81f, 0 };
    float m_waterFollow = 1.0f;
    std::vector<ContactInfo> m_contacts;
};

} // namespace ce
