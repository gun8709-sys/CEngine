#include "ce/Sprite2D.h"

#include <algorithm>
#include <cmath>

#include "ce/Asset.h"
#include "ce/DebugDraw.h"
#include "ce/Input.h"
#include "ce/World.h"
#include "ce/Components.h"
#include "ce/Physics2D.h"
#include "ce/Tilemap2D.h"

namespace ce {

// ─── 리플렉션 ────────────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(SpriteRenderer, "스프라이트 렌더러")
{
    type.Property(&SpriteRenderer::texture, "texture", "텍스처").Accepts(AssetType::Texture);
    type.Property(&SpriteRenderer::color, "color", "색 곱하기");
    type.Property(&SpriteRenderer::pixelsPerUnit, "pixelsPerUnit", "1m 당 픽셀").Range(0.01f, 100000.0f).Speed(1.0f);
    type.Property(&SpriteRenderer::size, "size", "크기 직접 지정(m)").Range(0.0f, 100000.0f).Speed(0.01f).Tooltip("0 이면 텍스처 픽셀 크기 / pixelsPerUnit");
    type.Property(&SpriteRenderer::pivot, "pivot", "기준점").Range(0.0f, 1.0f).Speed(0.01f).Tooltip("0,0 = 왼쪽 아래, 0.5,0.5 = 가운데, 0.5,0 = 발 아래");
    type.Property(&SpriteRenderer::flipX, "flipX", "좌우 뒤집기");
    type.Property(&SpriteRenderer::flipY, "flipY", "상하 뒤집기");
    type.Property(&SpriteRenderer::sortingOrder, "sortingOrder", "그리기 순서").Range(-32768.0f, 32767.0f).Tooltip("클수록 위에 그린다");
    type.Property(&SpriteRenderer::columns, "columns", "시트 열 수").Range(1.0f, 1024.0f).Category("스프라이트 시트");
    type.Property(&SpriteRenderer::rows, "rows", "시트 행 수").Range(1.0f, 1024.0f).Category("스프라이트 시트");
    type.Property(&SpriteRenderer::frame, "frame", "칸 번호").Range(0.0f, 1048575.0f).Category("스프라이트 시트").Tooltip("왼쪽 위가 0, 오른쪽→아래 순");
    type.EnumProperty(&SpriteRenderer::blend, "blend", "합성", { { 0, "Alpha", "반투명" }, { 1, "Additive", "더하기 (빛)" } });
    type.EnumProperty(&SpriteRenderer::filter, "filter", "필터", { { 0, "Linear", "부드럽게" }, { 1, "Point", "픽셀 아트" } });
    type.Property(&SpriteRenderer::tiled, "tiled", "타일 반복").Tooltip("크기 직접 지정(size)이 원본보다 크면 늘이지 않고 반복한다 (시트가 아닐 때)");
    type.Property(&SpriteRenderer::sprite, "sprite", "스프라이트(슬라이스)").SliceOf("texture").Tooltip("스프라이트 편집기에서 자른 이름. 비우면 칸 번호(frame)");
    type.EnumProperty(&SpriteRenderer::drawMode, "drawMode", "그리기 방식", { { 0, "Simple", "그대로 늘이기" }, { 1, "Sliced", "9-슬라이스" } })
        .Tooltip("9-슬라이스: 슬라이스 테두리(스프라이트 편집기)는 그대로 두고 가운데만 늘인다 — 크기 직접 지정(size)과 함께");
}

CE_IMPLEMENT_CLASS(SpriteAnimator, "스프라이트 애니메이터")
{
    type.Require(SpriteRenderer::StaticType());
    type.Property(&SpriteAnimator::firstFrame, "firstFrame", "시작 칸").Range(0.0f, 1048575.0f);
    type.Property(&SpriteAnimator::lastFrame, "lastFrame", "끝 칸").Range(0.0f, 1048575.0f);
    type.Property(&SpriteAnimator::fps, "fps", "초당 칸 수").Range(0.0f, 240.0f).Speed(0.1f);
    type.Property(&SpriteAnimator::loop, "loop", "반복");
    type.Property(&SpriteAnimator::playOnStart, "playOnStart", "시작 시 재생");
    type.Property(&SpriteAnimator::previewInEditor, "previewInEditor", "에디터 미리보기");
}

CE_IMPLEMENT_CLASS(PlatformerController2D, "2D 플랫포머 이동")
{
    // 물체를 밀고 트리거에 닿도록 이동 상자와 같은 크기의 충돌체 + 키네마틱 몸체
    type.Require(Collider2D::StaticType(), &BoxCollider2D::StaticType(), [](Object* added) {
        auto* box = static_cast<BoxCollider2D*>(added);
        if (auto* pc = box->Owner()->GetComponent<PlatformerController2D>()) {
            box->size = pc->colliderSize;
            box->offset = { 0.0f, pc->colliderSize.y * 0.5f };
        }
    });
    type.Require(Rigidbody2D::StaticType(), nullptr, [](Object* added) { static_cast<Rigidbody2D*>(added)->bodyType = BodyType2D::Kinematic; });
    type.Property(&PlatformerController2D::moveSpeed, "moveSpeed", "이동 속도(m/s)").Range(0.0f, 100.0f).Speed(0.05f);
    type.Property(&PlatformerController2D::runMultiplier, "runMultiplier", "달리기 배율").Range(1.0f, 5.0f).Speed(0.01f);
    type.Property(&PlatformerController2D::acceleration, "acceleration", "가속(m/s²)").Range(0.1f, 1000.0f).Speed(0.5f);
    type.Property(&PlatformerController2D::airControl, "airControl", "공중 조작").Range(0.0f, 1.0f).Speed(0.01f);
    type.Property(&PlatformerController2D::jumpSpeed, "jumpSpeed", "점프 속도(m/s)").Range(0.0f, 100.0f).Speed(0.05f);
    type.Property(&PlatformerController2D::gravity, "gravity", "중력(m/s²)").Range(0.0f, 500.0f).Speed(0.1f);
    type.Property(&PlatformerController2D::maxFallSpeed, "maxFallSpeed", "최대 낙하 속도").Range(0.1f, 500.0f).Speed(0.1f);
    type.Property(&PlatformerController2D::coyoteTime, "coyoteTime", "코요테 타임(초)").Range(0.0f, 0.5f).Speed(0.005f).Tooltip("발판을 벗어난 직후에도 점프 허용");
    type.Property(&PlatformerController2D::pushSpeed, "pushSpeed", "미는 속도(m/s)").Range(0.0f, 50.0f).Speed(0.05f).Tooltip("동적 물체를 미는 속도 (0 = 밀지 않고 통과)");
    type.Property(&PlatformerController2D::maxPushMass, "maxPushMass", "밀 수 있는 최대 질량(kg)").Range(0.0f, 100000.0f).Speed(0.1f);
    type.Property(&PlatformerController2D::colliderSize, "colliderSize", "충돌 크기(m)").Range(0.01f, 100.0f).Speed(0.01f).Tooltip("발 아래 중앙 기준 너비·높이");
    type.Property(&PlatformerController2D::flipSprite, "flipSprite", "방향 따라 뒤집기");
    type.Property(&PlatformerController2D::idleFirst, "idleFirst", "대기 시작 칸").Range(-1.0f, 1048575.0f).Category("애니메이션 칸");
    type.Property(&PlatformerController2D::idleLast, "idleLast", "대기 끝 칸").Range(-1.0f, 1048575.0f).Category("애니메이션 칸");
    type.Property(&PlatformerController2D::runFirst, "runFirst", "달리기 시작 칸").Range(-1.0f, 1048575.0f).Category("애니메이션 칸");
    type.Property(&PlatformerController2D::runLast, "runLast", "달리기 끝 칸").Range(-1.0f, 1048575.0f).Category("애니메이션 칸");
    type.Property(&PlatformerController2D::jumpFrame, "jumpFrame", "점프 칸").Range(-1.0f, 1048575.0f).Category("애니메이션 칸");
}

CE_IMPLEMENT_CLASS(CameraFollow2D, "2D 카메라 따라가기")
{
    type.Property(&CameraFollow2D::target, "target", "대상 이름");
    type.Property(&CameraFollow2D::offset, "offset", "오프셋(m)").Speed(0.05f);
    type.Property(&CameraFollow2D::smoothTime, "smoothTime", "부드러움(초)").Range(0.0f, 5.0f).Speed(0.01f);
    type.Property(&CameraFollow2D::deadZone, "deadZone", "무시 범위(m)").Range(0.0f, 100.0f).Speed(0.05f);
    type.Property(&CameraFollow2D::useBounds, "useBounds", "이동 범위 제한");
    type.Property(&CameraFollow2D::boundsMin, "boundsMin", "범위 최소").Speed(0.1f);
    type.Property(&CameraFollow2D::boundsMax, "boundsMax", "범위 최대").Speed(0.1f);
}

// ─── SpriteRenderer ─────────────────────────────────────────────────────────

int SpriteRenderer::FrameCount() const
{
    if (auto tex = AssetManager::Get<TextureAsset>(texture); tex && !tex->slices.empty()) return static_cast<int>(tex->slices.size());
    return (columns > 0 ? columns : 1) * (rows > 0 ? rows : 1);
}

int SpriteRenderer::CurrentFrame() const
{
    int f = m_animFrame >= 0 ? m_animFrame : frame;
    if (m_animFrame < 0 && !sprite.empty())
        if (auto tex = AssetManager::Get<TextureAsset>(texture))
            if (const int i = tex->FindSlice(sprite); i >= 0) f = i;
    return std::clamp(f, 0, FrameCount() - 1);
}

const SpriteSlice* SpriteRenderer::ActiveSlice() const
{
    auto tex = AssetManager::Get<TextureAsset>(texture);
    if (!tex || tex->slices.empty()) return nullptr;
    return &tex->slices[static_cast<size_t>(CurrentFrame())]; // 애셋은 캐시가 들고 있어 포인터가 유지된다
}

Vec2 SpriteRenderer::NativeSize() const
{
    if (auto tex = AssetManager::Get<TextureAsset>(texture); tex && tex->width && tex->height) {
        const float ppu = std::max(pixelsPerUnit, 0.01f);
        if (const SpriteSlice* s = ActiveSlice()) return { static_cast<float>(s->w) / ppu, static_cast<float>(s->h) / ppu };
        return { static_cast<float>(tex->width) / static_cast<float>(std::max(columns, 1)) / ppu,
                 static_cast<float>(tex->height) / static_cast<float>(std::max(rows, 1)) / ppu };
    }
    return { 1.0f, 1.0f };
}

void SpriteRenderer::LocalRect(float& x0, float& y0, float& x1, float& y1) const
{
    const Vec2 s = (size.x > 0.0f && size.y > 0.0f) ? size : NativeSize();
    const SpriteSlice* sl = ActiveSlice();
    const Vec2 pv = sl ? sl->pivot : pivot; // 슬라이스 기준점이 우선 (Unity 와 같음)
    x0 = -pv.x * s.x;
    y0 = -pv.y * s.y;
    x1 = x0 + s.x;
    y1 = y0 + s.y;
}

void SpriteRenderer::FrameUV(float& u0, float& v0, float& u1, float& v1) const
{
    if (IsTiling()) { // 원본 크기 단위로 반복 (왼쪽 위 기준)
        const Vec2 n = NativeSize();
        u0 = 0.0f;
        v0 = 0.0f;
        u1 = size.x / std::max(n.x, 1e-4f);
        v1 = size.y / std::max(n.y, 1e-4f);
    } else if (const SpriteSlice* sl = ActiveSlice()) {
        auto tex = AssetManager::Get<TextureAsset>(texture);
        const float W = static_cast<float>(tex->width), H = static_cast<float>(tex->height);
        u0 = static_cast<float>(sl->x) / W;
        u1 = static_cast<float>(sl->x + sl->w) / W;
        v0 = static_cast<float>(sl->y) / H;
        v1 = static_cast<float>(sl->y + sl->h) / H;
    } else {
        const int cols = std::max(columns, 1), rws = std::max(rows, 1);
        const int f = CurrentFrame();
        const int cx = f % cols, cy = f / cols;
        u0 = static_cast<float>(cx) / static_cast<float>(cols);
        u1 = static_cast<float>(cx + 1) / static_cast<float>(cols);
        v0 = static_cast<float>(cy) / static_cast<float>(rws);     // 위
        v1 = static_cast<float>(cy + 1) / static_cast<float>(rws); // 아래
    }
    if (flipX) std::swap(u0, u1);
    if (flipY) std::swap(v0, v1);
}

int SpriteRenderer::BuildQuads(SpriteQuad out[9]) const
{
    float x0, y0, x1, y1, u0, v0, u1, v1;
    LocalRect(x0, y0, x1, y1);
    const SpriteSlice* sl = drawMode == SpriteDrawMode::Sliced ? ActiveSlice() : nullptr;
    if (!sl || !sl->HasBorder() || IsTiling()) {
        FrameUV(u0, v0, u1, v1); // 뒤집기 포함
        out[0] = { x0, y0, x1, y1, u0, v0, u1, v1 };
        return 1;
    }
    auto tex = AssetManager::Get<TextureAsset>(texture);
    const float W = static_cast<float>(tex->width), H = static_cast<float>(tex->height);
    const float ppu = std::max(pixelsPerUnit, 0.01f);
    // 테두리 월드 크기 (픽셀 / ppu). 사각형보다 크면 비율대로 줄인다
    float bl = static_cast<float>(sl->borderL) / ppu, br = static_cast<float>(sl->borderR) / ppu;
    float bb = static_cast<float>(sl->borderB) / ppu, bt = static_cast<float>(sl->borderT) / ppu;
    const float w = x1 - x0, h = y1 - y0;
    if (bl + br > w && bl + br > 0.0f) { const float k = w / (bl + br); bl *= k; br *= k; }
    if (bb + bt > h && bb + bt > 0.0f) { const float k = h / (bb + bt); bb *= k; bt *= k; }
    const float xs[4] = { x0, x0 + bl, x1 - br, x1 };
    const float ys[4] = { y0, y0 + bb, y1 - bt, y1 };
    const float us[4] = { sl->x / W, (sl->x + sl->borderL) / W, (sl->x + sl->w - sl->borderR) / W, (sl->x + sl->w) / W };
    // v 는 위가 0: 아래쪽 y0 ↔ 슬라이스 아래 (y+h)
    const float vs[4] = { (sl->y + sl->h) / H, (sl->y + sl->h - sl->borderB) / H, (sl->y + sl->borderT) / H, sl->y / H };
    int n = 0;
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) {
            if (xs[i + 1] - xs[i] <= 0.0f || ys[j + 1] - ys[j] <= 0.0f) continue;
            SpriteQuad q{ xs[i], ys[j], xs[i + 1], ys[j + 1], us[i], vs[j + 1], us[i + 1], vs[j] };
            if (flipX) { // 사각형 가운데 기준으로 거울
                const float a = x0 + x1 - q.x1, b = x0 + x1 - q.x0;
                q.x0 = a; q.x1 = b;
                std::swap(q.u0, q.u1);
            }
            if (flipY) {
                const float a = y0 + y1 - q.y1, b = y0 + y1 - q.y0;
                q.y0 = a; q.y1 = b;
                std::swap(q.v0, q.v1);
            }
            out[n++] = q;
        }
    return n;
}

bool SpriteRenderer::GetLocalBounds(Vec3& mn, Vec3& mx) const
{
    float x0, y0, x1, y1;
    LocalRect(x0, y0, x1, y1);
    mn = { x0, y0, -0.01f };
    mx = { x1, y1, 0.01f };
    return true;
}

// ─── SpriteAnimator ─────────────────────────────────────────────────────────

void SpriteAnimator::Play(int first, int last, bool restart)
{
    if (!restart && m_playing && first == m_curFirst && last == m_curLast) return; // 같은 구간이면 이어서
    m_curFirst = std::max(first, 0);
    m_curLast = std::max(last, m_curFirst);
    m_index = 0;
    m_time = 0.0f;
    m_playing = true;
    Apply();
}

void SpriteAnimator::Stop() { m_playing = false; }

void SpriteAnimator::Apply()
{
    if (auto* sr = Owner()->GetComponent<SpriteRenderer>()) sr->SetAnimFrame(m_curFirst + m_index);
}

void SpriteAnimator::Advance(float dt)
{
    if (!m_playing || fps <= 0.0f) return;
    const int count = m_curLast - m_curFirst + 1;
    m_time += dt;
    const float step = 1.0f / fps;
    bool changed = false;
    while (m_time >= step) {
        m_time -= step;
        changed = true;
        if (m_index + 1 < count) {
            ++m_index;
        } else if (loop) {
            m_index = 0;
        } else {
            m_playing = false;
            m_time = 0.0f;
            break;
        }
    }
    if (changed) Apply();
}

void SpriteAnimator::BeginPlay()
{
    m_previewing = false;
    if (playOnStart) Play(firstFrame, lastFrame, true);
}

void SpriteAnimator::Tick(float dt) { Advance(dt); }

void SpriteAnimator::EndPlay()
{
    m_playing = false;
    if (auto* sr = Owner()->GetComponent<SpriteRenderer>()) sr->SetAnimFrame(-1);
}

void SpriteAnimator::EditorTick(float dt)
{
    auto* sr = Owner()->GetComponent<SpriteRenderer>();
    if (!sr) return;
    if (!previewInEditor || !enabled) {
        if (m_previewing) sr->SetAnimFrame(-1);
        m_previewing = false;
        m_playing = false;
        return;
    }
    // 구간을 Details 에서 바꾸면 처음부터 다시
    if (!m_previewing || m_curFirst != std::max(firstFrame, 0) || m_curLast != std::max(lastFrame, std::max(firstFrame, 0))) {
        m_previewing = true;
        Play(firstFrame, lastFrame, true);
    }
    if (!m_playing) Play(firstFrame, lastFrame, true); // 반복 아님: 끝나면 다시 보여 준다
    Advance(dt);
}

// ─── PlatformerController2D ─────────────────────────────────────────────────

namespace {
constexpr float kSkin2D = 0.001f;
} // namespace

void PlatformerController2D::BeginPlay()
{
    m_pos = Owner()->WorldPosition();
    m_spawn = m_pos;
    m_vel = { 0, 0 };
    m_onGround = false;
    m_sinceGround = 1.0f;
    m_jumpHeld = false;
}

void PlatformerController2D::MoveAxis(int axis, float delta, const std::vector<Box2>& boxes)
{
    if (delta == 0.0f) return;
    float& p = axis == 0 ? m_pos.x : m_pos.y;
    p += delta;
    const float hw = colliderSize.x * 0.5f;
    for (const Box2& b : boxes) {
        // 동적 몸체: 위에서 내려앉을 때만 착지. 옆은 pushSpeed 가 있으면 막고 밀며, 없으면 통과
        if (b.landOnly) {
            if (axis == 0 && pushSpeed <= 0.0f) continue;
            if (axis == 1 && (delta > 0.0f || m_pos.y - delta < b.y1 - 0.05f)) continue;
        }
        const float px0 = m_pos.x - hw, px1 = m_pos.x + hw, py0 = m_pos.y, py1 = m_pos.y + colliderSize.y;
        if (!(px1 > b.x0 && px0 < b.x1 && py1 > b.y0 && py0 < b.y1)) continue;
        if (axis == 0) {
            p = delta > 0.0f ? b.x0 - hw - kSkin2D : b.x1 + hw + kSkin2D;
            m_vel.x = 0.0f;
            if (b.landOnly && b.rb) m_pushes.push_back({ b.rb, delta > 0.0f ? 1.0f : -1.0f });
        } else if (delta > 0.0f) {
            p = b.y0 - colliderSize.y - kSkin2D; // 머리
            m_vel.y = 0.0f;
        } else {
            p = b.y1 + kSkin2D; // 착지
            m_vel.y = 0.0f;
            m_onGround = true;
        }
    }
}

void PlatformerController2D::Tick(float dt)
{
    GameObject* o = Owner();
    World* world = o->GetWorld();
    if (dt <= 0.0f || !world) return;
    dt = std::min(dt, 0.05f); // 긴 프레임에 벽을 뚫지 않게

    // 충돌 대상: 자기 자신·자식을 제외한 활성 BoxCollider · 2D 충돌체(트리거 제외, 레이어 규칙 적용)의 XY 사각형
    static thread_local std::vector<Box2> boxes;
    boxes.clear();
    const Collider2D* selfCol = o->GetComponent<Collider2D>();
    world->ForEach([&](GameObject& g) {
        if (!g.active) return false;
        if (&g == o || g.IsDescendantOf(o)) return true;
        for (const auto& c : g.Components())
            if (c->enabled && c->IsA<BoxCollider>()) {
                Vec3 mn, mx;
                static_cast<const BoxCollider*>(c.get())->WorldAabb(mn, mx);
                boxes.push_back({ mn.x, mn.y, mx.x, mx.y, false, nullptr });
            } else if (c->enabled && c->IsA<TilemapCollider2D>()) {
                const auto* tc = static_cast<const TilemapCollider2D*>(c.get());
                if (tc->isTrigger || (selfCol && !selfCol->LayersCollide(*tc))) continue;
                static thread_local std::vector<TileRect> rects;
                rects.clear();
                tc->WorldRects(rects);
                for (const TileRect& r : rects) boxes.push_back({ r.x0, r.y0, r.x1, r.y1, false, nullptr });
            } else if (c->enabled && c->IsA<PolygonCollider2D>()) {
                // 오목 다각형은 볼록 조각마다 상자 (L자 발판의 빈 곳에 서지 않게). 경사는 상자로 근사
                const auto* pc = static_cast<const PolygonCollider2D*>(c.get());
                if (pc->isTrigger || (selfCol && !selfCol->LayersCollide(*pc))) continue;
                static thread_local std::vector<std::pair<Vec2, Vec2>> pieces;
                pieces.clear();
                pc->WorldPieceBounds(pieces);
                auto* rb = g.GetComponent<Rigidbody2D>();
                const bool dyn = rb && rb->enabled && rb->bodyType == BodyType2D::Dynamic;
                for (const auto& [mn, mx] : pieces) boxes.push_back({ mn.x, mn.y, mx.x, mx.y, dyn, dyn ? rb : nullptr });
            } else if (c->enabled && c->IsA<Collider2D>()) {
                const auto* col = static_cast<const Collider2D*>(c.get());
                if (col->isTrigger || (selfCol && !selfCol->LayersCollide(*col))) continue;
                Vec2 mn, mx;
                col->WorldBounds2D(mn, mx);
                auto* rb = g.GetComponent<Rigidbody2D>();
                const bool dyn = rb && rb->enabled && rb->bodyType == BodyType2D::Dynamic;
                boxes.push_back({ mn.x, mn.y, mx.x, mx.y, dyn, dyn ? rb : nullptr });
            }
        return true;
    });

    const float in = std::clamp((Input::KeyDown(SDL_SCANCODE_D) || Input::KeyDown(SDL_SCANCODE_RIGHT) ? 1.0f : 0.0f) -
                                    (Input::KeyDown(SDL_SCANCODE_A) || Input::KeyDown(SDL_SCANCODE_LEFT) ? 1.0f : 0.0f) + Input::MoveX(),
                                -1.0f, 1.0f);
    const bool run = Input::KeyDown(SDL_SCANCODE_LSHIFT) || Input::KeyDown(SDL_SCANCODE_RSHIFT);
    const bool jumpPressed = Input::JumpPressed() || Input::KeyPressed(SDL_SCANCODE_W) || Input::KeyPressed(SDL_SCANCODE_UP);
    const bool jumpDown = Input::JumpDown() || Input::KeyDown(SDL_SCANCODE_W) || Input::KeyDown(SDL_SCANCODE_UP);

    // 좌우: 목표 속도로 가속 (공중은 덜)
    const float target = in * moveSpeed * (run ? runMultiplier : 1.0f);
    const float accel = acceleration * (m_onGround ? 1.0f : airControl) * dt;
    if (m_vel.x < target) m_vel.x = std::min(m_vel.x + accel, target);
    else if (m_vel.x > target) m_vel.x = std::max(m_vel.x - accel, target);

    // 점프 (코요테 타임) · 일찍 떼면 낮게
    m_sinceGround = m_onGround ? 0.0f : m_sinceGround + dt;
    if (jumpPressed && m_sinceGround <= coyoteTime) {
        m_vel.y = jumpSpeed;
        m_sinceGround = 1.0f;
        m_jumpHeld = true;
    }
    if (m_jumpHeld && !jumpDown) {
        if (m_vel.y > 0.0f) m_vel.y *= 0.5f;
        m_jumpHeld = false;
    }
    m_vel.y = std::max(m_vel.y - gravity * dt, -maxFallSpeed);

    m_pos = o->WorldPosition(); // 다른 곳에서 옮겼으면 반영
    m_pushes.clear();
    MoveAxis(0, m_vel.x * dt, boxes);
    // 밀기: 가벼울수록 빠르게 (최대 질량을 넘으면 못 민다)
    for (const Push& ps : m_pushes) {
        const float mass = ps.rb->Mass();
        if (maxPushMass <= 0.0f || mass > maxPushMass) continue;
        Vec2 v = ps.rb->Velocity();
        const float speed = pushSpeed * (1.0f - 0.5f * mass / maxPushMass);
        if (v.x * ps.dir < speed) v.x = ps.dir * speed;
        ps.rb->SetVelocity(v);
    }
    m_onGround = false;
    MoveAxis(1, m_vel.y * dt, boxes);
    if (m_vel.y <= 0.0f && !m_onGround) {
        // 발 바로 아래에 바닥이 있으면 착지 상태 유지 (경사·미세 떨림 방지)
        const float hw = colliderSize.x * 0.5f;
        for (const Box2& b : boxes)
            if (m_pos.x + hw > b.x0 && m_pos.x - hw < b.x1 && std::fabs(m_pos.y - b.y1) < 0.01f) m_onGround = true;
    }

    if (m_pos.y < world->settings.killZ) { // 떨어지면 시작 위치로
        m_pos = m_spawn;
        m_vel = { 0, 0 };
    }

    Mat4 wm = o->WorldMatrix();
    wm.m[12] = m_pos.x;
    wm.m[13] = m_pos.y;
    wm.m[14] = m_pos.z;
    o->SetWorldMatrix(wm);

    // 스프라이트 방향·애니메이션
    if (auto* sr = o->GetComponent<SpriteRenderer>(); sr && flipSprite) {
        if (in > 0.01f) sr->flipX = false;
        else if (in < -0.01f) sr->flipX = true;
    }
    if (auto* anim = o->GetComponent<SpriteAnimator>()) {
        if (!m_onGround && jumpFrame >= 0) anim->Play(jumpFrame, jumpFrame);
        else if (std::fabs(m_vel.x) > 0.1f && runFirst >= 0) anim->Play(runFirst, std::max(runLast, runFirst));
        else if (idleFirst >= 0) anim->Play(idleFirst, std::max(idleLast, idleFirst));
    }
}

bool PlatformerController2D::GetLocalBounds(Vec3& mn, Vec3& mx) const
{
    mn = { -colliderSize.x * 0.5f, 0.0f, -0.01f };
    mx = { colliderSize.x * 0.5f, colliderSize.y, 0.01f };
    return true;
}

void PlatformerController2D::DrawGizmos(DebugLines& lines, bool selected) const
{
    const Vec3 p = Owner()->WorldPosition();
    const float hw = colliderSize.x * 0.5f;
    const Color col = selected ? Color{ 0.3f, 1.0f, 0.4f, 1 } : Color{ 0.2f, 0.62f, 0.32f, 1.0f };
    const Vec3 a{ p.x - hw, p.y, p.z }, b{ p.x + hw, p.y, p.z }, c{ p.x + hw, p.y + colliderSize.y, p.z }, d{ p.x - hw, p.y + colliderSize.y, p.z };
    lines.CollisionLine(a, b, col, selected);
    lines.CollisionLine(b, c, col, selected);
    lines.CollisionLine(c, d, col, selected);
    lines.CollisionLine(d, a, col, selected);
}

// ─── CameraFollow2D ─────────────────────────────────────────────────────────

void CameraFollow2D::BeginPlay()
{
    m_targetId = 0;
    if (World* w = Owner()->GetWorld())
        if (GameObject* t = w->FindByName(target)) {
            m_targetId = t->Id();
            const Vec3 p = t->WorldPosition();
            m_focus = { p.x, p.y };
            // 시작할 때는 바로 대상 위치로
            Mat4 wm = Owner()->WorldMatrix();
            wm.m[12] = p.x + offset.x;
            wm.m[13] = p.y + offset.y;
            Owner()->SetWorldMatrix(wm);
        }
}

void CameraFollow2D::Tick(float dt)
{
    World* w = Owner()->GetWorld();
    GameObject* t = (w && m_targetId) ? w->Find(m_targetId) : nullptr;
    if (!t) return;
    const Vec3 p = t->WorldPosition();
    // 무시 범위 밖으로 나간 만큼만 초점을 옮긴다
    for (int k = 0; k < 2; ++k) {
        const float v = k == 0 ? p.x : p.y;
        float& f = k == 0 ? m_focus.x : m_focus.y;
        const float dz = k == 0 ? deadZone.x : deadZone.y;
        if (v > f + dz) f = v - dz;
        else if (v < f - dz) f = v + dz;
    }
    Vec2 goal{ m_focus.x + offset.x, m_focus.y + offset.y };
    if (useBounds) {
        goal.x = std::clamp(goal.x, boundsMin.x, std::max(boundsMin.x, boundsMax.x));
        goal.y = std::clamp(goal.y, boundsMin.y, std::max(boundsMin.y, boundsMax.y));
    }
    Mat4 wm = Owner()->WorldMatrix();
    const float k = smoothTime > 0.0f ? 1.0f - std::exp(-dt / smoothTime) : 1.0f;
    wm.m[12] += (goal.x - wm.m[12]) * k;
    wm.m[13] += (goal.y - wm.m[13]) * k;
    Owner()->SetWorldMatrix(wm);
}

} // namespace ce
