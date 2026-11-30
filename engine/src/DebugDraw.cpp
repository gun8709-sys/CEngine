#include "ce/DebugDraw.h"
#include <cmath>

namespace ce {

void DebugLines::Line(const Vec3& a, const Vec3& b, const Color& c, bool onTop)
{
    auto& v = onTop ? overlay : depthTested;
    v.push_back({ a.x, a.y, a.z, c.r, c.g, c.b, c.a });
    v.push_back({ b.x, b.y, b.z, c.r, c.g, c.b, c.a });
}

void DebugLines::Box(const Mat4& m, const Vec3& mn, const Vec3& mx, const Color& c, bool onTop)
{
    Vec3 p[8];
    for (int i = 0; i < 8; ++i)
        p[i] = m.TransformPoint({ (i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z });
    const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    for (const auto& e : edges) Line(p[e[0]], p[e[1]], c, onTop);
}

void DebugLines::Circle(const Vec3& center, const Vec3& u, const Vec3& v, const Color& c, int segments, bool onTop)
{
    Vec3 prev = center + u;
    for (int i = 1; i <= segments; ++i) {
        const float a = static_cast<float>(i) / static_cast<float>(segments) * 2.0f * kPi;
        const Vec3 p = center + u * std::cos(a) + v * std::sin(a);
        Line(prev, p, c, onTop);
        prev = p;
    }
}

void DebugLines::Arrow(const Vec3& a, const Vec3& b, const Color& c, float head, bool onTop)
{
    Line(a, b, c, onTop);
    const Vec3 d = Normalize(b - a);
    Vec3 side = Cross(d, { 0, 1, 0 });
    if (Length(side) < 0.1f) side = Cross(d, { 1, 0, 0 });
    side = Normalize(side) * head * 0.5f;
    const Vec3 up = Normalize(Cross(side, d)) * head * 0.5f;
    const Vec3 base = b - d * head;
    Line(b, base + side, c, onTop);
    Line(b, base - side, c, onTop);
    Line(b, base + up, c, onTop);
    Line(b, base - up, c, onTop);
}

void DebugLines::Frustum(const Mat4& m, float fovYRad, float aspect, float nearD, float farD, const Color& c, bool onTop)
{
    const float tn = std::tan(fovYRad * 0.5f);
    Vec3 p[8];
    for (int i = 0; i < 8; ++i) {
        const float d = (i & 4) ? farD : nearD;
        const float h = tn * d, w = h * aspect;
        p[i] = m.TransformPoint({ (i & 1) ? w : -w, (i & 2) ? h : -h, -d });
    }
    const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    for (const auto& e : edges) Line(p[e[0]], p[e[1]], c, onTop);
    // 위쪽 표시 삼각형
    const float h = tn * nearD;
    const Vec3 t0 = m.TransformPoint({ -h * 0.5f, h * 1.1f, -nearD }), t1 = m.TransformPoint({ h * 0.5f, h * 1.1f, -nearD });
    const Vec3 t2 = m.TransformPoint({ 0, h * 1.6f, -nearD });
    Line(t0, t1, c, onTop);
    Line(t1, t2, c, onTop);
    Line(t2, t0, c, onTop);
}

} // namespace ce
