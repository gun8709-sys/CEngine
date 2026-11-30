#include "ce/Camera.h"
#include <algorithm>
#include <cmath>

namespace ce {

namespace {
float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void Cross(const float a[3], const float b[3], float o[3])
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
// 열 우선: m[col*4 + row]
void Mul(const float a[16], const float b[16], float o[16])
{
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k];
            o[c * 4 + r] = s;
        }
}
} // namespace

void Camera::LookAt(const float target[3])
{
    float d[3] = { target[0] - pos[0], target[1] - pos[1], target[2] - pos[2] };
    const float len = std::sqrt(Dot(d, d));
    if (len < 1e-5f) return;
    pitch = std::asin(std::clamp(d[1] / len, -1.0f, 1.0f));
    yaw = std::atan2(d[0], -d[2]);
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

void Camera::ViewProj(float aspect, float out[16]) const
{
    float f[3], r[3], u[3];
    Forward(f);
    Right(r);
    Cross(r, f, u);

    const float view[16] = {
        r[0], u[0], -f[0], 0,
        r[1], u[1], -f[1], 0,
        r[2], u[2], -f[2], 0,
        -Dot(r, pos), -Dot(u, pos), Dot(f, pos), 1,
    };
    const float t = 1.0f / std::tan(fovY * 0.5f);
    const float a = aspect > 0.0f ? aspect : 1.0f;
    float proj[16] = {};
    proj[0] = t / a;
    proj[5] = t;
    proj[10] = farZ / (nearZ - farZ);
    proj[11] = -1.0f;
    proj[14] = nearZ * farZ / (nearZ - farZ);
    Mul(proj, view, out);
}

} // namespace ce
