#pragma once
#include <SDL3/SDL.h>
#include "ce/Camera.h"

namespace ce::editor {

// 에디터 시점 카메라 = 엔진 공용 카메라
using EditorCamera = ce::Camera;

enum class EditorMode { Edit, Play };

// UE FEditorViewportClient 대응: 뷰포트 입력 → 에디터 카메라 조작.
// 에디터 모드에서만 동작하고, 플레이(PIE) 중에는 게임 카메라가 시점을 가져가므로 쉰다.
//   우클릭 유지 + 마우스: 시점 회전 / W·S 전후, A·D 좌우, Q·E 하강·상승 / 휠: 이동 속도 / Shift: 4배 가속
//   휠(우클릭 없이): 앞뒤 이동 / 가운데 버튼 끌기: 화면 이동(팬) / Alt+왼쪽 끌기: 초점 기준 궤도 회전
//   F: 선택 오브젝트로 초점 (Focus 호출)
class EditorViewportClient
{
public:
    // SDL 이벤트 원본(상대 마우스 이동량 수집용). ImGui 처리와 별개로 매 이벤트 전달
    void OnSdlEvent(const SDL_Event& e);

    // Viewport 패널 이미지 직후에 호출. hovered = 이미지 위에 마우스가 있음
    void Tick(EditorMode mode, bool hovered, float dt);

    void StopNavigation();
    bool IsNavigating() const { return m_navigating; }
    bool IsBusy() const { return m_navigating || m_panning || m_orbiting; } // 왼쪽 클릭 선택을 막아야 하는 중
    float Speed() const { return m_speed; }

    // center 를 중심으로 radius 크기 물체가 화면에 들어오도록 부드럽게 이동
    void Focus(const Vec3& center, float radius);

    EditorCamera& Camera() { return m_camera; }
    const EditorCamera& Camera() const { return m_camera; }

private:
    void UpdateFocusAnimation(float dt);

    EditorCamera m_camera;
    bool         m_navigating = false;
    bool         m_panning = false;
    bool         m_orbiting = false;
    SDL_Window*  m_captured = nullptr;
    float        m_mouseDX = 0.0f;
    float        m_mouseDY = 0.0f;
    float        m_speed = 5.0f;   // m/s
    Vec3         m_pivot{ 0, 0, 0 }; // 궤도 회전 중심
    float        m_pivotDist = 10.0f;
    // 초점 이동 애니메이션
    bool         m_focusAnim = false;
    Vec3         m_focusFrom, m_focusTo;
    float        m_focusT = 0.0f;
};

} // namespace ce::editor
