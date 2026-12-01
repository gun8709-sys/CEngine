#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <functional>
#include <vector>

#include "IApp.h"
#include "ce/Camera.h"
#include "ce/GpuContext.h"
#include "ce/World.h"
#include "ce/SceneRenderer.h"
#include "ce/GlobalHotkeys.h"
#include "ce/VideoRecorder.h"

namespace ce::game {

// PIP(화면 속 화면) 오버레이 모드: 테두리 없는 항상-위 투명 창에 녹색 큐브만 띄운다.
// 바탕화면이 그대로 비쳐 보이고, 투명한 부분은 클릭도 뒤쪽 창으로 통과한다.
//
// 구현: D3D12/Vulkan 스왑체인은 창 투명도를 보장하지 않으므로, 씬을 2배(큰 창은 1배) 해상도 오프스크린
// 텍스처(배경 알파 0)에 그리고 CPU 로 읽어 2x2 평균(안티에일리어싱)한 뒤
// Win32 레이어드 창(UpdateLayeredWindow, 픽셀별 알파)으로 올린다. 현재 Windows 전용.
//
//   마우스가 창 범위에 들어오면 반투명 라운딩 테두리가 페이드 인
//   테두리 가장자리·모서리를 끌면 창 크기 조절 (반대쪽 변 고정)
//   그 밖의 곳을 끌면 창 이동 / 휠: 크기 조절 / Esc·Alt+F4: 종료 (닫기(X) 버튼과 같음)
//   SetResizeLocked(true) 또는 --lock-size: 크기 조절 잠금 (이동만 가능)
//   마우스 오버 시 위쪽 구석에 최소화(_)·닫기(X) 버튼 — SetCaptionButtons() 또는
//     --pip-buttons min,close | min | close | none, --pip-buttons-left (왼쪽 위에 배치)
//   게임 UI(버튼·raycastTarget 이미지)가 보이는 곳은 창 이동 대신 UI 가 클릭을 받는다
//   개발용 녹화: Ctrl+Alt+F9 (전역) 또는 --record [경로.mp4] --record-fps N --record-seconds N
class PipApp final : public IApp
{
public:
    bool Init(int argc, char** argv) override;
    SDL_AppResult HandleEvent(const SDL_Event& event) override;
    SDL_AppResult Tick() override;
    void Shutdown() override;

private:
    bool CreateTargets(uint32_t width, uint32_t height);
    void ReleaseTargets();
    bool Present(const uint8_t* rgba); // 렌더 결과(m_superSample 배 해상도) → 레이어드 창
    void BuildFrame();                 // 마우스 오버 시 보일 라운딩 테두리(알파 곱셈 BGRA) 미리 계산
    void UpdateHover(float dt);        // 커서가 창 범위 안인지 확인해 테두리 페이드 갱신
    void UpdateResize();               // 가장자리 끌기 진행 중이면 새 창 사각형 계산, 커서 모양 갱신
    void LayoutButtons();              // 창 크기에 맞춰 버튼 위치 계산
    void BuildButtons();               // 버튼 그림(알파 곱셈 BGRA, 현재 hot·pressed 상태 반영) 다시 그리기
    bool IsShown() const;              // 최소화·숨김이 아니면 true
    void UpdateUIPointer();            // 커서 → 게임 UI 포인터 (렌더 타깃 px)

public:
    // 화면 좌표 커서가 창의 어느 가장자리 위인지 (kEdge* 비트 조합, 0 = 가장자리 아님)
    uint32_t EdgeAt(int screenX, int screenY) const;
    // 화면 좌표 아래에 클릭을 받을 게임 UI 가 있는지 (창이 보일 때만)
    bool UIBlocksAt(int screenX, int screenY) const;

    // 개발용 녹화 (렌더 결과를 직접 인코딩, 창 포커스 무관)
    void ToggleRecording();
    bool IsRecording() const { return m_recorder.IsRecording(); }
    // false 면 녹화 전역 단축키를 이 창이 등록하지 않는다 (트레이 모드가 대신 등록). Init 전에 호출
    void SetOwnHotkeys(bool own) { m_ownHotkeys = own; }

    // 창 크기 조절 잠금. true 면 가장자리 끌기·휠 크기 조절을 모두 막는다 (창 이동은 그대로).
    // 실행 인자 --lock-size 로도 켤 수 있다. 크기 조절 중에 잠그면 그 자리에서 멈춘다
    void SetResizeLocked(bool locked);

    // Init 전에 호출하면 이 화면 좌표(물리 px)를 중심으로 창을 띄운다 (기본은 작업 영역 오른쪽 아래).
    // 창이 화면 밖으로 넘어가면 그 지점이 있는 모니터의 작업 영역(작업 표시줄 제외) 안으로 밀어 넣는다
    void SetSpawnCenter(int screenX, int screenY);
    // 이미 떠 있는 창을 크기 그대로 이 지점 중심으로 옮긴다 (화면 안으로 밀어 넣는 규칙 동일)
    void MoveCenterTo(int screenX, int screenY);
    bool IsResizeLocked() const { return m_resizeLocked; }

    // 마우스 오버 시 보일 창 버튼 (kButton* 비트 조합, 0 = 없음). leftSide 면 왼쪽 위, 아니면 오른쪽 위.
    // 기본값: 최소화 + 닫기, 오른쪽 위
    enum : uint32_t { kButtonMinimize = 1, kButtonClose = 2 };
    void SetCaptionButtons(uint32_t buttons, bool leftSide = false);
    // 최소화 버튼 동작을 바꾼다 (기본: 작업 표시줄로 최소화). 트레이 모드는 창 숨김으로 바꿔 쓴다
    void SetMinimizeHandler(std::function<void()> handler) { m_onMinimize = std::move(handler); }
    void Minimize();
    void Show(); // 최소화·숨김 상태에서 다시 보이기
    // false 면 보일 때(Init·Show) 창을 활성화하지 않는다 — 트레이·전역 단축키로 띄울 때 다른 앱의 키 입력을 뺏지 않게.
    // 클릭하면 평소대로 활성화되고 UI·창 버튼도 그대로 동작한다. 기본 true, Init 전에 호출
    void SetActivateOnShow(bool activate) { m_activateOnShow = activate; }
    uint32_t ButtonAt(int screenX, int screenY) const; // 화면 좌표 아래의 창 버튼 (kButton*, 0 = 없음)
    SDL_Window* Window() const { return m_window; }
    void* NativeWindow() const { return m_hwnd; } // Win32 HWND
    enum : uint32_t { kEdgeLeft = 1, kEdgeRight = 2, kEdgeTop = 4, kEdgeBottom = 8 };

private:

    SDL_Window*            m_window = nullptr;
    void*                  m_hwnd = nullptr;
    GpuContext             m_gpu;
    SceneRenderer          m_renderer;
    Camera                 m_camera;
    World                  m_world;          // --scene 으로 읽은 씬 (없으면 녹색 큐브 데모)
    bool                   m_orbit = false;  // 씬에 카메라가 없거나 --pip-orbit 이면 원점 주위를 도는 카메라

    uint32_t               m_width = 0;  // 창 픽셀 크기
    uint32_t               m_height = 0;
    uint32_t               m_superSample = 2; // 렌더 배율 (작은 창 2, 큰 창 1)
    SDL_GPUTexture*        m_color = nullptr; // m_superSample 배 크기
    SDL_GPUTexture*        m_depth = nullptr;
    SDL_GPUTransferBuffer* m_readback = nullptr;

    // GDI 출력 버퍼 (BGRA, 알파 곱셈 완료)
    void*                  m_memDC = nullptr;
    void*                  m_dib = nullptr;
    void*                  m_oldBitmap = nullptr;
    uint8_t*               m_dibBits = nullptr;

    std::vector<uint8_t>   m_frame;        // m_width*m_height*4, 완전 표시 상태 테두리
    float                  m_hover = 0.0f; // 0..1 테두리 페이드
    float                  m_dpiScale = 1.0f;
    Uint64                 m_lastTicks = 0;

    // 다음 프레임에 적용할 창 사각형 (화면 px). 크기 0 이면 변경 없음
    int32_t                m_pendingX = 0;
    int32_t                m_pendingY = 0;
    uint32_t               m_pendingW = 0;
    uint32_t               m_pendingH = 0;
    bool                   m_hasPendingPos = false;
    bool                   m_audioPaused = false; // 숨김 중 소리 정지
    int32_t                m_posX = 0; // UpdateLayeredWindow 에 넘길 창 왼쪽 위 (화면 px)
    int32_t                m_posY = 0;

    // 가장자리 끌어 크기 조절
    bool                   m_resizeLocked = false;
    bool                   m_hasSpawnCenter = false;
    int32_t                m_spawnCenter[2] = {};
    float                  m_initialW = 0.0f, m_initialH = 0.0f; // --pip-size (논리 px). 0 이면 기본 정사각형
    uint32_t               m_resizeEdge = 0; // 0 이면 크기 조절 중 아님
    int32_t                m_resizeStartCursor[2] = {};
    int32_t                m_resizeStartRect[4] = {}; // left, top, right, bottom
    SDL_Cursor*            m_cursors[5] = {};          // 기본, 좌우, 상하, ↖↘, ↗↙
    int                    m_cursorIndex = -1;
    Uint64                 m_startTicks = 0;
    Uint64                 m_frameCount = 0;
    Uint64                 m_maxFrames = 0; // --frames N : 자동 테스트용

    // 창 버튼 (최소화·닫기)
    struct CaptionButton { uint32_t kind; int32_t x, y, size; }; // 창 안 좌표 (px)
    uint32_t               m_buttons = kButtonMinimize | kButtonClose;
    bool                   m_buttonsLeft = false;
    CaptionButton          m_buttonSlots[2] = {};
    int                    m_buttonCount = 0;
    int32_t                m_buttonRect[4] = {}; // 버튼 그림 영역 x, y, w, h (창 안 px)
    std::vector<uint8_t>   m_buttonLayer;        // m_buttonRect 크기 BGRA (알파 곱셈)
    uint32_t               m_hotButton = 0;      // 커서가 올라간 버튼
    uint32_t               m_pressedButton = 0;  // 누르고 있는 버튼
    bool                   m_buttonsDirty = true;
    std::function<void()>  m_onMinimize;
    bool                   m_activateOnShow = true;

    // 게임 UI 클릭 (UI 위에서 누른 왼쪽 버튼)
    bool                   m_uiDown = false;
    bool                   m_uiReleasePending = false;
    // 녹화
    VideoRecorder          m_recorder;
    VideoRecorder::Options m_recordOptions;
    GlobalHotkeys          m_hotkeys;
    bool                   m_ownHotkeys = true;
};

} // namespace ce::game
