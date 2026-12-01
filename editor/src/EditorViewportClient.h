#pragma once
#include <SDL3/SDL.h>
#include "ce/Camera.h"
#include "ce/DebugDraw.h"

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

    // ─── 2D 보기 (XY 평면을 -Z 방향 직교 투영으로) ───
    //   오른쪽·가운데 끌기: 화면 이동 / 휠: 마우스 위치 기준 확대·축소 / F: 선택으로 초점
    void Set2D(bool on);
    bool Is2D() const { return m_2d; }
    // 뷰포트 이미지 영역 (ImGui 화면 좌표). 2D 이동·확대 계산용
    void SetViewportRect(float x, float y, float w, float h) { m_vpX = x; m_vpY = y; m_vpW = w; m_vpH = h; }
    // 2D 보기 격자 (보이는 범위만, 확대 정도에 맞춘 간격) + X·Y 축
    void Draw2DGrid(DebugLines& lines) const;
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
    // 2D 보기
    bool         m_2d = false;
    bool         m_pan2D = false;
    EditorCamera m_saved3D;           // 2D 로 바꾸기 전 3D 시점 (돌아올 때 복원)
    float        m_vpX = 0, m_vpY = 0, m_vpW = 1, m_vpH = 1;
    void         Tick2D(bool hovered);
    // 초점 이동 애니메이션
    bool         m_focusAnim = false;
    Vec3         m_focusFrom, m_focusTo;
    float        m_focusT = 0.0f;
};

} // namespace ce::editor
