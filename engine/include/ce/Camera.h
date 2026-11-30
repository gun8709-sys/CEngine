#pragma once

namespace ce {

// 시점 카메라. 좌표계: 오른손, Y-up, 미터 단위. yaw=0 이면 -Z 방향을 본다.
// 에디터 카메라와 게임 플레이어 카메라가 함께 쓴다.
struct Camera
{
    float pos[3] = { 6.0f, 4.0f, 8.0f };
    float yaw = 0.0f;   // 라디안, +면 오른쪽으로 회전
    float pitch = 0.0f; // 라디안, +면 위를 본다
    float fovY = 1.0472f; // 60도
    float nearZ = 0.05f;
    float farZ = 1000.0f;

    void LookAt(const float target[3]);
    void Forward(float out[3]) const;
    void Right(float out[3]) const;
    // 열 우선(column-major) 4x4 뷰·투영 행렬. 깊이 0..1 (SDL_GPU 전 백엔드 공통)
    void ViewProj(float aspect, float out[16]) const;
};

} // namespace ce
