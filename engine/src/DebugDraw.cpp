#include "ce/DebugDraw.h"
#include <algorithm>
#include <cmath>

namespace ce {

void DebugLines::Line(const Vec3& a, const Vec3& b, const Color& c, bool onTop)
{
    auto& v = onTop ? overlay : depthTested;
    v.push_back({ a.x, a.y, a.z, c.r, c.g, c.b, c.a });
    v.push_back({ b.x, b.y, b.z, c.r, c.g, c.b, c.a });
}

void DebugLines::ThickSegment(const Vec3& a, const Vec3& b, const Color& c, float widthPx, bool onTop)
{
    if (!(widthPx > 1.0f)) {
        Line(a, b, c, onTop);
        return;
    }
    (onTop ? thickOverlay : thickDepth).push_back({ a, b, c, widthPx });
}

namespace {
struct Clip4 { float x, y, z, w; };
Clip4 ToClip(const Mat4& m, const Vec3& p)
{
    return { m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12], m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
             m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14], m.m[3] * p.x + m.m[7] * p.y + m.m[11] * p.z + m.m[15] };
}
Clip4 Lerp4(const Clip4& a, const Clip4& b, float t)
{
    return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t };
}
} // namespace

bool ClipSegmentToNdc(const Mat4& viewProj, const Vec3& a, const Vec3& b, Vec3& outA, Vec3& outB)
{
    Clip4 ca = ToClip(viewProj, a), cb = ToClip(viewProj, b);
    const auto finite = [](const Clip4& c) { return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && std::isfinite(c.w); };
    if (!finite(ca) || !finite(cb)) return false;
    // 두 끝이 같은 화면 밖 평면 바깥이면 버린다 (큰 타일맵 등 화면 밖 선을 펼치지 않게)
    if ((ca.x > ca.w && cb.x > cb.w) || (ca.x < -ca.w && cb.x < -cb.w) || (ca.y > ca.w && cb.y > cb.w) || (ca.y < -ca.w && cb.y < -cb.w)) return false;
    // near 평면 (깊이 0..1 규약: z >= 0) 과 w > 0 둘 다 만족하는 쪽만 남긴다
    const auto inside = [](const Clip4& c) { return c.z >= 0.0f && c.w > 1e-6f; };
    const bool ia = inside(ca), ib = inside(cb);
    if (!ia && !ib) return false;
    if (!ia || !ib) {
        // z = 0 평면에서 자른다 (w 가 음수인 점은 z 도 음수라 같은 평면으로 충분하다)
        const float dz = ca.z - cb.z;
        if (std::fabs(dz) < 1e-12f) return false;
        const float t = ca.z / dz;
        const Clip4 m = Lerp4(ca, cb, std::clamp(t, 0.0f, 1.0f));
        if (!ia) ca = m;
        else cb = m;
        if (ca.w <= 1e-6f || cb.w <= 1e-6f) return false;
    }
    outA = { ca.x / ca.w, ca.y / ca.w, ca.z / ca.w };
    outB = { cb.x / cb.w, cb.y / cb.w, cb.z / cb.w };
    return true;
}

void ExpandThickLines(const std::vector<ThickLine>& in, const Mat4& viewProj, float width, float height, std::vector<LineVertex>& out)
{
    if (width <= 0.0f || height <= 0.0f) return;
    out.reserve(out.size() + in.size() * 6);
    for (const ThickLine& l : in) {
        Vec3 a, b;
        if (!ClipSegmentToNdc(viewProj, l.a, l.b, a, b)) continue;
        // 픽셀 공간에서 방향·법선을 구하고 NDC 로 되돌린다 (가로세로 비가 달라도 굵기가 같게)
        float dx = (b.x - a.x) * width * 0.5f, dy = (b.y - a.y) * height * 0.5f;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-4f) { // 화면에서 점 — 정사각형으로
            dx = 1.0f;
            dy = 0.0f;
        } else {
            dx /= len;
            dy /= len;
        }
        const float h = l.widthPx * 0.5f;
        // 선 끝을 반 굵기만큼 늘려 꺾이는 곳 이음매가 비지 않게 (사각 끝). 짧은 선분은 길이의 절반까지만
        const float ext = len < 1e-4f ? h : std::min(h, len * 0.5f);
        const float ex = dx * ext * 2.0f / width, ey = dy * ext * 2.0f / height;
        const float nx = -dy * h * 2.0f / width, ny = dx * h * 2.0f / height;
        const Vec3 p0{ a.x - ex + nx, a.y - ey + ny, a.z }, p1{ a.x - ex - nx, a.y - ey - ny, a.z };
        const Vec3 p2{ b.x + ex - nx, b.y + ey - ny, b.z }, p3{ b.x + ex + nx, b.y + ey + ny, b.z };
        const auto put = [&](const Vec3& p) { out.push_back({ p.x, p.y, p.z, l.c.r, l.c.g, l.c.b, l.c.a }); };
        put(p0), put(p1), put(p2);
        put(p0), put(p2), put(p3);
    }
}

float ThickLineScreenDistance(const ThickLine& l, const Mat4& viewProj, float width, float height, float px, float py, float* outNdcZ)
{
    Vec3 a, b;
    if (!ClipSegmentToNdc(viewProj, l.a, l.b, a, b)) return 1e30f;
    const float ax = (a.x * 0.5f + 0.5f) * width, ay = (0.5f - a.y * 0.5f) * height;
    const float bx = (b.x * 0.5f + 0.5f) * width, by = (0.5f - b.y * 0.5f) * height;
    const float vx = bx - ax, vy = by - ay, l2 = vx * vx + vy * vy;
    const float t = l2 > 1e-8f ? std::clamp(((px - ax) * vx + (py - ay) * vy) / l2, 0.0f, 1.0f) : 0.0f;
    const float qx = ax + vx * t - px, qy = ay + vy * t - py;
    if (outNdcZ) *outNdcZ = a.z + (b.z - a.z) * t; // NDC 깊이는 화면에서 선형
    return std::sqrt(qx * qx + qy * qy);
}

void DebugLines::Box(const Mat4& m, const Vec3& mn, const Vec3& mx, const Color& c, bool onTop, float widthPx)
{
    Vec3 p[8];
    for (int i = 0; i < 8; ++i)
        p[i] = m.TransformPoint({ (i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z });
    const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    for (const auto& e : edges) ThickSegment(p[e[0]], p[e[1]], c, widthPx, onTop);
}

void DebugLines::Circle(const Vec3& center, const Vec3& u, const Vec3& v, const Color& c, int segments, bool onTop, float widthPx)
{
    Vec3 prev = center + u;
    for (int i = 1; i <= segments; ++i) {
        const float a = static_cast<float>(i) / static_cast<float>(segments) * 2.0f * kPi;
        const Vec3 p = center + u * std::cos(a) + v * std::sin(a);
        ThickSegment(prev, p, c, widthPx, onTop);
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
