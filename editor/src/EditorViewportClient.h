#pragma once
#include <SDL3/SDL.h>
#include "ce/Camera.h"

namespace ce::editor {

// 에디터 시점 카메라 = 엔진 공용 카메라
using EditorCamera = ce::Camera;

enum class EditorMode { Edit, Play };

// UE FEditorViewportClient 대응: 뷰포트 입력 → 에디터 카메라 조작.
// 에디터 모드에서는 항상 동작하고, 플레이 모드에서는 게임 로직이 시점을 가져가므로 쉰다.
//   우클릭 유지 + 마우스: 시점 회전 / W·S 전후, A·D 좌우, Q·E 하강·상승
//   우클릭 중 휠: 이동 속도 조절 / Shift: 4배 가속
class EditorViewportClient
{
public:
    // SDL 이벤트 원본(상대 마우스 이동량 수집용). ImGui 처리와 별개로 매 이벤트 전달
    void OnSdlEvent(const SDL_Event& e);

    // Viewport 패널 이미지 직후에 호출. hovered = 이미지 위에 마우스가 있음
    void Tick(EditorMode mode, bool hovered, float dt);

    void StopNavigation();
    bool IsNavigating() const { return m_navigating; }
    float Speed() const { return m_speed; }

    EditorCamera& Camera() { return m_camera; }
    const EditorCamera& Camera() const { return m_camera; }

private:
    EditorCamera m_camera;
    bool         m_navigating = false;
    SDL_Window*  m_captured = nullptr;
    float        m_mouseDX = 0.0f;
    float        m_mouseDY = 0.0f;
    float        m_speed = 5.0f;   // m/s
};

} // namespace ce::editor
