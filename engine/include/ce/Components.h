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

// 상자 충돌체 (Unity BoxCollider). 1인칭 컨트롤러가 이것과 충돌한다. 회전은 무시하고 월드 AABB 로 근사
class BoxCollider : public Component
{
    CE_CLASS(BoxCollider, Component)
public:
    Vec3 center{ 0, 0, 0 };
    Vec3 size{ 1, 1, 1 };

    void WorldAabb(Vec3& mn, Vec3& mx) const;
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
// BoxCollider 들과 축 분리 AABB 충돌, 월드 KillZ 아래로 떨어지면 시작 위치로 돌아간다.
// 움직이는 발판: 밟은 충돌체가 움직이면 함께 옮겨지고(수평 = AABB 중심 이동, 50m/s 넘으면 순간 이동으로 봄), 움직여 파고든 충돌체는
// 움직인 거리 안에서 밀어낸다(벽과 사이에 끼면 그 충돌체가 몸을 지나가게 둠). 뛰거나 걸어 나가면 발판의 수평 속도를 이어받는다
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

    void BeginPlay() override;
    void Tick(float dt) override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;
    bool IsCollisionGizmo() const override { return true; }

    bool  OnGround() const { return m_onGround; }
    // 지금 밟고 있는 충돌체의 오브젝트 ID (없으면 0). 움직이는 발판이면 그 이동만큼 함께 옮겨진다
    uint64_t GroundObjectId() const { return m_onGround ? m_groundObj : 0; }

private:
    // 충돌 상자 월드 AABB (Tick 마다 한 번 계산). key = 충돌체 컴포넌트 (지난 프레임 위치와 짝짓기용, 역참조하지 않음)
    struct Box { Vec3 mn, mx; const void* key = nullptr; uint64_t objId = 0; bool ancestor = false; }; // ancestor = 플레이어의 조상(부모 발판)
    bool MoveAxis(int axis, float delta); // 막혔으면 true
    bool IsPassThrough(const Box& b) const;
    bool OverlapsXZ(const Box& b) const;
    bool Overlaps(const Box& b) const;
    bool GroundBelow(float gap, float& outTop, const Box** outBox = nullptr) const; // 발밑 gap 안의 가장 높은 충돌 상자 윗면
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
