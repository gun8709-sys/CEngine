#include "ce/Components.h"
#include "ce/DebugDraw.h"
#include "ce/Input.h"
#include "ce/World.h"

#include <algorithm>
#include <cmath>

namespace ce {

// ─── 리플렉션 등록 ───────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(MeshRenderer, "메시 렌더러")
{
    type.EnumProperty(&MeshRenderer::shape, "shape", "도형",
                      { { 0, "Cube", "정육면체" }, { 1, "Sphere", "구" }, { 2, "Plane", "평면" }, { 3, "Cylinder", "원기둥" } });
    type.Property(&MeshRenderer::material, "material", "머티리얼").Accepts(AssetType::Material).Tooltip("지정하면 아래 색·재질 값 대신 머티리얼 사용");
    type.Property(&MeshRenderer::color, "color", "색상");
    type.Property(&MeshRenderer::metallic, "metallic", "금속성").Range(0.0f, 1.0f).Speed(0.01f).Category("재질");
    type.Property(&MeshRenderer::roughness, "roughness", "거칠기").Range(0.02f, 1.0f).Speed(0.01f).Category("재질");
    type.Property(&MeshRenderer::emissive, "emissive", "발광 색").Category("재질");
    type.Property(&MeshRenderer::emissiveIntensity, "emissiveIntensity", "발광 세기").Range(0.0f, 100.0f).Speed(0.05f).Category("재질");
}

CE_IMPLEMENT_CLASS(BoxCollider, "상자 충돌체")
{
    type.Property(&BoxCollider::center, "center", "중심").Speed(0.02f);
    type.Property(&BoxCollider::size, "size", "크기").Speed(0.02f).Range(0.0f, 10000.0f);
}

CE_IMPLEMENT_CLASS(DirectionalLight, "방향광")
{
    type.Property(&DirectionalLight::color, "color", "색상");
    type.Property(&DirectionalLight::intensity, "intensity", "세기").Range(0.0f, 10.0f).Speed(0.01f);
}

CE_IMPLEMENT_CLASS(PointLight, "점광원")
{
    type.Property(&PointLight::color, "color", "색상");
    type.Property(&PointLight::intensity, "intensity", "세기").Range(0.0f, 1000.0f).Speed(0.05f);
    type.Property(&PointLight::range, "range", "범위(m)").Range(0.1f, 500.0f).Speed(0.05f);
}

CE_IMPLEMENT_CLASS(CameraComponent, "카메라")
{
    type.EnumProperty(&CameraComponent::projection, "projection", "투영",
                      { { 0, "Perspective", "원근 (3D)" }, { 1, "Orthographic", "직교 (2D)" } });
    type.Property(&CameraComponent::fovDeg, "fovDeg", "시야각(도)").Range(5.0f, 170.0f).Speed(0.2f);
    type.Property(&CameraComponent::orthoSize, "orthoSize", "직교 크기(m)").Range(0.01f, 10000.0f).Speed(0.05f).Tooltip("직교 투영일 때 화면 세로 절반이 덮는 월드 크기");
    type.Property(&CameraComponent::nearClip, "nearClip", "근평면").Range(0.001f, 100.0f).Speed(0.001f);
    type.Property(&CameraComponent::farClip, "farClip", "원평면").Range(1.0f, 100000.0f).Speed(1.0f);
    type.Property(&CameraComponent::primary, "primary", "주 카메라").Tooltip("플레이 시 이 카메라로 화면을 그린다");
}

CE_IMPLEMENT_CLASS(FirstPersonController, "1인칭 컨트롤러")
{
    type.Property(&FirstPersonController::walkSpeed, "walkSpeed", "걷기 속도(m/s)").Range(0.0f, 100.0f);
    type.Property(&FirstPersonController::runMultiplier, "runMultiplier", "달리기 배율").Range(1.0f, 10.0f).Speed(0.01f);
    type.Property(&FirstPersonController::jumpSpeed, "jumpSpeed", "점프 속도(m/s)").Range(0.0f, 100.0f);
    type.Property(&FirstPersonController::gravity, "gravity", "중력(m/s²)").Range(0.0f, 200.0f);
    type.Property(&FirstPersonController::lookSensitivity, "lookSensitivity", "마우스 감도(도/px)").Range(0.01f, 2.0f).Speed(0.005f);
    type.Property(&FirstPersonController::radius, "radius", "반경").Range(0.05f, 5.0f).Speed(0.01f).Category("충돌");
    type.Property(&FirstPersonController::height, "height", "키").Range(0.1f, 10.0f).Speed(0.01f).Category("충돌");
}

CE_IMPLEMENT_CLASS(Rotator, "회전")
{
    type.Property(&Rotator::degreesPerSecond, "degreesPerSecond", "초당 회전(도)").Speed(1.0f);
}

CE_IMPLEMENT_CLASS(Oscillator, "왕복 이동")
{
    type.Property(&Oscillator::amplitude, "amplitude", "진폭(m)").Speed(0.02f);
    type.Property(&Oscillator::frequency, "frequency", "주파수(Hz)").Range(0.0f, 20.0f).Speed(0.01f);
}

// ─── MeshRenderer ───────────────────────────────────────────────────────────

void MeshRenderer::LocalBounds(Vec3& mn, Vec3& mx) const
{
    mn = { -0.5f, -0.5f, -0.5f };
    mx = { 0.5f, 0.5f, 0.5f };
    if (shape == MeshShape::Plane) {
        mn.y = -0.005f;
        mx.y = 0.005f;
    }
}

// ─── BoxCollider ────────────────────────────────────────────────────────────

void BoxCollider::WorldAabb(Vec3& mn, Vec3& mx) const
{
    const Mat4 m = Owner()->WorldMatrix();
    const Vec3 h = size * 0.5f;
    mn = { 1e30f, 1e30f, 1e30f };
    mx = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < 8; ++i) {
        const Vec3 p = m.TransformPoint({ center.x + ((i & 1) ? h.x : -h.x), center.y + ((i & 2) ? h.y : -h.y),
                                          center.z + ((i & 4) ? h.z : -h.z) });
        for (int k = 0; k < 3; ++k) {
            mn[k] = std::min(mn[k], p[k]);
            mx[k] = std::max(mx[k], p[k]);
        }
    }
}

void BoxCollider::DrawGizmos(DebugLines& lines, bool selected) const
{
    // 선택하면 진하게·맨 위. 선택 안 됐으면: 메시 없는 충돌체(보이지 않는 벽·영역)는 항상, 메시에 붙은 것은 엔진 설정을 켰을 때만
    if (!selected && !lines.showMeshColliders) {
        if (const auto* mr = Owner()->GetComponent<MeshRenderer>(); mr && mr->enabled) return;
    }
    const Vec3 h = size * 0.5f;
    const Color col = selected ? Color{ 0.45f, 1.0f, 0.45f, 1.0f } : Color{ 0.2f, 0.62f, 0.32f, 1.0f };
    lines.Box(Owner()->WorldMatrix(), center - h, center + h, col, selected, lines.collisionWidth);
}

// ─── DirectionalLight ───────────────────────────────────────────────────────

Vec3 DirectionalLight::Direction() const
{
    const Vec3 d = Normalize(-Owner()->WorldMatrix().GetAxis(2));
    return Length(d) > 0.5f ? d : Vec3{ 0, -1, 0 };
}

void DirectionalLight::DrawGizmos(DebugLines& lines, bool selected) const
{
    const Mat4 m = Owner()->WorldMatrix();
    const Vec3 p = m.GetTranslation();
    const Color c = selected ? Color{ 1.0f, 0.85f, 0.3f, 1 } : Color{ 0.9f, 0.8f, 0.4f, 1 };
    const Vec3 u = Normalize(m.GetAxis(0)) * 0.35f, v = Normalize(m.GetAxis(1)) * 0.35f;
    lines.Circle(p, u, v, c, 16);
    const Vec3 d = Direction();
    lines.Arrow(p, p + d * 1.5f, c, 0.25f);
    for (int i = 0; i < 4; ++i) {
        const float a = i * kPi * 0.5f;
        const Vec3 o = u * std::cos(a) + v * std::sin(a);
        lines.Line(p + o, p + o + d * 0.8f, c);
    }
}

// ─── CameraComponent ────────────────────────────────────────────────────────

void CameraComponent::ApplyTo(Camera& cam) const
{
    cam.SetFromMatrix(Owner()->WorldMatrix());
    cam.fovY = fovDeg * kDegToRad;
    cam.nearZ = nearClip;
    cam.farZ = farClip;
    cam.orthographic = projection == CameraProjection::Orthographic;
    cam.orthoHalfHeight = orthoSize;
}

void CameraComponent::DrawGizmos(DebugLines& lines, bool selected) const
{
    // 스케일 영향 없이 위치·방향만 쓴다
    Camera c;
    ApplyTo(c);
    float f[3], r[3];
    c.Forward(f);
    c.Right(r);
    const Vec3 fw{ f[0], f[1], f[2] }, rt{ r[0], r[1], r[2] };
    const Vec3 up = Cross(rt, fw);
    Mat4 m;
    for (int i = 0; i < 3; ++i) {
        m.m[0 + i] = rt[i];
        m.m[4 + i] = up[i];
        m.m[8 + i] = -fw[i];
    }
    m.m[12] = c.pos[0];
    m.m[13] = c.pos[1];
    m.m[14] = c.pos[2];
    const Color col = selected ? Color{ 1.0f, 1.0f, 1.0f, 1 } : Color{ 0.75f, 0.75f, 0.8f, 1 };
    if (c.orthographic) { // 직교: 16:9 화면이 덮는 영역 상자 (선택 시 원평면 쪽으로 조금 길게)
        const float h = c.orthoHalfHeight, w = h * 16.0f / 9.0f;
        lines.Box(m, { -w, -h, -(selected ? 3.0f : 0.6f) }, { w, h, -c.nearZ }, col);
        return;
    }
    lines.Frustum(m, c.fovY, 16.0f / 9.0f, 0.15f, selected ? 3.0f : 0.6f, col);
}

// ─── FirstPersonController ──────────────────────────────────────────────────

namespace {
constexpr float kSkin = 0.001f;
constexpr float kMaxPitch = 89.0f;
} // namespace

void FirstPersonController::BeginPlay()
{
    GameObject* o = Owner();
    m_pos = o->WorldPosition();
    m_spawn = m_pos;
    m_yaw = -o->rotation.y; // 오브젝트 Y 회전 +θ → 시선 왼쪽. 시점 yaw 는 오른쪽이 +
    m_spawnYaw = m_yaw;
    m_velY = 0.0f;
    m_onGround = false;
    m_jumpBuffer = 0.0f;
    m_boxes.clear();
    m_prevBoxes.clear();
    m_groundKey = nullptr;
    m_groundObj = 0;
    m_groundVel = {};
    m_airVel = {};
    m_lastTickTime = -1.0;
    m_passThrough.clear();
    m_prevDt = 0.0f;
    m_sinceGround = 1.0f;
    m_cameraId = 0;
    if (auto* cam = o->GetComponentInChildren<CameraComponent>()) {
        GameObject* camObj = cam->Owner();
        m_cameraId = camObj->Id();
        m_pitch = camObj == o ? 0.0f : camObj->rotation.x;
    }
}

namespace {
// root 와 그 자손 중 ID 가 id 인 오브젝트 (없으면 nullptr)
GameObject* FindInSubtree(GameObject& root, uint64_t id)
{
    if (root.Id() == id) return &root;
    for (const auto& ch : root.Children())
        if (GameObject* f = FindInSubtree(*ch, id)) return f;
    return nullptr;
}
} // namespace

bool FirstPersonController::OverlapsXZ(const Box& b) const
{
    return m_pos.x + radius > b.mn.x && m_pos.x - radius < b.mx.x && m_pos.z + radius > b.mn.z && m_pos.z - radius < b.mx.z;
}

bool FirstPersonController::Overlaps(const Box& b) const { return OverlapsXZ(b) && m_pos.y + height > b.mn.y && m_pos.y < b.mx.y; }

bool FirstPersonController::GroundBelow(float gap, float& outTop, const Box** outBox) const
{
    bool found = false;
    for (const Box& b : m_boxes)
        if (OverlapsXZ(b) && b.mx.y <= m_pos.y + 1e-5f && b.mx.y >= m_pos.y - gap && (!found || b.mx.y > outTop)) {
            outTop = b.mx.y;
            if (outBox) *outBox = &b;
            found = true;
        }
    return found;
}

const FirstPersonController::Box* FirstPersonController::PrevBox(const Box& b) const
{
    auto it = std::lower_bound(m_prevBoxes.begin(), m_prevBoxes.end(), b.key, [](const Box& p, const void* k) { return std::less<const void*>()(p.key, k); });
    return it != m_prevBoxes.end() && it->key == b.key && it->objId == b.objId ? &*it : nullptr;
}

namespace {
constexpr float kMaxPlatformSpeed = 50.0f; // m/s. 한 Tick 이동이 이보다 빠르면 순간 이동으로 보고 따라가지 않는다
Vec3 Center(const Vec3& mn, const Vec3& mx) { return (mn + mx) * 0.5f; }
} // namespace

// 1) 밟고 있던 충돌체가 지난 Tick 뒤 움직였으면 그만큼 따라 옮긴다 (수직은 윗면에 붙이고, 수평은 벽에 막히게 축별 이동).
//    수평 이동량은 AABB 중심 차이 — 제자리 회전·크기 변화로 AABB 모서리가 움직여도 끌려가지 않게.
// 2) 움직이는 충돌체가 몸을 파고들었으면 그 충돌체가 이번에 움직인 거리 안에서 가장 얕은 쪽으로 밀어낸다 (위로 밀리면 그 위에 섬).
//    밀어낸 자리가 다른 충돌체와 겹치면(벽과 사이에 낌) 밀지 않는다 — 벽 속으로 넣었다가 그 윗면으로 순간 이동하지 않게.
//    멈춘 충돌체는 건드리지 않는다 — 처음부터 겹친 정적 상자의 동작은 예전(이동 축 기준 밀어내기) 그대로.
// 플레이어의 조상(부모 발판)에 붙은 충돌체는 제외한다 — 부모 이동은 이미 WorldPosition 에 들어 있다
void FirstPersonController::RideAndDepenetrate(float dt)
{
    m_groundVel = {};
    if (dt <= 0.0f) return;
    // 몸을 지나가게 둔 충돌체는 몸과 떨어질 때까지 계속 지나가게 둔다 (멈춘 순간 윗면·옆면으로 순간 이동하지 않게)
    m_passThrough.erase(std::remove_if(m_passThrough.begin(), m_passThrough.end(),
                                       [&](const void* k) {
                                           for (const Box& b : m_boxes)
                                               if (b.key == k) return !Overlaps(b);
                                           return true;
                                       }),
                        m_passThrough.end());
    // 발판 이동 컴포넌트가 이 컨트롤러보다 늦게 Tick 하면 차이는 지난 프레임 동안의 이동이다 — 두 dt 중 큰 것으로 나눈다
    const float dtRef = std::max(dt, m_prevDt);
    m_prevDt = dt;
    auto carried = [&](const Box& cur, const Box& prev, Vec3& d) {
        const Vec3 c = Center(cur.mn, cur.mx) - Center(prev.mn, prev.mx);
        d = { c.x, cur.mx.y - prev.mx.y, c.z };
        const float l = Length(d);
        return l > 0.0f && l <= kMaxPlatformSpeed * dtRef;
    };
    if (m_onGround && m_groundKey) {
        const Box* cur = nullptr;
        for (const Box& b : m_boxes)
            if (b.key == m_groundKey && b.objId == m_groundObj) { cur = &b; break; }
        const Box* prev = cur && !cur->ancestor ? PrevBox(*cur) : nullptr;
        if (Vec3 d; prev && carried(*cur, *prev, d)) {
            m_groundVel = d * (1.0f / dtRef);
            // 수직도 충돌 검사를 거치는 축 이동으로 (밟은 발판만 잠깐 빼고): 내려가다 옆 바닥 윗면에 걸리면 거기 서고(밟은 발판이 바뀜),
            // 올라가다 천장에 막히면 거기서 멈춘다 — 그때 발판이 몸과 겹치면 눌린 것이라 발판이 몸을 지나가게 둔다
            const float dy = d.y > 0.0f ? std::max(d.y, cur->mx.y + kSkin - m_pos.y) : d.y;
            m_passThrough.push_back(cur->key);
            MoveAxis(1, dy);
            m_passThrough.pop_back();
            if (Overlaps(*cur) && !IsPassThrough(*cur)) m_passThrough.push_back(cur->key);
            MoveAxis(0, d.x);
            MoveAxis(2, d.z);
        }
    }
    for (int pass = 0; pass < 2; ++pass)
        for (const Box& b : m_boxes) {
            if (b.ancestor || !Overlaps(b) || IsPassThrough(b)) continue;
            const Box* prev = PrevBox(b);
            if (!prev || (prev->mn == b.mn && prev->mx == b.mx)) continue; // 멈춘 것·새로 생긴 것은 제외
            if (Vec3 d; !carried(b, *prev, d)) continue;                   // 순간 이동한 충돌체는 밀지 않는다
            // 각 방향으로 빠져나가는 데 필요한 거리 (+x, -x, +y, -y, +z, -z)
            const float push[6] = { b.mx.x - (m_pos.x - radius), (m_pos.x + radius) - b.mn.x, b.mx.y - m_pos.y,
                                    (m_pos.y + height) - b.mn.y, b.mx.z - (m_pos.z - radius), (m_pos.z + radius) - b.mn.z };
            // 충돌체가 이번에 그 방향으로 움직인 만큼만 밀 수 있다 (움직여서 파고든 깊이). 그보다 깊으면 몸이 스스로 들어간 것이라
            // 밀어내지 않는다 — 발판 밑면에 옆으로 낀 몸을 윗면까지 순간 이동시키지 않게
            const Vec3 moveMn = b.mn - prev->mn, moveMx = b.mx - prev->mx;
            constexpr float kSlack = 0.02f;
            int best = -1;
            for (int i = 0; i < 6; ++i) {
                const int axis = i / 2;
                const float moved = (i % 2 == 0) ? std::max(moveMx[axis], 0.0f) : std::max(-moveMn[axis], 0.0f);
                // 한 번에 몸 폭(수직은 키)보다 멀리 밀지 않는다 — 그보다 멀면 밀어낸 끝 위치만 보는 끼임 검사가 얇은 벽을 건너뛸 수 있다
                const float limit = axis == 1 ? height : 2.0f * radius;
                if (moved <= 0.0f || push[i] > moved + kSlack || push[i] > limit) continue;
                if (best < 0 || push[i] < push[best]) best = i;
            }
            if (best < 0) { // 움직인 거리보다 깊이 겹침 = 지난 Tick 에 낀 채로 남은 것. 밀지 않고 지나가게 둔다
                m_passThrough.push_back(b.key);
                continue;
            }
            const int axis = best / 2;
            const float before = m_pos[axis];
            m_pos[axis] += (best % 2 == 0) ? push[best] + kSkin : -(push[best] + kSkin);
            bool wedged = false;
            for (const Box& other : m_boxes)
                if (&other != &b && !other.ancestor && !IsPassThrough(other) && Overlaps(other)) { wedged = true; break; }
            if (wedged) { // 벽(또는 바닥·천장)과 사이에 낌 — 밀지 않고, 이번 Tick 동안 이 충돌체는 몸을 지나가게 둔다
                m_pos[axis] = before; //  (MoveAxis 가 겹친 이 상자를 착지·머리 부딪힘으로 읽어 윗면·밑면으로 순간 이동시키지 않게)
                m_passThrough.push_back(b.key);
                continue;
            }
            if (best == 2) { // 위로 밀림 = 그 위에 섬
                m_velY = std::max(m_velY, 0.0f);
                m_onGround = true;
                m_groundKey = b.key;
                m_groundObj = b.objId;
                m_groundVel = (Center(b.mn, b.mx) - Center(prev->mn, prev->mx)) * (1.0f / dtRef);
            } else if (best == 3) {
                m_velY = std::min(m_velY, 0.0f); // 머리 위에서 내려오는 것에 눌림
            }
        }
}

bool FirstPersonController::IsPassThrough(const Box& b) const
{
    return std::find(m_passThrough.begin(), m_passThrough.end(), b.key) != m_passThrough.end();
}

// 축 하나씩 움직이고 겹친 상자 면에 붙인다 (축 분리 AABB 충돌). 막혔으면 true
bool FirstPersonController::MoveAxis(int axis, float delta)
{
    if (delta == 0.0f) return false;
    float& p = m_pos[axis];
    p += delta;
    const float extentMin = axis == 1 ? 0.0f : radius;
    const float extentMax = axis == 1 ? height : radius;
    bool blocked = false;
    for (const Box& b : m_boxes) {
        if (!Overlaps(b) || IsPassThrough(b)) continue;
        blocked = true;
        if (delta > 0.0f) {
            p = b.mn[axis] - extentMax - kSkin;
            if (axis == 1) m_velY = 0.0f; // 머리 부딪힘
        } else {
            p = b.mx[axis] + extentMin + kSkin;
            if (axis == 1) { // 착지. 붙인 뒤에도 겹치는 더 높은 상자가 있으면 다시 붙으므로 마지막 것 = 가장 높은 윗면
                m_velY = 0.0f;
                m_onGround = true;
                m_groundKey = b.key;
                m_groundObj = b.objId;
            }
        }
    }
    return blocked;
}

void FirstPersonController::Tick(float dt)
{
    GameObject* o = Owner();
    World* world = o->GetWorld();

    // 충돌 대상: 자기 자신·자식을 제외한 활성 BoxCollider. 월드 AABB 는 이 Tick 동안 변하지 않으므로 한 번만 계산.
    // 지난 Tick 목록은 남겨 두고(움직인 발판 판정) 새 목록을 충돌체 순으로 정렬한다
    m_prevBoxes.swap(m_boxes);
    m_boxes.clear();
    // 컨트롤러가 꺼져 있었거나 오브젝트가 쉬었다 오면(지난 Tick 이 바로 앞 Tick 이 아님) 지난 목록의 차이는 누적 이동이라 버린다
    const double now = world->TimeSeconds();
    if (m_lastTickTime < 0.0 || now - m_lastTickTime > static_cast<double>(dt) * 1.01 + 1e-5) m_prevBoxes.clear();
    m_lastTickTime = now;
    world->ForEach([&](GameObject& g) {
        if (!g.active) return false;
        if (&g == o || g.IsDescendantOf(o)) return true;
        for (const auto& c : g.Components())
            if (c->enabled && c->IsA<BoxCollider>()) {
                Box b;
                static_cast<const BoxCollider*>(c.get())->WorldAabb(b.mn, b.mx);
                b.key = c.get();
                b.objId = g.Id();
                b.ancestor = o->IsDescendantOf(&g);
                m_boxes.push_back(b);
            }
        return true;
    });
    std::sort(m_boxes.begin(), m_boxes.end(), [](const Box& a, const Box& b) { return std::less<const void*>()(a.key, b.key); });

    constexpr float kPadLookDegPerSec = 180.0f; // 게임패드 오른쪽 스틱 끝까지 = 초당 180도
    m_yaw += Input::MouseDeltaX() * lookSensitivity + Input::LookX() * kPadLookDegPerSec * dt;
    m_pitch = std::clamp(m_pitch - Input::MouseDeltaY() * lookSensitivity - Input::LookY() * kPadLookDegPerSec * dt, -kMaxPitch, kMaxPitch);

    const float fw = (Input::KeyDown(SDL_SCANCODE_W) ? 1.0f : 0.0f) - (Input::KeyDown(SDL_SCANCODE_S) ? 1.0f : 0.0f) + Input::MoveY();
    const float rt = (Input::KeyDown(SDL_SCANCODE_D) ? 1.0f : 0.0f) - (Input::KeyDown(SDL_SCANCODE_A) ? 1.0f : 0.0f) + Input::MoveX(); // + 터치 스틱·패드 왼쪽 스틱
    const float yr = m_yaw * kDegToRad;
    float mx = std::sin(yr) * fw + std::cos(yr) * rt; // 수평 이동만
    float mz = -std::cos(yr) * fw + std::sin(yr) * rt;
    const float len = std::sqrt(mx * mx + mz * mz);
    if (len > 1.0f) { mx /= len; mz /= len; }
    const bool run = Input::KeyDown(SDL_SCANCODE_LSHIFT) || Input::KeyDown(SDL_SCANCODE_RSHIFT);
    const float speed = walkSpeed * (run ? runMultiplier : 1.0f);

    m_pos = o->WorldPosition(); // 에디터(Details)나 다른 컴포넌트가 옮겼으면 반영
    // 움직이는 발판: 입력·점프 전에 발판 이동을 먼저 반영한다 (발판 속도를 알아야 점프가 이어받는다)
    RideAndDepenetrate(dt);

    // 점프: 눌림은 한 프레임뿐이라 착지 직전에 누른 것도 잠깐 기억하고(버퍼), 발판에서 막 떨어진 직후도 허용(코요테).
    // 둘 다 시간 기준이라 프레임률과 무관하다 (2D PlatformerController2D 와 같은 방식)
    constexpr float kJumpBuffer = 0.1f, kCoyote = 0.1f;
    m_jumpBuffer = Input::JumpPressed() ? kJumpBuffer : std::max(m_jumpBuffer - dt, 0.0f);
    m_sinceGround = m_onGround ? 0.0f : m_sinceGround + dt;
    const bool wasOnGround = m_onGround;
    if (m_jumpBuffer > 0.0f && m_sinceGround <= kCoyote && m_velY <= 0.0f) {
        m_velY = jumpSpeed + std::max(m_groundVel.y, 0.0f); // 올라가는 발판에서 뛰면 그 속도도 더한다
        m_onGround = false;
        m_jumpBuffer = 0.0f;
        m_sinceGround = kCoyote + 1.0f; // 같은 체공 중 다시 뛰지 않게
    }

    // 이어받은 속도는 벽에 막힌 축에서 끝난다 (벽을 넘는 순간 옆으로 튀어 나가지 않게)
    if (MoveAxis(0, (mx * speed + m_airVel.x) * dt)) m_airVel.x = 0.0f;
    if (MoveAxis(2, (mz * speed + m_airVel.z) * dt)) m_airVel.z = 0.0f;
    m_velY -= gravity * dt;
    m_onGround = false;
    MoveAxis(1, m_velY * dt);
    // 바닥 붙임: 착지하면 kSkin 만큼 떠서 멈추므로, 프레임이 빠르면(dt 작음) 몇 프레임 동안 바닥에 닿지 않은 것으로 나왔다.
    // 발밑 2*kSkin 안에 윗면이 있으면 그 위(kSkin)에 붙여 서 있게 한다
    if (float top = 0.0f; !m_onGround && m_velY <= 0.0f) {
        const Box* gb = nullptr;
        if (GroundBelow(2.0f * kSkin, top, &gb)) {
            m_pos.y = top + kSkin;
            m_velY = 0.0f;
            m_onGround = true;
            m_groundKey = gb->key;
            m_groundObj = gb->objId;
        }
    }
    if (m_onGround) {
        m_airVel = {}; // 착지하면 이어받은 속도는 끝
    } else {
        if (wasOnGround) m_airVel = { m_groundVel.x, 0.0f, m_groundVel.z }; // 발판에서 뛰거나 걸어 나가면 발판의 수평 속도를 이어받는다
        m_groundKey = nullptr;
        m_groundObj = 0;
    }

    if (m_pos.y < world->settings.killZ) { // 떨어지면 시작 위치로
        m_pos = m_spawn;
        m_yaw = m_spawnYaw;
        m_velY = 0.0f;
        m_airVel = {};
        m_groundKey = nullptr;
        m_groundObj = 0;
    }

    o->SetWorldMatrix(Mat4::TRS(m_pos, { 0, -m_yaw, 0 }, o->scale));
    // 카메라는 ID 로 매번 찾는다 (자식 카메라가 Destroy 됐으면 건너뜀)
    if (GameObject* camObj = m_cameraId ? FindInSubtree(*o, m_cameraId) : nullptr; camObj && camObj != o) {
        camObj->rotation.x = m_pitch;
        camObj->rotation.z = 0.0f;
    }
}

void FirstPersonController::DrawGizmos(DebugLines& lines, bool selected) const
{
    const Vec3 p = Owner()->WorldPosition();
    const Color c = selected ? Color{ 0.4f, 1.0f, 0.5f, 1 } : Color{ 0.3f, 0.7f, 0.4f, 1 };
    const Vec3 u{ radius, 0, 0 }, v{ 0, 0, radius };
    lines.Circle(p, u, v, c, 20, false, lines.collisionWidth);
    lines.Circle(p + Vec3{ 0, height, 0 }, u, v, c, 20, false, lines.collisionWidth);
    for (int i = 0; i < 4; ++i) {
        const float a = i * kPi * 0.5f;
        const Vec3 o = u * std::cos(a) + v * std::sin(a);
        lines.CollisionLine(p + o, p + o + Vec3{ 0, height, 0 }, c);
    }
    // 정면 방향
    const Vec3 f = Normalize(-Owner()->WorldMatrix().GetAxis(2));
    const Vec3 mid = p + Vec3{ 0, height * 0.5f, 0 };
    lines.Arrow(mid, mid + Vec3{ f.x, 0, f.z } * (radius + 0.5f), c, 0.15f);
}

// ─── Rotator / Oscillator ───────────────────────────────────────────────────

void Rotator::Tick(float dt)
{
    Vec3& r = Owner()->rotation;
    r += degreesPerSecond * dt;
    for (int i = 0; i < 3; ++i) r[i] = std::remainder(r[i], 360.0f);
}

void Oscillator::BeginPlay()
{
    m_base = Owner()->position;
    m_t = 0.0f;
}

void Oscillator::Tick(float dt)
{
    m_t += dt;
    Owner()->position = m_base + amplitude * std::sin(2.0f * kPi * frequency * m_t);
}

} // namespace ce

namespace ce {

void PointLight::DrawGizmos(DebugLines& lines, bool selected) const
{
    const Vec3 p = Owner()->WorldPosition();
    const Color c{ color.r, color.g, color.b, selected ? 1.0f : 0.7f };
    const float r = 0.18f;
    lines.Circle(p, { r, 0, 0 }, { 0, r, 0 }, c, 12);
    lines.Circle(p, { r, 0, 0 }, { 0, 0, r }, c, 12);
    lines.Circle(p, { 0, r, 0 }, { 0, 0, r }, c, 12);
    if (selected) {
        const Color rc{ color.r, color.g, color.b, 0.35f };
        lines.Circle(p, { range, 0, 0 }, { 0, 0, range }, rc, 48);
        lines.Circle(p, { range, 0, 0 }, { 0, range, 0 }, rc, 48);
    }
}

} // namespace ce
