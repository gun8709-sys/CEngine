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
    if (m_2d) { // 2D: 중심만 옮기고 크기에 맞춰 확대
        m_focusFrom = m_camera.Position();
        m_focusTo = { center.x, center.y, m_camera.pos[2] };
        m_focusT = 0.0f;
        m_focusAnim = true;
        m_camera.orthoHalfHeight = std::clamp(std::max(radius, 0.25f) * 1.4f, 0.5f, 5000.0f);
        return;
    }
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
    if (m_2d) {
        Tick2D(hovered);
        return;
    }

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


// ─── 2D 보기 ────────────────────────────────────────────────────────────────

void EditorViewportClient::Set2D(bool on)
{
    if (on == m_2d) return;
    StopNavigation();
    m_pan2D = false;
    m_focusAnim = false;
    if (on) {
        m_saved3D = m_camera;
        // 지금 보던 초점의 XY 를 중심으로, 초점 거리만큼 보이게
        const Vec3 focus = m_camera.Position() + m_camera.ForwardVec() * m_pivotDist;
        m_camera.orthographic = true;
        m_camera.yaw = 0.0f;
        m_camera.pitch = 0.0f;
        m_camera.pos[0] = focus.x;
        m_camera.pos[1] = focus.y;
        m_camera.pos[2] = 100.0f; // z 0 평면 앞 (근·원평면 사이에 넉넉히)
        m_camera.orthoHalfHeight = std::clamp(m_pivotDist * 0.5f, 2.0f, 50.0f);
    } else {
        m_camera = m_saved3D;
        m_camera.orthographic = false;
    }
    m_2d = on;
}

void EditorViewportClient::Tick2D(bool hovered)
{
    ImGuiIO& io = ImGui::GetIO();
    EditorCamera& c = m_camera;
    const float worldPerPx = 2.0f * c.orthoHalfHeight / std::max(m_vpH, 1.0f);
    if (!m_pan2D && hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle))) {
        m_pan2D = true;
        m_focusAnim = false;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (m_pan2D) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            m_pan2D = false;
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        } else {
            // 마우스를 잡은 땅이 커서를 따라오게 (화면 픽셀 = 월드 크기 1:1)
            c.pos[0] -= io.MouseDelta.x * worldPerPx;
            c.pos[1] += io.MouseDelta.y * worldPerPx;
        }
    }
    if (hovered && io.MouseWheel != 0.0f) {
        // 커서 아래 지점이 그대로 남도록 확대·축소
        const float aspect = m_vpW / std::max(m_vpH, 1.0f);
        const float nx = ((io.MousePos.x - m_vpX) / std::max(m_vpW, 1.0f)) * 2.0f - 1.0f;
        const float ny = 1.0f - ((io.MousePos.y - m_vpY) / std::max(m_vpH, 1.0f)) * 2.0f;
        const float h0 = c.orthoHalfHeight;
        const float h1 = std::clamp(h0 * std::pow(0.85f, io.MouseWheel), 0.05f, 5000.0f);
        c.pos[0] += nx * aspect * (h0 - h1);
        c.pos[1] += ny * (h0 - h1);
        c.orthoHalfHeight = h1;
        m_focusAnim = false;
    }
}

void EditorViewportClient::Draw2DGrid(DebugLines& lines) const
{
    const EditorCamera& c = m_camera;
    const float h = c.orthoHalfHeight, w = h * m_vpW / std::max(m_vpH, 1.0f);
    // 화면에 선이 40개 안팎이 되도록 1·2·5 단위로 간격을 고른다
    float step = 0.1f;
    for (int i = 0; 2.0f * h / step > 40.0f && i < 30; ++i) step *= (i % 3 == 1) ? 2.5f : 2.0f;
    const float x0 = std::floor((c.pos[0] - w) / step) * step, x1 = c.pos[0] + w;
    const float y0 = std::floor((c.pos[1] - h) / step) * step, y1 = c.pos[1] + h;
    const Color minor{ 0.6f, 0.6f, 0.65f, 0.10f };
    for (float x = x0; x <= x1; x += step) lines.Line({ x, c.pos[1] - h, 0 }, { x, c.pos[1] + h, 0 }, minor);
    for (float y = y0; y <= y1; y += step) lines.Line({ c.pos[0] - w, y, 0 }, { c.pos[0] + w, y, 0 }, minor);
    lines.Line({ c.pos[0] - w, 0, 0 }, { c.pos[0] + w, 0, 0 }, { 0.85f, 0.3f, 0.3f, 0.45f }); // X 축
    lines.Line({ 0, c.pos[1] - h, 0 }, { 0, c.pos[1] + h, 0 }, { 0.35f, 0.8f, 0.35f, 0.45f }); // Y 축
}

} // namespace ce::editor
