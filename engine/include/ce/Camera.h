#pragma once
#include "ce/Math.h"

namespace ce {

// 시점 카메라. 좌표계: 오른손, Y-up, 미터 단위. yaw=0 이면 -Z 방향을 본다.
// 에디터 카메라와 게임 카메라(CameraComponent 에서 만든 것)가 함께 쓴다.
struct Camera
{
    float pos[3] = { 6.0f, 4.0f, 8.0f };
    float yaw = 0.0f;   // 라디안, +면 오른쪽으로 회전
    float pitch = 0.0f; // 라디안, +면 위를 본다
    float fovY = 1.0472f; // 60도
    float nearZ = 0.05f;
    float farZ = 1000.0f;
    // 직교 투영 (2D). orthoHalfHeight = 화면 세로 절반이 덮는 월드 크기(m) (Unity orthographicSize)
    bool  orthographic = false;
    float orthoHalfHeight = 5.0f;

    void LookAt(const float target[3]);
    void Forward(float out[3]) const;
    void Right(float out[3]) const;
    Vec3 Position() const { return { pos[0], pos[1], pos[2] }; }
    Vec3 ForwardVec() const { float f[3]; Forward(f); return { f[0], f[1], f[2] }; }

    // 오브젝트 월드 행렬(-Z 가 앞)에서 위치·방향을 가져온다. 롤은 무시
    void SetFromMatrix(const Mat4& world);

    // 열 우선(column-major) 4x4. 깊이 0..1 (SDL_GPU 전 백엔드 공통)
    Mat4 ViewMatrix() const;
    Mat4 ProjMatrix(float aspect) const;
    void ViewProj(float aspect, float out[16]) const;
    Mat4 ViewProjMatrix(float aspect) const { return ProjMatrix(aspect) * ViewMatrix(); }
};

} // namespace ce
