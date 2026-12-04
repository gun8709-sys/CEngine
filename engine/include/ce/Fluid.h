#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "ce/Math.h"
#include "ce/Shapes3D.h"

// 입자 유체 (PBF: Position Based Fluids, Macklin & Müller 2013). 게임 이름 없는 범용 기능.
//   컨테이너: 방향이 있는 상자(안쪽 반길이). 어떤 자세로 돌려도(뒤집어도) 되고, 빠르게 흔들어도 새지 않는다.
//             세계 좌표에서 계산하고 벽이 움직인다: SetContainerPose 가 목표 자세를 주면 Step 의 하위 스텝마다 이전→목표를 보간한
//             벽 자세를 쓰고, 입자는 매 하위 스텝 컨테이너 로컬에서 상자 안으로 투영된다 (터널링 없음, 벽 속도가 입자에 전달됨).
//   정적 충돌체: 컨테이너 로컬 좌표의 상자 목록·삼각형 메시 (지형). 컨테이너와 함께 움직인다.
//   강체 연동: 몸마다 형상 목록·자세·속도를 넣으면 (SetBody) 입자가 형상 밖으로 밀려나 물이 밀려나고(변위),
//             몸이 받는 부력·항력·양력 없는 감쇠 힘/토크를 계산해 돌려준다 (GetBodyOutput). 입자→몸 충돌 반작용은 더하지 않는다 (부력과 이중 계산 방지).
//   입력 검증: 비유한(NaN/무한) 몸·자세·충격은 무시하고 이전 값을 유지한다. 입자 위치가 비유한이 되면 이전 위치로 되돌린다.
//   부력·항력: 중력축 수직 2D 높이장(Step 끝에 한 번 O(N))으로 샘플마다 O(1) 수면 조회, 몸 단위 병렬. 바닥에 납작한 몸도 잠긴 것으로 센다.
//   병렬: ce::Jobs::ParallelFor. 같은 seed·같은 입력이면 결과가 같다 (스레드 수와 무관 — 입자별 계산은 이웃 순서에 의존하지 않게 정렬한다).
//   단위: m, s, kg. 물 밀도 1000.
namespace ce {

struct FluidParams
{
    int      targetParticles = 4000;    // 물 부피를 이 개수로 채운다 (간격은 부피에서 역산)
    float    gravity = 9.81f;           // m/s^2, 방향은 SetGravity
    int      solverIterations = 3;
    float    maxSubstepDt = 1.0f / 240.0f; // Step 이 이보다 길면 나눈다
    int      maxSubsteps = 8;
    float    viscosity = 0.02f;         // XSPH
    float    cohesion = 0.0f;           // 표면 장력 느낌 (0 = 끔)
    float    restDensity = 1000.0f;
    float    smoothingFactor = 2.2f;    // 커널 반경 = 간격 × 이 값
    float    wallFriction = 0.02f;
    float    maxSpeed = 6.0f;           // 입자 속도 상한 (m/s)
    uint32_t seed = 1;                  // 초기 배치 지터
};

// 컨테이너 자세 (세계). 안쪽 반길이 half 는 Init 에서 정한다
struct FluidPose
{
    Vec3 pos{ 0, 0, 0 };
    Quat rot;
};

struct FluidBodyInput
{
    Vec3  pos{ 0, 0, 0 };   // 세계
    Quat  rot;
    Vec3  linVel{ 0, 0, 0 };
    Vec3  angVel{ 0, 0, 0 };
    std::vector<Shape3D> shapes; // 최대 8개
    float density = 500.0f; // kg/m^3. 질량 추정(항력의 암묵 적분 한계)에만 쓴다. 질량은 호출자(Physics3D)가 쥔다
    // false 면 입자만 밀어내고 부력·항력을 계산하지 않는다 (정적 몸: 물은 밀어내되 힘은 받지 않음). 기본 true
    bool  needOutput = true;
};

struct FluidBodyOutput
{
    Vec3  force{ 0, 0, 0 };   // 세계 N (부력 + 항력 = buoyancy + drag)
    Vec3  torque{ 0, 0, 0 };  // 세계 N·m, 몸 pos 기준 (buoyancyTorque + dragTorque)
    float submergedFraction = 0; // 0..1 (형상 부피 중 물에 잠긴 비율)
    float submergedVolume = 0;   // m^3
    Vec3  fluidVelocity{ 0, 0, 0 }; // 몸 중심 근처 물 속도
    // 추가 출력 (force/torque 의 성분과 호출자가 관성력·부가질량을 보정할 때 쓰는 값)
    Vec3  buoyancy{ 0, 0, 0 };       // 부력 (중력 방향 기준)
    Vec3  drag{ 0, 0, 0 };           // 항력: ½ρ·Cd·A·|v_rel|·v_rel + 점성 항 (한 스텝에 상대 속도를 못 뒤집게 암묵 적분)
    Vec3  buoyancyTorque{ 0, 0, 0 };
    Vec3  dragTorque{ 0, 0, 0 };
    float fluidDensity = 0;          // 물 밀도 (restDensity)
    float addedMass = 0;             // 부가 질량 0.5·ρ·V_wet (kg)
};

// 바깥 힘 (파도·해류): 컨테이너 로컬 위치와 시뮬레이션 시각(s)을 받아 가속도(m/s^2, 컨테이너 로컬)를 돌려준다.
// 입자 병렬 계산 안에서 불리므로 스레드 안전해야 한다 (읽기만 하는 순수 함수)
using FluidForceFn = std::function<Vec3(const Vec3& localPos, float time)>;

class Fluid
{
public:
    Fluid();
    ~Fluid();
    Fluid(const Fluid&) = delete;
    Fluid& operator=(const Fluid&) = delete;

    // half = 컨테이너 안쪽 반길이 (m). fillHeight = 컨테이너가 똑바로 섰을 때 물 높이 (바닥에서, m).
    // 정적 충돌체가 먼저 설정돼 있으면 그 안쪽을 피해 채운다 (정적 충돌체 설정 후 Init 을 부르는 순서도 허용: Init 이 다시 채운다)
    void Init(const FluidParams& p, const Vec3& half, float fillHeight);
    void Reset(); // 입자를 처음 배치로 되돌리고 속도 0, 시각 0

    void SetContainerPose(const FluidPose& target); // 다음 Step 이 이 자세로 간다. 처음 부르면 순간 이동 (속도 0)
    void TeleportContainer(const FluidPose& pose);  // 보간 없이 (입자도 같이 옮겨진다)
    void SetGravity(const Vec3& dir);               // 단위 벡터 (기본 0,-1,0 세계). 크기는 params.gravity
    void SetExternalForce(FluidForceFn fn);         // nullptr = 없음
    // 세계 점 worldPos 반경 radius 안의 입자에 속도 deltaVelocity 를 거리 가중(1-d/r)^2 로 더한다 (탭·항적 같은 순간 충격). 결정론적, maxSpeed 로 자른다
    void ApplyImpulse(const Vec3& worldPos, float radius, const Vec3& deltaVelocity);

    // 정적 충돌체 (컨테이너 로컬)
    struct StaticBox { Vec3 center; Vec3 half; Quat rot; };
    void ClearStatics();
    void AddStaticBox(const StaticBox& b);
    // 삼각형 메시 (로컬, 인덱스 3개씩). 두 면 모두 막는다 (얇은 껍질도 새지 않게)
    void SetStaticMesh(const std::vector<Vec3>& verts, const std::vector<uint32_t>& indices);

    // 강체 연동. id 는 AddBody 가 준다
    int  AddBody();
    void RemoveBody(int id);
    void SetBody(int id, const FluidBodyInput& in);
    const FluidBodyOutput& GetBodyOutput(int id) const; // 마지막 Step 결과

    void Step(float dt);

    // 질의 (세계 좌표)
    bool  InWater(const Vec3& p) const;        // 그 점 근처에 물 입자 밀도가 기준 이상인가
    float Density(const Vec3& p) const;        // 0..~1.2 (기준 밀도 비율)
    Vec3  Velocity(const Vec3& p) const;       // 근처 입자 평균 속도 (물이 없으면 0)
    float SurfaceHeightAlong(const Vec3& p, const Vec3& dirUp) const; // p 를 지나는 dirUp 방향 직선에서 가장 높은 입자 높이 (물 없으면 -1e9)

    // 입자 읽기 (렌더·시험)
    uint32_t               ParticleCount() const;
    const std::vector<Vec3>& Positions() const;   // 세계
    const std::vector<Vec3>& Velocities() const;  // 세계
    float ParticleSpacing() const;
    float ParticleVolume() const;   // 입자 하나가 나타내는 부피 m^3
    float WaterVolume() const;      // 입자 수 × 입자 부피 (보존량 — 새는지는 CountOutside 로)
    // 컨테이너 안쪽(여유 포함) 밖으로 나간 입자 수. 새면 0 이 아니다
    uint32_t CountOutside(float margin = 0.0f) const;
    const FluidPose& ContainerPose() const;
    Vec3 ContainerHalf() const;
    float Time() const;
    // 측정 (최근 Step): 평균 이웃 밀도 비율, 한 Step ms
    float AvgDensityRatio() const;
    float LastStepMs() const;

private:
    struct Impl;
    Impl* m;
};

} // namespace ce
