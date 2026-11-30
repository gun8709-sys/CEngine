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

} // namespace

void EditorViewportClient::OnSdlEvent(const SDL_Event& e)
{
    if (m_navigating && e.type == SDL_EVENT_MOUSE_MOTION) {
        m_mouseDX += e.motion.xrel;
        m_mouseDY += e.motion.yrel;
    }
}

void EditorViewportClient::StopNavigation()
{
    if (m_captured) SDL_SetWindowRelativeMouseMode(m_captured, false);
    m_captured = nullptr;
    if (m_navigating) ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    m_navigating = false;
}

void EditorViewportClient::Tick(EditorMode mode, bool hovered, float dt)
{
    // 플레이 모드: 시점은 게임 로직 몫
    if (mode != EditorMode::Edit) {
        StopNavigation();
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    if (!m_navigating) {
        if (!(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))) return;
        m_navigating = true;
        m_mouseDX = m_mouseDY = 0.0f;
        // 패널이 들어 있는 OS 창(멀티 뷰포트로 떼어낸 창일 수도 있음)에서 커서를 숨기고 가둔다
        const ImGuiViewport* vp = ImGui::GetWindowViewport();
        m_captured = SDL_GetWindowFromID(static_cast<SDL_WindowID>(reinterpret_cast<intptr_t>(vp->PlatformHandle)));
        if (m_captured) SDL_SetWindowRelativeMouseMode(m_captured, true);
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        return; // 첫 프레임 이동량은 버린다
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) { // 포커스 상실 시에도 ImGui가 버튼을 떼므로 여기서 종료
        StopNavigation();
        return;
    }

    EditorCamera& c = m_camera;
    c.yaw += m_mouseDX * kLookSensitivity;
    c.pitch = std::clamp(c.pitch - m_mouseDY * kLookSensitivity, -kMaxPitch, kMaxPitch);
    m_mouseDX = m_mouseDY = 0.0f;

    if (io.MouseWheel != 0.0f)
        m_speed = std::clamp(m_speed * std::pow(1.25f, io.MouseWheel), kMinSpeed, kMaxSpeed);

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
