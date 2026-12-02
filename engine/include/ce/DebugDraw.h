#pragma once
#include <vector>

#include "ce/Math.h"

namespace ce {

struct LineVertex { float x, y, z; float r, g, b, a; };

// 화면 픽셀 굵기를 가진 선 (충돌체 표시). 렌더러가 카메라에 맞춰 사각형(삼각형 2개)으로 펼친다
struct ThickLine { Vec3 a, b; Color c; float widthPx; };

// 한 프레임 동안 모으는 보조선 (에디터 기즈모 아이콘, 선택 외곽선, 디버그 표시).
// depthTested = 깊이 테스트하는 선, overlay = 항상 위에 그리는 선
class DebugLines
{
public:
    void Clear() { depthTested.clear(); overlay.clear(); thickDepth.clear(); thickOverlay.clear(); }
    bool Empty() const { return depthTested.empty() && overlay.empty() && thickDepth.empty() && thickOverlay.empty(); }

    void Line(const Vec3& a, const Vec3& b, const Color& c, bool onTop = false);
    // 픽셀 굵기 선. widthPx <= 1 이면 보통 선으로 넣는다
    void ThickSegment(const Vec3& a, const Vec3& b, const Color& c, float widthPx, bool onTop = false);
    // 충돌체 외곽선 — 굵기는 collisionWidth (엔진 설정에서 정한다)
    void CollisionLine(const Vec3& a, const Vec3& b, const Color& c, bool onTop = false) { ThickSegment(a, b, c, collisionWidth, onTop); }
    // 변환 행렬 m 을 적용한 축 정렬 상자(로컬 min..max) 12개 모서리. widthPx > 1 이면 굵은 선
    void Box(const Mat4& m, const Vec3& mn, const Vec3& mx, const Color& c, bool onTop = false, float widthPx = 0.0f);
    // 중심 center, 평면 축 u·v(반지름 포함) 원
    void Circle(const Vec3& center, const Vec3& u, const Vec3& v, const Color& c, int segments = 24, bool onTop = false, float widthPx = 0.0f);
    // a → b 화살표 (머리 크기 head)
    void Arrow(const Vec3& a, const Vec3& b, const Color& c, float head = 0.15f, bool onTop = false);
    // 원근 시야 절두체 (카메라 아이콘) — m 의 -Z 방향
    void Frustum(const Mat4& m, float fovYRad, float aspect, float nearD, float farD, const Color& c, bool onTop = false);

    std::vector<LineVertex> depthTested;
    std::vector<LineVertex> overlay;
    std::vector<ThickLine>  thickDepth;
    std::vector<ThickLine>  thickOverlay;
    float                   collisionWidth = 3.0f; // 충돌체 선 굵기 (픽셀). 에디터가 엔진 설정 값으로 채운다
    bool                    showMeshColliders = false; // 메시에 붙은 3D 충돌체도 선택 안 했을 때 그린다 (엔진 설정)
};

// 월드 선분 a→b 를 viewProj 로 화면에 투영하고 near 평면 앞쪽만 남긴다. 결과는 NDC (x,y: -1..1, z: 0..1).
// 전부 카메라 뒤면 false
bool ClipSegmentToNdc(const Mat4& viewProj, const Vec3& a, const Vec3& b, Vec3& outA, Vec3& outB);
// 굵은 선들을 NDC 삼각형 목록(정점 6개/선)으로 펼친다 (단위 행렬로 그린다). width·height = 렌더 대상 픽셀 크기
void ExpandThickLines(const std::vector<ThickLine>& in, const Mat4& viewProj, float width, float height, std::vector<LineVertex>& out);
// 화면 점(px, py; 픽셀, 왼쪽 위 원점)에서 선 중심까지의 픽셀 거리. 화면에 안 보이면 큰 값
float ThickLineScreenDistance(const ThickLine& l, const Mat4& viewProj, float width, float height, float px, float py,
                              float* outNdcZ = nullptr); // outNdcZ = 가장 가까운 점의 깊이 (NDC 0..1)

} // namespace ce
