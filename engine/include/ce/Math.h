#pragma once
#include <cmath>

namespace ce {

// 엔진 공통 수학. 좌표계: 오른손, Y-up, 미터. 행렬은 열 우선(column-major, m[col*4+row]), 열 벡터 곱(M * v).
// 회전은 오일러 각(도) — 적용 순서 X → Y → Z (R = Rz * Ry * Rx). ImGuizmo 분해 규칙과 같다.

constexpr float kPi = 3.14159265358979f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

struct Vec3
{
    float x = 0, y = 0, z = 0;

    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    float*       Data() { return &x; }
    const float* Data() const { return &x; }
    float& operator[](int i) { return (&x)[i]; }
    float  operator[](int i) const { return (&x)[i]; }

    Vec3 operator+(const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec3 operator-(const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
    Vec3 operator-() const { return { -x, -y, -z }; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
    bool operator==(const Vec3& o) const { return x == o.x && y == o.y && z == o.z; }
};

inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3  Cross(const Vec3& a, const Vec3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float Length(const Vec3& v) { return std::sqrt(Dot(v, v)); }
inline Vec3  Normalize(const Vec3& v)
{
    const float l = Length(v);
    return l > 1e-8f ? v * (1.0f / l) : Vec3{ 0, 0, 0 };
}

struct Color
{
    float r = 1, g = 1, b = 1, a = 1;
    float*       Data() { return &r; }
    const float* Data() const { return &r; }
};

struct Mat4
{
    float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

    static Mat4 Identity() { return {}; }
    static Mat4 Translation(const Vec3& t);
    static Mat4 Scale(const Vec3& s);
    static Mat4 RotationEulerDeg(const Vec3& deg); // Rz * Ry * Rx
    static Mat4 TRS(const Vec3& t, const Vec3& eulerDeg, const Vec3& s);

    Mat4 operator*(const Mat4& o) const;
    Vec3 TransformPoint(const Vec3& p) const;
    Vec3 TransformDir(const Vec3& d) const;
    Vec3 GetTranslation() const { return { m[12], m[13], m[14] }; }
    Vec3 GetAxis(int i) const { return { m[i * 4 + 0], m[i * 4 + 1], m[i * 4 + 2] }; }
    Mat4 Inverse() const; // 일반 4x4 역행렬 (특이 행렬이면 단위 행렬)

    // TRS 행렬 → 위치·오일러(도)·스케일 (TRS() 의 역). 전단(shear)은 무시
    void Decompose(Vec3& t, Vec3& eulerDeg, Vec3& s) const;
};

} // namespace ce
