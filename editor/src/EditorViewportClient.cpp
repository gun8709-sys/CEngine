#include "EditorViewportClient.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace ce::editor {

namespace {
constexpr float kLookSensitivity = 0.0035f; // 라디안/픽셀
constexpr float kMaxPitch = 1.5533f;        // 89도
constexpr float kMinSpeed = 0.1f;
constexpr float kMaxSpeed = 200.0f;
constexpr float kBoost = 4.0f;
constexpr float kFocusDuration = 0.25f;

SDL_Window* WindowOfCurrentImGuiViewport()
{
    const ImGuiViewport* vp = ImGui::GetWindowViewport();
    return SDL_GetWindowFromID(static_cast<SDL_WindowID>(reinterpret_cast<intptr_t>(vp->PlatformHandle)));
}
} // namespace

void EditorViewportClient::OnSdlEvent(const SDL_Event& e)
{
    if ((m_navigating || m_panning || m_orbiting) && e.type == SDL_EVENT_MOUSE_MOTION) {
        m_mouseDX += e.motion.xrel;
        m_mouseDY += e.motion.yrel;
    }
}

void EditorViewportClient::StopNavigation()
{
    if (m_captured) SDL_SetWindowRelativeMouseMode(m_captured, false);
    m_captured = nullptr;
    if (m_navigating || m_panning || m_orbiting) ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    m_navigating = m_panning = m_orbiting = false;
}

void EditorViewportClient::Focus(const Vec3& center, float radius)
{
    const float r = std::max(radius, 0.25f);
    const float dist = r / std::sin(m_camera.fovY * 0.5f) * 1.1f;
    m_focusFrom = m_camera.Position();
    m_focusTo = center - m_camera.ForwardVec() * dist;
    m_focusT = 0.0f;
    m_focusAnim = true;
    m_pivot = center;
    m_pivotDist = dist;
}

void EditorViewportClient::UpdateFocusAnimation(float dt)
{
    if (!m_focusAnim) return;
    m_focusT = std::min(m_focusT + dt / kFocusDuration, 1.0f);
    const float s = m_focusT * m_focusT * (3.0f - 2.0f * m_focusT); // smoothstep
    const Vec3 p = m_focusFrom + (m_focusTo - m_focusFrom) * s;
    m_camera.pos[0] = p.x;
    m_camera.pos[1] = p.y;
    m_camera.pos[2] = p.z;
    if (m_focusT >= 1.0f) m_focusAnim = false;
}

void EditorViewportClient::Tick(EditorMode mode, bool hovered, float dt)
{
    // 플레이 모드: 시점은 게임 로직 몫
    if (mode != EditorMode::Edit) {
        StopNavigation();
        m_focusAnim = false;
        return;
    }
    UpdateFocusAnimation(dt);

    ImGuiIO& io = ImGui::GetIO();
    EditorCamera& c = m_camera;

    // --- 시작 판정 ---
    if (!m_navigating && !m_panning && !m_orbiting && hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) m_navigating = true;
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) m_panning = true;
        else if (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_orbiting = true;
            m_pivot = c.Position() + c.ForwardVec() * m_pivotDist;
        }
        if (m_navigating || m_panning || m_orbiting) {
            m_focusAnim = false;
            m_mouseDX = m_mouseDY = 0.0f;
            // 패널이 들어 있는 OS 창(멀티 뷰포트로 떼어낸 창일 수도 있음)에서 커서를 숨기고 가둔다
            m_captured = WindowOfCurrentImGuiViewport();
            if (m_captured) SDL_SetWindowRelativeMouseMode(m_captured, true);
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
            return; // 첫 프레임 이동량은 버린다
        }
        // 휠: 앞뒤 이동
        if (io.MouseWheel != 0.0f) {
            const Vec3 f = c.ForwardVec();
            const float step = io.MouseWheel * std::max(m_speed * 0.4f, 0.5f) * (io.KeyShift ? kBoost : 1.0f);
            for (int i = 0; i < 3; ++i) c.pos[i] += f[i] * step;
            m_pivotDist = std::max(m_pivotDist - step, 0.5f);
            m_focusAnim = false;
        }
        return;
    }
    if (!m_navigating && !m_panning && !m_orbiting) return;

    // --- 진행 중: 버튼을 떼면 종료 (포커스 상실 시에도 ImGui 가 버튼을 뗀다) ---
    const bool held = (m_navigating && ImGui::IsMouseDown(ImGuiMouseButton_Right)) ||
                      (m_panning && ImGui::IsMouseDown(ImGuiMouseButton_Middle)) ||
                      (m_orbiting && ImGui::IsMouseDown(ImGuiMouseButton_Left));
    if (!held) {
        StopNavigation();
        return;
    }
    const float dx = m_mouseDX, dy = m_mouseDY;
    m_mouseDX = m_mouseDY = 0.0f;

    if (m_panning) {
        float r[3];
        c.Right(r);
        const Vec3 right{ r[0], r[1], r[2] };
        const Vec3 up = Cross(right, c.ForwardVec());
        const float k = std::max(m_pivotDist, 1.0f) * 0.0018f;
        const Vec3 d = right * (-dx * k) + up * (dy * k);
        for (int i = 0; i < 3; ++i) c.pos[i] += d[i];
        return;
    }
    if (m_orbiting) {
        c.yaw += dx * kLookSensitivity;
        c.pitch = std::clamp(c.pitch - dy * kLookSensitivity, -kMaxPitch, kMaxPitch);
        const Vec3 p = m_pivot - c.ForwardVec() * m_pivotDist;
        c.pos[0] = p.x;
        c.pos[1] = p.y;
        c.pos[2] = p.z;
        return;
    }

    // 우클릭 비행
    c.yaw += dx * kLookSensitivity;
    c.pitch = std::clamp(c.pitch - dy * kLookSensitivity, -kMaxPitch, kMaxPitch);
    if (io.MouseWheel != 0.0f) m_speed = std::clamp(m_speed * std::pow(1.25f, io.MouseWheel), kMinSpeed, kMaxSpeed);

    float f[3], r[3];
    c.Forward(f);
    c.Right(r);
    const float fw = (ImGui::IsKeyDown(ImGuiKey_W) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(ImGuiKey_S) ? 1.0f : 0.0f);
    const float rt = (ImGui::IsKeyDown(ImGuiKey_D) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(ImGuiKey_A) ? 1.0f : 0.0f);
    const float up = (ImGui::IsKeyDown(ImGuiKey_E) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(ImGuiKey_Q) ? 1.0f : 0.0f);
    const float step = m_speed * (io.KeyShift ? kBoost : 1.0f) * dt;
    for (int i = 0; i < 3; ++i) c.pos[i] += (f[i] * fw + r[i] * rt) * step;
    c.pos[1] += up * step;
}

} // namespace ce::editor
