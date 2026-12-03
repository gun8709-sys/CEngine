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
    type.Property(&FirstPersonController::maxSlopeDeg, "maxSlopeDeg", "최대 경사(도)").Range(0.0f, 80.0f).Speed(0.5f).Category("충돌")
        .Tooltip("이보다 완만한 경사는 걸어 올라가고 서 있을 수 있다. 더 가파르면 미끄러진다");
    type.Property(&FirstPersonController::stepHeight, "stepHeight", "오를 수 있는 턱 높이(m)").Range(0.0f, 1.0f).Speed(0.01f).Category("충돌")
        .Tooltip("땅에 서 있을 때 걸어서 이 높이 이하의 턱은 프레임률과 무관하게 올라선다. 더 높으면 벽으로 막힌다");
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

void BoxCollider::WorldObb(Obb& out) const
{
    const Mat4 m = Owner()->WorldMatrix();
    out.c = m.TransformPoint(center);
    bool valid[3];
    for (int i = 0; i < 3; ++i) {
        const Vec3 a = m.GetAxis(i);
        const float l = Length(a);
        valid[i] = l > 1e-8f;
        out.axis[i] = valid[i] ? a * (1.0f / l) : Vec3{ 0.0f, 0.0f, 0.0f };
        out.half[i] = std::fabs(size[i]) * 0.5f * l; // 스케일은 반 길이에 접어 넣는다 (전단은 무시). 음수 크기도 절댓값으로
    }
    // 스케일 0 인 축: 나머지 두 축의 외적으로 채워 정규직교를 유지한다 (둘 다 쓸 수 없으면 월드 축)
    for (int i = 0; i < 3; ++i) {
        if (valid[i]) continue;
        const Vec3 c = Cross(out.axis[(i + 1) % 3], out.axis[(i + 2) % 3]);
        const float cl = Length(c);
        if (valid[(i + 1) % 3] && valid[(i + 2) % 3] && cl > 1e-6f) out.axis[i] = c * (1.0f / cl);
        else out.axis[i] = Vec3{ i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f };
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

bool FirstPersonController::Collide(const Box& b, Vec3& outN, float& outDepth, Cand* cands, int* numCands) const
{
    if (numCands) *numCands = 0;
    // 넓은 범위: 몸 AABB 와 충돌체 AABB 가 겹쳐야 SAT 를 한다
    if (!(m_pos.x + radius > b.mn.x && m_pos.x - radius < b.mx.x && m_pos.y + height > b.mn.y && m_pos.y < b.mx.y &&
          m_pos.z + radius > b.mn.z && m_pos.z - radius < b.mx.z))
        return false;
    const Obb& o = b.obb;
    const Vec3 ph{ radius, height * 0.5f, radius };
    const Vec3 t = Vec3{ m_pos.x, m_pos.y + ph.y, m_pos.z } - o.c;
    float best = 1e30f;
    int nc = 0;
    // L = 정규화된 분리축 후보. 겹침 길이가 가장 작은 축이 최소 이동 방향. 모서리-모서리 축은 면 축보다 약간 불리하게(편향) 둔다
    // 면 축(양쪽 상자)은 + / - 두 방향 후보를 따로 남긴다: L 쪽으로 밀면 rp+rb-d, 반대로 밀면 rp+rb+d 만큼 필요하다
    auto test = [&](const Vec3& L, bool face) {
        const float d = Dot(t, L);
        const float rp = ph.x * std::fabs(L.x) + ph.y * std::fabs(L.y) + ph.z * std::fabs(L.z);
        const float rb = o.half.x * std::fabs(Dot(o.axis[0], L)) + o.half.y * std::fabs(Dot(o.axis[1], L)) + o.half.z * std::fabs(Dot(o.axis[2], L));
        const float ov = rp + rb - std::fabs(d);
        if (ov <= 0.0f) return false; // 분리축 발견
        if (face && cands && nc + 2 <= kMaxCand) {
            cands[nc++] = { L, rp + rb - d };
            cands[nc++] = { -L, rp + rb + d };
        }
        const float score = face ? ov : ov + 1e-3f;
        if (score < best) {
            best = score;
            outDepth = ov;
            outN = d >= 0.0f ? L : -L;
        }
        return true;
    };
    static const Vec3 kAxes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    for (int i = 0; i < 3; ++i)
        if (!test(kAxes[i], true)) return false;
    for (int i = 0; i < 3; ++i)
        if (!test(o.axis[i], true)) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            Vec3 L = Cross(kAxes[i], o.axis[j]);
            const float l = Length(L);
            if (l < 1e-3f) continue; // 거의 평행 = 이미 면 축이 검사함
            if (!test(L * (1.0f / l), false)) return false;
        }
    if (numCands) *numCands = nc;
    return true;
}

bool FirstPersonController::Overlaps(const Box& b) const
{
    Vec3 n;
    float d;
    return Collide(b, n, d);
}

float FirstPersonController::CosSlope() const
{
    return std::cos(std::clamp(maxSlopeDeg, 0.0f, 80.0f) * kDegToRad) - 1e-4f;
}

namespace {
constexpr float kCeilingNormalY = -0.7f; // 법선 y 가 이 이하면 천장

// 벽·가파른 경사를 밀어낼 이동 벡터: 법선의 수평 성분 방향으로 (몸이 바닥으로 파고들지 않게) 겹침이 풀릴 만큼 + kSkin.
// 천장이거나 수평 성분이 거의 없으면 법선 그대로
Vec3 WallPush(const Vec3& n, float depth)
{
    const float hl = std::sqrt(n.x * n.x + n.z * n.z);
    if (n.y <= kCeilingNormalY || hl < 0.2f) return n * (depth + kSkin);
    return Vec3{ n.x / hl, 0.0f, n.z / hl } * (depth / hl + kSkin);
}
} // namespace

// 겹침 하나에서 이번 이동 종류에 맞는 밀어내기 (법선, 깊이)를 고른다 (기본은 SAT 최소 이동).
//  수평 이동: 걸을 수 있는 위쪽 면으로 올라서는 높이(깊이/n.y)가 (땅에 서 있으면 stepHeight, 아니면 kSkin 정도) 이하면 위로 올라서고(프레임률과 무관한 턱 오르기),
//            아니면 최소축이 위쪽 면이어도 벽 후보(수평 면) 중 가장 얕은 것으로 민다 (낮은 턱 모서리를 타고 오르거나 위로 튕기지 않게)
//  아래로 이동: 최소축이 벽이어도 올라설 수 있는 위쪽 면(높이 stepHeight 이하)이 있고 옆 겹침이 kSkin 보다 크면 올라선다 (좁은 모서리에 내려앉기)
bool FirstPersonController::ChooseContact(const Box& b, Vec3& outN, float& outDepth) const
{
    Cand c[kMaxCand];
    int nc = 0;
    if (!Collide(b, outN, outDepth, c, &nc)) return false;
    if (m_moveKind == MoveKind::General) return true;
    const float cosSlope = CosSlope();
    int up = -1;
    float upLift = 1e30f;
    for (int i = 0; i < nc; ++i) {
        if (c[i].n.y < cosSlope) continue;
        const float lift = c[i].depth / std::max(c[i].n.y, 0.1f);
        if (lift < upLift) { upLift = lift; up = i; }
    }
    if (m_moveKind == MoveKind::Horizontal) {
        const float lim = m_canStep ? stepHeight : 2.0f * kSkin;
        if (up >= 0 && upLift <= lim) {
            outN = c[up].n;
            outDepth = c[up].depth;
            return true;
        }
        if (outN.y >= cosSlope) { // 올라설 수 없는 높이 = 벽. 수평 면 후보 중 가장 얕은 것 (너무 깊으면 원래대로)
            int w = -1;
            float wd = radius;
            for (int i = 0; i < nc; ++i)
                if (c[i].n.y < cosSlope && c[i].n.y > kCeilingNormalY && c[i].depth < wd) { wd = c[i].depth; w = i; }
            if (w >= 0) {
                outN = c[w].n;
                outDepth = c[w].depth;
            }
        }
    } else if (m_moveKind == MoveKind::VerticalDown) {
        if (up >= 0 && upLift <= stepHeight && outN.y < cosSlope && outN.y > kCeilingNormalY && outDepth > 1.5f * kSkin) {
            outN = c[up].n;
            outDepth = c[up].depth;
        }
    }
    return true;
}

const FirstPersonController::Box* FirstPersonController::PrevBox(const Box& b) const
{
    auto it = std::lower_bound(m_prevBoxes.begin(), m_prevBoxes.end(), b.key, [](const Box& p, const void* k) { return std::less<const void*>()(p.key, k); });
    return it != m_prevBoxes.end() && it->key == b.key && it->objId == b.objId ? &*it : nullptr;
}

namespace {
constexpr float kMaxPlatformSpeed = 50.0f; // m/s. 한 Tick 이동이 이보다 빠르면 순간 이동으로 보고 따라가지 않는다
} // namespace

// 충돌체의 지난 Tick 프레임(중심 + 정규직교 축 — 스케일 제외)에서 지금 프레임으로 가는 강체 변환을 점 p 에 적용: p' = Fcur * inverse(Fprev) * p
int FirstPersonController::RigidDelta(const Box& cur, const Box& prev, const Vec3& p, float dtRef, Vec3& outP, float* outYawRad) const
{
    const Obb& a = cur.obb;
    const Obb& b = prev.obb;
    bool same = a.c == b.c;
    for (int i = 0; i < 3; ++i) same = same && a.axis[i] == b.axis[i];
    if (same) return 0;
    const Vec3 r = p - b.c;
    outP = a.c;
    for (int i = 0; i < 3; ++i) outP += a.axis[i] * Dot(b.axis[i], r);
    if (outYawRad) { // 회전 R = Rcur * Rprev^T 가 월드 X 축을 보내는 곳에서 Y축 회전량을 뽑는다
        Vec3 rx;
        for (int i = 0; i < 3; ++i) rx += a.axis[i] * b.axis[i].x;
        *outYawRad = std::atan2(-rx.z, rx.x);
    }
    return Length(outP - p) <= kMaxPlatformSpeed * dtRef ? 1 : 2;
}

// 1) 밟고 있던 충돌체가 지난 Tick 뒤 움직였으면 그 강체 이동(회전 포함)만큼 따라 옮기고 시점도 같이 돌린다 (축 이동이 아니라 충돌하며 서브스텝 이동).
//    충돌체 프레임은 스케일을 뺀 정규직교 축 + 중심이라 크기 변화로는 끌려가지 않는다.
//    옮긴 뒤 발판이 몸과 겹치면(기울어진 발판의 높은 모서리 등) 보통 바닥처럼 풀어 올라서고, 따라가는 이동이 실제로 막혔고(천장 등) 그래도 겹치면 눌린 것이라 발판이 몸을 지나가게 둔다.
//    이번 Tick 에 따라간 발판은 아래 밀어내기에서 제외한다 (이동을 두 번 적용하지 않게)
// 2) 움직이는 충돌체가 몸을 파고들었으면, 두 상자의 면 축 12개 방향 중 "그 방향으로 충돌체가 (몸의 가장 깊은 점 기준) 이번에 움직인 거리 + 여유" 이하로 겹친 것 가운데
//    가장 얕은 방향으로 밀어낸다 (위로 밀리면 그 위에 섬). 그런 방향이 없으면 몸이 스스로 들어갔거나 끼인 것이라 지나가게 둔다.
//    밀어낸 뒤 (그 충돌체를 뺀) 다른 충돌체와의 겹침을 풀었는데도 그 충돌체와 다시 겹치면(벽과 사이에 낌) 밀지 않는다.
//    멈춘 충돌체는 건드리지 않는다.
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
    const void* carriedKey = nullptr;
    if (m_onGround && m_groundKey) {
        const Box* cur = nullptr;
        for (const Box& b : m_boxes)
            if (b.key == m_groundKey && b.objId == m_groundObj) { cur = &b; break; }
        const Box* prev = cur && !cur->ancestor ? PrevBox(*cur) : nullptr;
        Vec3 np;
        float yawRad = 0.0f;
        if (prev && RigidDelta(*cur, *prev, m_pos, dtRef, np, &yawRad) == 1) {
            const Vec3 d = np - m_pos;
            m_groundVel = d * (1.0f / dtRef);
            m_yaw -= yawRad * kRadToDeg; // 오브젝트 Y 회전 +θ → 시점 yaw 는 -θ
            carriedKey = cur->key;
            // 밟은 발판만 잠깐 빼고 충돌하며 옮긴다: 내려가다 옆 바닥에 걸리면 거기 서고(밟은 발판이 바뀜), 올라가다 천장에 막히면 거기서 멈춘다
            const Vec3 start = m_pos;
            m_passThrough.push_back(cur->key);
            MoveDelta(d);
            m_passThrough.pop_back();
            const bool blocked = Length((m_pos - start) - d) > kSkin; // 따라가는 이동이 실제로 막혔다
            Vec3 sn;
            float sdepth = 0.0f;
            if (Collide(*cur, sn, sdepth) && sdepth > 0.5f * kSkin) {
                if (blocked) {
                    m_passThrough.push_back(cur->key); // 눌림: 발판이 몸을 지나가게 둔다
                } else {
                    ResolveContacts(); // 기울어진 발판의 높은 모서리 등: 보통 바닥처럼 풀어 올라선다
                    if (Collide(*cur, sn, sdepth) && sdepth > 2.0f * kSkin && !IsPassThrough(*cur)) m_passThrough.push_back(cur->key); // 그래도 안 풀리면 낀 것
                }
            }
        }
    }
    const float cosSlope = CosSlope();
    constexpr float kSlack = 0.02f;     // 방향별 "움직인 거리" 판정 여유 (m)
    constexpr float kMinMoved = 1e-4f;  // 이만큼은 몸 쪽으로 움직여야 그 방향으로 민 것으로 본다
    const Vec3 ph{ radius, height * 0.5f, radius };
    for (int pass = 0; pass < 2; ++pass)
        for (const Box& b : m_boxes) {
            if (b.ancestor || b.key == carriedKey || IsPassThrough(b)) continue;
            Cand cands[kMaxCand];
            int nc = 0;
            Vec3 n;
            float depth;
            if (!Collide(b, n, depth, cands, &nc)) continue;
            const Box* prev = PrevBox(b);
            if (!prev) continue; // 새로 생긴 것은 제외
            const Vec3 q{ m_pos.x, m_pos.y + ph.y, m_pos.z };
            Vec3 qn;
            if (RigidDelta(b, *prev, q, dtRef, qn, nullptr) != 1) continue; // 멈춘 것·순간 이동한 충돌체는 밀지 않는다
            // 후보 방향마다: 그 방향으로 가장 깊이 파고든 몸의 점이 충돌체와 함께 강체로 움직였다면 간 거리 = 충돌체가 그 방향(몸 쪽)으로 움직인 거리.
            // 겹친 깊이가 그 거리(+여유) 이하인 후보 중 가장 얕은 것으로 민다
            int pick = -1;
            float pickDepth = 1e30f;
            for (int i = 0; i < nc; ++i) {
                const Vec3& cn = cands[i].n;
                const Vec3 pt = q - Vec3{ cn.x >= 0.0f ? ph.x : -ph.x, cn.y >= 0.0f ? ph.y : -ph.y, cn.z >= 0.0f ? ph.z : -ph.z };
                Vec3 ptn;
                if (RigidDelta(b, *prev, pt, dtRef, ptn, nullptr) != 1) continue;
                const float moved = Dot(ptn - pt, cn);
                // 한 번에 몸 폭(수직은 키)보다 멀리 밀지 않는다 — 그보다 멀면 밀어낸 끝 위치만 보는 끼임 검사가 얇은 벽을 건너뛸 수 있다
                const float limit = std::fabs(cn.y) > 0.7f ? height : 2.0f * radius;
                if (moved <= kMinMoved || cands[i].depth > moved + kSlack || cands[i].depth > limit) continue;
                if (cands[i].depth < pickDepth) { pickDepth = cands[i].depth; pick = i; }
            }
            if (pick < 0) { // 충돌체가 움직인 거리보다 깊이 겹침 = 몸이 스스로 들어갔거나 지난 Tick 에 낀 채로 남은 것. 밀지 않고 지나가게 둔다
                m_passThrough.push_back(b.key);
                continue;
            }
            n = cands[pick].n;
            depth = cands[pick].depth;
            // 밀어보고, 다른 충돌체와의 겹침을 풀어도(이 충돌체는 잠시 빼고) 이 충돌체와 다시 겹치면 낀 것 — 되돌리고 이번 Tick 동안 지나가게 둔다
            const Vec3 savedPos = m_pos, savedAir = m_airVel;
            const float savedVelY = m_velY;
            const bool savedGround = m_onGround;
            const void* savedKey = m_groundKey;
            const uint64_t savedObj = m_groundObj;
            const bool ground = n.y >= cosSlope;
            if (ground) m_pos.y += depth / std::max(n.y, 0.1f) + kSkin;
            else m_pos += WallPush(n, depth);
            m_passThrough.push_back(b.key);
            ResolveContacts();
            m_passThrough.pop_back();
            Vec3 wn;
            float wd = 0.0f;
            if (Collide(b, wn, wd) && wd > 0.5f * kSkin) {
                m_pos = savedPos;
                m_airVel = savedAir;
                m_velY = savedVelY;
                m_onGround = savedGround;
                m_groundKey = savedKey;
                m_groundObj = savedObj;
                m_passThrough.push_back(b.key);
                continue;
            }
            if (ground) { // 위로 밀림 = 그 위에 섬
                m_velY = std::max(m_velY, 0.0f);
                m_onGround = true;
                m_groundKey = b.key;
                m_groundObj = b.objId;
                m_groundVel = (qn - q) * (1.0f / dtRef);
            } else if (n.y <= kCeilingNormalY) {
                m_velY = std::min(m_velY, 0.0f); // 머리 위에서 내려오는 것에 눌림
            }
        }
}

bool FirstPersonController::IsPassThrough(const Box& b) const
{
    return std::find(m_passThrough.begin(), m_passThrough.end(), b.key) != m_passThrough.end();
}

// 겹침 하나를 푼다. 바닥(걸을 수 있는 경사): 수직으로 밀어 올려 경사에서 흘러내리지 않게. 천장: 법선 방향으로 밀고 머리를 부딪힌다.
// 벽·가파른 경사: 법선의 수평 성분 방향으로 밀고 (몸이 바닥에 파고들지 않게) 이어받은 속도에서 면 쪽 성분을 뺀다 (가파른 경사는 중력과 합쳐져 미끄러진다)
void FirstPersonController::ApplyContact(const Box& b, const Vec3& n, float depth)
{
    if (n.y >= CosSlope()) {
        m_pos.y += depth / std::max(n.y, 0.1f) + kSkin;
        if (m_velY <= 0.0f) { // 오르는 중이면 땅에 선 것으로 보지 않는다
            m_velY = 0.0f;
            m_onGround = true;
            m_groundKey = b.key;
            m_groundObj = b.objId;
        }
        return;
    }
    m_pos += WallPush(n, depth);
    Vec3 v{ m_airVel.x, m_velY, m_airVel.z };
    const float vn = Dot(v, n);
    if (vn < 0.0f) {
        v -= n * vn;
        m_airVel.x = v.x;
        m_airVel.z = v.z;
        m_velY = v.y;
    }
    if (n.y <= kCeilingNormalY) m_velY = std::min(m_velY, 0.0f); // 머리 부딪힘
}

bool FirstPersonController::ResolveContacts()
{
    bool any = false;
    // 30도 쐐기처럼 두 벽 사이 모서리는 여러 번 번갈아 밀어야 풀린다. 겹침이 없으면 바로 끝낸다
    for (int iter = 0; iter < 8; ++iter) {
        bool hit = false;
        for (const Box& b : m_boxes) {
            if (IsPassThrough(b)) continue;
            Vec3 n;
            float depth;
            if (!ChooseContact(b, n, depth)) continue;
            ApplyContact(b, n, depth);
            hit = true;
        }
        if (!hit) break;
        any = true;
    }
    return any;
}

// 한 걸음이 반경의 절반을 넘지 않게 나눠 움직인다 (얇은 벽 통과 방지). kind·canStep 은 겹침 해소 규칙 (ChooseContact)
void FirstPersonController::MoveDelta(const Vec3& delta, MoveKind kind, bool canStep)
{
    const float len = Length(delta);
    if (len <= 0.0f) return;
    const int steps = std::clamp(static_cast<int>(std::ceil(len / (radius * 0.5f))), 1, 64);
    const Vec3 step = delta * (1.0f / static_cast<float>(steps));
    m_moveKind = kind;
    m_canStep = canStep;
    for (int i = 0; i < steps; ++i) {
        m_pos += step;
        ResolveContacts();
    }
    m_moveKind = MoveKind::General;
    m_canStep = false;
}

// 아래로 dist 만큼 시험 이동해 걸을 수 있는 바닥에 닿으면 그 위에 붙인다 (내리막 경사에서 뜨지 않게).
// 벽 등 걸을 수 없는 면에 닿거나 바닥에 안 닿으면 되돌린다
bool FirstPersonController::SnapToGround(float dist)
{
    const float cosSlope = CosSlope();
    const Vec3 start = m_pos;
    m_pos.y -= dist;
    m_moveKind = MoveKind::VerticalDown;
    const Box* ground = nullptr;
    bool bad = false;
    for (int iter = 0; iter < 8 && !bad; ++iter) {
        bool hit = false;
        for (const Box& b : m_boxes) {
            if (IsPassThrough(b)) continue;
            Vec3 n;
            float depth;
            if (!ChooseContact(b, n, depth)) continue;
            hit = true;
            if (n.y < cosSlope) { bad = true; break; }
            m_pos.y += depth / std::max(n.y, 0.1f) + kSkin;
            ground = &b;
        }
        if (!hit) break;
    }
    m_moveKind = MoveKind::General;
    // 바닥에서 kSkin 보다 덜 떠 있다가(프레임이 빠르면 g·dt² < kSkin 이라 이렇게 서게 된다) 붙으면 kSkin 만큼 올라가므로, 그 정도 올림은 허용한다.
    // 이미 겹친 채 시작해 더 올라가는 경우(겹침 > kSkin 의 절반)만 거른다
    if (bad || !ground || m_pos.y > start.y + 1.5f * kSkin) {
        m_pos = start;
        return false;
    }
    m_velY = 0.0f;
    m_onGround = true;
    m_groundKey = ground->key;
    m_groundObj = ground->objId;
    return true;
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
    if (m_lastTickTime < 0.0 || now - m_lastTickTime > static_cast<double>(dt) * 1.5 + 1e-4) m_prevBoxes.clear();
    m_lastTickTime = now;
    world->ForEach([&](GameObject& g) {
        if (!g.active) return false;
        if (&g == o || g.IsDescendantOf(o)) return true;
        for (const auto& c : g.Components())
            if (c->enabled && c->IsA<BoxCollider>()) {
                Box b;
                static_cast<const BoxCollider*>(c.get())->WorldObb(b.obb);
                for (int k = 0; k < 3; ++k) {
                    const float e = std::fabs(b.obb.axis[0][k]) * b.obb.half.x + std::fabs(b.obb.axis[1][k]) * b.obb.half.y + std::fabs(b.obb.axis[2][k]) * b.obb.half.z;
                    b.mn[k] = b.obb.c[k] - e;
                    b.mx[k] = b.obb.c[k] + e;
                }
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

    // 수평 이동 → 중력 + 수직 이동. 벽에 부딪히면 이어받은 속도에서 벽 쪽 성분이 빠진다 (벽을 넘는 순간 옆으로 튀어 나가지 않게)
    const Vec3 horiz{ (mx * speed + m_airVel.x) * dt, 0.0f, (mz * speed + m_airVel.z) * dt };
    MoveDelta(horiz, MoveKind::Horizontal, wasOnGround); // 땅에 서 있었으면 stepHeight 이하 턱은 올라선다
    m_velY -= gravity * dt;
    m_onGround = false;
    MoveDelta({ 0.0f, m_velY * dt, 0.0f }, m_velY < 0.0f ? MoveKind::VerticalDown : MoveKind::General);
    // 바닥 붙임: 착지하면 kSkin 만큼 떠서 멈추므로, 프레임이 빠르면(dt 작음) 몇 프레임 동안 바닥에 닿지 않은 것으로 나왔다.
    // 발밑 짧은 거리 안에 걸을 수 있는 바닥이 있으면 붙여 서 있게 한다. 땅 위를 걷던 중이면 이번 수평 이동 × tan(최대 경사)까지
    // 내려다봐서 내리막 경사에서 뜨지 않게 한다
    if (!m_onGround && m_velY <= 0.0f) {
        float probe = 2.0f * kSkin;
        if (wasOnGround) probe = std::max(probe, std::min(Length(horiz) * std::tan(std::clamp(maxSlopeDeg, 0.0f, 80.0f) * kDegToRad), 0.4f));
        SnapToGround(probe);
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
