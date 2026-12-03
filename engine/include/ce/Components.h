#pragma once
#include "ce/Camera.h"
#include "ce/AssetRef.h"
#include "ce/GameObject.h"

// 엔진 기본 컴포넌트 모음. 새 컴포넌트를 만들 때 이 파일의 패턴(CE_CLASS + CE_IMPLEMENT_CLASS)을 따른다.

namespace ce {

enum class MeshShape : int { Cube = 0, Sphere = 1, Plane = 2, Cylinder = 3 };

// 기본 도형 메시를 그린다 (Unity MeshFilter+MeshRenderer / UE StaticMeshComponent 대응).
// 도형은 모두 1m 크기(정육면체 -0.5..0.5, 구 지름 1, 평면 1x1, 원기둥 지름 1·높이 1) — 크기는 Transform 스케일로
class MeshRenderer : public Component
{
    CE_CLASS(MeshRenderer, Component)
public:
    MeshShape shape = MeshShape::Cube;
    Color     color{ 0.8f, 0.8f, 0.8f, 1.0f };
    // PBR 재질 (금속성·거칠기 워크플로)
    float     metallic = 0.0f;
    float     roughness = 0.55f;
    Color     emissive{ 0, 0, 0, 1 };
    float     emissiveIntensity = 0.0f;
    AssetRef  material;   // 머티리얼 애셋 (지정하면 위 색·재질 값 대신 사용)

    // 로컬 공간 경계 상자 (선택·피킹용)
    void LocalBounds(Vec3& mn, Vec3& mx) const;
};

// 월드 공간 회전 상자 (OBB): 중심 c, 정규화된 세 축 axis[i], 각 축 방향 반 길이 half[i]
struct Obb
{
    Vec3 c;
    Vec3 axis[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    Vec3 half;
};

// 상자 충돌체 (Unity BoxCollider). 1인칭 컨트롤러는 회전을 반영한 OBB 로, 2D 플랫포머는 월드 AABB 로 충돌한다
class BoxCollider : public Component
{
    CE_CLASS(BoxCollider, Component)
public:
    Vec3 center{ 0, 0, 0 };
    Vec3 size{ 1, 1, 1 };

    void WorldAabb(Vec3& mn, Vec3& mx) const; // 회전한 8 꼭짓점의 월드 AABB (2D 플랫포머용)
    void WorldObb(Obb& out) const;            // 월드 OBB. 스케일은 반 길이에 접어 넣고 전단은 무시
    void DrawGizmos(DebugLines& lines, bool selected) const override;
    bool IsCollisionGizmo() const override { return true; }
};

// 방향광 (태양). 오브젝트의 -Z(앞) 방향으로 빛이 나간다. 첫 번째로 찾은 것만 쓴다
class DirectionalLight : public Component
{
    CE_CLASS(DirectionalLight, Component)
public:
    Color color{ 1.0f, 0.96f, 0.88f, 1.0f };
    float intensity = 1.0f;

    Vec3 Direction() const; // 빛이 나가는 방향 (정규화)
    void DrawGizmos(DebugLines& lines, bool selected) const override;
};

// 점광원 (거리 감쇠, 그림자 없음). 화면에 가까운 것부터 최대 8개까지 적용
class PointLight : public Component
{
    CE_CLASS(PointLight, Component)
public:
    Color color{ 1.0f, 0.85f, 0.6f, 1.0f };
    float intensity = 4.0f;
    float range = 8.0f;
    void DrawGizmos(DebugLines& lines, bool selected) const override;
};

enum class CameraProjection : int { Perspective = 0, Orthographic = 1 };

// 게임 카메라. 플레이 시 primary 인 것 중 첫 번째(없으면 아무거나 첫 번째)로 화면을 그린다
class CameraComponent : public Component
{
    CE_CLASS(CameraComponent, Component)
public:
    CameraProjection projection = CameraProjection::Perspective;
    float fovDeg = 60.0f;
    float orthoSize = 5.0f; // 직교: 화면 세로 절반의 월드 크기(m)
    float nearClip = 0.05f;
    float farClip = 1000.0f;
    bool  primary = true;

    void ApplyTo(Camera& cam) const;
    void DrawGizmos(DebugLines& lines, bool selected) const override;
};

// 1인칭 플레이어 이동 (UE Character + PlayerController 단순화).
//   마우스: 시점 / W·A·S·D: 이동 / Shift: 달리기 / Space: 점프
// 오브젝트 위치 = 발 위치. 자식(또는 자신)의 CameraComponent 오브젝트 X 회전을 시점 상하로 쓴다.
// 몸은 똑바로 선 축 정렬 상자(반경, 키)이고 BoxCollider 의 회전 OBB 와 SAT(분리축) 로 겹침·최소 이동 벡터를 구해 충돌한다.
// 한 Tick 의 이동은 반경의 절반 이하씩 나눠(서브스텝) 얇은 벽을 뚫지 않게 하고, 각 걸음마다 겹침을 풀어 낸다:
//   바닥(법선 y >= cos(maxSlopeDeg)): 수직으로 밀어 올려 경사에서 미끄러지지 않고 선다. 천장(법선 y <= -0.7): 법선 방향으로 밀고 머리를 부딪힌다.
//   그 밖의 벽·가파른 경사: 법선 방향으로 밀어 벽을 따라 미끄러지고, 가파른 경사는 중력으로 흘러내린다 (이어받은 속도에서 벽 쪽 성분을 뺀다).
// 걷다가 바닥이 살짝 멀어지면(내리막 경사 등) 짧게 아래로 시험 이동해 닿으면 붙인다. 월드 KillZ 아래로 떨어지면 시작 위치로 돌아간다.
// 움직이는·회전하는 발판: 밟은 충돌체의 지난 Tick 대비 강체 이동(위치+회전, 스케일 변화는 무시)만큼 함께 옮겨지고 시점 yaw 도 같이 돈다
// (50m/s 넘으면 순간 이동으로 봄). 움직여 파고든 충돌체는 그 충돌체가 몸 쪽으로 움직인 거리 안에서만 SAT 최소 이동 벡터로 밀어낸다
// (벽과 사이에 끼면 그 충돌체가 몸을 지나가게 둠). 땅에 서 있을 때 걸어서 stepHeight 이하 턱은 프레임률과 무관하게 올라서고, 더 높으면 벽이다.
// 벽·가파른 경사는 법선의 수평 성분 방향으로 민다. 뛰거나 걸어 나가면 발판의 속도(회전 접선 포함)를 이어받는다
class FirstPersonController : public Component
{
    CE_CLASS(FirstPersonController, Component)
public:
    float walkSpeed = 4.5f;
    float runMultiplier = 2.0f;
    float jumpSpeed = 6.5f;
    float gravity = 18.0f;
    float lookSensitivity = 0.15f; // 도/픽셀
    float radius = 0.3f;
    float height = 1.8f;
    float maxSlopeDeg = 45.0f; // 이보다 완만한 경사는 걸어 올라가고 서 있을 수 있다 (더 가파르면 미끄러진다). 0~80
    float stepHeight = 0.3f;   // 땅에 서 있을 때 수평 이동으로 자동으로 오를 수 있는 턱 높이(m). 이보다 높으면 벽

    void BeginPlay() override;
    void Tick(float dt) override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;
    bool IsCollisionGizmo() const override { return true; }

    bool  OnGround() const { return m_onGround; }
    // 지금 밟고 있는 충돌체의 오브젝트 ID (없으면 0). 움직이는 발판이면 그 이동만큼 함께 옮겨진다
    uint64_t GroundObjectId() const { return m_onGround ? m_groundObj : 0; }

private:
    // 충돌 상자 월드 OBB 와 그 AABB(넓은 범위 걸러내기용). Tick 마다 한 번 계산.
    // key = 충돌체 컴포넌트 (지난 프레임 위치와 짝짓기용, 역참조하지 않음)
    struct Box { Obb obb; Vec3 mn, mx; const void* key = nullptr; uint64_t objId = 0; bool ancestor = false; }; // ancestor = 플레이어의 조상(부모 발판)
    // 이동 종류: 일반(발판 따라가기·점프 상승 등) / 수평 이동(땅에 서 있으면 stepHeight 이하 턱은 오른다) / 아래로 이동(모서리에 걸쳐도 올라선다)
    enum class MoveKind : int { General = 0, Horizontal = 1, VerticalDown = 2 };
    struct Cand { Vec3 n; float depth = 0.0f; }; // 밀어내기 후보: 몸을 n 방향으로 depth 만큼 밀면 겹침이 풀린다
    static constexpr int kMaxCand = 12;          // 상자 면 축 6개 x 양 방향
    // 몸과 겹치면 true. 법선 = 충돌체에서 몸 쪽, 깊이 = 최소 이동 거리 (SAT). cands 를 주면 두 상자의 면 축(양 방향) 후보도 채운다
    bool Collide(const Box& b, Vec3& outN, float& outDepth, Cand* cands = nullptr, int* numCands = nullptr) const;
    bool Overlaps(const Box& b) const;
    bool IsPassThrough(const Box& b) const;
    float CosSlope() const;                   // 걸을 수 있는 면의 법선 y 하한 (maxSlopeDeg 는 0~80 으로 제한)
    bool ChooseContact(const Box& b, Vec3& outN, float& outDepth) const; // 겹치면 true. 현재 이동 종류에 맞는 밀어내기 방향·깊이를 고른다
    void ApplyContact(const Box& b, const Vec3& n, float depth); // 겹침 하나 풀기 (바닥·천장·벽 규칙 + 속도 정리)
    bool ResolveContacts();                   // 모든 겹침을 몇 번 반복해 풀기. 겹침이 있었으면 true
    void MoveDelta(const Vec3& delta, MoveKind kind = MoveKind::General, bool canStep = false); // 서브스텝으로 나눠 움직이며 매 걸음 겹침 풀기
    bool SnapToGround(float dist);            // 아래로 dist 이내에 걸을 수 있는 바닥이 있으면 붙인다
    // 충돌체의 지난 Tick 대비 강체 이동을 점 p 에 적용. 0 = 안 움직임, 1 = 이동, 2 = 순간 이동(너무 빠름). outYawRad = Y축 회전량
    int RigidDelta(const Box& cur, const Box& prev, const Vec3& p, float dtRef, Vec3& outP, float* outYawRad) const;
    const Box* PrevBox(const Box& b) const;   // 지난 Tick 의 같은 충돌체 (없으면 nullptr)
    void RideAndDepenetrate(float dt);        // 밟은 발판 따라 이동 + 움직여 파고든 충돌체 밀어내기

    Vec3  m_pos;
    Vec3  m_spawn;
    float m_spawnYaw = 0.0f;
    float m_yaw = 0.0f;   // 도
    float m_pitch = 0.0f; // 도
    float m_velY = 0.0f;
    bool  m_onGround = false;
    uint64_t m_cameraId = 0; // 시점 카메라 오브젝트 ID (포인터는 카메라가 Destroy 되면 무효 → 매 Tick 다시 찾는다)
    float m_jumpBuffer = 0.0f;  // 점프 눌림 기억 (초)
    float m_sinceGround = 1.0f; // 땅을 떠난 뒤 지난 시간 (초)
    std::vector<Box> m_boxes;   // 프레임마다 갱신
    std::vector<Box> m_prevBoxes; // 지난 Tick 의 m_boxes (key 순 정렬)
    const void* m_groundKey = nullptr; // 밟고 있는 충돌체 (지난 Tick 기준)
    uint64_t    m_groundObj = 0;
    Vec3  m_groundVel;          // 밟은 발판의 속도 (m/s, 점프하면 수평 성분을 이어받음)
    Vec3  m_airVel;             // 공중에서 이어받은 수평 속도 (착지하면 0)
    double m_lastTickTime = -1.0; // 지난 Tick 의 월드 시간 (쉬었다 오면 지난 상자 목록을 버린다)
    float  m_prevDt = 0.0f;       // 지난 Tick 의 dt
    MoveKind m_moveKind = MoveKind::General; // MoveDelta·SnapToGround 동안의 이동 종류
    bool     m_canStep = false;              // 수평 이동 중 턱 오르기 허용 (땅에 서 있었음)
    std::vector<const void*> m_passThrough; // 이번 Tick 에 벽과 사이에 끼어 몸을 지나가게 둔 움직이는 충돌체
};

// 일정 속도로 회전 (데모용 게임 로직)
class Rotator : public Component
{
    CE_CLASS(Rotator, Component)
public:
    Vec3 degreesPerSecond{ 0, 90, 0 };
    void Tick(float dt) override;
};

// 시작 위치를 중심으로 사인파 왕복 이동 (데모용 게임 로직)
class Oscillator : public Component
{
    CE_CLASS(Oscillator, Component)
public:
    Vec3  amplitude{ 0, 0.5f, 0 };
    float frequency = 0.5f; // Hz
    void BeginPlay() override;
    void Tick(float dt) override;

private:
    Vec3  m_base;
    float m_t = 0.0f;
};

} // namespace ce
