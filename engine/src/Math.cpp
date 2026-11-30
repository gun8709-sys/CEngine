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
    eulerDeg.x = std::atan2(ay.z, az.z) * kRadToDeg;
    eulerDeg.y = std::atan2(-ax.z, std::sqrt(ay.z * ay.z + az.z * az.z)) * kRadToDeg;
    eulerDeg.z = std::atan2(ax.y, ax.x) * kRadToDeg;
}

} // namespace ce
