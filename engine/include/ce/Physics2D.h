#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ce/GameObject.h"

// 2D 물리 (Box2D v3, MIT). 같은 월드의 XY 평면 위 오브젝트에 강체·충돌체를 붙인다 (Unity Rigidbody2D·Collider2D 대응).
//   · Rigidbody2D 가 있으면 동적(중력·충돌로 움직임)·키네마틱(스크립트가 옮기면 따라가며 밀어냄)·정적 몸체가 된다.
//   · Rigidbody2D 없이 Collider2D 만 있으면 정적 몸체 (땅·벽).
//   · isTrigger 충돌체는 밀어내지 않고 OnTriggerEnter2D / OnTriggerExit2D 만 알린다.
//   · 고정 시간 간격(기본 60Hz)으로 계산하고, 화면에는 두 계산 사이를 보간해 보여 준다.
//   · 충돌체 크기는 플레이 시작(BeginPlay) 때의 오브젝트 스케일을 반영한다.

namespace ce {

class Collider2D;
class World;

enum class BodyType2D : int { Static = 0, Kinematic = 1, Dynamic = 2 };

// 충돌 알림 내용 (Component::OnCollisionEnter2D / Exit2D)
struct Collision2D
{
    GameObject* other = nullptr;         // 부딪힌 상대 오브젝트
    Collider2D* otherCollider = nullptr; // 상대 충돌체
    Collider2D* collider = nullptr;      // 내 충돌체
    Vec2        normal{ 0, 0 };          // 상대 → 나 방향 (나를 밀어내는 방향). 끝 알림에서는 0
};

struct RaycastHit2D
{
    GameObject* object = nullptr;
    Collider2D* collider = nullptr;
    Vec2        point{ 0, 0 };
    Vec2        normal{ 0, 0 };
    float       distance = 0.0f;
};

// 물리 몸체. 같은 오브젝트의 Collider2D 들이 이 몸체의 모양이 된다
class Rigidbody2D : public Component
{
    CE_CLASS(Rigidbody2D, Component)
public:
    BodyType2D bodyType = BodyType2D::Dynamic;
    float gravityScale = 1.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.05f;
    bool  fixedRotation = false; // 회전하지 않음 (캐릭터)
    bool  bullet = false;        // 빠른 물체 뚫림 방지 (비용 큼)
    bool  interpolate = true;    // 화면 표시를 계산 사이에서 보간

    // 실행 중 조작 (플레이 중 몸체가 있을 때만 효과)
    Vec2  Velocity() const;
    void  SetVelocity(const Vec2& v);
    float AngularVelocity() const; // 라디안/초
    void  SetAngularVelocity(float w);
    void  AddForce(const Vec2& f);   // N (매 프레임 지속적으로)
    void  AddImpulse(const Vec2& j); // N·s (한 번에)
    float Mass() const;
    Vec2  Position() const;          // 물리 몸체 위치 (보간 전)
    // 순간이동 (속도는 유지). 오브젝트 위치를 직접 바꿔도 같은 효과
    void  Teleport(const Vec2& pos, float angleDeg);
    bool  InPlay() const { return m_inPlay; }

    void BeginPlay() override;
    void EndPlay() override;

private:
    bool m_inPlay = false;
};

// 충돌체 공통 (추상). offset 은 오브젝트 로컬 기준
class Collider2D : public Component
{
    CE_CLASS(Collider2D, Component)
public:
    Vec2  offset{ 0, 0 };
    bool  isTrigger = false;
    float density = 1.0f;     // kg/m² — 동적 몸체 질량
    float friction = 0.6f;
    float restitution = 0.0f; // 튕김 0..1

    // 월드 XY 경계 (회전 포함, 오브젝트 현재 변환 기준) — 플랫포머 이동 충돌·에디터용
    void WorldBounds2D(Vec2& mn, Vec2& mx) const;
    // 몸체에 붙이는 Box2D 모양 생성 (scale = 오브젝트 월드 스케일 XY)
    virtual uint64_t CreateShape(uint64_t body, const Vec2& scale) = 0;

    void BeginPlay() override;
    void EndPlay() override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;
    bool GetLocalBounds(Vec3& mn, Vec3& mx) const override;
    bool HasShape() const { return m_shape != 0; }

protected:
    friend class PhysicsWorld2D;
    virtual void LocalOutline(std::vector<Vec2>& pts) const = 0; // 닫힌 외곽선 (오브젝트 로컬, offset 포함)
    uint64_t m_shape = 0; // b2ShapeId
};

class BoxCollider2D : public Collider2D
{
    CE_CLASS(BoxCollider2D, Collider2D)
public:
    Vec2  size{ 1, 1 };
    float edgeRadius = 0.0f; // 모서리 둥글게 (m)

    uint64_t CreateShape(uint64_t body, const Vec2& scale) override;


protected:
    void LocalOutline(std::vector<Vec2>& pts) const override;
};

class CircleCollider2D : public Collider2D
{
    CE_CLASS(CircleCollider2D, Collider2D)
public:
    float radius = 0.5f;

    uint64_t CreateShape(uint64_t body, const Vec2& scale) override;


protected:
    void LocalOutline(std::vector<Vec2>& pts) const override;
};

// 세로 캡슐 (캐릭터). size = 전체 너비·높이
class CapsuleCollider2D : public Collider2D
{
    CE_CLASS(CapsuleCollider2D, Collider2D)
public:
    Vec2 size{ 0.5f, 1.0f };

    uint64_t CreateShape(uint64_t body, const Vec2& scale) override;


protected:
    void LocalOutline(std::vector<Vec2>& pts) const override;
};

// 트리거에 수집자가 닿으면 사라지고 점수 글자(UIText)의 숫자를 올린다 (코인·아이템)
class Collectible2D : public Component
{
    CE_CLASS(Collectible2D, Component)
public:
    std::string collector;          // 수집할 수 있는 오브젝트 이름 (비우면 2D 플랫포머 이동이 있는 오브젝트)
    int         value = 1;
    std::string counterText;        // 점수를 표시할 UIText 오브젝트 이름 (비우면 표시 안 함)
    std::string counterPrefix = "코인 ";

    void OnTriggerEnter2D(Collider2D* other) override;

private:
    bool m_taken = false;
};

// 월드마다 하나 (World 가 플레이 중에만 만든다). 고정 간격 계산·변환 동기화·충돌 알림
class PhysicsWorld2D
{
public:
    PhysicsWorld2D();
    ~PhysicsWorld2D();
    PhysicsWorld2D(const PhysicsWorld2D&) = delete;
    PhysicsWorld2D& operator=(const PhysicsWorld2D&) = delete;

    void Start(World& world);
    void Stop();
    bool Running() const;
    // World::Tick 에서 컴포넌트 Tick 전에 호출
    void Step(float dt);

    // 몸체 관리 (컴포넌트가 호출)
    uint64_t AcquireBody(GameObject& obj);       // 없으면 만든다 (Rigidbody2D 설정 반영)
    void     ReleaseBodyIfUnused(GameObject& obj);
    void     OnRigidbodyChanged(GameObject& obj); // Rigidbody2D 추가·제거
    uint64_t BodyOf(const GameObject& obj) const;
    void     ShapeAdded(GameObject& obj, int delta);

    // 질의
    bool Raycast(const Vec2& origin, const Vec2& dir, float distance, RaycastHit2D& hit,
                 const GameObject* ignore = nullptr, bool hitTriggers = false) const;

    float fixedTimeStep = 1.0f / 60.0f;
    int   subSteps = 4;
    int   maxStepsPerFrame = 5;

    // 통계 (디버그·테스트)
    int BodyCount() const;
    int StepsLastFrame() const { return m_stepsLastFrame; }

private:
    struct Impl;
    std::unique_ptr<Impl> m;
    int m_stepsLastFrame = 0;
};

} // namespace ce
