// 타일 팔레트 (Unity Tile Palette 대응): 선택한 타일맵의 타일셋에서 칠할 타일을 고르고 도구(브러시·지우개·사각형)를 정한다.
// 실제 칠하기는 Viewport 패널이 마우스 아래 칸에 적용한다 (TilePaintInViewport).
#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <imgui.h>
#include <imgui_internal.h> // 처음 열 때 Content Browser 옆에 도킹

#include "EditorContext.h"
#include "Panels.h"
#include "ce/Asset.h"
#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/Tilemap2D.h"

namespace ce::editor {

namespace {
// 에디터 미리보기 텍스처 (sRGB 디코딩 없이 값 그대로 = 화면에 원본 색). 애셋 revision 이 바뀌면 다시 만든다
struct PreviewTex
{
    SDL_GPUTexture* tex = nullptr;
    uint64_t        revision = 0;
    uint32_t        w = 0, h = 0;
};
std::unordered_map<std::string, PreviewTex> g_previews;

const PreviewTex* GetPreview(GpuContext& gpu, const AssetRef& ref)
{
    auto asset = AssetManager::Get<TextureAsset>(ref);
    if (!asset || !asset->width || !asset->height || asset->pixels.size() < static_cast<size_t>(asset->width) * asset->height * 4) return nullptr;
    PreviewTex& p = g_previews[ref.guid];
    if (p.tex && p.revision == asset->revision && p.w == asset->width && p.h == asset->height) return &p;
    if (p.tex) SDL_ReleaseGPUTexture(gpu.Device(), p.tex);
    p.tex = gpu.CreateTextureWithData(asset->width, asset->height, asset->pixels.data(), false);
    p.revision = asset->revision;
    p.w = asset->width;
    p.h = asset->height;
    return p.tex ? &p : nullptr;
}

} // namespace

SDL_GPUTexture* EditorPreviewTexture(GpuContext& gpu, const AssetRef& ref, uint32_t* w, uint32_t* h)
{
    const PreviewTex* p = GetPreview(gpu, ref);
    if (!p) return nullptr;
    if (w) *w = p->w;
    if (h) *h = p->h;
    return p->tex;
}

namespace {
bool ToolButton(const char* label, bool active, const char* tooltip)
{
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::Button(label);
    if (active) ImGui::PopStyleColor();
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    return clicked;
}
} // namespace

void ShutdownTilePalette(GpuContext& gpu)
{
    for (auto& [guid, p] : g_previews)
        if (p.tex) SDL_ReleaseGPUTexture(gpu.Device(), p.tex);
    g_previews.clear();
}

void DrawTilePalettePanel(bool* open, EditorContext& ctx, GpuContext& gpu)
{
    // 타일맵을 새로 고르면 팔레트를 앞으로
    static uint64_t s_lastSel = 0;
    GameObject* sel = ctx.Selected();
    Tilemap* tm = sel ? sel->GetComponent<Tilemap>() : nullptr;
    if (tm && sel->Id() != s_lastSel) ImGui::SetNextWindowFocus();
    s_lastSel = tm ? sel->Id() : 0;
    if (!tm && ctx.tileTool != TileTool::None) ctx.tileTool = TileTool::None; // 타일맵이 아니면 칠하기 끔

    if (!ImGui::FindWindowSettingsByID(ImHashStr(kTilePaletteWindow)))
        if (ImGuiWindow* cb = ImGui::FindWindowByName(kContentBrowserWindow); cb && cb->DockId) ImGui::SetNextWindowDockID(cb->DockId, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kTilePaletteWindow, open)) {
        ImGui::End();
        return;
    }
    if (!tm) {
        ImGui::TextDisabled("타일맵 오브젝트를 선택하세요");
        ImGui::TextDisabled("게임 오브젝트 → 2D → 타일맵 으로 만들 수 있습니다");
        ImGui::End();
        return;
    }
    if (ctx.IsPlayingInEditor()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1), "플레이 중 — 칠한 칸은 정지하면 사라집니다");

    // 도구
    if (ToolButton("선택", ctx.tileTool == TileTool::None, "칠하기 끔 (기즈모로 오브젝트 이동)")) ctx.tileTool = TileTool::None;
    ImGui::SameLine();
    if (ToolButton("브러시", ctx.tileTool == TileTool::Brush, "왼쪽 끌기로 칠하기 · Shift 지우기 · Ctrl+클릭 스포이트")) ctx.tileTool = TileTool::Brush;
    ImGui::SameLine();
    if (ToolButton("지우개", ctx.tileTool == TileTool::Erase, "왼쪽 끌기로 지우기")) ctx.tileTool = TileTool::Erase;
    ImGui::SameLine();
    if (ToolButton("사각형", ctx.tileTool == TileTool::Rect, "끌어서 사각형 채우기 · Shift 사각형 지우기")) ctx.tileTool = TileTool::Rect;
    ImGui::SameLine();
    ImGui::TextDisabled("| 칸 %d개", tm->TileCount());

    int cols = 1, rows = 1;
    tm->TilesetGrid(cols, rows);
    const int count = cols * rows;
    ctx.tileBrush = std::clamp(ctx.tileBrush, 0, std::max(count - 1, 0));
    ImGui::Text("선택한 타일: %d", ctx.tileBrush);
    ImGui::SameLine();
    static float s_zoom = 3.0f;
    ImGui::SetNextItemWidth(120);
    ImGui::SliderFloat("##zoom", &s_zoom, 1.0f, 8.0f, "확대 %.0fx");

    const PreviewTex* pv = GetPreview(gpu, tm->tileset);
    if (!pv) {
        ImGui::TextDisabled("타일셋 텍스처가 없습니다 — Details 의 '타일셋 텍스처' 에 지정하세요");
        ImGui::End();
        return;
    }
    // 타일셋 격자 (클릭으로 고르기)
    const float tw = static_cast<float>(tm->tileWidth) * s_zoom, th = static_cast<float>(tm->tileHeight) * s_zoom;
    ImGui::BeginChild("##tileset", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 size(static_cast<float>(cols) * tw, static_cast<float>(rows) * th);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // 체커 배경 (투명 부분 구분)
    for (int y = 0; y < rows * 2; ++y)
        for (int x = 0; x < cols * 2; ++x)
            dl->AddRectFilled(ImVec2(o.x + x * tw * 0.5f, o.y + y * th * 0.5f), ImVec2(o.x + (x + 1) * tw * 0.5f, o.y + (y + 1) * th * 0.5f),
                              ((x + y) & 1) ? IM_COL32(70, 70, 70, 255) : IM_COL32(50, 50, 50, 255));
    // 픽셀 아트가 번지지 않게 최근접 샘플러로 그린다
    const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    if (pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    const float u1 = static_cast<float>(cols * tm->tileWidth) / static_cast<float>(pv->w);
    const float v1 = static_cast<float>(rows * tm->tileHeight) / static_cast<float>(pv->h);
    dl->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(pv->tex)), o, ImVec2(o.x + size.x, o.y + size.y), ImVec2(0, 0), ImVec2(u1, v1));
    if (pio.DrawCallback_ResetRenderState) dl->AddCallback(pio.DrawCallback_ResetRenderState, nullptr);
    for (int x = 0; x <= cols; ++x) dl->AddLine(ImVec2(o.x + x * tw, o.y), ImVec2(o.x + x * tw, o.y + size.y), IM_COL32(0, 0, 0, 90));
    for (int y = 0; y <= rows; ++y) dl->AddLine(ImVec2(o.x, o.y + y * th), ImVec2(o.x + size.x, o.y + y * th), IM_COL32(0, 0, 0, 90));
    ImGui::InvisibleButton("##grid", size);
    if (ImGui::IsItemHovered()) {
        const ImVec2 mp = ImGui::GetMousePos();
        const int cx = std::clamp(static_cast<int>((mp.x - o.x) / tw), 0, cols - 1), cy = std::clamp(static_cast<int>((mp.y - o.y) / th), 0, rows - 1);
        dl->AddRect(ImVec2(o.x + cx * tw, o.y + cy * th), ImVec2(o.x + (cx + 1) * tw, o.y + (cy + 1) * th), IM_COL32(255, 255, 255, 160), 0, 0, 1.5f);
        ImGui::SetTooltip("타일 %d", cy * cols + cx);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            ctx.tileBrush = cy * cols + cx;
            if (ctx.tileTool == TileTool::None || ctx.tileTool == TileTool::Erase) ctx.tileTool = TileTool::Brush;
        }
    }
    const int sx = ctx.tileBrush % cols, sy = ctx.tileBrush / cols;
    dl->AddRect(ImVec2(o.x + sx * tw, o.y + sy * th), ImVec2(o.x + (sx + 1) * tw, o.y + (sy + 1) * th), IM_COL32(255, 200, 40, 255), 0, 0, 3.0f);
    ImGui::EndChild();
    ImGui::End();
}

} // namespace ce::editor
