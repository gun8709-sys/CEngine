#include "Panels.h"
#include "EditorContext.h"
#include "EditorLog.h"

#include "ce/Console.h"

#include "imgui.h"
#include "imgui_internal.h" // GetInputTextState · SetKeyOwner

#include <algorithm>

namespace ce::editor {

// ─── 콘솔 입력 (docs/CONSOLE.md) ───────────────────────────────────────────
namespace {
struct ConsoleUi
{
    char        buf[1024] = "";
    int         sel = -1;     // 고른 후보 (-1 = 없음)
    int         histPos = -1; // 기록 탐색 위치 (-1 = 새 입력)
    bool        focus = false;
    bool        active = false;
    bool        scrollToEnd = false;
    bool        reload = false; // 밖에서 buf 를 바꿈 (활성 InputText 에 반영)
    Console::Guide guide;
};
ConsoleUi& Ui()
{
    static ConsoleUi s;
    return s;
}

void SetText(ImGuiInputTextCallbackData* d, const std::string& s)
{
    d->DeleteChars(0, d->BufTextLen);
    d->InsertChars(0, s.c_str());
}

int ConsoleCallback(ImGuiInputTextCallbackData* d)
{
    ConsoleUi& ui = Ui();
    switch (d->EventFlag) {
    case ImGuiInputTextFlags_CallbackCharFilter:
        return d->EventChar == '`' ? 1 : 0; // 콘솔 열기 키는 입력하지 않는다
    case ImGuiInputTextFlags_CallbackCompletion: {
        // Tab: 고른 후보(없으면 첫 후보)로 현재 단어 완성
        const std::string text(d->Buf, static_cast<size_t>(d->BufTextLen));
        const Console::Guide g = Console::BuildGuide(text);
        if (!g.items.empty()) {
            const size_t i = ui.sel >= 0 && ui.sel < static_cast<int>(g.items.size()) ? static_cast<size_t>(ui.sel) : 0;
            SetText(d, Console::Apply(text, g, i));
        }
        ui.sel = -1;
        break;
    }
    case ImGuiInputTextFlags_CallbackHistory: {
        const bool up = d->EventKey == ImGuiKey_UpArrow;
        // 입력 중이고 후보가 있으면 후보 이동, 비어 있거나 기록 탐색 중이면 기록
        if (d->BufTextLen > 0 && ui.histPos < 0 && !ui.guide.items.empty()) {
            const int n = static_cast<int>(ui.guide.items.size());
            ui.sel = ui.sel < 0 ? (up ? n - 1 : 0) : (ui.sel + (up ? -1 : 1) + n) % n;
            break;
        }
        const auto& h = Console::History();
        if (h.empty()) break;
        if (up) ui.histPos = ui.histPos < 0 ? static_cast<int>(h.size()) - 1 : std::max(0, ui.histPos - 1);
        else if (ui.histPos >= 0) ui.histPos = ui.histPos + 1 >= static_cast<int>(h.size()) ? -1 : ui.histPos + 1;
        SetText(d, ui.histPos >= 0 ? h[static_cast<size_t>(ui.histPos)] : std::string());
        ui.sel = -1;
        break;
    }
    case ImGuiInputTextFlags_CallbackEdit:
        ui.sel = -1;
        ui.histPos = -1;
        break;
    default: break;
    }
    return 0;
}

// 입력 칸 위에 붙는 가이드: 사용법(지금 인자 강조) · 설명 · 오류 · 후보 목록
void DrawGuide(const ImVec2& anchor, float width)
{
    ConsoleUi& ui = Ui();
    const Console::Guide& g = ui.guide;
    if (g.items.empty() && g.usage.empty() && g.error.empty()) return;
    ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(width, 420.0f), 0), ImVec2(std::max(width, 420.0f), 460.0f));
    ImGui::SetNextWindowBgAlpha(0.96f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (!ImGui::Begin("##ConsoleGuide", nullptr, flags)) {
        ImGui::End();
        return;
    }
    if (!g.usage.empty()) {
        for (size_t i = 0; i < g.usage.size(); ++i) {
            const Console::UsagePart& p = g.usage[i];
            if (i) ImGui::SameLine(0, 6);
            const ImVec4 col = i == 0 ? ImVec4(0.55f, 0.8f, 1.0f, 1) : p.active ? ImVec4(1.0f, 0.85f, 0.3f, 1)
                               : p.optional ? ImVec4(0.6f, 0.6f, 0.6f, 1) : ImVec4(0.9f, 0.9f, 0.9f, 1);
            ImGui::TextColored(col, "%s", p.text.c_str());
        }
        if (!g.help.empty()) ImGui::TextDisabled("%s", g.help.c_str());
        if (!g.argHelp.empty()) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1), "▸ %s", g.argHelp.c_str());
    }
    if (!g.error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", g.error.c_str());
    if (!g.items.empty()) {
        if (!g.usage.empty() || !g.error.empty()) ImGui::Separator();
        constexpr int kShow = 12;
        const int n = static_cast<int>(g.items.size());
        const int first = ui.sel >= kShow ? ui.sel - kShow + 1 : 0;
        if (ImGui::BeginTable("##cands", 2, ImGuiTableFlags_SizingFixedFit)) {
            for (int i = first; i < std::min(n, first + kShow); ++i) {
                ImGui::TableNextRow();
                if (i == ui.sel) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(40, 90, 160, 220));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(g.items[static_cast<size_t>(i)].label.c_str());
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", g.items[static_cast<size_t>(i)].detail.c_str());
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled("%d개%s · Tab 완성 · ↑↓ 고르기 · Enter 실행", n, n > kShow ? " (일부)" : "");
    }
    ImGui::End();
}

void DrawConsoleInput(EditorContext& ctx)
{
    ConsoleUi& ui = Ui();
    ImGui::SetNextItemWidth(-1);
    if (ui.focus) {
        ImGui::SetKeyboardFocusHere();
        ui.focus = false;
    }
    const ImGuiID inputId = ImGui::GetID("##console");
    // 입력 중(활성)에 밖에서 내용을 바꿨으면 ImGui 내부 편집 버퍼도 다시 읽게 한다 (아니면 다음 프레임에 덮어쓴다)
    if (ui.reload) {
        if (ImGuiInputTextState* st = ImGui::GetInputTextState(inputId)) st->ReloadUserBufAndMoveToEnd();
        ui.reload = false;
    }
    // 후보를 고른 상태의 Esc 는 고르기만 취소: InputText 의 "편집 취소(되돌리고 포커스 해제)" 로 가지 않게 키를 가져간다
    if (ui.active && ui.sel >= 0 && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ui.sel = -1;
        ImGui::SetKeyOwner(ImGuiKey_Escape, ImGui::GetID("##consoleEsc"), ImGuiInputFlags_LockThisFrame);
    }
    const ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion |
                                      ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackEdit | ImGuiInputTextFlags_CallbackCharFilter;
    const bool enter = ImGui::InputTextWithHint("##console", "명령 입력  ( ` 키로 열기 · Tab 자동 완성 · ↑↓ 후보/기록 · help )", ui.buf,
                                                sizeof(ui.buf), flags, &ConsoleCallback);
    ui.active = ImGui::IsItemActive();
    ctx.uiRects["console_input"] = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y };
    const ImVec2 anchor(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y - 2.0f);
    const float width = ImGui::GetItemRectSize().x;
    if (enter) {
        const std::string text = ui.buf;
        const Console::Guide g = Console::BuildGuide(text);
        if (ui.sel >= 0 && ui.sel < static_cast<int>(g.items.size())) {
            // 후보를 고른 채 Enter → 완성만 (실행은 다음 Enter)
            const std::string applied = Console::Apply(text, g, static_cast<size_t>(ui.sel));
            SDL_strlcpy(ui.buf, applied.c_str(), sizeof(ui.buf));
        } else {
            Console::Execute(text);
            ui.buf[0] = '\0';
            ui.scrollToEnd = true;
        }
        ui.sel = -1;
        ui.histPos = -1;
        ui.focus = true; // Enter 뒤에도 계속 입력
    }
    ui.guide = (ui.active || ui.focus) && ui.buf[0] ? Console::BuildGuide(ui.buf) : Console::Guide{};
    if (ui.active && ui.buf[0]) DrawGuide(anchor, width);
}
} // namespace

void RequestConsoleFocus() { Ui().focus = true; }
bool IsConsoleInputActive() { return Ui().active; }
// MCP 시험·시연용: 입력 칸 내용을 바꾸고 포커스 (가이드가 그 내용으로 뜬다). select = 고를 후보 (-1 없음)
void SetConsoleInput(const std::string& text, int select)
{
    SDL_strlcpy(Ui().buf, text.c_str(), sizeof(Ui().buf));
    Ui().sel = select;
    Ui().histPos = -1;
    Ui().focus = true;
    Ui().reload = true;
}

void DrawOutputLogPanel(EditorContext& ctx, bool* open)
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

    const float footer = ImGui::GetFrameHeightWithSpacing(); // 아래 한 줄은 콘솔 입력
    ImGui::BeginChild("##logscroll", ImVec2(0, -footer), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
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
    if ((autoScroll && v != lastVersion) || Ui().scrollToEnd) ImGui::SetScrollHereY(1.0f);
    Ui().scrollToEnd = false;
    lastVersion = v;
    ImGui::EndChild();
    DrawConsoleInput(ctx);
    ImGui::End();
}

} // namespace ce::editor
