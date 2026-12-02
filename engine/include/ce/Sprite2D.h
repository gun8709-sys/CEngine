#pragma once
#include <string>
#include <vector>

#include "ce/AssetRef.h"
#include "ce/GameObject.h"

// 2D 게임용 컴포넌트: 스프라이트 그리기 · 스프라이트 시트 애니메이션 · 횡스크롤 캐릭터 이동 · 카메라 따라가기.
// 2D 는 별도 엔진이 아니라 같은 월드의 XY 평면 위 오브젝트다 (Unity 2D 와 같은 방식):
//   +X 오른쪽, +Y 위, 카메라는 -Z 를 보는 직교 투영 (CameraComponent.projection = 직교).
//   그리기 순서는 sortingOrder(작은 것 먼저) → 카메라에서 먼 것 먼저.

namespace ce {

enum class SpriteBlend : int { Alpha = 0, Additive = 1 };
enum class SpriteFilter : int { Linear = 0, Point = 1 }; // Point = 픽셀 아트 (번짐 없음)
enum class SpriteDrawMode : int { Simple = 0, Sliced = 1 }; // Sliced = 9-슬라이스 (슬라이스 테두리는 그대로, 가운데만 늘임)

struct SpriteSlice;

// 화면에 그릴 사각형 하나 (로컬 m, UV 는 텍스처 v=0 이 위). 9-슬라이스면 최대 9개
struct SpriteQuad
{
    float x0, y0, x1, y1;
    float u0, v0, u1, v1; // (x0,y0) 쪽이 (u0,v1)
};

// 텍스처 한 장(또는 격자로 나눈 스프라이트 시트의 한 칸)을 사각형으로 그린다 (Unity SpriteRenderer).
// 크기 = 칸 픽셀 크기 / pixelsPerUnit (m). size 를 0 보다 크게 주면 그 크기로 늘인다. 조명은 받지 않는다
class SpriteRenderer : public Component
{
    CE_CLASS(SpriteRenderer, Component)
public:
    AssetRef     texture;
    Color        color{ 1, 1, 1, 1 };       // 곱하기 색 (알파 = 투명도)
    float        pixelsPerUnit = 100.0f;
    Vec2         size{ 0, 0 };              // 0 이면 텍스처 크기 / pixelsPerUnit (텍스처가 없으면 1x1)
    Vec2         pivot{ 0.5f, 0.5f };       // 0,0 = 왼쪽 아래, 1,1 = 오른쪽 위
    bool         flipX = false;
    bool         flipY = false;
    int          columns = 1;               // 스프라이트 시트 격자 (왼쪽 위 칸이 0번, 오른쪽→아래 순)
    int          rows = 1;
    int          frame = 0;
    int          sortingOrder = 0;          // 클수록 위에 그린다
    SpriteBlend  blend = SpriteBlend::Alpha;
    SpriteFilter filter = SpriteFilter::Linear;
    bool         tiled = false;             // size 가 원본보다 크면 늘이지 않고 반복 (발판·배경). 시트(여러 칸)에는 쓰지 않는다
    std::string  sprite;                    // 텍스처 슬라이스 이름 (스프라이트 편집기에서 자른 것). 비우면 frame 번호
    SpriteDrawMode drawMode = SpriteDrawMode::Simple;

    // 텍스처에 슬라이스가 있으면 칸 = 슬라이스 (애니메이터 frame 번호도 슬라이스 순서). 없으면 columns x rows 격자
    const SpriteSlice* ActiveSlice() const;
    // 그릴 사각형들 (Simple 1개, Sliced 최대 9개, 뒤집기 반영). 개수
    int  BuildQuads(SpriteQuad out[9]) const;

    // 실제로 그릴 칸 (애니메이터가 정한 칸이 있으면 그것)
    int  CurrentFrame() const;
    int  FrameCount() const;
    // 애니메이터·미리보기가 쓰는 실행 중 칸 (저장되지 않는다). -1 이면 frame 사용
    void SetAnimFrame(int f) { m_animFrame = f; }
    // 로컬 사각형 (pivot 기준, 단위 m) 과 UV (텍스처 v=0 이 위)
    void LocalRect(float& x0, float& y0, float& x1, float& y1) const;
    void FrameUV(float& u0, float& v0, float& u1, float& v1) const;
    // 원본 한 칸 크기(m) — 텍스처 픽셀 / pixelsPerUnit (텍스처가 없으면 1x1)
    Vec2 NativeSize() const;
    bool IsTiling() const { return tiled && !ActiveSlice() && FrameCount() == 1 && size.x > 0.0f && size.y > 0.0f; }
    bool GetLocalBounds(Vec3& mn, Vec3& mx) const override;

private:
    int m_animFrame = -1;
};

// 같은 오브젝트의 SpriteRenderer 칸을 시간에 따라 넘긴다 (스프라이트 시트 애니메이션).
// firstFrame..lastFrame 을 fps 로 재생. 다른 스크립트가 Play(구간) 으로 바꿀 수 있다
class SpriteAnimator : public Component
{
    CE_CLASS(SpriteAnimator, Component)
public:
    int   firstFrame = 0;
    int   lastFrame = 3;
    float fps = 10.0f;
    bool  loop = true;
    bool  playOnStart = true;
    bool  previewInEditor = true; // 에디터에서도 재생해 보여 준다 (저장되는 frame 값은 바꾸지 않음)

    void Play(int first, int last, bool restart = false);
    void Stop();
    bool IsPlaying() const { return m_playing; }
    int  CurrentFrame() const { return m_curFirst + m_index; }

    void BeginPlay() override;
    void Tick(float dt) override;
    void EndPlay() override;
    void EditorTick(float dt) override;

private:
    void Advance(float dt);
    void Apply();
    float m_time = 0.0f;
    int   m_index = 0;
    int   m_curFirst = 0, m_curLast = 0;
    bool  m_playing = false;
    bool  m_previewing = false;
};

// 횡스크롤 캐릭터 이동 (플랫포머). XY 평면에서 상자 충돌(BoxCollider·2D 충돌체 경계, Z 무시)과 축 분리로 부딪힌다.
// 트리거는 무시하고, 동적 2D 강체는 위에서 올라설 수만 있다. 물체를 밀거나 트리거에 닿으려면 키네마틱 Rigidbody2D + 2D 충돌체를 같이 붙인다
//   A·D / ←·→ / 터치 스틱: 좌우, Space·W·↑: 점프(누르는 시간만큼 높이), Shift: 달리기
// 오브젝트 위치 = 발 아래 중앙. SpriteAnimator 가 있으면 대기·달리기·점프 칸 구간을 자동으로 바꾼다
class PlatformerController2D : public Component
{
    CE_CLASS(PlatformerController2D, Component)
public:
    float moveSpeed = 6.0f;
    float runMultiplier = 1.6f;
    float acceleration = 60.0f;   // 지상 가속 (m/s²)
    float airControl = 0.6f;      // 공중 가속 비율
    float jumpSpeed = 13.0f;      // 최고 높이 ≈ jumpSpeed² / (2·gravity) = 2.6m
    float gravity = 32.0f;
    float maxFallSpeed = 20.0f;
    float coyoteTime = 0.08f;     // 발판을 벗어난 직후에도 점프 허용(초)
    float pushSpeed = 2.5f;       // 동적 물체를 미는 속도 (m/s, 0 = 밀지 않고 통과)
    float maxPushMass = 10.0f;    // 이보다 무거운 물체는 못 민다 (kg). 무거울수록 천천히
    Vec2  colliderSize{ 0.7f, 1.0f };
    bool  flipSprite = true;      // 이동 방향으로 스프라이트 좌우 뒤집기
    // 애니메이션 칸 구간 (-1 이면 바꾸지 않음)
    int   idleFirst = 0, idleLast = 0;
    int   runFirst = -1, runLast = -1;
    int   jumpFrame = -1;

    bool  OnGround() const { return m_onGround; }
    Vec2  Velocity() const { return m_vel; }

    void BeginPlay() override;
    void Tick(float dt) override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;
    bool IsCollisionGizmo() const override { return true; }
    bool GetLocalBounds(Vec3& mn, Vec3& mx) const override;

private:
    struct Box2 { float x0, y0, x1, y1; bool landOnly; class Rigidbody2D* rb; }; // landOnly = 동적 몸체 (위에서만 막고, 옆은 pushSpeed 로 민다)
    void MoveAxis(int axis, float delta, const std::vector<Box2>& boxes);
    Vec3  m_pos;
    Vec3  m_spawn;
    Vec2  m_vel{ 0, 0 };
    bool  m_onGround = false;
    float m_sinceGround = 1.0f;
    bool  m_jumpHeld = false;
    struct Push { class Rigidbody2D* rb; float dir; };
    std::vector<Push> m_pushes;
};

// 대상 오브젝트를 부드럽게 따라가는 카메라 (보통 카메라 오브젝트에 붙인다). Z 는 그대로 둔다
class CameraFollow2D : public Component
{
    CE_CLASS(CameraFollow2D, Component)
public:
    std::string target;           // 따라갈 오브젝트 이름
    Vec2  offset{ 0, 1.5f };
    float smoothTime = 0.15f;     // 0 이면 즉시
    Vec2  deadZone{ 0.5f, 0.75f }; // 이 범위 안 움직임은 무시
    bool  useBounds = false;      // 카메라 중심 이동 범위 제한
    Vec2  boundsMin{ -50, -10 };
    Vec2  boundsMax{ 50, 30 };

    void BeginPlay() override;
    void Tick(float dt) override;

private:
    uint64_t m_targetId = 0;
    Vec2     m_focus{ 0, 0 };
};

} // namespace ce
