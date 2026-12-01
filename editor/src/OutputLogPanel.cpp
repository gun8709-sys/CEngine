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

    // 카테고리: 보이기 필터 + 카테고리별 출력 수준 (UE 의 Categories 메뉴 대응)
    constexpr int kCats = static_cast<int>(LogCat::Count);
    static bool showCat[kCats] = {};
    static bool catInit = false;
    if (!catInit) {
        for (bool& b : showCat) b = true;
        catInit = true;
    }
    int hidden = 0;
    for (bool b : showCat) hidden += b ? 0 : 1;
    char catLabel[48];
    SDL_snprintf(catLabel, sizeof(catLabel), hidden ? "카테고리 (%d개 숨김)###cats" : "카테고리###cats", hidden);
    if (ImGui::Button(catLabel)) ImGui::OpenPopup("##logcats");
    if (ImGui::BeginPopup("##logcats")) {
        if (ImGui::SmallButton("모두 보기")) for (bool& b : showCat) b = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("모두 숨기기")) for (bool& b : showCat) b = false;
        ImGui::Separator();
        static const char* kLevels[] = { "verbose", "debug", "info", "warn", "error" };
        static const SDL_LogPriority kLevelValues[] = { SDL_LOG_PRIORITY_VERBOSE, SDL_LOG_PRIORITY_DEBUG, SDL_LOG_PRIORITY_INFO,
                                                        SDL_LOG_PRIORITY_WARN, SDL_LOG_PRIORITY_ERROR };
        if (ImGui::BeginTable("##cattable", 2, ImGuiTableFlags_SizingFixedFit)) {
            for (int i = 0; i < kCats; ++i) {
                const LogCat c = static_cast<LogCat>(i);
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Checkbox(LogCatName(c), &showCat[i]);
                ImGui::TableNextColumn();
                int cur = 2;
                const SDL_LogPriority p = GetLogLevel(c);
                for (int k = 0; k < 5; ++k)
                    if (kLevelValues[k] == p) cur = k;
                ImGui::SetNextItemWidth(90);
                if (ImGui::Combo("##lvl", &cur, kLevels, 5)) SetLogLevel(c, kLevelValues[cur]);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##logfilter", "로그 검색...", filter, sizeof(filter));

    ImGui::BeginChild("##logscroll", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    EditorLog::Read([&](std::vector<EditorLog::Entry>& entries) {
        for (const EditorLog::Entry& e : entries) {
            const bool err = e.priority >= SDL_LOG_PRIORITY_ERROR;
            const bool warn = e.priority == SDL_LOG_PRIORITY_WARN;
            if ((err && !showError) || (warn && !showWarn) || (!err && !warn && !showInfo)) continue;
            const int ci = static_cast<int>(e.cat);
            if (ci >= 0 && ci < kCats && !showCat[ci]) continue;
            if (filter[0] && !SDL_strcasestr(e.text.c_str(), filter) && !SDL_strcasestr(LogCatName(e.cat), filter)) continue;
            const ImVec4 col = err ? ImVec4(1.0f, 0.45f, 0.4f, 1) : warn ? ImVec4(1.0f, 0.8f, 0.35f, 1) : ImVec4(0.8f, 0.8f, 0.8f, 1);
            ImGui::TextDisabled("[%8.3f]", e.time);
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.55f, 0.75f, 1.0f, 1), "%-8s", LogCatName(e.cat));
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
