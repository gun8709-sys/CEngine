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

private:
    struct Box { Vec3 mn, mx; }; // 충돌 상자 월드 AABB (Tick 마다 한 번 계산)
    void MoveAxis(int axis, float delta);
    bool OverlapsXZ(const Box& b) const;
    bool Overlaps(const Box& b) const;
    bool GroundBelow(float gap, float& outTop) const; // 발밑 gap 안의 가장 높은 충돌 상자 윗면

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
