// 실행 취소 기록 (UE Undo History 창 대응): 지금까지의 편집을 이름과 함께 시간 순으로 보여 주고,
// 항목을 클릭하면 그 지점까지 한꺼번에 실행 취소·다시 실행한다.
#include <cinttypes>
#include <iterator>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

#include "EditorContext.h"
#include "Panels.h"
#include "ce/Asset.h"

namespace ce::editor {

namespace {
// 방금 그린 항목의 화면 사각형을 이름으로 남긴다 (MCP 마우스 자동 조작용)
void StoreRect(EditorContext& ctx, const std::string& name)
{
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ctx.uiRects[name] = { mn.x, mn.y, mx.x - mn.x, mx.y - mn.y };
}

void FormatBytes(char* out, size_t n, size_t bytes)
{
    if (bytes >= (size_t(1) << 20)) SDL_snprintf(out, n, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else SDL_snprintf(out, n, "%.1f KB", static_cast<double>(bytes) / 1024.0);
}
} // namespace

void DrawUndoHistoryPanel(bool* open, EditorContext& ctx)
{
    // 화면 사각형은 이번 프레임에 보이는 것만 남긴다 (탭이 가려지거나 항목 수가 줄면 옛 좌표가 남지 않게)
    for (auto it = ctx.uiRects.begin(); it != ctx.uiRects.end();)
        it = it->first.rfind("undo_", 0) == 0 ? ctx.uiRects.erase(it) : std::next(it);
    // 처음 한 번: Details 와 같은 자리에 탭으로 넣고 앞 탭은 Details 로 둔다.
    // (창 설정은 ini 를 저장할 때 생기므로 "설정이 없으면" 으로 판단하면 몇 초 동안 매 프레임 포커스를 빼앗는다 → 정적 플래그로 한 번만)
    static bool s_placed = false;
    const bool place = !s_placed && !ImGui::FindWindowSettingsByID(ImHashStr(kUndoHistoryWindow));
    s_placed = true;
    if (place)
        if (ImGuiWindow* d = ImGui::FindWindowByName(kDetailsWindow); d && d->DockId) ImGui::SetNextWindowDockID(d->DockId, ImGuiCond_FirstUseEver);
    const bool visible = ImGui::Begin(kUndoHistoryWindow, open, place ? ImGuiWindowFlags_NoFocusOnAppearing : 0);
    if (place) ImGui::SetWindowFocus(kDetailsWindow);
    if (!visible) {
        ImGui::End();
        return;
    }
    const bool pie = ctx.IsPlayingInEditor();
    const auto items = ctx.History();
    const int applied = ctx.AppliedCount();

    ImGui::BeginDisabled(pie || !ctx.CanUndo());
    if (ImGui::Button("실행 취소")) ctx.Undo();
    StoreRect(ctx, "undo_button");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(pie || !ctx.CanRedo());
    if (ImGui::Button("다시 실행")) ctx.Redo();
    StoreRect(ctx, "redo_button");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(pie || items.empty());
    if (ImGui::Button("기록 지우기")) ctx.ClearHistory();
    ImGui::EndDisabled();
    char mem[32];
    FormatBytes(mem, sizeof(mem), ctx.HistoryBytes());
    ImGui::TextDisabled("%d개 적용 · %d개 다시 실행 가능 · 메모리 %s", applied, static_cast<int>(items.size()) - applied, mem);
    if (pie) ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.5f, 1), "플레이 중에는 실행 취소할 수 없습니다");
    ImGui::Separator();

    ImGui::BeginChild("##hist", ImVec2(0, 0));
    // 맨 위 = 처음 상태 (모든 편집을 되돌린 지점)
    const uint64_t now = SDL_GetTicks();
    auto row = [&](int count, const char* label, const char* detail, bool redoable) {
        ImGui::PushID(count);
        const bool current = count == applied;
        if (redoable) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (ImGui::Selectable(label, current, pie ? ImGuiSelectableFlags_Disabled : 0) && !current) ctx.JumpTo(count);
        if (ImGui::IsItemVisible()) StoreRect(ctx, "undo_row_" + std::to_string(count)); // 스크롤로 가려진 항목은 누를 수 없으니 빼고
        if (redoable) ImGui::PopStyleColor();
        if (detail && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", detail);
        if (current && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
        ImGui::PopID();
    };
    row(0, "(처음 상태)###row", "모든 편집을 되돌린 지점", false);
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const auto& h = items[static_cast<size_t>(i)];
        const bool redoable = i >= applied;
        char label[320];
        const uint64_t ago = h.timeMs && now > h.timeMs ? (now - h.timeMs) / 1000 : 0;
        SDL_snprintf(label, sizeof(label), "%s %s%s###row", h.asset.empty() ? "[씬]" : "[애셋]", h.label.c_str(), i + 1 == applied ? "   ◀ 현재" : ""); // ### : "현재" 표시가 옮겨 가도 ID 는 그대로
        char detail[256], size[32];
        FormatBytes(size, sizeof(size), h.bytes);
        if (ago < 60) SDL_snprintf(detail, sizeof(detail), "%" PRIu64 "초 전 · %s%s", ago, size, redoable ? " · 클릭하면 여기까지 다시 실행" : " · 클릭하면 여기까지 되돌림");
        else SDL_snprintf(detail, sizeof(detail), "%" PRIu64 "분 전 · %s%s", ago / 60, size, redoable ? " · 클릭하면 여기까지 다시 실행" : " · 클릭하면 여기까지 되돌림");
        row(i + 1, label, detail, redoable);
    }
    // 새 항목이 생기면 맨 아래로
    static size_t s_lastCount = 0;
    if (items.size() != s_lastCount) {
        if (items.size() > s_lastCount) ImGui::SetScrollHereY(1.0f);
        s_lastCount = items.size();
    }
    ImGui::EndChild();
    ImGui::End();
}

} // namespace ce::editor
