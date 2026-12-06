#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "ce/Math.h"
#include "ce/Shapes3D.h"

// 범용 연체(soft body) 모듈 — 젤리·물고기 같은 말랑한 몸 (게임 이름 없는 엔진 기능).
//   표현: 입자 + 제약. 메시를 덮는 규칙 3D 격자(삼각형-상자 분리축 판정으로 메시와 겹치는 셀 + 일반화 감김수로 안쪽 셀,
//         가장 큰 연결 덩어리만, 셀 질량은 실제로 찬 비율대로)나, 입자 + 사면체를 직접 받아 만든다.
//   풀이: XPBD (Macklin·Müller·Chentanez 2016) 를 고정 하위 스텝(기본 1/120 s)으로, 프레임당 하위 스텝 상한 있음
//         ("Small Steps in Physics Simulation", Macklin 등 2019).
//   제약: 거리(셀 모서리[·면 대각·몸 대각] / 사면체 모서리), 겹치는 군집별 형상 맞춤(Müller 등 2005, 회전은 극분해 —
//         Müller 등 2016), 부피 보존(사면체별 + 전체), 잡기(pin, 늘임 상한 있음). 감쇠는 전역과 상대(Müller 등 2007).
//         형상 맞춤은 XPBD λ 누적이 아닌 «비율(stiffness)» 이다: 반복마다 목표점 쪽으로 shapeStiffness 만큼 (군집 안 같은 비율 = 운동량 보존).
//   외력: 중력, 입자별 힘 콜백, 몸별 주변 유속장(선형 장 또는 군집 표본) 기준 비등방 선형 항력, 물(수면 높이) 잠김 비율에 따른
//         부력·항력, 움직이는 컨테이너 프레임의 관성력(Physics3D::SetFrame 과 같은 규칙, Froude–Krylov 일관).
//   충돌 표현 (메시 몸, 모두 셀 삼선형 매립 — 스키닝과 같은 가중치):
//         · 보이는 표면 표본(메시 정점): 컨테이너 벽·바닥·높이장(지형 법선으로 밀고 그 법선으로 마찰) — 무한 평면은 표면 점이 먼저 닿는다.
//         · 몸 안 구 프록시: 중심이 보이는 메시 안, 반지름 = 표면까지 거리, 탐욕 덮기로 보이는 표면의 정점·삼각형 변 중점·삼각형 안 점(무게중심과
//           세 점)이 어떤 구 표면에서 허용 오차 안 (틀 납작한 물고기: 표면 무작위 점 99% 가 허용 오차 안, 최대 ≈ 1.3배 — 얇은 테두리).
//           늘 몸 안이라 떨어진 물체를 미리 미는 일이 구조적으로 없고, 보이는 파고듦은 허용 오차로 묶인다
//           (낮은 속도 ≤ 0.3 m/s 에서 성립 — 충격 순간에는 셀 변형 때문에 그보다 더 파고들 수 있다. 두 몸끼리는 두 허용 오차의 합).
//           프록시 반지름은 둘레(자기 꼭짓점에 닿은 셀들)의 가장 작은 주 늘임(굽힌 휴지 / 원래 휴지 변형 기울기의 가장 작은 특이값, ≤ 1)만큼
//           줄여 근육으로 굽어 눌린 쪽에서도 밖으로 나가지 않는다 (충격 변형에는 줄이지 않는다 — 충돌 순간 구가 작아지면 관통이 커진다).
//           허용 오차는 틀 크기(scale)에 비례한다 (단위 길이 틀에서 정해져 함께 늘고 준다).
//           몸끼리(SoftBodyWorld, 구–구, 균등 해시 격자)와 충돌체(구·캡슐·상자, 중심 이전→현재 선분 판정)에 쓴다.
//         보정은 매립된 8 꼭짓점에 가중·역질량(질량 하한) 비율로 나눈다. 접촉마다 쿨롱 마찰: 정지 마찰은 위치 단계
//         (Macklin 등 2014 — 휴지 접촉(법선 상대 속도 < 0.1 m/s + |g|·h) 의 접선 이동 < μ·법선 보정이면 되돌림. 접촉 묶음(같은 충돌체·몸 쌍) 단위로
//         판정하고, 몸끼리 붙은 묶음은 두 접촉 조각 꼭짓점의 접선 이동을 질량 가중 공통 이동으로 맞춘다 — 환경 정지 마찰을 먼저 해 바닥에 붙은
//         꼭짓점은 고정), 운동 마찰은 속도 단계.
//         충돌체는 이전 자세(pos − linVel·h, angVel·h 만큼 되돌린 회전)에서 지금 자세로 움직인 것으로 보고 상대 경로를 판정한다.
//         상자는 가장 가까운 점(로컬 ±h 로 자름) 방향으로 거리 < r 일 때만 민다 (모서리·꼭짓점 유령 접촉 없음).
//         한계: 허용 오차보다 얇은 부분(지느러미 끝)은 덮이지 않아 충돌하지 않는다.
//   근육·조향: 휴지 형상 굽힘(진행파·정상파·치우침 곡률)으로 꼬리를 움직이고, 강체 구동(SetRigidDrive)은 몸 전체의 평균 선·각속도만
//         목표로 섞어 근육과 싸우지 않는다. RigidState(무게중심·속도·각속도·회전)와 RegionFrame(머리 부분의 안정된 자세) 제공.
//   표면: 렌더 정점 매립(격자 = 삼선형, 사면체 = 무게중심 좌표). 법선은 다시 계산 또는 원래 법선을 군집 회전으로 돌림.
//         부착점(눈·지느러미)과 표면 정점 잡기 지원.
//   좌표: 모든 위치·속도는 «시뮬레이션 공간»(보통 컨테이너 로컬). 컨테이너·높이장·수면·충돌체도 같은 공간이다.
//   결정론: 같은 입력·같은 호출 순서면 비트 단위로 같은 결과.
//   스레드: 단일 스레드 계약 — 한 몸·한 월드의 모든 호출과 콜백은 한 스레드에서 일어난다. 서로 다른 월드는 공유 상태가 없어 다른 스레드에서 돌려도 된다.
namespace ce {

enum class SoftVolumeMode : uint8_t
{
    None,            // 부피 제약 없음 (형상 맞춤만)
    Global,          // 몸 전체 부피 하나
    PerTet,          // 사면체마다
    PerTetAndGlobal, // 사면체마다 + 반복 끝에 전체 하나 (기본 — 충격 순간에도 총 부피 오차가 작다)
};

enum class SoftNormalMode : uint8_t
{
    Recompute,  // 변형된 삼각형에서 다시 계산 (매끈한 닫힌 메시)
    RotateRest, // 원래 법선을 국소 회전(군집 극분해)으로 돌림 — 각진 모서리·양면 지느러미가 검게 뒤집히지 않는다
};

struct SoftBodyParams
{
    // 젤리 물고기 기본값 (말랑함: 0.30 m/s 정면 접촉에 보이는 두께 8~15% 줄고 0.5 s 안에 ±5% 로 복원, 늘임 상한 1.35·0.5 s 복원, 부피 오차 < 5%).
    //   보정 조건: 틀 납작한 물고기 0.12 kg, 길이 0.15 m, 셀 L/7, SoftWorldParams::Game(), 벽에 등을 대고 0.30 m/s 접촉.
    //   값: distanceCompliance 0.3, shapeStiffness 0.005, volumeMode PerTetAndGlobal. 다른 크기·셀·질량이면 다시 맞춘다.
    // 게임 물고기의 추진은 SetRigidDrive·SetHeadingDrive(두뇌) 가 맡고 SoftBend 꼬리 굽힘은 보이는 변형이다
    static SoftBodyParams Jelly();
    float totalMass = 1.0f;            // kg (> 0). 격자는 셀이 실제로 찬 비율대로 꼭짓점에 나눈다
    // 시간 적분 (SoftBodyWorld 안에서는 월드 값이 쓰인다)
    float substep = 1.0f / 120.0f;     // 고정 하위 스텝 (s)
    int   maxSubsteps = 4;             // 프레임당 상한 (넘는 시간은 버린다)
    int   iterations = 2;              // 하위 스텝당 제약 반복
    // 거리·부피: XPBD 순응도 (m/N 계열, 0 = 단단함)
    float distanceCompliance = 2e-4f;
    float volumeCompliance = 0.0f;
    SoftVolumeMode volumeMode = SoftVolumeMode::PerTetAndGlobal;
    // 형상 맞춤 비율 (0..1, 반복마다 목표점 쪽으로 이만큼). λ 누적이 없어 실제 단단함은 하위 스텝·반복 수에 따라간다
    float shapeStiffness = 0.95f;
    // 감쇠 (1/s, 지수 — 하위 스텝 크기와 무관)
    float damping = 0.05f;             // 전역: 절대 속도
    float relativeDamping = 2.0f;      // 상대: 몸의 강체 운동에서 벗어난 성분
    float maxSpeed = 30.0f;            // 입자 속력 상한 (m/s)
    // 외력
    Vec3  gravity{ 0, -9.81f, 0 };     // 관성계(월드) 중력. 컨테이너 프레임이 돌면 로컬로 돌려 쓴다
    float densityRatio = 1.0f;         // 몸/물 밀도비. 물(SoftEnvironment::hasWater) 잠김만큼 부력·관성 물 효과 = 잠김/비율. 0 이하면 부력 없음
    // 내장 선형 항력: 가속 = k ⊙ (u − v), k 는 몸의 원래 휴지 형상 로컬 축별 (1/s), 국소 회전을 따라 돈다.
    //   u = 몸별 주변 유속(SetAmbientField / SetAmbientSampler, 없으면 0). 물이 있으면 잠김 비율만큼만
    Vec3  dragCoeff{ 0, 0, 0 };
    // 충돌
    float friction = 0.5f;             // 환경 접촉 마찰 계수 (충돌체가 따로 주면 그 값)
    float collisionMargin = 0.0f;      // 모든 입자 충돌 여유에 더하는 값 (m)
    bool  surfaceMargins = true;       // 메시 몸: 접촉 표현(보이는 표면 표본 + 몸 안 구 프록시)을 메시에서 만든다. false 면 사면체 몸처럼 입자 구
    // 잡기
    float pinMaxStretch = 1.35f;       // 잡은 입자와 그 입자에서 가장 먼 입자 사이 거리 ≤ 이 배수 × 휴지 거리 (목표점을 끌어당겨 자른다). ≤0 이면 제한 없음
};

// 메시 → 격자 만들기 설정
struct SoftLatticeDesc
{
    int   cellsX = 8, cellsY = 3, cellsZ = 2; // targetCellSize ≤ 0 일 때 셀 수
    float targetCellSize = 0.0f;               // > 0 이면 축마다 셀 수 = max(1, round(길이 / 이 값)) — 긴 축 기준 자동 분할
    Vec3  padding{ 0, 0, 0 };                  // 경계 상자를 축마다 넓힘 (m)
    float minThickness = 0.0f;                 // 어느 축이든 이보다 얇으면 이 두께로 (납작한 물고기)
    bool  insideTest = true;                   // 삼각형과 안 겹치는 셀도 중심이 메시 안(일반화 감김수 > 0.5)이면 남긴다 — 열린 지느러미 메시에도 안전
    int   diagonals = 0;                       // 거리 제약: 0 = 셀 모서리만(기본, 전단은 형상 맞춤이 막는다), 1 = + 면 대각, 2 = + 몸 대각
    bool  keepLargestComponent = true;         // 면으로 이어진 가장 큰 셀 덩어리만 남김
    int   fillSamples = 3;                     // 셀 찬 비율 표본 (축당, 3 → 27점). 질량 분배에 쓴다
    float proxyTolerance = 0.0f;               // 프록시 덮기 허용 오차 (m) — 보이는 파고듦 상한. 0 = 자동 min(3 mm, 0.15·가장 얇은 경계)
    int   maxProxies = 192;                    // 프록시 구 상한
    int   contactSamples = 512;                // 환경 접촉에 쓰는 보이는 표면 표본 수 (메시 정점에서 고름, 0 = 끔). 표본이 바닥·벽·충돌체에 닿아 보이는 메시에서 멈춘다
};

// 강체 충돌체 (월드 = pos + rot·(shape.center + shape.rot·로컬))
struct SoftCollider
{
    Shape3D shape;
    Vec3    pos{ 0, 0, 0 };
    Quat    rot;
    Vec3    linVel{ 0, 0, 0 };
    Vec3    angVel{ 0, 0, 0 };
    float   friction = -1.0f;   // <0 이면 몸의 friction
};

// 충돌·물·프레임 환경 (몸 단독 Step 은 몸의 것을, SoftBodyWorld 는 월드의 것을 쓴다)
struct SoftEnvironment
{
    bool useContainer = false;
    Vec3 containerMin{ -1, -1, -1 }, containerMax{ 1, 1, 1 };
    std::function<float(float x, float z)> height; // 지형 높이 y(x,z)
    float heightMaxHint = 1e30f;                 // 지형 최대 높이 (알면): 몸이 이보다 위면 높이장 판정을 건너뛴다
    std::vector<SoftCollider> colliders;         // 매 프레임 바꿔도 된다 (용량 재사용)
    // 물: 수면 아래 잠긴 비율(입자별, 수면 근처 한 셀 두께로 부드럽게)만큼 부력·항력. 물이 없으면 항력은 어디서나, 부력은 없음
    bool  hasWater = false;
    float waterLevel = 0.0f;                     // 수면 평면: dot(waterNormal, p) = waterLevel (기본 수평 y = level)
    Vec3  waterNormal{ 0, 1, 0 };                // 수면 평면 법선 (단위, 물 밖 방향). 기울어진 수조 수면을 콜백 없이
    std::function<float(float x, float z)> waterSurface; // 있으면 평면 대신 (입자마다 부른다 — 비싸다)
    // 컨테이너 프레임 (Physics3D::SetFrame 규칙: 위치는 로컬, 아래 값은 월드 축). 기본 = 정지
    Quat  frameRot;
    Vec3  frameLinAcc{ 0, 0, 0 };
    Vec3  frameAngVel{ 0, 0, 0 };
    Vec3  frameAngAcc{ 0, 0, 0 };
    float waterFollow = 1.0f; // 물이 수조 «회전» 의 수평 성분을 따라가는 비율 (Physics3D::SetWaterFollow 와 같은 뜻)
};

// 몸별 주변 유속 선형 장: u(p) = v0 + dvdx·(p−origin).x + dvdy·(p−origin).y + dvdz·(p−origin).z
struct SoftAmbientField
{
    Vec3 v0{ 0, 0, 0 }, origin{ 0, 0, 0 };
    Vec3 dvdx{ 0, 0, 0 }, dvdy{ 0, 0, 0 }, dvdz{ 0, 0, 0 };
};

// 휴지 형상 굽힘 (근육). 곡률 κ(s) = bias + amplitude · env(u) · 파동
//   진행파: sin(phase − 2π·s/wavelength) — phase 가 늘면 꼬리 쪽으로 흐른다 (머리 쪽으로 헤엄)
//   정상파(standing): sin(phase) · cos(2π·s/wavelength)
//   u = 0(머리)..1(꼬리), env 는 startFrac 부터 꼬리까지 0→1 선형. bias 는 몸 전체 고정 곡률 (선회). 머리 쪽 방향은 원래 축을 유지
struct SoftBend
{
    int   lengthAxis = 0;      // 0=x 1=y 2=z (휴지 형상 로컬)
    int   lateralAxis = 2;     // 휘는 방향 축
    bool  headAtMax = true;    // 길이 축의 큰 쪽이 머리 (기본 — 물고기 아트는 +X 가 머리)
    float amplitude = 0.0f;    // 최대 곡률 (1/m). 꼬리 끝 옆 진폭으로 정하려면 CurvatureForTipAmplitude
    float wavelength = 1.0f;   // 파장 (m)
    float phase = 0.0f;        // rad
    float startFrac = 0.3f;
    float bias = 0.0f;         // 고정 곡률 (1/m, +는 lateralAxis + 쪽으로 휨)
    bool  standing = false;

    // 꼬리 끝 옆 진폭(몸길이 비율 tipFrac) → amplitude. length = 몸 길이, 같은 wavelength·startFrac 기준 (위상 16개 중 최대)
    // 비용 약 40 µs (중심선 적분 64구간 × 위상 16 × 4회) — 마지막 입력 몇 개를 기억해 같은 값이면 바로 돌려준다 (프레임마다 불러도 된다)
    static float CurvatureForTipAmplitude(float tipFrac, float length, float wavelength, float startFrac);
};

struct SoftRigidState
{
    Vec3 com{ 0, 0, 0 };
    Vec3 vel{ 0, 0, 0 };
    Vec3 angVel{ 0, 0, 0 };
    Quat rot;              // 원래 휴지 형상 → 현재 최적 회전
};

struct SoftFrame
{
    Vec3 pos{ 0, 0, 0 };
    Quat rot;
};

class SoftBodyWorld;
class SoftBodyTemplate;

class SoftBody3D
{
public:
    SoftBody3D();
    ~SoftBody3D();
    SoftBody3D(SoftBody3D&&) noexcept;
    SoftBody3D& operator=(SoftBody3D&&) noexcept;
    SoftBody3D(const SoftBody3D&) = delete;
    SoftBody3D& operator=(const SoftBody3D&) = delete;

    // ── 만들기 (휴지 공간 = 입력 좌표, 만든 뒤 입자는 휴지 위치) ── 실패(빈 입력, totalMass ≤ 0)면 false. vertexStrideBytes = 정점 간격 (인터리브 버퍼)
    bool CreateFromMesh(const Vec3* verts, int vertCount, const uint32_t* indices, int indexCount,
                        const SoftLatticeDesc& lattice, const SoftBodyParams& params, size_t vertexStrideBytes = sizeof(Vec3));
    bool CreateFromTets(const Vec3* particles, int particleCount, const int* tets, int tetCount, const SoftBodyParams& params);
    // 틀에서 만들기 (O(입자 수)): 크기 = scale × 단위 길이 (원래 크기 = tpl.SourceLength()). 질량은 params.totalMass. 표면 0 = 틀 메시
    bool CreateFromTemplate(const SoftBodyTemplate& tpl, float scale, const SoftBodyParams& params);
    // 만들기 성공 여부. 옮겨진(moved-from) 몸에도 안전하게 false. 그런 몸에서 SetPose 는 무시되고 Create* 로 다시 만들 수 있다 —
    // 그 밖의 호출은 다시 만든 뒤에만
    bool Valid() const;

    SoftBodyParams&       Params();
    const SoftBodyParams& Params() const;
    SoftEnvironment&      Environment(); // 단독 Step 용

    // ── 진행 ──
    void Step(float dt);                 // 단독 (몸끼리 충돌 없음). 월드에 넣었으면 SoftBodyWorld 만 부른다
    void StepExact(float h, int substeps); // 하위 스텝 h 를 정확히 n 번 (자체 고정 스텝을 가진 호출자용, 누적 시간 무시)
    // 휴지 형상을 rot 로 돌려 pos(휴지 무게중심이 갈 곳)에 놓고 속도 0. 잡기는 모두 풀린다
    void SetPose(const Vec3& pos, const Quat& rot = {});
    void AddVelocity(const Vec3& dv);
    void SetVelocity(const Vec3& v);

    // ── 콜백·유속 ──
    using ForceFn = std::function<void(const SoftBody3D& body, Vec3* forces)>; // 하위 스텝마다, forces 는 0 으로 채워져 ParticleCount() 개 (N)
    using AmbientFn = std::function<Vec3(const Vec3& pos)>;
    using SubstepFn = std::function<void(SoftBody3D& body, float time, float h)>;
    void SetForceCallback(ForceFn fn);
    void SetAmbientField(const SoftAmbientField& field); // 선형 장 (콜백 없음, 가장 싸다)
    void SetAmbientSampler(AmbientFn fn);                // 프레임(Step/StepExact 호출)마다 군집 중심에서 한 번씩만 부른다
    void ClearAmbient();
    void SetSubstepCallback(SubstepFn fn);

    // ── 휴지 형상 (실행 중 바꿔도 된다) ──
    void SetRestShapeBend(const SoftBend& bend);
    void SetRestPositions(const Vec3* rest);
    void ResetRestShape();

    // ── 강체 구동·상태 ── (조향: 몸 전체 평균 선속도·각속도만 목표로 지수 혼합 — 변형(근육)은 건드리지 않는다)
    void SetRigidDrive(const Vec3& targetVel, const Vec3& targetAngVel, float kLin, float kAng); // k: 1/s
    void ClearRigidDrive();
    // 머리 방향 구동: 부분(region) 의 +x(앞)·+y(위) 축을 fwd·up 으로 돌리는 각속도 = k·오차 (1/s) 를 강체 구동 각속도 목표로 쓴다
    // 켜져 있으면 SetRigidDrive 의 각속도 목표를 덮어쓴다 (선속도 목표는 그대로)
    void SetHeadingDrive(int region, const Vec3& fwd, const Vec3& up, float k);
    void ClearHeadingDrive();
    const SoftRigidState& RigidState() const; // 하위 스텝마다 갱신
    // 부분 자세 (예: 머리 30%): 원래 휴지 형상의 axis 좌표 비율 [fromFrac, toFrac] 입자. 반환 = 부분 id
    int       DefineRegion(int axis, float fromFrac, float toFrac);
    SoftFrame RegionFrame(int region) const; // 부분 무게중심과 원래 휴지 → 현재 최적 회전

    // ── 잡기 ── (XPBD 점 제약. compliance 0 = 딱 붙음. 목표점은 Params().pinMaxStretch 로 잘린다)
    int  Pin(int particle, const Vec3& target, float compliance = 0.0f);
    int  PinNearest(const Vec3& point, float compliance = 0.0f);
    int  PinEmbedded(int surface, int vertex, const Vec3& target, float compliance = 0.0f); // 표면 정점 (매립 가중 입자들을 같이 끈다)
    void SetPinTarget(int pin, const Vec3& target);
    void Release(int pin);
    void ReleaseAll();
    int  PinParticle(int pin) const; // 주 입자, 없으면 -1

    // ── 상태 ──
    int          ParticleCount() const;
    const Vec3*  Positions() const;
    const Vec3*  Velocities() const;
    const Vec3*  RestPositions() const;
    const Vec3*  OrigRestPositions() const;
    const float* Immersion() const;        // 입자별 잠김 0..1 (마지막 하위 스텝)
    float        ParticleMass(int i) const;
    int          ProxyCount() const;                         // 몸 안 구 프록시 수
    void         GetProxy(int k, Vec3& center, float& radius) const; // 현재 중심·반지름
    float        ProxyTolerance() const;                     // 덮기 허용 오차 (m)
    int          SurfaceSampleCount() const;
    float        RestLength() const;
    float        Time() const;
    int          LastSubsteps() const;
    int          RecoveredCount() const;   // NaN·무한대로 이전 위치로 되돌린 횟수

    // ── 표면 ──
    // weld = 같은 위치 정점의 법선 공유 (Recompute 모드). restNormals 는 RotateRest 모드용 (없으면 휴지 형상에서 계산)
    // 매립 가중치는 셀 안으로 잘린다 (외삽 없음). 셀 밖이라 잘린 정점 수 = SurfaceClampedCount
    int  BindSurface(const Vec3* restVerts, int vertCount, const uint32_t* indices, int indexCount,
                     bool weld = true, const Vec3* restNormals = nullptr, size_t vertexStrideBytes = sizeof(Vec3), size_t normalStrideBytes = sizeof(Vec3));
    // SkinSurface 는 내부 임시 버퍼를 쓴다 — const 이지만 한 몸에 대해 여러 스레드에서 동시에 부르면 안 된다
    void SkinSurface(int surface, Vec3* outPositions, Vec3* outNormals, size_t strideBytes = sizeof(Vec3),
                     SoftNormalMode mode = SoftNormalMode::Recompute) const;
    int  SurfaceVertexCount(int surface) const;
    int  SurfaceClampedCount(int surface) const;
    int  BindPoint(const Vec3& restPos, const Quat& restRot = {});   // 부착점 (원래 휴지 공간)
    void EvalPoint(int point, Vec3& pos, Quat& rot) const;

    // ── 진단 ──
    float Volume() const;
    float RestVolume() const;
    float KineticEnergy() const;
    float MaxStrain() const;
    Vec3  CenterOfMass() const;
    Vec3  AverageVelocity() const;
    float MaxSpeed() const;
    float ShapeError() const;      // 현재 휴지 형상을 최적 강체 정렬했을 때 입자 최대 어긋남 (m)
    Quat  BestFitRotation() const;
    int   InvertedTetCount() const; // 부피가 0 이하로 뒤집힌 사면체 수

private:
    friend class SoftBodyWorld;
    struct Impl;
    std::unique_ptr<Impl> m;
};

struct SoftWorldParams
{
    // 게임 기본값: 추가 접촉 패스 1, 패스당 접촉 상한 512, 환경 충돌은 마지막 반복에만, 전체 부피는 하위 스텝 끝에 한 번
    static SoftWorldParams Game();
    float substep = 1.0f / 120.0f;
    int   maxSubsteps = 4;
    int   iterations = 2;
    bool  softContacts = true;
    int   contactPasses = 2;      // 반복 뒤 몸끼리 접촉만 더 푸는 횟수 (그 뒤 환경 충돌 한 번 더). Game() 은 1
    float softFriction = 0.3f;
    int   maxSoftContactsPerPass = 4096; // 한 번에 처리하는 몸끼리 접촉 상한 (몰려도 비용 상한). 넘쳐 건너뛴 프록시 수는 LastDroppedContacts
    bool  collideEveryIteration = true;  // false 면 환경 충돌을 하위 스텝의 마지막 반복(+끝 투영)에서만 — 싸지만 빠른 몸·얇은 장식에 덜 견고
    bool  globalVolumeFinalOnly = false; // true 면 전체 부피 투영을 반복마다 하지 않고 하위 스텝 끝에 한 번만
};

using SoftHandle = uint32_t; // 0 = 무효. 제거·Clear 해도 다른(옛) 핸들이 다시 유효해지지 않는다 (슬롯 세대 증가)
constexpr SoftHandle kInvalidSoftHandle = 0;

// 여러 연체를 같은 하위 스텝으로 함께 풀고 몸끼리 충돌을 처리한다.
// 구조 변경(Add/Remove/Clear)은 Step 중(콜백 안)에 불러도 된다 — 그 Step 이 끝난 뒤 적용된다 (Add 는 핸들을 바로 주지만 다음 Step 부터 돈다).
// 한계: 몸 4095개, 몸당 입자 2^20 개, 슬롯 65535개.
class SoftBodyWorld
{
public:
    SoftBodyWorld();
    ~SoftBodyWorld();
    SoftBodyWorld(const SoftBodyWorld&) = delete;
    SoftBodyWorld& operator=(const SoftBodyWorld&) = delete;

    SoftHandle  Add(SoftBody3D&& body);         // 한계 초과면 kInvalidSoftHandle
    bool        Remove(SoftHandle h);
    bool        Valid(SoftHandle h) const;
    SoftBody3D* Get(SoftHandle h);
    void        Clear();
    int         BodyCount() const;              // 순회: 추가 순서 (제거해도 나머지 순서 유지)
    SoftBody3D& BodyAt(int dense);
    SoftHandle  HandleAt(int dense) const;

    SoftWorldParams& Params() { return m_params; }
    SoftEnvironment& Environment() { return m_env; }
    // 컨테이너 프레임 — Physics3D::SetFrame 과 같은 뜻: 자세·선속도·각속도(월드 축). 가속도는 호출 사이 누적 Step 시간으로 미분한다
    void SetFrame(const Vec3& pos, const Quat& rot, const Vec3& linVel, const Vec3& angVel);
    // 가속도를 직접 줄 때 (월드 축): 회전, 선가속도, 각속도, 각가속도
    void SetFrameAccel(const Quat& rot, const Vec3& linAcc, const Vec3& angVel, const Vec3& angAcc);

    void Step(float dt);
    void StepExact(float h, int substeps);
    int  LastSubsteps() const { return m_lastSubsteps; }
    int  LastSoftContacts() const { return m_lastContacts; } // 마지막 Step 의 (몸·입자 쌍 기준 중복 없는) 접촉 수 합
    int  LastDroppedContacts() const { return m_lastDropped; } // 마지막 Step 에서 상한(maxSoftContactsPerPass) 때문에 몸끼리 검사를 건너뛴 프록시 수 (패스 합)

private:
    struct Slot { std::unique_ptr<SoftBody3D> body; uint32_t gen = 1; };
    struct SoftContact;
    struct SoftStick;
    void Substep(float h);
    void SolveSoftContacts(bool rebuild);
    void ApplyPending();

    std::vector<Slot>     m_slots;
    std::vector<uint32_t> m_dense;   // 살아 있는 슬롯 (추가 순서)
    std::vector<uint32_t> m_free;
    SoftWorldParams m_params;
    SoftEnvironment m_env;
    float m_accum = 0;
    int   m_lastSubsteps = 0;
    int   m_lastContacts = 0;
    int   m_lastDropped = 0;
    uint32_t m_substepCounter = 0;
    // Step 중 구조 변경 대기열
    bool m_stepping = false;
    bool m_pendingClear = false;
    std::vector<uint32_t> m_pendingAdd;    // 슬롯
    std::vector<uint32_t> m_pendingRemove; // 핸들 (세대 포함 — Clear 뒤 옛 핸들은 무효로 무시)
    // SetFrame(속도) 미분 상태
    bool  m_frameHave = false;
    Vec3  m_frameLin{ 0, 0, 0 }, m_frameAng{ 0, 0, 0 };
    float m_frameAccum = 0;
    // 하위 스텝 공용 버퍼 (용량 재사용)
    std::vector<SoftContact> m_contacts;
    std::vector<SoftStick> m_sf; std::vector<uint64_t> m_sfKey; std::vector<Vec3> m_sfNrm, m_sfU; std::vector<float> m_sfT, m_sfN, m_sfW; // 몸끼리 정지 마찰 (재사용)
    std::vector<float>       m_bodyBox; // 몸별 경계 상자 (몸끼리 후보 거르기)
    // 프록시 접촉 버퍼 (m_sPos = 중심, m_sDen = 반지름)
    bool                     m_inStep = false;
    std::vector<Vec3>        m_sPos;
    std::vector<float>       m_sDen;
    std::vector<float>       m_sMot; // 프록시 중심이 이번 하위 스텝에 움직인 거리 (선분 판정·후보 거르기)
    std::vector<int>         m_sBodyOff;
    std::vector<uint32_t>    m_sOwner, m_sStart, m_sItems, m_sKey, m_sCur;
    std::vector<uint8_t>     m_sLater; // 프록시가 뒤 번호 몸 상자와 겹치나 (아니면 쌍 찾기 생략)
    struct EnvCacheHolder;
    std::unique_ptr<EnvCacheHolder> m_cache;
};

// 미리 만든 연체 틀 (단위 길이 = 가장 긴 경계 1). 같은 물고기를 여러 마리 만들 때 격자·여유·표면 매립을 한 번만 계산한다
class SoftBodyTemplate
{
public:
    SoftBodyTemplate();
    ~SoftBodyTemplate();
    SoftBodyTemplate(SoftBodyTemplate&&) noexcept;
    SoftBodyTemplate& operator=(SoftBodyTemplate&&) noexcept;
    bool  Valid() const;
    float SourceLength() const; // 원래 메시의 가장 긴 경계 (m) — 원래 크기로 만들려면 scale = 이 값
    int   ParticleCount() const;
private:
    friend bool BuildSoftBodyTemplate(const Vec3*, int, const uint32_t*, int, const SoftLatticeDesc&, SoftBodyTemplate&, size_t, const Vec3*, size_t, bool);
    friend class SoftBody3D;
    std::unique_ptr<SoftBody3D> m_body; // 단위 길이·질량 1
    float m_srcLength = 0;
};
// 메시(정점 stride 바이트)로 틀을 만든다. 같은 메시를 표면 0 으로 매립해 둔다 (CreateFromTemplate 뒤 SkinSurface(0, ...)).
// desc.targetCellSize·padding·minThickness·proxyTolerance 는 원래 크기(m) 기준 (프록시 허용 오차는 CreateFromTemplate 의 scale 에 비례해 바뀐다).
// 스레드 안전: 전역 상태가 없어 서로 다른 out 으로 여러 스레드에서 동시에 불러도 된다 (게임 로딩 스레드에서 미리 만들기)
bool BuildSoftBodyTemplate(const Vec3* verts, int vertCount, const uint32_t* indices, int indexCount, const SoftLatticeDesc& desc,
                           SoftBodyTemplate& out, size_t vertexStrideBytes = sizeof(Vec3),
                           const Vec3* normals = nullptr, size_t normalStrideBytes = sizeof(Vec3), bool weld = true); // 표면 0 의 원래 법선·용접 (BindSurface 와 같은 뜻)

} // namespace ce
