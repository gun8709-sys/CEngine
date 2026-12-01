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
    // (&x)[i] 는 멤버 x 밖을 읽는 정의되지 않은 동작이라 분기로 고른다 (최적화되면 같은 코드)
    float& operator[](int i) { return i == 0 ? x : (i == 1 ? y : z); }
    float  operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }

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

// 2D 값 (UI 앵커·피벗·크기)
struct Vec2
{
    float x = 0, y = 0;

    constexpr Vec2() = default;
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}
    float*       Data() { return &x; }
    const float* Data() const { return &x; }
    bool operator==(const Vec2& o) const { return x == o.x && y == o.y; }
};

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
    static Mat4 LookAt(const Vec3& eye, const Vec3& target, const Vec3& up); // 뷰 행렬 (오른손, -Z 앞)
    static Mat4 Ortho(float left, float right, float bottom, float top, float nearZ, float farZ); // 깊이 0..1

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

namespace ce {

// 회전 쿼터니언 (x, y, z, w). 애니메이션 보간용
struct Quat
{
    float x = 0, y = 0, z = 0, w = 1;

    static Quat FromMatrix(const Mat4& m); // 회전 부분(스케일 제거 후)
    Mat4 ToMatrix() const;
    Quat operator*(const Quat& o) const;
};

Quat Nlerp(const Quat& a, const Quat& b, float t); // 짧은 경로 정규화 선형 보간 (프레임 간격이 작아 충분)
Quat Slerp(const Quat& a, const Quat& b, float t);

// 위치·회전·스케일 (뼈 포즈)
struct Transform
{
    Vec3 t{ 0, 0, 0 };
    Quat r;
    Vec3 s{ 1, 1, 1 };

    Mat4 ToMatrix() const;
    static Transform FromMatrix(const Mat4& m);
};
Transform Lerp(const Transform& a, const Transform& b, float t);

} // namespace ce

namespace ce {

// 경계 상자 변환: 로컬 AABB 를 행렬로 옮긴 뒤 다시 감싸는 AABB (Arvo 1990, "Transforming Axis-Aligned Bounding Boxes")
void TransformAabb(const Mat4& m, const Vec3& mn, const Vec3& mx, Vec3& outMn, Vec3& outMx);

// 시야 절두체 6평면 (Gribb & Hartmann 2001, 깊이 0..1 투영용). 컬링에 쓴다
struct Frustum
{
    float planes[6][4]; // ax + by + cz + d >= 0 이 안쪽
    static Frustum FromViewProj(const Mat4& viewProj);
    // 상자가 절두체와 겹치면 true (평면마다 가장 안쪽 꼭짓점 검사)
    bool IntersectsAabb(const Vec3& mn, const Vec3& mx) const;
};

} // namespace ce
