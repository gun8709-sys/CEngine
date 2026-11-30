#include "Panels.h"
#include "ViewportRenderer.h"
#include "EditorViewportClient.h"
#include "imgui.h"
#include <cmath>

namespace ce::editor {

void DrawViewportPanel(bool* open, ViewportRenderer& viewport, EditorViewportClient& client, EditorMode mode,
                       const char* backendName, uint32_t& outW, uint32_t& outH)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool visible = ImGui::Begin(kViewportWindow, open);
    ImGui::PopStyleVar();
    if (visible) {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        // 렌더 타깃은 프레임버퍼 픽셀 기준 (고DPI 화면에서 흐려지지 않게)
        const ImVec2 fb = ImGui::GetWindowViewport()->FramebufferScale;
        const float sx = fb.x > 0.0f ? fb.x : 1.0f;
        const float sy = fb.y > 0.0f ? fb.y : 1.0f;
        outW = static_cast<uint32_t>(std::lround(avail.x * sx));
        outH = static_cast<uint32_t>(std::lround(avail.y * sy));

        if (viewport.Texture() && avail.x > 0 && avail.y > 0) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(viewport.Texture())), avail);
            client.Tick(mode, ImGui::IsItemHovered(), ImGui::GetIO().DeltaTime);

            // 좌상단 오버레이 (UE 뷰포트 툴바 자리)
            ImGui::SetCursorScreenPos(ImVec2(origin.x + 8, origin.y + 6));
            ImGui::TextDisabled("원근 | 라이팅 | %s | %ux%u", backendName, viewport.Width(), viewport.Height());
            ImGui::SetCursorScreenPos(ImVec2(origin.x + 8, origin.y + avail.y - ImGui::GetTextLineHeightWithSpacing() - 4));
            if (mode == EditorMode::Edit)
                ImGui::TextDisabled("우클릭+WASD 이동 · Q/E 하강/상승 · 휠 속도 · Shift 가속 | 속도 %.1f m/s%s",
                                    static_cast<double>(client.Speed()), client.IsNavigating() ? " | 조작 중" : "");
        }
    } else {
        client.StopNavigation(); // 패널이 가려지면 커서 잠금 해제
    }
    ImGui::End();
}

void DrawOutlinerPanel(bool* open)
{
    if (ImGui::Begin(kOutlinerWindow, open)) {
        static char filter[128] = "";
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##OutlinerSearch", "검색...", filter, sizeof(filter));
        if (ImGui::BeginTable("##OutlinerTable", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupColumn("항목 라벨", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("타입", ImGuiTableColumnFlags_WidthFixed, 90.0f);
            ImGui::TableHeadersRow();
            ImGui::EndTable();
        }
        ImGui::TextDisabled("액터 없음");
    }
    ImGui::End();
}

void DrawDetailsPanel(bool* open)
{
    if (ImGui::Begin(kDetailsWindow, open)) {
        static char filter[128] = "";
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##DetailsSearch", "디테일 검색", filter, sizeof(filter));
        ImGui::Separator();
        ImGui::TextDisabled("오브젝트를 선택하면 디테일이 표시됩니다.");
    }
    ImGui::End();
}

} // namespace ce::editor
