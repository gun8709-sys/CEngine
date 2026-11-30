#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

#include "IApp.h"
#include "ce/Camera.h"
#include "ce/GpuContext.h"
#include "ce/Scene.h"
#include "ce/SceneRenderer.h"

namespace ce::game {

// 1인칭 플레이어 (UE의 Character + PlayerController 를 아주 단순화한 것).
// 좌표계는 엔진 공통: 오른손, Y-up, 미터. pos 는 발 위치.
struct Player
{
    float pos[3] = { 0.0f, 0.0f, 8.0f };
    float velY = 0.0f;
    bool  onGround = true;
    float yaw = 0.0f;
    float pitch = 0.0f;
};

// 에디터 없이 단독으로 도는 게임 런타임 (UE 패키징 게임 / -game 실행 대응).
// 씬을 스왑체인에 바로 그린다.
//   마우스: 시점 / W·A·S·D: 이동 / Shift: 달리기 / Space: 점프
//   F11 또는 Alt+Enter: 전체 화면 전환 / Esc: 종료
class GameApp final : public IApp
{
public:
    bool Init(int argc, char** argv) override;
    SDL_AppResult HandleEvent(const SDL_Event& event) override;
    SDL_AppResult Tick() override;
    void Shutdown() override;

private:
    void SetMouseCaptured(bool captured);
    void UpdatePlayer(float dt);
    void MoveAxis(int axis, float delta);
    bool Overlaps(const SceneBox& b) const;
    void UpdateTitle(float dt);

    SDL_Window*     m_window = nullptr;
    GpuContext      m_gpu;
    Scene           m_scene;
    SceneRenderer   m_renderer;
    SDL_GPUTexture* m_depth = nullptr;
    uint32_t        m_depthW = 0;
    uint32_t        m_depthH = 0;

    Player          m_player;
    Camera          m_camera;
    bool            m_mouseCaptured = false;
    float           m_mouseDX = 0.0f;
    float           m_mouseDY = 0.0f;

    Uint64          m_lastTicks = 0;
    Uint64          m_frameCount = 0;
    Uint64          m_maxFrames = 0; // --frames N : 자동 테스트용
    float           m_titleTimer = 0.0f;
    uint32_t        m_titleFrames = 0;
};

} // namespace ce::game
