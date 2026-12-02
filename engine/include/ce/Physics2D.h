#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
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
    int   layer = 0;          // 충돌 레이어 0..31 (이름은 월드 설정 layerNames)
    int   collidesWith = -1;  // 부딪힐 레이어 비트 (-1 = 모두). 두 쪽 모두 상대 레이어를 허용해야 부딪힌다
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
    bool IsCollisionGizmo() const override { return true; }
    bool GetLocalBounds(Vec3& mn, Vec3& mx) const override;
    bool HasShape() const { return m_shape != 0; }
    // 레이어 규칙상 두 충돌체가 부딪히는가 (플랫포머 이동도 같은 규칙)
    bool LayersCollide(const Collider2D& other) const;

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

// 다각형 (오목 가능). points = 오브젝트 로컬 꼭짓점 "x y; x y; ..." (m, offset 이 더해진다).
// 오목하면 플레이 시작 때 볼록 조각(각 8점 이하) 여러 개로 나눠 붙인다. 변이 서로 교차하면 볼록 껍질로 대신하고 경고한다.
// 붙일 때 스프라이트가 있으면 그림의 불투명 외곽을 따라 점을 만든다 (FitToSprite)
class PolygonCollider2D : public Collider2D
{
    CE_CLASS(PolygonCollider2D, Collider2D)
public:
    static constexpr const char* kDefaultPoints = "-0.5 -0.5; 0.5 -0.5; 0.5 0.1; 0 0.5; -0.5 0.1"; // 집 모양 오각형
    std::string points = kDefaultPoints;

    void     BeginPlay() override;
    void     EndPlay() override;
    uint64_t CreateShape(uint64_t body, const Vec2& scale) override; // 여러 모양은 BeginPlay 에서 (0 반환)
    void     DrawGizmos(DebugLines& lines, bool selected) const override;

    // 플레이 중에 부르면 모양만 다시 만든다 (몸체·속도·조인트 유지)
    // 정리한 꼭짓점 (반시계, 겹침·일직선 제거, offset 제외). 점이 3개 미만이거나 형식이 틀리면 false
    bool Points(std::vector<Vec2>& out) const;
    void SetPoints(const std::vector<Vec2>& pts);
    // 플레이 중이면 지금 points 로 모양을 다시 만든다 (points 를 직접 바꾼 뒤)
    void RebuildIfPlaying();
    // 볼록 조각 (offset 포함 로컬). simple = 변이 교차하지 않았는가 (false 면 볼록 껍질 하나)
    bool Pieces(std::vector<std::vector<Vec2>>& out, bool* simple = nullptr) const;
    // 같은 오브젝트 SpriteRenderer 현재 칸의 불투명 외곽으로 점을 다시 만든다. tolerancePx = 단순화 허용 픽셀
    bool FitToSprite(float tolerancePx = 1.5f, int alphaThreshold = 8, int maxPoints = 32);
    size_t ShapeCount() const { return m_shapes.size(); }
    // 조각별 월드 XY 경계 (플랫포머 이동용 — 경사는 상자로 근사)
    void WorldPieceBounds(std::vector<std::pair<Vec2, Vec2>>& out) const;

protected:
    void LocalOutline(std::vector<Vec2>& pts) const override;

private:
    struct Parsed
    {
        bool        valid = false;
        bool        simple = true;
        bool        truncated = false;             // 256점을 넘어 뒤를 버렸다
        std::string source;                    // 이 결과를 만든 points
        std::vector<Vec2> points;              // 정리한 꼭짓점 (offset 제외)
        std::vector<std::vector<Vec2>> pieces; // 볼록 조각 (offset 제외)
    };
    const Parsed& Cached() const;
    void BuildShapes();
    void RemoveShapes(bool rebuilding);
    std::vector<uint64_t> m_shapes;
    bool m_inPlay = false;
    mutable Parsed m_parsed;
};

// ─── 조인트 (두 몸체를 잇는다. connectedObject 를 비우면 월드의 고정점에 잇는다) ──────────────
// 몸체는 플레이 시작 후 첫 물리 계산 전에 연결된다 (상대 오브젝트가 계층 어디에 있든). 붙이면 2D 강체가 자동으로 붙는다
class Joint2D : public Component
{
    CE_CLASS(Joint2D, Component)
public:
    std::string connectedObject;        // 상대 오브젝트 이름 (비우면 월드 고정점)
    Vec2        anchor{ 0, 0 };         // 내 로컬 연결점
    bool        autoConnectedAnchor = true; // 상대 연결점 = 시작할 때 내 연결점과 같은 곳
    Vec2        connectedAnchor{ 0, 0 };    // 상대 로컬 연결점 (상대가 없으면 월드 좌표)
    bool        collideConnected = false;

    virtual void SetMotorSpeed(float /*degPerSecond*/) {}
    bool IsConnected() const { return m_joint != 0; }

    void BeginPlay() override;
    void EndPlay() override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;

protected:
    friend class PhysicsWorld2D;
    bool TryCreate(PhysicsWorld2D& physics); // 만들었거나 포기하면 true
    void WorldAnchors(Vec2& self, Vec2& other) const;
    virtual uint64_t CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& localA, const Vec2& localB,
                                 const Vec2& worldA, const Vec2& worldB) = 0;
    uint64_t m_joint = 0;
};

// 경첩: 한 점을 중심으로 돈다 (문·시소·풍차·진자). 모터·각도 제한
class HingeJoint2D : public Joint2D
{
    CE_CLASS(HingeJoint2D, Joint2D)
public:
    bool  useMotor = false;
    float motorSpeed = 90.0f;      // 도/초 (양수 = 반시계)
    float maxMotorTorque = 200.0f; // N·m
    bool  useLimits = false;
    float lowerAngle = -45.0f;     // 도 (시작 자세 기준)
    float upperAngle = 45.0f;

    void SetMotorSpeed(float degPerSecond) override;

protected:
    uint64_t CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& localA, const Vec2& localB, const Vec2& worldA,
                         const Vec2& worldB) override;
};

// 거리: 두 점 사이 길이를 유지 (막대) 하거나 용수철처럼 늘었다 줄었다 한다
class DistanceJoint2D : public Joint2D
{
    CE_CLASS(DistanceJoint2D, Joint2D)
public:
    float length = -1.0f;       // m (음수면 시작할 때 거리)
    bool  spring = true;
    float frequency = 2.0f;     // 용수철 진동수 (Hz)
    float dampingRatio = 0.2f;  // 0 = 계속 출렁, 1 = 바로 멈춤

protected:
    uint64_t CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& localA, const Vec2& localB, const Vec2& worldA,
                         const Vec2& worldB) override;
};

// 바퀴: 축 방향 서스펜션 + 회전 모터 (수레·자동차). 몸통(상대)에 바퀴(자신)를 잇는다
class WheelJoint2D : public Joint2D
{
    CE_CLASS(WheelJoint2D, Joint2D)
public:
    float axisAngle = 90.0f;     // 서스펜션 방향 (도, 90 = 위아래)
    float frequency = 5.0f;      // 서스펜션 Hz
    float dampingRatio = 0.7f;
    bool  useMotor = false;
    float motorSpeed = -360.0f;  // 도/초 (음수 = 시계 방향 = 오른쪽으로 굴러감)
    float maxMotorTorque = 40.0f;

    void SetMotorSpeed(float degPerSecond) override;

protected:
    uint64_t CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& localA, const Vec2& localB, const Vec2& worldA,
                         const Vec2& worldB) override;
};

// 트리거에 수집자가 닿으면 점수 글자(UIText)의 숫자를 올린다 (코인·아이템)
class Collectible2D : public Component
{
    CE_CLASS(Collectible2D, Component)
public:
    std::string collector;          // 수집할 수 있는 오브젝트 이름 (비우면 2D 플랫포머 이동이 있는 오브젝트)
    int         value = 1;
    std::string counterText;        // 점수를 표시할 UIText 오브젝트 이름 (비우면 표시 안 함)
    std::string counterPrefix = "코인 ";
    std::string eventName;          // 수집하면 보낼 이벤트 (비우면 안 보냄, 상대 = 수집한 오브젝트)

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
    // 오브젝트(와 자손)가 지워질 때: 남은 몸체를 모두 없앤다 (World 가 호출)
    void     ForgetSubtree(const GameObject& root);
    void     OnRigidbodyChanged(GameObject& obj); // Rigidbody2D 추가·제거
    uint64_t BodyOf(const GameObject& obj) const;
    void     ShapeAdded(GameObject& obj, int delta);
    // 충돌체 모양을 모두 지울 때 접촉 기록 정리. rebuilding = 곧바로 다시 만든다 (계속 닿아 있으면 Exit·Enter 를 보내지 않음)
    void     ForgetColliderTouches(Collider2D* collider, bool rebuilding);
    // 조인트: 첫 계산 전에 연결 (상대 몸체가 준비될 때까지 기다린다)
    void     AddPendingJoint(Joint2D* joint);
    void     RemovePendingJoint(Joint2D* joint);
    uint64_t GroundBody();              // 월드 고정점용 정적 몸체
    uint32_t WorldHandle() const;       // b2WorldId
    World*   GetWorld() const;
    // 레이어 이름 (월드 설정 layerNames, 쉼표 구분)
    static std::vector<std::string> LayerNames(const World& world);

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
