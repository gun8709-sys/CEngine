#include "Panels.h"
#include "EditorLog.h"

#include "imgui.h"

namespace ce::editor {

void DrawOutputLogPanel(bool* open)
{
    if (!ImGui::Begin(kOutputLogWindow, open)) {
        ImGui::End();
        return;
    }
    static char filter[128] = "";
    static bool showInfo = true, showWarn = true, showError = true, autoScroll = true;
    static uint64_t lastVersion = 0;

    if (ImGui::Button("지우기")) EditorLog::Clear();
    ImGui::SameLine();
    ImGui::Checkbox("정보", &showInfo);
    ImGui::SameLine();
    ImGui::Checkbox("경고", &showWarn);
    ImGui::SameLine();
    ImGui::Checkbox("오류", &showError);
    ImGui::SameLine();
    ImGui::Checkbox("자동 스크롤", &autoScroll);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##logfilter", "로그 검색...", filter, sizeof(filter));

    ImGui::BeginChild("##logscroll", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    EditorLog::Read([&](std::vector<EditorLog::Entry>& entries) {
        for (const EditorLog::Entry& e : entries) {
            const bool err = e.priority >= SDL_LOG_PRIORITY_ERROR;
            const bool warn = e.priority == SDL_LOG_PRIORITY_WARN;
            if ((err && !showError) || (warn && !showWarn) || (!err && !warn && !showInfo)) continue;
            if (filter[0] && !SDL_strcasestr(e.text.c_str(), filter)) continue;
            const ImVec4 col = err ? ImVec4(1.0f, 0.45f, 0.4f, 1) : warn ? ImVec4(1.0f, 0.8f, 0.35f, 1) : ImVec4(0.8f, 0.8f, 0.8f, 1);
            ImGui::TextDisabled("[%8.3f]", e.time);
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, col);
            ImGui::TextUnformatted(e.text.c_str());
            ImGui::PopStyleColor();
        }
    });
    const uint64_t v = EditorLog::Version();
    if (autoScroll && v != lastVersion) ImGui::SetScrollHereY(1.0f);
    lastVersion = v;
    ImGui::EndChild();
    ImGui::End();
}

} // namespace ce::editor
