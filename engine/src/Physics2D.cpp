#include "ce/Physics2D.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <unordered_map>

#include <box2d/box2d.h>

#include "ce/Asset.h"
#include "ce/DebugDraw.h"
#include "ce/Events.h"
#include "ce/Geometry2D.h"
#include "ce/Log.h"
#include "ce/Sprite2D.h"
#include "ce/UI.h"
#include "ce/World.h"

namespace ce {

// ─── 리플렉션 ────────────────────────────────────────────────────────────────

namespace {
// 스프라이트가 있으면 그 사각형에 맞춘 상자 충돌체 (없으면 1x1)
void FitBoxToSprite(Object* added)
{
    auto* box = static_cast<BoxCollider2D*>(added);
    if (auto* sr = box->Owner()->GetComponent<SpriteRenderer>()) {
        float x0, y0, x1, y1;
        sr->LocalRect(x0, y0, x1, y1);
        box->size = { x1 - x0, y1 - y0 };
        box->offset = { (x0 + x1) * 0.5f, (y0 + y1) * 0.5f };
    }
}
// 수집 아이템: 스프라이트 크기에 맞춘 원 트리거
void FitTriggerCircle(Object* added)
{
    auto* c = static_cast<CircleCollider2D*>(added);
    c->isTrigger = true;
    if (auto* sr = c->Owner()->GetComponent<SpriteRenderer>()) {
        float x0, y0, x1, y1;
        sr->LocalRect(x0, y0, x1, y1);
        c->radius = std::max(std::max(x1 - x0, y1 - y0) * 0.4f, 0.05f); // 긴 변 기준 (칼처럼 가는 그림도 닿기 쉽게)
        c->offset = { (x0 + x1) * 0.5f, (y0 + y1) * 0.5f };
    }
}
} // namespace

CE_IMPLEMENT_CLASS(Rigidbody2D, "2D 강체")
{
    type.Require(Collider2D::StaticType(), &BoxCollider2D::StaticType(), &FitBoxToSprite);    type.EnumProperty(&Rigidbody2D::bodyType, "bodyType", "몸체 종류",
                      { { 0, "Static", "정적 (움직이지 않음)" }, { 1, "Kinematic", "키네마틱 (스크립트로 이동)" }, { 2, "Dynamic", "동적 (물리로 이동)" } });
    type.Property(&Rigidbody2D::gravityScale, "gravityScale", "중력 배율").Range(-100.0f, 100.0f).Speed(0.01f);
    type.Property(&Rigidbody2D::linearDamping, "linearDamping", "이동 감쇠").Range(0.0f, 100.0f).Speed(0.01f);
    type.Property(&Rigidbody2D::angularDamping, "angularDamping", "회전 감쇠").Range(0.0f, 100.0f).Speed(0.01f);
    type.Property(&Rigidbody2D::fixedRotation, "fixedRotation", "회전 고정");
    type.Property(&Rigidbody2D::bullet, "bullet", "빠른 물체").Tooltip("얇은 벽을 뚫지 않도록 연속 충돌 검사 (비용 큼)");
    type.Property(&Rigidbody2D::interpolate, "interpolate", "보간").Tooltip("고정 간격 계산 사이를 부드럽게 표시");
}

CE_IMPLEMENT_CLASS(Collider2D, "2D 충돌체")
{
    type.Property(&Collider2D::offset, "offset", "오프셋(m)").Speed(0.01f);
    type.Property(&Collider2D::isTrigger, "isTrigger", "트리거").Tooltip("밀어내지 않고 들어옴·나감만 알린다");
    type.Property(&Collider2D::layer, "layer", "레이어").Range(0.0f, 31.0f).Layer().Category("충돌 레이어");
    type.Property(&Collider2D::collidesWith, "collidesWith", "부딪힐 레이어").LayerMask().Category("충돌 레이어");
    type.Property(&Collider2D::density, "density", "밀도(kg/m²)").Range(0.0f, 100000.0f).Speed(0.05f).Category("재질");
    type.Property(&Collider2D::friction, "friction", "마찰").Range(0.0f, 10.0f).Speed(0.01f).Category("재질");
    type.Property(&Collider2D::restitution, "restitution", "튕김").Range(0.0f, 1.0f).Speed(0.01f).Category("재질");
}

CE_IMPLEMENT_CLASS(BoxCollider2D, "2D 상자 충돌체")
{
    type.Property(&BoxCollider2D::size, "size", "크기(m)").Range(0.001f, 100000.0f).Speed(0.01f);
    type.Property(&BoxCollider2D::edgeRadius, "edgeRadius", "모서리 반경(m)").Range(0.0f, 100.0f).Speed(0.005f);
}

CE_IMPLEMENT_CLASS(CircleCollider2D, "2D 원 충돌체")
{
    type.Property(&CircleCollider2D::radius, "radius", "반지름(m)").Range(0.001f, 100000.0f).Speed(0.01f);
}

CE_IMPLEMENT_CLASS(CapsuleCollider2D, "2D 캡슐 충돌체")
{
    type.Property(&CapsuleCollider2D::size, "size", "크기(m)").Range(0.001f, 100000.0f).Speed(0.01f).Tooltip("전체 너비·높이 (세로 캡슐)");
}

CE_IMPLEMENT_CLASS(PolygonCollider2D, "2D 다각형 충돌체")
{
    // 붙일 때 스프라이트가 있으면 그림 외곽으로 (초기 points 를 받았으면 그대로)
    type.OnAdded([](Object* added) {
        auto* pc = static_cast<PolygonCollider2D*>(added);
        if (pc->points == PolygonCollider2D::kDefaultPoints) pc->FitToSprite();
    });
    type.Property(&PolygonCollider2D::points, "points", "꼭짓점(m)")
        .Multiline()
        .Tooltip("로컬 꼭짓점 \"x y; x y; ...\" (3점 이상, 순서대로 이은 외곽). 오목하면 볼록 조각으로 나눠 붙인다");
}

CE_IMPLEMENT_CLASS(Joint2D, "2D 조인트")
{
    type.Require(Rigidbody2D::StaticType());
    type.Property(&Joint2D::connectedObject, "connectedObject", "연결 상대 이름").Tooltip("비우면 월드의 고정점에 잇는다");
    type.Property(&Joint2D::anchor, "anchor", "내 연결점(로컬)").Speed(0.01f);
    type.Property(&Joint2D::autoConnectedAnchor, "autoConnectedAnchor", "상대 연결점 자동").Tooltip("시작할 때 내 연결점과 같은 위치");
    type.Property(&Joint2D::connectedAnchor, "connectedAnchor", "상대 연결점").Speed(0.01f).Tooltip("상대 로컬 (상대가 없으면 월드 좌표)");
    type.Property(&Joint2D::collideConnected, "collideConnected", "서로 부딪힘");
}

CE_IMPLEMENT_CLASS(HingeJoint2D, "2D 경첩 조인트")
{
    type.Property(&HingeJoint2D::useMotor, "useMotor", "모터 사용").Category("모터");
    type.Property(&HingeJoint2D::motorSpeed, "motorSpeed", "모터 속도(도/초)").Speed(1.0f).Category("모터");
    type.Property(&HingeJoint2D::maxMotorTorque, "maxMotorTorque", "최대 토크(N·m)").Range(0.0f, 1e6f).Speed(1.0f).Category("모터");
    type.Property(&HingeJoint2D::useLimits, "useLimits", "각도 제한").Category("제한");
    type.Property(&HingeJoint2D::lowerAngle, "lowerAngle", "최소 각도(도)").Range(-178.0f, 178.0f).Speed(0.5f).Category("제한");
    type.Property(&HingeJoint2D::upperAngle, "upperAngle", "최대 각도(도)").Range(-178.0f, 178.0f).Speed(0.5f).Category("제한");
}

CE_IMPLEMENT_CLASS(DistanceJoint2D, "2D 거리 조인트")
{
    type.Property(&DistanceJoint2D::length, "length", "길이(m)").Range(-1.0f, 1000.0f).Speed(0.01f).Tooltip("음수면 시작할 때의 거리");
    type.Property(&DistanceJoint2D::spring, "spring", "용수철");
    type.Property(&DistanceJoint2D::frequency, "frequency", "진동수(Hz)").Range(0.01f, 60.0f).Speed(0.05f);
    type.Property(&DistanceJoint2D::dampingRatio, "dampingRatio", "감쇠").Range(0.0f, 2.0f).Speed(0.01f);
}

CE_IMPLEMENT_CLASS(WheelJoint2D, "2D 바퀴 조인트")
{
    type.Property(&WheelJoint2D::axisAngle, "axisAngle", "서스펜션 방향(도)").Range(-180.0f, 180.0f).Speed(1.0f);
    type.Property(&WheelJoint2D::frequency, "frequency", "서스펜션 Hz").Range(0.01f, 60.0f).Speed(0.05f);
    type.Property(&WheelJoint2D::dampingRatio, "dampingRatio", "서스펜션 감쇠").Range(0.0f, 2.0f).Speed(0.01f);
    type.Property(&WheelJoint2D::useMotor, "useMotor", "모터 사용").Category("모터");
    type.Property(&WheelJoint2D::motorSpeed, "motorSpeed", "모터 속도(도/초)").Speed(1.0f).Tooltip("음수 = 시계 방향 = 오른쪽으로").Category("모터");
    type.Property(&WheelJoint2D::maxMotorTorque, "maxMotorTorque", "최대 토크(N·m)").Range(0.0f, 1e6f).Speed(1.0f).Category("모터");
}

CE_IMPLEMENT_CLASS(Collectible2D, "2D 수집 아이템")
{
    type.Require(Collider2D::StaticType(), &CircleCollider2D::StaticType(), &FitTriggerCircle);
    type.Property(&Collectible2D::collector, "collector", "수집자 이름").Tooltip("비우면 2D 플랫포머 이동이 붙은 오브젝트");
    type.Property(&Collectible2D::value, "value", "점수").Range(-1000000.0f, 1000000.0f);
    type.Property(&Collectible2D::counterText, "counterText", "점수 글자 오브젝트").Tooltip("UIText 가 붙은 오브젝트 이름");
    type.Property(&Collectible2D::counterPrefix, "counterPrefix", "점수 앞 글자");
    type.Property(&Collectible2D::eventName, "eventName", "수집 이벤트").Tooltip("수집하면 보낼 이벤트 이름 (이벤트 받기 컴포넌트와 연결)");
}

// ─── 공용 ───────────────────────────────────────────────────────────────────

namespace {
constexpr float kPhysPi = 3.14159265358979f;
constexpr float kPhysRadToDeg = 180.0f / kPhysPi;
constexpr float kPoseEps = 1e-4f;

struct Pose
{
    float x = 0, y = 0, a = 0;
};

b2BodyId  LoadBody(uint64_t v) { return v ? b2LoadBodyId(v) : b2_nullBodyId; }
b2ShapeId LoadShape(uint64_t v) { return v ? b2LoadShapeId(v) : b2_nullShapeId; }

Pose ReadPose(const GameObject& o)
{
    const Mat4 m = o.WorldMatrix();
    return { m.m[12], m.m[13], std::atan2(m.m[1], m.m[0]) };
}

Vec2 WorldScale2D(const GameObject& o)
{
    const Mat4 m = o.WorldMatrix();
    return { std::sqrt(m.m[0] * m.m[0] + m.m[1] * m.m[1] + m.m[2] * m.m[2]),
             std::sqrt(m.m[4] * m.m[4] + m.m[5] * m.m[5] + m.m[6] * m.m[6]) };
}

float WrapAngle(float a)
{
    while (a > kPhysPi) a -= 2.0f * kPhysPi;
    while (a < -kPhysPi) a += 2.0f * kPhysPi;
    return a;
}

bool Differs(const Pose& a, const Pose& b)
{
    return std::fabs(a.x - b.x) > kPoseEps || std::fabs(a.y - b.y) > kPoseEps || std::fabs(WrapAngle(a.a - b.a)) > kPoseEps;
}

Pose Lerp(const Pose& a, const Pose& b, float t)
{
    return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.a + WrapAngle(b.a - a.a) * t };
}

Pose BodyPose(b2BodyId id)
{
    const b2Pos p = b2Body_GetPosition(id);
    return { p.x, p.y, b2Rot_GetAngle(b2Body_GetRotation(id)) };
}

// 물리 결과를 오브젝트에 쓴다. 루트는 위치·Z 회전만 바꿔 X/Y 회전·스케일은 그대로 둔다
void WritePose(GameObject& o, const Pose& p, bool rotate)
{
    if (!o.Parent()) {
        o.position.x = p.x;
        o.position.y = p.y;
        if (rotate) o.rotation.z = p.a * kPhysRadToDeg;
        return;
    }
    const Mat4 m = o.WorldMatrix();
    const Vec3 s{ std::sqrt(m.m[0] * m.m[0] + m.m[1] * m.m[1] + m.m[2] * m.m[2]),
                  std::sqrt(m.m[4] * m.m[4] + m.m[5] * m.m[5] + m.m[6] * m.m[6]),
                  std::sqrt(m.m[8] * m.m[8] + m.m[9] * m.m[9] + m.m[10] * m.m[10]) };
    const float a = rotate ? p.a : std::atan2(m.m[1], m.m[0]);
    o.SetWorldMatrix(Mat4::TRS({ p.x, p.y, m.m[14] }, { 0, 0, a * kPhysRadToDeg }, s));
}

PhysicsWorld2D* PhysicsOf(const Component& c)
{
    World* w = c.GetWorld();
    return (w && w->Physics2D().Running()) ? &w->Physics2D() : nullptr;
}

b2BodyType ToB2(BodyType2D t)
{
    switch (t) {
    case BodyType2D::Kinematic: return b2_kinematicBody;
    case BodyType2D::Dynamic:   return b2_dynamicBody;
    default:                    return b2_staticBody;
    }
}

Rigidbody2D* ActiveRigidbody(const GameObject& o)
{
    Rigidbody2D* rb = o.GetComponent<Rigidbody2D>();
    return (rb && rb->InPlay()) ? rb : nullptr;
}

b2ShapeDef MakeShapeDef(const Collider2D& c)
{
    b2ShapeDef d = b2DefaultShapeDef();
    d.userData = const_cast<Collider2D*>(&c);
    d.density = std::max(c.density, 0.0f);
    d.material.friction = std::max(c.friction, 0.0f);
    d.material.restitution = std::clamp(c.restitution, 0.0f, 1.0f);
    d.isSensor = c.isTrigger;
    d.enableSensorEvents = true;
    d.enableContactEvents = true;
    d.filter.categoryBits = 1ull << std::clamp(c.layer, 0, 31);
    d.filter.maskBits = static_cast<uint64_t>(static_cast<uint32_t>(c.collidesWith));
    return d;
}

Collider2D* ColliderOf(b2ShapeId s)
{
    return b2Shape_IsValid(s) ? static_cast<Collider2D*>(b2Shape_GetUserData(s)) : nullptr;
}
} // namespace

// ─── PhysicsWorld2D ─────────────────────────────────────────────────────────

struct PhysicsWorld2D::Impl
{
    struct Body
    {
        b2BodyId   id = b2_nullBodyId;
        int        shapes = 0;
        bool       enabled = true;
        Pose       written, prev, cur, k0, k1;
        // 적용한 Rigidbody2D 설정 (바뀌면 다시 적용)
        BodyType2D type = BodyType2D::Static;
        float      gravityScale = 1.0f, linearDamping = 0.0f, angularDamping = 0.0f;
        bool       fixedRotation = false, bullet = false;
    };
    enum class EventKind { ContactBegin, ContactEnd, TriggerBegin, TriggerEnd };
    struct Event
    {
        EventKind   kind;
        Collider2D* a;
        Collider2D* b;
        Vec2        normal; // a → b
    };

    World*    world = nullptr;
    b2WorldId id = b2_nullWorldId;
    std::unordered_map<GameObject*, Body> bodies;
    std::vector<Event> events;
    float acc = 0.0f;
    std::vector<Joint2D*> pendingJoints; // 첫 계산 전에 연결할 조인트
    b2BodyId ground = b2_nullBodyId;     // 월드 고정점 (조인트 상대가 없을 때)

    void ApplySettings(GameObject& o, Body& b)
    {
        Rigidbody2D* rb = ActiveRigidbody(o);
        const BodyType2D t = rb ? rb->bodyType : BodyType2D::Static;
        if (t != b.type) {
            b2Body_SetType(b.id, ToB2(t));
            b.type = t;
        }
        if (!rb) return;
        if (rb->gravityScale != b.gravityScale) b2Body_SetGravityScale(b.id, b.gravityScale = rb->gravityScale);
        if (rb->linearDamping != b.linearDamping) b2Body_SetLinearDamping(b.id, b.linearDamping = rb->linearDamping);
        if (rb->angularDamping != b.angularDamping) b2Body_SetAngularDamping(b.id, b.angularDamping = rb->angularDamping);
        if (rb->fixedRotation != b.fixedRotation) {
            b.fixedRotation = rb->fixedRotation;
            b2MotionLocks locks{};
            locks.angularZ = b.fixedRotation;
            b2Body_SetMotionLocks(b.id, locks);
            if (b.fixedRotation) b2Body_SetAngularVelocity(b.id, 0.0f);
        }
        if (rb->bullet != b.bullet) b2Body_SetBullet(b.id, b.bullet = rb->bullet);
    }

    // 한 충돌체가 모양 여러 개(다각형 조각·타일맵 사각형)를 가질 수 있으므로 충돌체 쌍마다 닿은 모양 수를 센다.
    // 0→1 일 때만 Enter, 1→0 일 때만 Exit 를 보낸다 (조각 경계를 넘을 때 Exit→Enter 가 끼지 않게)
    struct TouchKey
    {
        Collider2D* a;
        Collider2D* b;
        bool        trigger;
        bool operator==(const TouchKey& o) const { return a == o.a && b == o.b && trigger == o.trigger; }
    };
    struct TouchKeyHash
    {
        size_t operator()(const TouchKey& k) const
        {
            const size_t h1 = std::hash<const void*>()(k.a), h2 = std::hash<const void*>()(k.b);
            return h1 ^ (h2 * 0x9E3779B97F4A7C15ull) ^ (k.trigger ? 0x5bd1e995u : 0u);
        }
    };
    struct Touch
    {
        int  count = 0;
        bool rebuilding = false; // 모양을 다시 만드는 중 (새 모양이 닿으면 Enter 없이 이어 간다)
    };
    std::unordered_map<TouchKey, Touch, TouchKeyHash> touching;
    // 접촉은 방향이 없으므로 주소 순으로 (모양 쌍마다 A·B 순서가 다를 수 있다). 트리거는 (센서, 방문자) 그대로
    static TouchKey Key(Collider2D* a, Collider2D* b, bool trigger)
    {
        if (!trigger && std::less<Collider2D*>()(b, a)) std::swap(a, b);
        return { a, b, trigger };
    }

    void TouchBegin(EventKind kind, Collider2D* a, Collider2D* b, const Vec2& n)
    {
        const bool trigger = kind == EventKind::TriggerBegin;
        Touch& t = touching[Key(a, b, trigger)];
        if (++t.count == 1 && !t.rebuilding) events.push_back({ kind, a, b, n });
        t.rebuilding = false;
    }
    void TouchEnd(EventKind kind, Collider2D* a, Collider2D* b)
    {
        const bool trigger = kind == EventKind::TriggerEnd;
        const auto it = touching.find(Key(a, b, trigger));
        if (it == touching.end()) return;
        if (--it->second.count > 0) return;
        if (!it->second.rebuilding) events.push_back({ kind, a, b, { 0, 0 } });
        touching.erase(it);
    }
    // 다시 만들기 뒤 첫 계산에서 새 모양이 닿지 않은 쌍은 이제 끝난 것
    void FinishRebuilds()
    {
        for (auto it = touching.begin(); it != touching.end();) {
            if (it->second.rebuilding && it->second.count <= 0) {
                events.push_back({ it->first.trigger ? EventKind::TriggerEnd : EventKind::ContactEnd, it->first.a, it->first.b, { 0, 0 } });
                it = touching.erase(it);
            } else {
                ++it;
            }
        }
    }
    // 충돌체의 모양을 모두 지울 때. rebuilding 이면 쌍을 남겨 두고 수만 0 으로 (바로 다시 만든다)
    void ForgetCollider(Collider2D* c, bool rebuilding)
    {
        for (auto it = touching.begin(); it != touching.end();) {
            if (it->first.a != c && it->first.b != c) {
                ++it;
            } else if (rebuilding) {
                it->second.count = 0;
                it->second.rebuilding = true;
                ++it;
            } else {
                it = touching.erase(it);
            }
        }
        if (!rebuilding) // 아직 보내지 않은 알림도 버린다 (해제된 충돌체를 가리키지 않게)
            events.erase(std::remove_if(events.begin(), events.end(), [c](const Event& e) { return e.a == c || e.b == c; }), events.end());
    }

    void CollectEvents()
    {
        const b2ContactEvents ce = b2World_GetContactEvents(id);
        for (int i = 0; i < ce.beginCount; ++i) {
            const b2ContactBeginTouchEvent& e = ce.beginEvents[i];
            b2ShapeId sa = e.shapeIdA, sb = e.shapeIdB;
            Vec2 n{ 0, 0 };
            if (b2Contact_IsValid(e.contactId)) {
                const b2ContactData d = b2Contact_GetData(e.contactId);
                sa = d.shapeIdA;
                sb = d.shapeIdB;
                n = { d.manifold.normal.x, d.manifold.normal.y };
            }
            Collider2D* a = ColliderOf(sa);
            Collider2D* b = ColliderOf(sb);
            if (a && b) TouchBegin(EventKind::ContactBegin, a, b, n);
        }
        for (int i = 0; i < ce.endCount; ++i) {
            Collider2D* a = ColliderOf(ce.endEvents[i].shapeIdA);
            Collider2D* b = ColliderOf(ce.endEvents[i].shapeIdB);
            if (a && b) TouchEnd(EventKind::ContactEnd, a, b);
        }
        const b2SensorEvents se = b2World_GetSensorEvents(id);
        for (int i = 0; i < se.beginCount; ++i) {
            Collider2D* s = ColliderOf(se.beginEvents[i].sensorShapeId);
            Collider2D* v = ColliderOf(se.beginEvents[i].visitorShapeId);
            if (s && v) TouchBegin(EventKind::TriggerBegin, s, v, { 0, 0 });
        }
        for (int i = 0; i < se.endCount; ++i) {
            Collider2D* s = ColliderOf(se.endEvents[i].sensorShapeId);
            Collider2D* v = ColliderOf(se.endEvents[i].visitorShapeId);
            if (s && v) TouchEnd(EventKind::TriggerEnd, s, v);
        }
    }

    template <class Fn>
    static void Send(Collider2D* self, Fn&& fn)
    {
        GameObject* o = self->Owner();
        // 알림 안에서 컴포넌트가 늘어도 안전하게 인덱스로
        for (size_t i = 0; i < o->Components().size(); ++i) {
            Component* c = o->Components()[i].get();
            if (c->enabled) fn(c);
        }
    }

    void DispatchEvents()
    {
        std::vector<Event> list;
        list.swap(events);
        for (const Event& e : list) {
            switch (e.kind) {
            case EventKind::ContactBegin:
            case EventKind::ContactEnd: {
                const bool begin = e.kind == EventKind::ContactBegin;
                Collision2D ca{ e.b->Owner(), e.b, e.a, { -e.normal.x, -e.normal.y } };
                Collision2D cb{ e.a->Owner(), e.a, e.b, e.normal };
                Send(e.a, [&](Component* c) { begin ? c->OnCollisionEnter2D(ca) : c->OnCollisionExit2D(ca); });
                Send(e.b, [&](Component* c) { begin ? c->OnCollisionEnter2D(cb) : c->OnCollisionExit2D(cb); });
                break;
            }
            case EventKind::TriggerBegin:
                Send(e.a, [&](Component* c) { c->OnTriggerEnter2D(e.b); });
                Send(e.b, [&](Component* c) { c->OnTriggerEnter2D(e.a); });
                break;
            case EventKind::TriggerEnd:
                Send(e.a, [&](Component* c) { c->OnTriggerExit2D(e.b); });
                Send(e.b, [&](Component* c) { c->OnTriggerExit2D(e.a); });
                break;
            }
        }
    }
};

PhysicsWorld2D::PhysicsWorld2D() : m(std::make_unique<Impl>()) {}
PhysicsWorld2D::~PhysicsWorld2D() { Stop(); }

void PhysicsWorld2D::Start(World& world)
{
    Stop();
    m->world = &world;
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = { world.settings.gravity2D.x, world.settings.gravity2D.y };
    m->id = b2CreateWorld(&def);
    CE_LOGD(Physics, "2D 물리 월드 생성 ('%s', 중력 %.2f, %.2f)", world.name.c_str(), static_cast<double>(def.gravity.x), static_cast<double>(def.gravity.y));
    m->acc = 0.0f;
    m_stepsLastFrame = 0;
}

void PhysicsWorld2D::Stop()
{
    if (b2World_IsValid(m->id)) {
        CE_LOGD(Physics, "2D 물리 월드 해제 (몸체 %zu개)", m->bodies.size());
        b2DestroyWorld(m->id);
    }
    m->id = b2_nullWorldId;
    m->bodies.clear();
    m->events.clear();
    m->pendingJoints.clear();
    m->ground = b2_nullBodyId;
    m->world = nullptr;
}

bool PhysicsWorld2D::Running() const { return b2World_IsValid(m->id); }

void PhysicsWorld2D::AddPendingJoint(Joint2D* joint)
{
    if (std::find(m->pendingJoints.begin(), m->pendingJoints.end(), joint) == m->pendingJoints.end()) m->pendingJoints.push_back(joint);
}

void PhysicsWorld2D::RemovePendingJoint(Joint2D* joint) { std::erase(m->pendingJoints, joint); }

uint64_t PhysicsWorld2D::GroundBody()
{
    if (!Running()) return 0;
    if (B2_IS_NULL(m->ground) || !b2Body_IsValid(m->ground)) {
        b2BodyDef def = b2DefaultBodyDef();
        m->ground = b2CreateBody(m->id, &def);
    }
    return b2StoreBodyId(m->ground);
}

uint32_t PhysicsWorld2D::WorldHandle() const { return b2StoreWorldId(m->id); }
World*   PhysicsWorld2D::GetWorld() const { return m->world; }

std::vector<std::string> PhysicsWorld2D::LayerNames(const World& world)
{
    std::vector<std::string> out;
    std::string cur;
    for (char ch : world.settings.layerNames + ",") {
        if (ch == ',') {
            while (!cur.empty() && cur.front() == ' ') cur.erase(cur.begin());
            while (!cur.empty() && cur.back() == ' ') cur.pop_back();
            out.push_back(cur);
            cur.clear();
            if (out.size() >= 32) break;
        } else {
            cur += ch;
        }
    }
    return out;
}
int  PhysicsWorld2D::BodyCount() const { return static_cast<int>(m->bodies.size()); }

uint64_t PhysicsWorld2D::AcquireBody(GameObject& obj)
{
    if (!Running()) return 0;
    if (auto it = m->bodies.find(&obj); it != m->bodies.end()) return b2StoreBodyId(it->second.id);
    const Pose p = ReadPose(obj);
    b2BodyDef def = b2DefaultBodyDef();
    def.position = { p.x, p.y };
    def.rotation = b2MakeRot(p.a);
    def.userData = &obj;
    def.isEnabled = obj.IsActiveInHierarchy();
    Impl::Body b;
    b.id = b2CreateBody(m->id, &def);
    b.enabled = def.isEnabled;
    b.written = b.prev = b.cur = b.k0 = b.k1 = p;
    b.angularDamping = def.angularDamping;
    b.linearDamping = def.linearDamping;
    b.gravityScale = def.gravityScale;
    m->ApplySettings(obj, b);
    const uint64_t stored = b2StoreBodyId(b.id);
    m->bodies.emplace(&obj, b);
    return stored;
}

uint64_t PhysicsWorld2D::BodyOf(const GameObject& obj) const
{
    auto it = m->bodies.find(const_cast<GameObject*>(&obj));
    return it != m->bodies.end() ? b2StoreBodyId(it->second.id) : 0;
}

void PhysicsWorld2D::ShapeAdded(GameObject& obj, int delta)
{
    if (auto it = m->bodies.find(&obj); it != m->bodies.end()) it->second.shapes = std::max(0, it->second.shapes + delta);
}

void PhysicsWorld2D::ForgetColliderTouches(Collider2D* collider, bool rebuilding) { m->ForgetCollider(collider, rebuilding); }

void PhysicsWorld2D::ReleaseBodyIfUnused(GameObject& obj)
{
    auto it = m->bodies.find(&obj);
    if (it == m->bodies.end()) return;
    if (it->second.shapes > 0 || ActiveRigidbody(obj)) return;
    if (b2Body_IsValid(it->second.id)) b2DestroyBody(it->second.id);
    m->bodies.erase(it);
}

void PhysicsWorld2D::ForgetSubtree(const GameObject& root)
{
    for (auto it = m->bodies.begin(); it != m->bodies.end();) {
        GameObject* o = it->first;
        if (o == &root || o->IsDescendantOf(&root)) {
            if (b2Body_IsValid(it->second.id)) b2DestroyBody(it->second.id); // 붙은 조인트도 Box2D 가 함께 없앤다
            it = m->bodies.erase(it);
        } else {
            ++it;
        }
    }
}

void PhysicsWorld2D::OnRigidbodyChanged(GameObject& obj)
{
    auto it = m->bodies.find(&obj);
    if (it != m->bodies.end()) m->ApplySettings(obj, it->second);
}

void PhysicsWorld2D::Step(float dt)
{
    m_stepsLastFrame = 0;
    if (!Running() || !m->world) return;
    b2World_SetGravity(m->id, { m->world->settings.gravity2D.x, m->world->settings.gravity2D.y });

    // 1) 오브젝트 → 몸체: 켜짐·설정 반영, 정적은 순간이동, 키네마틱은 목표, 동적은 스크립트가 옮겼을 때만 순간이동
    for (auto& [obj, b] : m->bodies) {
        const bool active = obj->IsActiveInHierarchy();
        if (active != b.enabled) {
            b.enabled = active;
            if (active) b2Body_Enable(b.id);
            else b2Body_Disable(b.id);
        }
        if (!active) continue;
        m->ApplySettings(*obj, b);
        const Pose now = ReadPose(*obj);
        switch (b.type) {
        case BodyType2D::Dynamic:
            if (Differs(now, b.written)) {
                b2Body_SetTransform(b.id, { now.x, now.y }, b2MakeRot(now.a));
                b.prev = b.cur = b.written = now;
            }
            break;
        case BodyType2D::Static:
            if (Differs(now, b.cur)) {
                b2Body_SetTransform(b.id, { now.x, now.y }, b2MakeRot(now.a));
                b.cur = now;
            }
            break;
        case BodyType2D::Kinematic:
            b.k0 = BodyPose(b.id);
            b.k1 = now;
            break;
        }
    }

    // 조인트 연결 (모든 BeginPlay 가 끝난 뒤라 상대 몸체가 준비돼 있다)
    if (!m->pendingJoints.empty()) {
        std::vector<Joint2D*> list;
        list.swap(m->pendingJoints);
        for (Joint2D* j : list)
            if (!j->TryCreate(*this)) m->pendingJoints.push_back(j);
    }

    // 2) 고정 간격 계산 (느린 프레임은 최대 횟수까지만 따라잡고 나머지는 버린다)
    m->acc += std::min(dt, 0.25f);
    const float h = std::max(fixedTimeStep, 1e-4f);
    int n = static_cast<int>(m->acc / h);
    if (n > maxStepsPerFrame) {
        n = maxStepsPerFrame;
        m->acc = static_cast<float>(n) * h;
    }
    for (int i = 0; i < n; ++i) {
        for (auto& [obj, b] : m->bodies) {
            if (!b.enabled) continue;
            if (b.type == BodyType2D::Kinematic) {
                const Pose t = Lerp(b.k0, b.k1, static_cast<float>(i + 1) / static_cast<float>(n));
                b2WorldTransform xf;
                xf.p = { t.x, t.y };
                xf.q = b2MakeRot(t.a);
                b2Body_SetTargetTransform(b.id, xf, h, true);
            } else if (b.type == BodyType2D::Dynamic) {
                b.prev = b.cur;
            }
        }
        b2World_Step(m->id, h, std::max(subSteps, 1));
        m->acc -= h;
        for (auto& [obj, b] : m->bodies)
            if (b.enabled && b.type != BodyType2D::Static) b.cur = BodyPose(b.id);
        m->CollectEvents();
        m->FinishRebuilds();
    }
    m_stepsLastFrame = n;
    if (n > 0) // 목표에 도달한 키네마틱은 멈춘다 (다음 계산에서 계속 미끄러지지 않게)
        for (auto& [obj, b] : m->bodies)
            if (b.enabled && b.type == BodyType2D::Kinematic) {
                b2Body_SetLinearVelocity(b.id, { 0, 0 });
                b2Body_SetAngularVelocity(b.id, 0.0f);
            }

    // 3) 몸체 → 오브젝트 (동적만, 보간)
    const float alpha = std::clamp(m->acc / h, 0.0f, 1.0f);
    for (auto& [obj, b] : m->bodies) {
        if (!b.enabled || b.type != BodyType2D::Dynamic) continue;
        Rigidbody2D* rb = ActiveRigidbody(*obj);
        const Pose p = (rb && rb->interpolate) ? Lerp(b.prev, b.cur, alpha) : b.cur;
        WritePose(*obj, p, !(rb && rb->fixedRotation));
        b.written = ReadPose(*obj); // 다시 읽어 둔다 (부모 분해 오차로 순간이동으로 오인하지 않게)
    }

    // 4) 알림 (World::Tick 안이므로 Destroy 는 프레임 끝으로 미뤄진다)
    m->DispatchEvents();
}

bool PhysicsWorld2D::Raycast(const Vec2& origin, const Vec2& dir, float distance, RaycastHit2D& hit, const GameObject* ignore,
                             bool hitTriggers) const
{
    if (!Running() || distance <= 0.0f) return false;
    const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    if (len < 1e-6f) return false;
    const b2Vec2 d{ dir.x / len * distance, dir.y / len * distance };
    struct Ctx
    {
        const GameObject* ignore;
        bool              triggers;
        float             best = 2.0f;
        b2ShapeId         shape = b2_nullShapeId;
        b2Pos             point{};
        b2Vec2            normal{};
    } ctx{ ignore, hitTriggers };
    auto cb = [](b2ShapeId s, b2Pos p, b2Vec2 nrm, float fraction, void* user) -> float {
        auto* c = static_cast<Ctx*>(user);
        auto* col = static_cast<Collider2D*>(b2Shape_GetUserData(s));
        if (!col) return -1.0f;
        if (!c->triggers && b2Shape_IsSensor(s)) return -1.0f;
        if (c->ignore && (col->Owner() == c->ignore || col->Owner()->IsDescendantOf(c->ignore))) return -1.0f;
        if (fraction < c->best) {
            c->best = fraction;
            c->shape = s;
            c->point = p;
            c->normal = nrm;
        }
        return fraction; // 더 가까운 것만 계속 찾는다
    };
    b2World_CastRay(m->id, { origin.x, origin.y }, d, b2DefaultQueryFilter(), cb, &ctx);
    if (B2_IS_NULL(ctx.shape)) return false;
    hit.collider = static_cast<Collider2D*>(b2Shape_GetUserData(ctx.shape));
    hit.object = hit.collider ? hit.collider->Owner() : nullptr;
    hit.point = { ctx.point.x, ctx.point.y };
    hit.normal = { ctx.normal.x, ctx.normal.y };
    hit.distance = ctx.best * distance;
    return true;
}

// ─── Rigidbody2D ────────────────────────────────────────────────────────────

namespace {
b2BodyId BodyFor(const Component& c)
{
    PhysicsWorld2D* p = PhysicsOf(c);
    return p ? LoadBody(p->BodyOf(*c.Owner())) : b2_nullBodyId;
}
} // namespace

void Rigidbody2D::BeginPlay()
{
    m_inPlay = true;
    if (PhysicsWorld2D* p = PhysicsOf(*this)) {
        p->AcquireBody(*Owner());
        p->OnRigidbodyChanged(*Owner());
    }
}

void Rigidbody2D::EndPlay()
{
    m_inPlay = false;
    if (PhysicsWorld2D* p = PhysicsOf(*this)) {
        p->OnRigidbodyChanged(*Owner()); // 충돌체가 남으면 정적 몸체로
        p->ReleaseBodyIfUnused(*Owner());
    }
}

Vec2 Rigidbody2D::Velocity() const
{
    const b2BodyId b = BodyFor(*this);
    if (B2_IS_NULL(b)) return { 0, 0 };
    const b2Vec2 v = b2Body_GetLinearVelocity(b);
    return { v.x, v.y };
}

void Rigidbody2D::SetVelocity(const Vec2& v)
{
    const b2BodyId b = BodyFor(*this);
    if (!B2_IS_NULL(b)) b2Body_SetLinearVelocity(b, { v.x, v.y });
}

float Rigidbody2D::AngularVelocity() const
{
    const b2BodyId b = BodyFor(*this);
    return B2_IS_NULL(b) ? 0.0f : b2Body_GetAngularVelocity(b);
}

void Rigidbody2D::SetAngularVelocity(float w)
{
    const b2BodyId b = BodyFor(*this);
    if (!B2_IS_NULL(b)) b2Body_SetAngularVelocity(b, w);
}

void Rigidbody2D::AddForce(const Vec2& f)
{
    const b2BodyId b = BodyFor(*this);
    if (!B2_IS_NULL(b)) b2Body_ApplyForceToCenter(b, { f.x, f.y }, true);
}

void Rigidbody2D::AddImpulse(const Vec2& j)
{
    const b2BodyId b = BodyFor(*this);
    if (!B2_IS_NULL(b)) b2Body_ApplyLinearImpulseToCenter(b, { j.x, j.y }, true);
}

float Rigidbody2D::Mass() const
{
    const b2BodyId b = BodyFor(*this);
    return B2_IS_NULL(b) ? 0.0f : b2Body_GetMass(b);
}

Vec2 Rigidbody2D::Position() const
{
    const b2BodyId b = BodyFor(*this);
    if (B2_IS_NULL(b)) {
        const Vec3 p = Owner()->WorldPosition();
        return { p.x, p.y };
    }
    const b2Pos p = b2Body_GetPosition(b);
    return { p.x, p.y };
}

void Rigidbody2D::Teleport(const Vec2& pos, float angleDeg)
{
    // 오브젝트를 옮기면 다음 계산 전에 몸체가 따라온다 (동적·정적은 순간이동, 키네마틱은 밀어내며 이동)
    WritePose(*Owner(), { pos.x, pos.y, angleDeg / kPhysRadToDeg }, true);
}

// ─── Collider2D ─────────────────────────────────────────────────────────────

void Collider2D::BeginPlay()
{
    PhysicsWorld2D* p = PhysicsOf(*this);
    if (!p || m_shape) return;
    const uint64_t body = p->AcquireBody(*Owner());
    if (!body) return;
    m_shape = CreateShape(body, WorldScale2D(*Owner()));
    if (m_shape) p->ShapeAdded(*Owner(), +1);
}

void Collider2D::EndPlay()
{
    if (!m_shape) return;
    if (PhysicsWorld2D* p = PhysicsOf(*this)) {
        p->ForgetColliderTouches(this, false);
        const b2ShapeId s = LoadShape(m_shape);
        if (b2Shape_IsValid(s)) b2DestroyShape(s, true);
        p->ShapeAdded(*Owner(), -1);
        p->ReleaseBodyIfUnused(*Owner());
    }
    m_shape = 0;
}

void Collider2D::WorldBounds2D(Vec2& mn, Vec2& mx) const
{
    static thread_local std::vector<Vec2> pts;
    pts.clear();
    LocalOutline(pts);
    const Mat4 m = Owner()->WorldMatrix();
    mn = { 1e30f, 1e30f };
    mx = { -1e30f, -1e30f };
    for (const Vec2& p : pts) {
        const float x = m.m[0] * p.x + m.m[4] * p.y + m.m[12];
        const float y = m.m[1] * p.x + m.m[5] * p.y + m.m[13];
        mn = { std::min(mn.x, x), std::min(mn.y, y) };
        mx = { std::max(mx.x, x), std::max(mx.y, y) };
    }
}

bool Collider2D::GetLocalBounds(Vec3& mn, Vec3& mx) const
{
    std::vector<Vec2> pts;
    LocalOutline(pts);
    if (pts.empty()) return false;
    mn = { 1e30f, 1e30f, -0.01f };
    mx = { -1e30f, -1e30f, 0.01f };
    for (const Vec2& p : pts) {
        mn.x = std::min(mn.x, p.x);
        mn.y = std::min(mn.y, p.y);
        mx.x = std::max(mx.x, p.x);
        mx.y = std::max(mx.y, p.y);
    }
    return true;
}

void Collider2D::DrawGizmos(DebugLines& lines, bool selected) const
{
    std::vector<Vec2> pts;
    LocalOutline(pts);
    if (pts.size() < 2) return;
    const Mat4 m = Owner()->WorldMatrix();
    const Color col = isTrigger ? (selected ? Color{ 1.0f, 0.85f, 0.2f, 1 } : Color{ 0.75f, 0.58f, 0.12f, 1.0f })
                                : (selected ? Color{ 0.4f, 1.0f, 0.5f, 1 } : Color{ 0.2f, 0.62f, 0.32f, 1.0f });
    const auto toWorld = [&](const Vec2& p) { return m.TransformPoint({ p.x, p.y, 0.0f }); };
    for (size_t i = 0; i < pts.size(); ++i) lines.CollisionLine(toWorld(pts[i]), toWorld(pts[(i + 1) % pts.size()]), col, selected);
}

// ─── 모양 ───────────────────────────────────────────────────────────────────

uint64_t BoxCollider2D::CreateShape(uint64_t body, const Vec2& scale)
{
    const b2ShapeDef def = MakeShapeDef(*this);
    const float hx = std::max(std::fabs(size.x * scale.x) * 0.5f, 0.005f);
    const float hy = std::max(std::fabs(size.y * scale.y) * 0.5f, 0.005f);
    const float r = std::clamp(edgeRadius, 0.0f, std::min(hx, hy) * 0.9f);
    const b2Vec2 c{ offset.x * scale.x, offset.y * scale.y };
    const b2Polygon poly = r > 0.0f ? b2MakeOffsetRoundedBox(hx - r, hy - r, c, b2Rot_identity, r)
                                    : b2MakeOffsetBox(hx, hy, c, b2Rot_identity);
    return b2StoreShapeId(b2CreatePolygonShape(LoadBody(body), &def, &poly));
}

void BoxCollider2D::LocalOutline(std::vector<Vec2>& pts) const
{
    const float hx = size.x * 0.5f, hy = size.y * 0.5f;
    pts.push_back({ offset.x - hx, offset.y - hy });
    pts.push_back({ offset.x + hx, offset.y - hy });
    pts.push_back({ offset.x + hx, offset.y + hy });
    pts.push_back({ offset.x - hx, offset.y + hy });
}

uint64_t CircleCollider2D::CreateShape(uint64_t body, const Vec2& scale)
{
    const b2ShapeDef def = MakeShapeDef(*this);
    b2Circle circle;
    circle.center = { offset.x * scale.x, offset.y * scale.y };
    circle.radius = std::max(radius * std::max(std::fabs(scale.x), std::fabs(scale.y)), 0.005f);
    return b2StoreShapeId(b2CreateCircleShape(LoadBody(body), &def, &circle));
}

void CircleCollider2D::LocalOutline(std::vector<Vec2>& pts) const
{
    constexpr int kSeg = 24;
    for (int i = 0; i < kSeg; ++i) {
        const float a = 2.0f * kPhysPi * static_cast<float>(i) / kSeg;
        pts.push_back({ offset.x + std::cos(a) * radius, offset.y + std::sin(a) * radius });
    }
}

uint64_t CapsuleCollider2D::CreateShape(uint64_t body, const Vec2& scale)
{
    const b2ShapeDef def = MakeShapeDef(*this);
    const float w = std::max(std::fabs(size.x * scale.x), 0.01f);
    const float h = std::max(std::fabs(size.y * scale.y), w);
    const float r = w * 0.5f;
    const float hs = std::max(h * 0.5f - r, 0.001f);
    const b2Vec2 c{ offset.x * scale.x, offset.y * scale.y };
    b2Capsule cap;
    cap.center1 = { c.x, c.y - hs };
    cap.center2 = { c.x, c.y + hs };
    cap.radius = r;
    return b2StoreShapeId(b2CreateCapsuleShape(LoadBody(body), &def, &cap));
}

void CapsuleCollider2D::LocalOutline(std::vector<Vec2>& pts) const
{
    const float r = size.x * 0.5f;
    const float hs = std::max(size.y * 0.5f - r, 0.0f);
    constexpr int kHalf = 12;
    for (int i = 0; i <= kHalf; ++i) { // 위 반원 (오른쪽 → 왼쪽)
        const float a = kPhysPi * static_cast<float>(i) / kHalf;
        pts.push_back({ offset.x + std::cos(a) * r, offset.y + hs + std::sin(a) * r });
    }
    for (int i = 0; i <= kHalf; ++i) { // 아래 반원 (왼쪽 → 오른쪽)
        const float a = kPhysPi + kPhysPi * static_cast<float>(i) / kHalf;
        pts.push_back({ offset.x + std::cos(a) * r, offset.y - hs + std::sin(a) * r });
    }
}

// ─── PolygonCollider2D ──────────────────────────────────────────────────────

// points 문자열이 바뀔 때만 다시 읽고 나눈다 (플랫포머 이동·기즈모가 매 프레임 묻는다). 메인 스레드 전용
const PolygonCollider2D::Parsed& PolygonCollider2D::Cached() const
{
    if (m_parsed.valid && m_parsed.source == points) return m_parsed;
    Parsed& c = m_parsed;
    c = Parsed{};
    c.valid = true;
    c.source = points;
    if (!geom2d::ParsePoints(points, c.points)) {
        c.points.clear();
        return c;
    }
    if (c.points.size() > 256) { // 분해 비용 상한 (n²)
        c.points.resize(256);
        c.truncated = true;
    }
    if (!geom2d::Normalize(c.points)) {
        c.points.clear();
        return c;
    }
    c.simple = geom2d::IsSimple(c.points);
    if (!c.simple || !geom2d::DecomposeConvex(c.points, c.pieces, B2_MAX_POLYGON_VERTICES)) {
        // 변이 교차하면 (또는 분해 실패) 볼록 껍질. 8점이 넘으면 다시 나눈다
        c.simple = false;
        const std::vector<Vec2> hull = geom2d::ConvexHull(c.points);
        if (hull.size() < 3 || !geom2d::DecomposeConvex(hull, c.pieces, B2_MAX_POLYGON_VERTICES)) c.pieces.clear();
    }
    return c;
}

bool PolygonCollider2D::Points(std::vector<Vec2>& out) const
{
    out = Cached().points;
    return out.size() >= 3;
}

void PolygonCollider2D::SetPoints(const std::vector<Vec2>& pts)
{
    points = geom2d::FormatPoints(pts);
    RebuildIfPlaying();
}

void PolygonCollider2D::RebuildIfPlaying()
{
    if (!m_inPlay) return;
    // 모양만 다시 만든다 (몸체·속도·조인트 유지, 계속 닿아 있으면 알림 없음)
    RemoveShapes(true);
    BuildShapes();
}

bool PolygonCollider2D::Pieces(std::vector<std::vector<Vec2>>& out, bool* simple) const
{
    const Parsed& c = Cached();
    out = c.pieces;
    if (simple) *simple = c.simple;
    for (auto& piece : out)
        for (Vec2& p : piece) p = { p.x + offset.x, p.y + offset.y };
    return !out.empty();
}

uint64_t PolygonCollider2D::CreateShape(uint64_t /*body*/, const Vec2& /*scale*/) { return 0; } // 여러 모양은 BeginPlay 에서

void PolygonCollider2D::BeginPlay()
{
    if (!PhysicsOf(*this) || m_inPlay) return;
    m_inPlay = true;
    BuildShapes();
}

void PolygonCollider2D::EndPlay()
{
    RemoveShapes(false);
    m_inPlay = false;
}

void PolygonCollider2D::BuildShapes()
{
    PhysicsWorld2D* p = PhysicsOf(*this);
    if (!p || !m_shapes.empty()) return;
    const Parsed& c = Cached();
    if (c.pieces.empty()) {
        CE_LOGW(Physics, "%s: 2D 다각형 충돌체 점이 잘못됐습니다 (\"x y; x y; ...\" 3점 이상)", Owner()->name.c_str());
        p->ReleaseBodyIfUnused(*Owner());
        return;
    }
    if (!c.simple) CE_LOGW(Physics, "%s: 2D 다각형 충돌체 변이 서로 교차해 볼록 껍질로 대신합니다", Owner()->name.c_str());
    if (c.truncated) CE_LOGW(Physics, "%s: 2D 다각형 충돌체 꼭짓점이 256개를 넘어 뒤를 버렸습니다", Owner()->name.c_str());
    const uint64_t body = p->AcquireBody(*Owner());
    if (!body) return;
    const Vec2 scale = WorldScale2D(*Owner());
    const b2ShapeDef def = MakeShapeDef(*this);
    const b2BodyId bid = LoadBody(body);
    b2Vec2 v[B2_MAX_POLYGON_VERTICES];
    size_t dropped = 0;
    for (const auto& piece : c.pieces) {
        int n = 0;
        for (const Vec2& q : piece)
            if (n < B2_MAX_POLYGON_VERTICES) v[n++] = { (q.x + offset.x) * scale.x, (q.y + offset.y) * scale.y };
        const b2Hull hull = b2ComputeHull(v, n);
        if (hull.count < 3) { // 너무 작거나 납작한 조각 (Box2D 용접 거리 0.005m 미만)
            ++dropped;
            continue;
        }
        const b2Polygon poly = b2MakePolygon(&hull, 0.0f);
        m_shapes.push_back(b2StoreShapeId(b2CreatePolygonShape(bid, &def, &poly)));
    }
    if (dropped)
        CE_LOGW(Physics, "%s: 2D 다각형 충돌체 조각 %zu/%zu 개가 너무 작아(0.005m 미만) 빠졌습니다", Owner()->name.c_str(), dropped,
                c.pieces.size());
    if (m_shapes.empty()) {
        p->ReleaseBodyIfUnused(*Owner());
        return;
    }
    m_shape = m_shapes.front();
    p->ShapeAdded(*Owner(), static_cast<int>(m_shapes.size()));
}

void PolygonCollider2D::RemoveShapes(bool rebuilding)
{
    if (PhysicsWorld2D* p = PhysicsOf(*this)) {
        p->ForgetColliderTouches(this, rebuilding);
        for (uint64_t s : m_shapes) {
            const b2ShapeId id = LoadShape(s);
            if (b2Shape_IsValid(id)) b2DestroyShape(id, true);
        }
        if (!m_shapes.empty()) p->ShapeAdded(*Owner(), -static_cast<int>(m_shapes.size()));
        if (!rebuilding) p->ReleaseBodyIfUnused(*Owner()); // 다시 만들 때는 몸체(속도·조인트)를 유지
    }
    m_shapes.clear();
    m_shape = 0;
}

void PolygonCollider2D::LocalOutline(std::vector<Vec2>& pts) const
{
    std::vector<Vec2> raw;
    if (!Points(raw)) return;
    for (const Vec2& p : raw) pts.push_back({ p.x + offset.x, p.y + offset.y });
}

void PolygonCollider2D::WorldPieceBounds(std::vector<std::pair<Vec2, Vec2>>& out) const
{
    const Mat4 m = Owner()->WorldMatrix();
    for (const auto& piece : Cached().pieces) { // 매 프레임 불리므로 복사 없이
        Vec2 mn{ 1e30f, 1e30f }, mx{ -1e30f, -1e30f };
        for (const Vec2& q : piece) {
            const Vec2 p{ q.x + offset.x, q.y + offset.y };
            const float x = m.m[0] * p.x + m.m[4] * p.y + m.m[12];
            const float y = m.m[1] * p.x + m.m[5] * p.y + m.m[13];
            mn = { std::min(mn.x, x), std::min(mn.y, y) };
            mx = { std::max(mx.x, x), std::max(mx.y, y) };
        }
        out.push_back({ mn, mx });
    }
}

void PolygonCollider2D::DrawGizmos(DebugLines& lines, bool selected) const
{
    Collider2D::DrawGizmos(lines, selected); // 외곽선
    if (!selected) return;
    // 선택하면 볼록 조각 나눔선도 (흐리게)
    std::vector<std::vector<Vec2>> pieces;
    if (!Pieces(pieces) || pieces.size() < 2) return;
    const Mat4 m = Owner()->WorldMatrix();
    const Color col{ 0.35f, 0.85f, 0.45f, 0.35f };
    for (const auto& piece : pieces)
        for (size_t i = 0; i < piece.size(); ++i) {
            const Vec2& a = piece[i];
            const Vec2& b = piece[(i + 1) % piece.size()];
            lines.Line(m.TransformPoint({ a.x, a.y, 0.0f }), m.TransformPoint({ b.x, b.y, 0.0f }), col, false);
        }
}

bool PolygonCollider2D::FitToSprite(float tolerancePx, int alphaThreshold, int maxPoints)
{
    const auto* sr = Owner()->GetComponent<SpriteRenderer>();
    if (!sr || sr->IsTiling()) return false;
    auto tex = AssetManager::Get<TextureAsset>(sr->texture);
    if (!tex || !tex->width || !tex->height || tex->pixels.size() < static_cast<size_t>(tex->width) * tex->height * 4) return false;
    float u0, v0, u1, v1, x0, y0, x1, y1;
    sr->FrameUV(u0, v0, u1, v1);
    sr->LocalRect(x0, y0, x1, y1);
    const float W = static_cast<float>(tex->width), H = static_cast<float>(tex->height);
    if (std::fabs(u1 - u0) * W < 1.0f || std::fabs(v1 - v0) * H < 1.0f) return false;
    const int px0 = static_cast<int>(std::floor(std::min(u0, u1) * W + 0.5f)), px1 = static_cast<int>(std::floor(std::max(u0, u1) * W + 0.5f));
    const int py0 = static_cast<int>(std::floor(std::min(v0, v1) * H + 0.5f)), py1 = static_cast<int>(std::floor(std::max(v0, v1) * H + 0.5f));
    const std::vector<Vec2> outline =
        geom2d::TraceAlphaOutline(tex->pixels.data(), static_cast<int>(tex->width), static_cast<int>(tex->height), px0, py0, px1, py1, alphaThreshold);
    if (outline.size() < 3) return false;
    // 픽셀 → 로컬 (m). UV 가 뒤집혀 있으면 (flipX/flipY) 나눗셈 부호가 알아서 뒤집는다. v=0 이 위 = y1
    const auto toLocal = [&](const std::vector<Vec2>& px) {
        std::vector<Vec2> local;
        local.reserve(px.size());
        for (const Vec2& q : px) {
            const float tx = (q.x / W - u0) / (u1 - u0);
            const float ty = (q.y / H - v0) / (v1 - v0);
            local.push_back({ x0 + tx * (x1 - x0), y1 - ty * (y1 - y0) });
        }
        return local;
    };
    // 단순화는 픽셀 공간에서 (가로·세로 픽셀 크기가 달라도 허용 거리가 같다).
    // 허용 거리를 키워 가며 maxPoints 이하 + 단순 다각형인 결과를 찾는다 (단순화가 변을 교차시키면 그 허용은 건너뜀)
    std::vector<Vec2> best;
    for (float tol = std::max(tolerancePx, 0.5f); tol < 4096.0f; tol *= 1.5f) {
        std::vector<Vec2> s = toLocal(geom2d::SimplifyClosed(outline, tol));
        if (!geom2d::Normalize(s) || !geom2d::IsSimple(s)) continue;
        best = std::move(s);
        if (static_cast<int>(best.size()) <= std::max(maxPoints, 3)) break;
    }
    if (best.size() < 3 || static_cast<int>(best.size()) > std::max(maxPoints, 3)) best = geom2d::ConvexHull(toLocal(outline));
    if (best.size() < 3) return false;
    for (Vec2& p : best) p = { p.x - offset.x, p.y - offset.y }; // points 는 offset 제외
    SetPoints(best);
    return true;
}

// ─── Collectible2D ──────────────────────────────────────────────────────────

void Collectible2D::OnTriggerEnter2D(Collider2D* other)
{
    if (m_taken || !other) return;
    GameObject* who = other->Owner();
    const bool ok = collector.empty() ? who->GetComponent<PlatformerController2D>() != nullptr : who->name == collector;
    if (!ok) return;
    m_taken = true;
    World* w = GetWorld();
    if (!w) return;
    if (!counterText.empty())
        if (GameObject* t = w->FindByName(counterText))
            if (auto* ui = t->GetComponent<UIText>()) {
                long cur = 0;
                if (ui->text.rfind(counterPrefix, 0) == 0) cur = std::strtol(ui->text.c_str() + counterPrefix.size(), nullptr, 10);
                ui->text = counterPrefix + std::to_string(cur + value);
            }
    CE_LOGI(Physics, "'%s' 수집 (%s)", Owner()->name.c_str(), who->name.c_str());
    if (!eventName.empty()) w->Events().Emit(eventName, Owner(), who, static_cast<float>(value));
    w->Destroy(Owner());
}

// ─── 충돌 레이어 ────────────────────────────────────────────────────────────

bool Collider2D::LayersCollide(const Collider2D& o) const
{
    const uint32_t catA = 1u << std::clamp(layer, 0, 31), catB = 1u << std::clamp(o.layer, 0, 31);
    return (catA & static_cast<uint32_t>(o.collidesWith)) && (catB & static_cast<uint32_t>(collidesWith));
}

// ─── 조인트 ─────────────────────────────────────────────────────────────────

void Joint2D::BeginPlay()
{
    m_joint = 0;
    if (PhysicsWorld2D* p = PhysicsOf(*this)) p->AddPendingJoint(this);
}

void Joint2D::EndPlay()
{
    if (PhysicsWorld2D* p = PhysicsOf(*this)) {
        p->RemovePendingJoint(this);
        if (m_joint) {
            const b2JointId j = b2LoadJointId(m_joint);
            if (b2Joint_IsValid(j)) b2DestroyJoint(j); // 몸체가 먼저 지워졌으면 Box2D 가 이미 없앴다
        }
    }
    m_joint = 0;
}

void Joint2D::WorldAnchors(Vec2& self, Vec2& other) const
{
    const Vec3 a = Owner()->WorldMatrix().TransformPoint({ anchor.x, anchor.y, 0.0f });
    self = { a.x, a.y };
    if (autoConnectedAnchor) {
        other = self;
        return;
    }
    World* w = GetWorld();
    GameObject* o = (w && !connectedObject.empty()) ? w->FindByName(connectedObject) : nullptr;
    if (o) {
        const Vec3 b = o->WorldMatrix().TransformPoint({ connectedAnchor.x, connectedAnchor.y, 0.0f });
        other = { b.x, b.y };
    } else {
        other = connectedAnchor; // 월드 좌표
    }
}

bool Joint2D::TryCreate(PhysicsWorld2D& p)
{
    if (m_joint || !enabled) return true;
    World* w = p.GetWorld();
    if (!w) return true;
    const uint64_t bodyB = p.BodyOf(*Owner());
    if (!bodyB) return false; // 내 몸체가 아직 없다
    uint64_t bodyA = 0;
    if (connectedObject.empty()) {
        bodyA = p.GroundBody();
    } else {
        GameObject* o = w->FindByName(connectedObject);
        if (!o) {
            CE_LOGW(Physics, "조인트: '%s' 의 연결 상대 '%s' 를 찾지 못함", Owner()->name.c_str(), connectedObject.c_str());
            return true;
        }
        bodyA = p.AcquireBody(*o); // 몸체가 없으면 정적 몸체로
    }
    if (!bodyA || bodyA == bodyB) return true;
    Vec2 ws, wo;
    WorldAnchors(ws, wo);
    const b2Vec2 la = b2Body_GetLocalPoint(b2LoadBodyId(bodyA), { wo.x, wo.y });
    const b2Vec2 lb = b2Body_GetLocalPoint(b2LoadBodyId(bodyB), { ws.x, ws.y });
    m_joint = CreateJoint(p.WorldHandle(), bodyA, bodyB, { la.x, la.y }, { lb.x, lb.y }, wo, ws);
    return true;
}

void Joint2D::DrawGizmos(DebugLines& lines, bool selected) const
{
    Vec2 ws, wo;
    WorldAnchors(ws, wo);
    const float z = Owner()->WorldPosition().z;
    const Color c = selected ? Color{ 1.0f, 0.55f, 0.2f, 1 } : Color{ 1.0f, 0.55f, 0.2f, 0.5f };
    lines.Line({ ws.x, ws.y, z }, { wo.x, wo.y, z }, c, true);
    lines.Circle({ ws.x, ws.y, z }, { 0.12f, 0, 0 }, { 0, 0.12f, 0 }, c, 12, true);
    lines.Circle({ wo.x, wo.y, z }, { 0.08f, 0, 0 }, { 0, 0.08f, 0 }, c, 12, true);
}

namespace {
b2JointDef BaseDef(uint64_t bodyA, uint64_t bodyB, const Vec2& la, const Vec2& lb, bool collide, void* user)
{
    b2JointDef d{};
    d.bodyIdA = b2LoadBodyId(bodyA);
    d.bodyIdB = b2LoadBodyId(bodyB);
    d.localFrameA = { { la.x, la.y }, b2Rot_identity };
    d.localFrameB = { { lb.x, lb.y }, b2Rot_identity };
    d.collideConnected = collide;
    d.userData = user;
    return d;
}
constexpr float kJointDegToRad = kPhysPi / 180.0f;
} // namespace

uint64_t HingeJoint2D::CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& la, const Vec2& lb, const Vec2&, const Vec2&)
{
    b2RevoluteJointDef d = b2DefaultRevoluteJointDef();
    const b2JointDef base = BaseDef(bodyA, bodyB, la, lb, collideConnected, this);
    d.base.bodyIdA = base.bodyIdA;
    d.base.bodyIdB = base.bodyIdB;
    d.base.localFrameA = base.localFrameA;
    d.base.localFrameB = base.localFrameB;
    d.base.collideConnected = base.collideConnected;
    d.base.userData = base.userData;
    d.enableMotor = useMotor;
    d.motorSpeed = motorSpeed * kJointDegToRad;
    d.maxMotorTorque = maxMotorTorque;
    d.enableLimit = useLimits;
    d.lowerAngle = std::clamp(std::min(lowerAngle, upperAngle), -178.0f, 178.0f) * kJointDegToRad;
    d.upperAngle = std::clamp(std::max(lowerAngle, upperAngle), -178.0f, 178.0f) * kJointDegToRad;
    return b2StoreJointId(b2CreateRevoluteJoint(b2LoadWorldId(world), &d));
}

void HingeJoint2D::SetMotorSpeed(float degPerSecond)
{
    motorSpeed = degPerSecond;
    useMotor = true;
    if (!m_joint) return;
    const b2JointId j = b2LoadJointId(m_joint);
    if (!b2Joint_IsValid(j)) return;
    b2RevoluteJoint_EnableMotor(j, true);
    b2RevoluteJoint_SetTargetMotorSpeed(j, degPerSecond * kJointDegToRad);
    b2Joint_WakeBodies(j);
}

uint64_t DistanceJoint2D::CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& la, const Vec2& lb, const Vec2& wa,
                                      const Vec2& wb)
{
    b2DistanceJointDef d = b2DefaultDistanceJointDef();
    const b2JointDef base = BaseDef(bodyA, bodyB, la, lb, collideConnected, this);
    d.base.bodyIdA = base.bodyIdA;
    d.base.bodyIdB = base.bodyIdB;
    d.base.localFrameA = base.localFrameA;
    d.base.localFrameB = base.localFrameB;
    d.base.collideConnected = base.collideConnected;
    d.base.userData = base.userData;
    const float dx = wb.x - wa.x, dy = wb.y - wa.y;
    d.length = length >= 0.0f ? length : std::sqrt(dx * dx + dy * dy);
    d.enableSpring = spring;
    d.hertz = frequency;
    d.dampingRatio = dampingRatio;
    return b2StoreJointId(b2CreateDistanceJoint(b2LoadWorldId(world), &d));
}

uint64_t WheelJoint2D::CreateJoint(uint32_t world, uint64_t bodyA, uint64_t bodyB, const Vec2& la, const Vec2& lb, const Vec2&, const Vec2&)
{
    b2WheelJointDef d = b2DefaultWheelJointDef();
    const b2JointDef base = BaseDef(bodyA, bodyB, la, lb, collideConnected, this);
    d.base.bodyIdA = base.bodyIdA;
    d.base.bodyIdB = base.bodyIdB;
    // 서스펜션 축 = A 프레임의 x 축 (몸통이 회전해 있어도 몸통 기준 방향)
    const b2Rot bodyRot = b2Body_GetRotation(base.bodyIdA);
    d.base.localFrameA = { base.localFrameA.p, b2InvMulRot(bodyRot, b2MakeRot(axisAngle * kJointDegToRad)) };
    d.base.localFrameB = { base.localFrameB.p, b2InvMulRot(b2Body_GetRotation(base.bodyIdB), b2MakeRot(axisAngle * kJointDegToRad)) };
    d.base.collideConnected = base.collideConnected;
    d.base.userData = base.userData;
    d.enableSpring = true;
    d.hertz = frequency;
    d.dampingRatio = dampingRatio;
    d.enableMotor = useMotor;
    d.motorSpeed = motorSpeed * kJointDegToRad;
    d.maxMotorTorque = maxMotorTorque;
    return b2StoreJointId(b2CreateWheelJoint(b2LoadWorldId(world), &d));
}

void WheelJoint2D::SetMotorSpeed(float degPerSecond)
{
    motorSpeed = degPerSecond;
    useMotor = true;
    if (!m_joint) return;
    const b2JointId j = b2LoadJointId(m_joint);
    if (!b2Joint_IsValid(j)) return;
    b2WheelJoint_EnableMotor(j, true);
    b2WheelJoint_SetTargetMotorSpeed(j, degPerSecond * kJointDegToRad);
    b2Joint_WakeBodies(j);
}
} // namespace ce
