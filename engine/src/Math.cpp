#include "ce/Math.h"

namespace ce {

Mat4 Mat4::Translation(const Vec3& t)
{
    Mat4 r;
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

Mat4 Mat4::Scale(const Vec3& s)
{
    Mat4 r;
    r.m[0] = s.x;
    r.m[5] = s.y;
    r.m[10] = s.z;
    return r;
}

Mat4 Mat4::RotationEulerDeg(const Vec3& deg)
{
    const float x = deg.x * kDegToRad, y = deg.y * kDegToRad, z = deg.z * kDegToRad;
    const float cx = std::cos(x), sx = std::sin(x), cy = std::cos(y), sy = std::sin(y), cz = std::cos(z), sz = std::sin(z);
    // R = Rz * Ry * Rx, 열 = 회전된 기저 벡터
    Mat4 r;
    r.m[0] = cy * cz;               r.m[1] = cy * sz;               r.m[2] = -sy;
    r.m[4] = sx * sy * cz - cx * sz; r.m[5] = sx * sy * sz + cx * cz; r.m[6] = sx * cy;
    r.m[8] = cx * sy * cz + sx * sz; r.m[9] = cx * sy * sz - sx * cz; r.m[10] = cx * cy;
    return r;
}

Mat4 Mat4::TRS(const Vec3& t, const Vec3& eulerDeg, const Vec3& s)
{
    Mat4 r = RotationEulerDeg(eulerDeg);
    for (int i = 0; i < 3; ++i) {
        r.m[0 + i] *= s.x;
        r.m[4 + i] *= s.y;
        r.m[8 + i] *= s.z;
    }
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

Mat4 Mat4::operator*(const Mat4& o) const
{
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += m[k * 4 + row] * o.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

Vec3 Mat4::TransformPoint(const Vec3& p) const
{
    const float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
    const float iw = (w != 0.0f && w != 1.0f) ? 1.0f / w : 1.0f;
    return { (m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) * iw,
             (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) * iw,
             (m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]) * iw };
}

Vec3 Mat4::TransformDir(const Vec3& d) const
{
    return { m[0] * d.x + m[4] * d.y + m[8] * d.z,
             m[1] * d.x + m[5] * d.y + m[9] * d.z,
             m[2] * d.x + m[6] * d.y + m[10] * d.z };
}

Mat4 Mat4::Inverse() const
{
    const float* a = m;
    float inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    Mat4 r;
    if (std::fabs(det) < 1e-12f) return r;
    const float id = 1.0f / det;
    for (int i = 0; i < 16; ++i) r.m[i] = inv[i] * id;
    return r;
}

void Mat4::Decompose(Vec3& t, Vec3& eulerDeg, Vec3& s) const
{
    t = GetTranslation();
    Vec3 ax = GetAxis(0), ay = GetAxis(1), az = GetAxis(2);
    s = { Length(ax), Length(ay), Length(az) };
    // 음수 스케일(좌우 반전) 감지: 기저가 왼손계면 X 를 뒤집는다
    if (Dot(Cross(ax, ay), az) < 0.0f) s.x = -s.x;
    if (s.x != 0.0f) ax *= 1.0f / s.x;
    if (s.y != 0.0f) ay *= 1.0f / s.y;
    if (s.z != 0.0f) az *= 1.0f / s.z;
    // ax = (cy*cz, cy*sz, -sy), ay.z = sx*cy, az.z = cx*cy
    if (std::fabs(ax.z) > 0.99999f) {
        // 짐벌 락 (Y = ±90°, cy ≈ 0): 위 식의 atan2 가 (≈0, ≈0) 이 되어 불안정하다.
        // 이때 X·Z 회전은 같은 축이 되므로 Z = 0 으로 두고 X 에 몰아준다: ay.y = cx, az.y = -sx
        eulerDeg.y = ax.z < 0.0f ? 90.0f : -90.0f;
        eulerDeg.x = std::atan2(-az.y, ay.y) * kRadToDeg;
        eulerDeg.z = 0.0f;
        return;
    }
    eulerDeg.x = std::atan2(ay.z, az.z) * kRadToDeg;
    eulerDeg.y = std::atan2(-ax.z, std::sqrt(ay.z * ay.z + az.z * az.z)) * kRadToDeg;
    eulerDeg.z = std::atan2(ax.y, ax.x) * kRadToDeg;
}

} // namespace ce

namespace ce {

Quat Quat::FromMatrix(const Mat4& mat)
{
    Vec3 ax = Normalize(mat.GetAxis(0)), ay = Normalize(mat.GetAxis(1)), az = Normalize(mat.GetAxis(2));
    const float m00 = ax.x, m10 = ax.y, m20 = ax.z;
    const float m01 = ay.x, m11 = ay.y, m21 = ay.z;
    const float m02 = az.x, m12 = az.y, m22 = az.z;
    Quat q;
    const float tr = m00 + m11 + m22;
    if (tr > 0.0f) {
        const float s = std::sqrt(tr + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    return q;
}

Mat4 Quat::ToMatrix() const
{
    Mat4 r;
    const float xx = x * x, yy = y * y, zz = z * z, xy = x * y, xz = x * z, yz = y * z, wx = w * x, wy = w * y, wz = w * z;
    r.m[0] = 1 - 2 * (yy + zz); r.m[1] = 2 * (xy + wz);     r.m[2] = 2 * (xz - wy);
    r.m[4] = 2 * (xy - wz);     r.m[5] = 1 - 2 * (xx + zz); r.m[6] = 2 * (yz + wx);
    r.m[8] = 2 * (xz + wy);     r.m[9] = 2 * (yz - wx);     r.m[10] = 1 - 2 * (xx + yy);
    return r;
}

Quat Quat::operator*(const Quat& o) const
{
    return { w * o.x + x * o.w + y * o.z - z * o.y, w * o.y - x * o.z + y * o.w + z * o.x,
             w * o.z + x * o.y - y * o.x + z * o.w, w * o.w - x * o.x - y * o.y - z * o.z };
}

Quat Nlerp(const Quat& a, const Quat& b, float t)
{
    const float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const float s = d < 0.0f ? -1.0f : 1.0f;
    Quat q{ a.x + (b.x * s - a.x) * t, a.y + (b.y * s - a.y) * t, a.z + (b.z * s - a.z) * t, a.w + (b.w * s - a.w) * t };
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l > 1e-8f) { q.x /= l; q.y /= l; q.z /= l; q.w /= l; }
    return q;
}

Quat Slerp(const Quat& a, const Quat& b0, float t)
{
    Quat b = b0;
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0.0f) { d = -d; b = { -b.x, -b.y, -b.z, -b.w }; }
    if (d > 0.9995f) return Nlerp(a, b, t);
    const float th = std::acos(d), sn = std::sin(th);
    const float wa = std::sin((1 - t) * th) / sn, wb = std::sin(t * th) / sn;
    return { a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb };
}

Mat4 Transform::ToMatrix() const
{
    Mat4 m = r.ToMatrix();
    for (int i = 0; i < 3; ++i) {
        m.m[0 + i] *= s.x;
        m.m[4 + i] *= s.y;
        m.m[8 + i] *= s.z;
    }
    m.m[12] = t.x;
    m.m[13] = t.y;
    m.m[14] = t.z;
    return m;
}

Transform Transform::FromMatrix(const Mat4& m)
{
    Transform tr;
    tr.t = m.GetTranslation();
    tr.s = { Length(m.GetAxis(0)), Length(m.GetAxis(1)), Length(m.GetAxis(2)) };
    tr.r = Quat::FromMatrix(m);
    return tr;
}

Transform Lerp(const Transform& a, const Transform& b, float t)
{
    return { a.t + (b.t - a.t) * t, Nlerp(a.r, b.r, t), a.s + (b.s - a.s) * t };
}

} // namespace ce

namespace ce {

Mat4 Mat4::LookAt(const Vec3& eye, const Vec3& target, const Vec3& up)
{
    const Vec3 f = Normalize(target - eye);
    Vec3 r = Normalize(Cross(f, up));
    if (Length(r) < 0.5f) r = Normalize(Cross(f, Vec3{ 1, 0, 0 }));
    const Vec3 u = Cross(r, f);
    Mat4 v;
    v.m[0] = r.x; v.m[4] = r.y; v.m[8] = r.z;
    v.m[1] = u.x; v.m[5] = u.y; v.m[9] = u.z;
    v.m[2] = -f.x; v.m[6] = -f.y; v.m[10] = -f.z;
    v.m[12] = -Dot(r, eye);
    v.m[13] = -Dot(u, eye);
    v.m[14] = Dot(f, eye);
    return v;
}

Mat4 Mat4::Ortho(float l, float r, float b, float t, float n, float f)
{
    Mat4 o;
    o.m[0] = 2.0f / (r - l);
    o.m[5] = 2.0f / (t - b);
    o.m[10] = 1.0f / (n - f);
    o.m[12] = -(r + l) / (r - l);
    o.m[13] = -(t + b) / (t - b);
    o.m[14] = n / (n - f);
    return o;
}

} // namespace ce

namespace ce {

void TransformAabb(const Mat4& m, const Vec3& mn, const Vec3& mx, Vec3& outMn, Vec3& outMx)
{
    const Vec3 c = (mn + mx) * 0.5f, e = (mx - mn) * 0.5f;
    const Vec3 wc = m.TransformPoint(c);
    Vec3 we;
    for (int r = 0; r < 3; ++r)
        we[r] = std::fabs(m.m[0 * 4 + r]) * e.x + std::fabs(m.m[1 * 4 + r]) * e.y + std::fabs(m.m[2 * 4 + r]) * e.z;
    outMn = wc - we;
    outMx = wc + we;
}

Frustum Frustum::FromViewProj(const Mat4& vp)
{
    auto row = [&](int i, float out[4]) {
        for (int c = 0; c < 4; ++c) out[c] = vp.m[c * 4 + i];
    };
    float r0[4], r1[4], r2[4], r3[4];
    row(0, r0);
    row(1, r1);
    row(2, r2);
    row(3, r3);
    Frustum f;
    for (int k = 0; k < 4; ++k) {
        f.planes[0][k] = r3[k] + r0[k]; // 왼쪽
        f.planes[1][k] = r3[k] - r0[k]; // 오른쪽
        f.planes[2][k] = r3[k] + r1[k]; // 아래
        f.planes[3][k] = r3[k] - r1[k]; // 위
        f.planes[4][k] = r2[k];         // 가까운 면 (깊이 0)
        f.planes[5][k] = r3[k] - r2[k]; // 먼 면
    }
    return f;
}

bool Frustum::IntersectsAabb(const Vec3& mn, const Vec3& mx) const
{
    for (const auto& p : planes) {
        const float x = p[0] >= 0 ? mx.x : mn.x, y = p[1] >= 0 ? mx.y : mn.y, z = p[2] >= 0 ? mx.z : mn.z;
        if (p[0] * x + p[1] * y + p[2] * z + p[3] < 0.0f) return false;
    }
    return true;
}

} // namespace ce
