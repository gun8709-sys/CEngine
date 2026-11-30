#include "EditorStyle.h"
#include "imgui.h"
#include <SDL3/SDL.h>

namespace ce::editor {

namespace {
constexpr ImVec4 Rgb(int r, int g, int b, float a = 1.0f)
{
    return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a);
}
} // namespace

void ApplyEditorStyle(float dpiScale)
{
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s); // 기본값에서 출발해 필요한 것만 덮어쓴다

    // --- 간격·모서리 (UE 5 에디터처럼 각지고 촘촘하게) ---
    s.WindowPadding     = ImVec2(8, 8);
    s.FramePadding      = ImVec2(6, 4);
    s.ItemSpacing       = ImVec2(6, 4);
    s.ItemInnerSpacing  = ImVec2(4, 4);
    s.IndentSpacing     = 14.0f;
    s.ScrollbarSize     = 12.0f;
    s.GrabMinSize       = 8.0f;
    s.WindowBorderSize  = 1.0f;
    s.FrameBorderSize   = 0.0f;
    s.TabBorderSize     = 0.0f;
    s.WindowRounding    = 0.0f;   // 멀티 뷰포트(분리 창)에서 OS 창과 모양을 맞추려면 0
    s.ChildRounding     = 2.0f;
    s.FrameRounding     = 2.0f;
    s.PopupRounding     = 2.0f;
    s.ScrollbarRounding = 2.0f;
    s.GrabRounding      = 2.0f;
    s.TabRounding       = 2.0f;

    // --- 색 (UE 5 다크 테마 근사: 무채색 회색 + 파란 강조) ---
    const ImVec4 bg0    = Rgb(21, 21, 21);   // 가장 어두운 바탕(타이틀, 메뉴)
    const ImVec4 bg1    = Rgb(36, 36, 36);   // 패널 바탕
    const ImVec4 bg2    = Rgb(47, 47, 47);   // 입력 칸
    const ImVec4 bg3    = Rgb(60, 60, 60);   // 호버
    const ImVec4 accent = Rgb(0, 112, 224);  // 선택·활성 강조
    const ImVec4 text   = Rgb(192, 192, 192);

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text]                 = text;
    c[ImGuiCol_TextDisabled]         = Rgb(110, 110, 110);
    c[ImGuiCol_WindowBg]             = bg1;
    c[ImGuiCol_ChildBg]              = Rgb(0, 0, 0, 0);
    c[ImGuiCol_PopupBg]              = Rgb(26, 26, 26);
    c[ImGuiCol_Border]               = Rgb(10, 10, 10);
    c[ImGuiCol_FrameBg]              = bg2;
    c[ImGuiCol_FrameBgHovered]       = bg3;
    c[ImGuiCol_FrameBgActive]        = Rgb(70, 70, 70);
    c[ImGuiCol_TitleBg]              = bg0;
    c[ImGuiCol_TitleBgActive]        = bg0;
    c[ImGuiCol_TitleBgCollapsed]     = bg0;
    c[ImGuiCol_MenuBarBg]            = bg0;
    c[ImGuiCol_ScrollbarBg]          = bg1;
    c[ImGuiCol_ScrollbarGrab]        = bg3;
    c[ImGuiCol_CheckMark]            = accent;
    c[ImGuiCol_SliderGrab]           = accent;
    c[ImGuiCol_SliderGrabActive]     = Rgb(40, 140, 240);
    c[ImGuiCol_Button]               = bg2;
    c[ImGuiCol_ButtonHovered]        = bg3;
    c[ImGuiCol_ButtonActive]         = accent;
    c[ImGuiCol_Header]               = Rgb(0, 112, 224, 0.55f); // 트리·리스트 선택 행
    c[ImGuiCol_HeaderHovered]        = Rgb(0, 112, 224, 0.35f);
    c[ImGuiCol_HeaderActive]         = accent;
    c[ImGuiCol_Separator]            = Rgb(15, 15, 15);
    c[ImGuiCol_Tab]                  = bg0;
    c[ImGuiCol_TabHovered]           = bg3;
    c[ImGuiCol_TabSelected]          = bg1;
    c[ImGuiCol_TabSelectedOverline]  = accent;
    c[ImGuiCol_TabDimmed]            = bg0;
    c[ImGuiCol_TabDimmedSelected]    = bg1;
    c[ImGuiCol_DockingPreview]       = Rgb(0, 112, 224, 0.6f);
    c[ImGuiCol_DockingEmptyBg]       = bg0;
    c[ImGuiCol_NavCursor]            = accent;

    s.ScaleAllSizes(dpiScale);
    s.FontScaleDpi = dpiScale;
}

void LoadEditorFonts()
{
    ImGuiIO& io = ImGui::GetIO();
#ifdef _WIN32
    // 1.92+ 동적 폰트: 글리프를 필요할 때 굽기 때문에 한글 범위를 따로 지정하지 않아도 된다
    if (SDL_GetPathInfo("C:/Windows/Fonts/malgun.ttf", nullptr)) {
        ImFontConfig cfg;
        cfg.OversampleH = 1;
        if (io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/malgun.ttf", 15.0f, &cfg))
            return;
    }
#endif
    io.Fonts->AddFontDefault();
}

} // namespace ce::editor
