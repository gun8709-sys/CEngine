#pragma once
#include <cstdint>

#include "ce/Math.h"

// 3D 충돌 형상 (강체·유체 공용). 형상은 소유한 몸(body)의 로컬 좌표에서 center·rot 로 놓인다.
namespace ce {

struct Shape3D
{
    enum class Type : uint8_t { Sphere, Box, Capsule };
    Type  type = Type::Sphere;
    Vec3  center{ 0, 0, 0 };          // 몸 로컬 위치 (m)
    Quat  rot;                        // 몸 로컬 회전 (캡슐의 축은 형상 로컬 Y)
    Vec3  halfExtents{ 0.5f, 0.5f, 0.5f }; // Box 반길이
    float radius = 0.5f;              // Sphere·Capsule 반지름
    float halfHeight = 0.5f;          // Capsule 원기둥 부분의 반길이 (양 끝 반구 제외)

    float Volume() const; // m^3
    static Shape3D MakeSphere(float r, Vec3 c = {}) { Shape3D s; s.type = Type::Sphere; s.radius = r; s.center = c; return s; }
    static Shape3D MakeBox(Vec3 half, Vec3 c = {}) { Shape3D s; s.type = Type::Box; s.halfExtents = half; s.center = c; return s; }
    static Shape3D MakeCapsule(float r, float halfH, Vec3 c = {}) { Shape3D s; s.type = Type::Capsule; s.radius = r; s.halfHeight = halfH; s.center = c; return s; }
};

} // namespace ce
