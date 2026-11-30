#pragma once
#include <vector>

#include "ce/Math.h"

namespace ce {

struct LineVertex { float x, y, z; float r, g, b, a; };

// 한 프레임 동안 모으는 보조선 (에디터 기즈모 아이콘, 선택 외곽선, 디버그 표시).
// depthTested = 깊이 테스트하는 선, overlay = 항상 위에 그리는 선
class DebugLines
{
public:
    void Clear() { depthTested.clear(); overlay.clear(); }
    bool Empty() const { return depthTested.empty() && overlay.empty(); }

    void Line(const Vec3& a, const Vec3& b, const Color& c, bool onTop = false);
    // 변환 행렬 m 을 적용한 축 정렬 상자(로컬 min..max) 12개 모서리
    void Box(const Mat4& m, const Vec3& mn, const Vec3& mx, const Color& c, bool onTop = false);
    // 중심 center, 평면 축 u·v(반지름 포함) 원
    void Circle(const Vec3& center, const Vec3& u, const Vec3& v, const Color& c, int segments = 24, bool onTop = false);
    // a → b 화살표 (머리 크기 head)
    void Arrow(const Vec3& a, const Vec3& b, const Color& c, float head = 0.15f, bool onTop = false);
    // 원근 시야 절두체 (카메라 아이콘) — m 의 -Z 방향
    void Frustum(const Mat4& m, float fovYRad, float aspect, float nearD, float farD, const Color& c, bool onTop = false);

    std::vector<LineVertex> depthTested;
    std::vector<LineVertex> overlay;
};

} // namespace ce
