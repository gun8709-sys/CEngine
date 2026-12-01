#include "ce/Camera.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ce {

void Camera::LookAt(const float target[3])
{
    const Vec3 d = Vec3{ target[0], target[1], target[2] } - Position();
    const float len = Length(d);
    if (len < 1e-5f) return;
    pitch = std::asin(std::clamp(d.y / len, -1.0f, 1.0f));
    yaw = std::atan2(d.x, -d.z);
}

void Camera::Forward(float o[3]) const
{
    const float cp = std::cos(pitch);
    o[0] = cp * std::sin(yaw);
    o[1] = std::sin(pitch);
    o[2] = -cp * std::cos(yaw);
}

void Camera::Right(float o[3]) const
{
    o[0] = std::cos(yaw);
    o[1] = 0.0f;
    o[2] = std::sin(yaw);
}

void Camera::SetFromMatrix(const Mat4& world)
{
    const Vec3 t = world.GetTranslation();
    pos[0] = t.x;
    pos[1] = t.y;
    pos[2] = t.z;
    const Vec3 f = Normalize(-world.GetAxis(2));
    if (Length(f) < 0.5f) return;
    pitch = std::asin(std::clamp(f.y, -1.0f, 1.0f));
    yaw = std::atan2(f.x, -f.z);
}

Mat4 Camera::ViewMatrix() const
{
    const Vec3 f = ForwardVec();
    float rr[3];
    Right(rr);
    const Vec3 r{ rr[0], rr[1], rr[2] };
    const Vec3 u = Cross(r, f);
    const Vec3 p = Position();
    Mat4 v;
    const float m[16] = {
        r.x, u.x, -f.x, 0,
        r.y, u.y, -f.y, 0,
        r.z, u.z, -f.z, 0,
        -Dot(r, p), -Dot(u, p), Dot(f, p), 1,
    };
    std::memcpy(v.m, m, sizeof(m));
    return v;
}

Mat4 Camera::ProjMatrix(float aspect) const
{
    const float a = aspect > 0.0f ? aspect : 1.0f;
    Mat4 p;
    std::memset(p.m, 0, sizeof(p.m));
    if (orthographic) {
        // 직교: 시야 -Z, 깊이 near→0, far→1
        const float h = std::max(orthoHalfHeight, 1e-4f);
        p.m[0] = 1.0f / (h * a);
        p.m[5] = 1.0f / h;
        p.m[10] = 1.0f / (nearZ - farZ);
        p.m[14] = nearZ / (nearZ - farZ);
        p.m[15] = 1.0f;
        return p;
    }
    const float t = 1.0f / std::tan(fovY * 0.5f);
    p.m[0] = t / a;
    p.m[5] = t;
    p.m[10] = farZ / (nearZ - farZ);
    p.m[11] = -1.0f;
    p.m[14] = nearZ * farZ / (nearZ - farZ);
    return p;
}

void Camera::ViewProj(float aspect, float out[16]) const
{
    const Mat4 vp = ViewProjMatrix(aspect);
    std::memcpy(out, vp.m, sizeof(vp.m));
}

} // namespace ce
