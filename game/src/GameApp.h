#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <string>

#include "IApp.h"
#include "ce/Camera.h"
#include "ce/GpuContext.h"
#include "ce/SceneRenderer.h"
#include "ce/World.h"
#include "ce/GlobalHotkeys.h"
#include "ce/VideoRecorder.h"

namespace ce::game {

// 에디터 없이 단독으로 도는 게임 런타임 (UE 패키징 게임 / Standalone Game 실행 대응).
// .scene 파일을 읽어 월드를 만들고 BeginPlay → 매 프레임 Tick → 활성 카메라로 스왑체인에 그린다.
//   --scene <경로> : 씬 파일 (없으면 content/scenes/Main.scene, 그것도 없으면 데모 씬)
//   --res WxH / --fullscreen / --frames N(자동 테스트) / --title "창 제목"
//   F11 또는 Alt+Enter: 전체 화면 전환 / Esc: 종료 / 다른 창 클릭 후 돌아오면 클릭으로 마우스 다시 잡기
//   개발용 녹화: Ctrl+Alt+F9 (전역 단축키 — 게임 창에 포커스가 없어도 동작) 또는 --record [경로.mp4]
//     --record-fps N, --record-seconds N(지나면 자동 정지). 화면 캡처가 아니라 렌더 결과를 직접 인코딩
class GameApp final : public IApp
{
public:
    bool Init(int argc, char** argv) override;
    SDL_AppResult HandleEvent(const SDL_Event& event) override;
    SDL_AppResult Tick() override;
    void Shutdown() override;
#if CE_WITH_DEV_TOOLS
    World*      DevWorld() override { return &m_world; }
    SDL_Window* DevWindow() override { return m_window; }
    bool        DevCapture(const std::string& pngPath) override;
#endif

private:
    void SetMouseCaptured(bool captured);
    void UpdateTitle(float dt);
    void UpdateUIPointer();
    void ToggleRecording();

    SDL_Window*     m_window = nullptr;
    GpuContext      m_gpu;
    World           m_world;
    SceneRenderer   m_renderer;
    SDL_GPUTexture* m_depth = nullptr;
    uint32_t        m_depthW = 0;
    uint32_t        m_depthH = 0;
    Camera          m_camera;
    // 녹화 중에는 오프스크린(m_capture)에 그리고 스왑체인으로 복사한다 (스왑체인은 읽을 수 없는 백엔드가 있음)
    VideoRecorder   m_recorder;
    VideoRecorder::Options m_recordOptions;
    GlobalHotkeys   m_hotkeys;
    SDL_GPUTexture* m_capture = nullptr;
    uint32_t        m_captureW = 0, m_captureH = 0;
    bool            m_mouseCaptured = false;
    bool            m_suppressUIDown = false; // 마우스를 다시 잡은 클릭을 뗄 때까지 UI 누름 무시
    std::string     m_title = "CustomEngine Game";

    Uint64          m_lastTicks = 0;
    Uint64          m_frameCount = 0;
    Uint64          m_maxFrames = 0; // --frames N : 자동 테스트용
    float           m_titleTimer = 0.0f;
    uint32_t        m_titleFrames = 0;
};

// 실행 인자 --scene 처리 공용: 씬을 world 에 읽는다. 실패하거나 없으면 fallback 으로 채운다
void LoadSceneFromArgs(World& world, int argc, char** argv, void (*fallback)(World&));

} // namespace ce::game
