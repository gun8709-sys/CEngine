// 타일 팔레트 (Unity Tile Palette 대응): 선택한 타일맵의 타일셋에서 칠할 타일을 고르고 도구(브러시·지우개·사각형)를 정한다.
// 실제 칠하기는 Viewport 패널이 마우스 아래 칸에 적용한다 (TilePaintInViewport).
#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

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

void RecordRect(EditorContext& ctx, const char* name)
{
    const ImVec2 mn = ImGui::GetItemRectMin(), sz = ImGui::GetItemRectSize();
    ctx.uiRects[name] = { mn.x, mn.y, sz.x, sz.y };
}

int g_editTerrain = -1;      // 규칙 편집 중인 지형 (칠하기 모드와 따로 — 타일을 골라도 편집은 이어진다)
uint64_t g_editOwner = 0;    // 그 지형이 속한 타일맵 오브젝트
bool g_showRules = false;

// 타일 그림 한 칸 (타일셋 미리보기 텍스처에서 잘라 그린다)
void TileThumb(const Tilemap& tm, const PreviewTex* pv, int tile, float size)
{
    if (!pv) {
        ImGui::Dummy(ImVec2(size, size));
        return;
    }
    float u0, v0, u1, v1;
    tm.TileUV(tile, u0, v0, u1, v1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    if (pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    ImGui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(pv->tex)), ImVec2(size, size), ImVec2(u0, v0), ImVec2(u1, v1));
    if (pio.DrawCallback_ResetRenderState) dl->AddCallback(pio.DrawCallback_ResetRenderState, nullptr);
}

// 자동 타일 (규칙 타일) — 지형 고르기·프리셋 추가·규칙 편집
void DrawAutoTileSection(EditorContext& ctx, Tilemap& tm, const PreviewTex* pv, int tileCount)
{
    static std::string s_error; // 마지막 편집이 거부된 까닭 (지형끼리 타일 번호가 겹침 등)
    if (g_editOwner != tm.Owner()->Id()) { // 다른 타일맵을 골랐으면 규칙 편집 상태 초기화 (칠할 지형은 ctx 가 소유자로 가린다)
        g_editOwner = tm.Owner()->Id();
        g_editTerrain = -1;
        s_error.clear();
    }
    const int cur = ctx.TileTerrainFor(tm);
    const int maxTile = std::max(tileCount - 1, 0);
    std::vector<AutoTileTerrain> terrains = tm.Terrains(); // 편집용 사본 (SetTerrains 가 원본을 바꾼다)
    const int n = static_cast<int>(terrains.size());
    if (g_editTerrain >= n) g_editTerrain = n - 1;

    // 사본을 적용한다. 지형끼리 타일 번호가 겹치면 소속이 흔들리므로 거부 (BeginChange 도 하지 않음)
    const auto commit = [&](const char* label) {
        if (const int shared = Tilemap::SharedTerrainTile(terrains); shared >= 0) {
            s_error = "타일 " + std::to_string(shared) + " 이(가) 다른 지형에도 있어 적용하지 않았습니다";
            return;
        }
        s_error.clear();
        ctx.BeginChange(label);
        tm.SetTerrains(terrains);
        tm.RefreshAllTerrain(); // 규칙이 바뀌면 칠해 둔 칸도 바로 맞춘다
        ctx.MarkDirty();
    };
    const auto uniqueName = [&]() {
        for (int k = n + 1;; ++k) {
            std::string name = "지형 " + std::to_string(k);
            if (tm.FindTerrain(name) < 0) return name;
        }
    };

    ImGui::SetNextItemWidth(200);
    const char* preview = cur >= 0 ? terrains[static_cast<size_t>(cur)].name.c_str() : "끔 (타일 직접 칠하기)";
    if (ImGui::BeginCombo("자동 타일##terrain", preview)) {
        if (ImGui::Selectable("끔 (타일 직접 칠하기)", cur < 0)) ctx.SetTileTerrain(nullptr, -1);
        for (int i = 0; i < n; ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(terrains[static_cast<size_t>(i)].name.c_str(), cur == i)) {
                ctx.SetTileTerrain(&tm, i);
                g_editTerrain = i;
                if (ctx.tileTool == TileTool::None || ctx.tileTool == TileTool::Erase) ctx.tileTool = TileTool::Brush;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    RecordRect(ctx, "tile_terrain_combo");
    ImGui::SameLine();
    if (ImGui::Button("+ 지형")) ImGui::OpenPopup("##addTerrain");
    RecordRect(ctx, "tile_add_terrain");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("선택한 타일(%d)부터 차례로 놓인 타일 묶음으로 지형을 만든다", ctx.tileBrush);
    if (ImGui::BeginPopup("##addTerrain")) {
        ImGui::TextDisabled("타일 %d 부터 차례로:", ctx.tileBrush);
        struct Item { const char* label; AutoTilePreset preset; bool empty; };
        static const Item kItems[] = {
            { "4방향 16칸 (번호 = 위1+오른2+아래4+왼8)", AutoTilePreset::Blob4, false },
            { "가로 4칸 (홀로 · 왼끝 · 가운데 · 오른끝)", AutoTilePreset::Row, false },
            { "세로 4칸 (홀로 · 위끝 · 가운데 · 아래끝)", AutoTilePreset::Column, false },
            { "빈 지형 (기본 타일만, 규칙은 직접 추가)", AutoTilePreset::Blob4, true },
        };
        for (const Item& item : kItems) {
            if (!ImGui::MenuItem(item.label)) continue;
            const std::string name = uniqueName();
            int idx = -1;
            // 겹치는지 먼저 본 뒤에 실행 취소 기록을 남긴다 (거부되면 빈 기록이 남지 않게)
            Tilemap scratch;
            scratch.autoTiles = tm.autoTiles;
            if (item.empty) {
                std::vector<AutoTileTerrain> next = terrains;
                AutoTileTerrain e;
                e.name = name;
                e.defaultTile = ctx.tileBrush;
                next.push_back(e);
                if (Tilemap::SharedTerrainTile(next) < 0) {
                    ctx.BeginChange("자동 타일 지형 추가");
                    tm.SetTerrains(next);
                    idx = n;
                }
            } else if (scratch.AddPresetTerrain(name, item.preset, ctx.tileBrush) >= 0) {
                ctx.BeginChange("자동 타일 지형 추가");
                idx = tm.AddPresetTerrain(name, item.preset, ctx.tileBrush);
            }
            if (idx < 0) {
                s_error = "타일 " + std::to_string(ctx.tileBrush) + " 부터의 묶음이 다른 지형의 타일과 겹칩니다 — 다른 첫 타일을 고르세요";
                continue;
            }
            // 새 지형 추가만으로는 칠해 둔 칸을 바꾸지 않는다 (손으로 놓은 타일 보존 — 필요하면 '다시 맞추기')
            s_error.clear();
            ctx.MarkDirty();
            ctx.SetTileTerrain(&tm, idx);
            g_editTerrain = idx;
            g_showRules = true;
            if (ctx.tileTool == TileTool::None || ctx.tileTool == TileTool::Erase) ctx.tileTool = TileTool::Brush;
            terrains = tm.Terrains();
        }
        ImGui::EndPopup();
    }
    if (!s_error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", s_error.c_str());
    if (terrains.empty()) return;
    if (g_editTerrain < 0) g_editTerrain = std::max(cur, 0);
    ImGui::SameLine();
    if (ImGui::Button(g_showRules ? "규칙 닫기" : "규칙 편집")) g_showRules = !g_showRules;
    RecordRect(ctx, "tile_rules_toggle");
    ImGui::SameLine();
    if (ImGui::Button("다시 맞추기")) {
        ctx.BeginChange("자동 타일 다시 맞추기");
        if (tm.RefreshAllTerrain() > 0) ctx.MarkDirty();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("칠해 둔 지형 칸을 모두 지금 규칙대로 다시 고른다");
    if (!g_showRules || g_editTerrain >= static_cast<int>(terrains.size())) return;

    AutoTileTerrain& t = terrains[static_cast<size_t>(g_editTerrain)];
    ImGui::PushID("rules");
    ImGui::SeparatorText("규칙 편집");
    // 편집할 지형 고르기 (칠하기 모드와 별개)
    ImGui::SetNextItemWidth(140);
    if (ImGui::BeginCombo("##editTerrain", t.name.c_str())) {
        for (int i = 0; i < static_cast<int>(terrains.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(terrains[static_cast<size_t>(i)].name.c_str(), g_editTerrain == i)) g_editTerrain = i;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    char nameBuf[64];
    SDL_strlcpy(nameBuf, t.name.c_str(), sizeof(nameBuf));
    ImGui::SetNextItemWidth(120);
    ImGui::InputText("이름", nameBuf, sizeof(nameBuf));
    if (ImGui::IsItemDeactivatedAfterEdit() && t.name != nameBuf) {
        const bool painting = cur == g_editTerrain;
        t.name = nameBuf;
        commit("자동 타일 이름");
        if (painting) ctx.SetTileTerrain(&tm, g_editTerrain); // 이름으로 기억하므로 새 이름으로
    }
    ImGui::SameLine();
    if (ImGui::Button("지형 삭제")) {
        ctx.BeginChange("자동 타일 지형 삭제");
        terrains.erase(terrains.begin() + g_editTerrain);
        tm.SetTerrains(terrains); // 칠할 지형은 이름으로 다시 찾으므로 다른 지형을 지워도 그대로 이어진다
        ctx.MarkDirty();
        g_editTerrain = -1;
        ImGui::PopID();
        return;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("지형 정의만 지운다 (칠해 둔 타일은 그대로)");

    // 숫자 입력은 입력이 끝날 때 한 번 적용한다 (한 글자마다 적용하면 중간 값으로 칸이 다시 맞춰져 결과가 달라진다)
    static int s_pendingValue = 0;
    const auto tileInput = [&](const char* label, int& target, const char* undoLabel) {
        int v = target;
        ImGui::SetNextItemWidth(60);
        if (ImGui::InputInt(label, &v, 0, 0)) s_pendingValue = v;
        if (ImGui::IsItemActivated()) s_pendingValue = target;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            const int nv = std::clamp(s_pendingValue, 0, maxTile);
            if (nv != target) {
                target = nv;
                commit(undoLabel);
            }
        }
    };
    TileThumb(tm, pv, t.defaultTile, 24.0f);
    ImGui::SameLine();
    tileInput("기본 타일 (맞는 규칙이 없을 때)", t.defaultTile, "자동 타일 기본 타일");
    ImGui::SameLine();
    if (ImGui::SmallButton("선택 타일로##def") && t.defaultTile != ctx.tileBrush) {
        t.defaultTile = ctx.tileBrush;
        commit("자동 타일 기본 타일");
    }
    ImGui::TextDisabled("3x3 이웃 칸 클릭: 상관없음 → 같은 지형(초록) → 다른 것(빨강). 위 규칙부터 처음 맞는 것을 쓴다");

    ImGui::BeginChild("##ruleList", ImVec2(0, 230), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
    int removeAt = -1, moveUp = -1, moveDown = -1;
    for (int ri = 0; ri < static_cast<int>(t.rules.size()); ++ri) {
        AutoTileRule& r = t.rules[static_cast<size_t>(ri)];
        ImGui::PushID(ri);
        ImGui::BeginGroup();
        // 3x3 조건 격자 (가운데 = 이 칸)
        static constexpr int kCellBit[9] = { 0, 1, 2, 3, -1, 4, 5, 6, 7 };
        const float cs = 14.0f;
        for (int c = 0; c < 9; ++c) {
            if (c % 3) ImGui::SameLine(0, 1);
            const int bit = kCellBit[c];
            ImGui::PushID(c);
            ImVec4 col(0.25f, 0.25f, 0.28f, 1);
            if (bit < 0) col = ImVec4(0.35f, 0.55f, 0.8f, 1);
            else if (r.same & (1u << bit)) col = ImVec4(0.25f, 0.7f, 0.3f, 1);
            else if (r.other & (1u << bit)) col = ImVec4(0.8f, 0.28f, 0.25f, 1);
            ImGui::PushStyleColor(ImGuiCol_Button, col);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
            if (ImGui::Button("##c", ImVec2(cs, cs)) && bit >= 0) {
                const uint8_t m = static_cast<uint8_t>(1u << bit);
                if (r.same & m) { r.same &= static_cast<uint8_t>(~m); r.other |= m; }       // 같음 → 다름
                else if (r.other & m) r.other &= static_cast<uint8_t>(~m);                   // 다름 → 상관없음
                else r.same |= m;                                                           // 상관없음 → 같음
                commit("자동 타일 규칙 조건");
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndGroup();
        ImGui::SameLine();
        TileThumb(tm, pv, r.tile, 30.0f);
        ImGui::SameLine();
        ImGui::BeginGroup();
        tileInput("타일", r.tile, "자동 타일 규칙 타일");
        ImGui::SameLine();
        if (ImGui::SmallButton("선택 타일로") && r.tile != ctx.tileBrush) {
            r.tile = ctx.tileBrush;
            commit("자동 타일 규칙 타일");
        }
        if (ImGui::SmallButton("위로")) moveUp = ri;
        ImGui::SameLine();
        if (ImGui::SmallButton("아래로")) moveDown = ri;
        ImGui::SameLine();
        if (ImGui::SmallButton("삭제")) removeAt = ri;
        ImGui::EndGroup();
        ImGui::PopID();
    }
    if (removeAt >= 0) {
        t.rules.erase(t.rules.begin() + removeAt);
        commit("자동 타일 규칙 삭제");
    } else if (moveUp > 0) {
        std::swap(t.rules[static_cast<size_t>(moveUp)], t.rules[static_cast<size_t>(moveUp - 1)]);
        commit("자동 타일 규칙 순서");
    } else if (moveDown >= 0 && moveDown + 1 < static_cast<int>(t.rules.size())) {
        std::swap(t.rules[static_cast<size_t>(moveDown)], t.rules[static_cast<size_t>(moveDown) + 1]);
        commit("자동 타일 규칙 순서");
    }
    if (ImGui::Button("+ 규칙 (선택 타일)")) {
        AutoTileRule r;
        r.tile = ctx.tileBrush;
        t.rules.push_back(r);
        commit("자동 타일 규칙 추가");
    }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::Separator();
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
    const PreviewTex* pv = GetPreview(gpu, tm->tileset);
    DrawAutoTileSection(ctx, *tm, pv, count);
    ImGui::Text("선택한 타일: %d", ctx.tileBrush);
    ImGui::SameLine();
    static float s_zoom = 3.0f;
    ImGui::SetNextItemWidth(120);
    ImGui::SliderFloat("##zoom", &s_zoom, 1.0f, 8.0f, "확대 %.0fx");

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
            ctx.SetTileTerrain(nullptr, -1); // 타일을 직접 고르면 일반 칠하기
            if (ctx.tileTool == TileTool::None || ctx.tileTool == TileTool::Erase) ctx.tileTool = TileTool::Brush;
        }
    }
    // 규칙 편집 중인 지형에 속한 타일은 하늘색 테두리 (지형 목록을 한 번만 읽는다)
    if (const auto& terrains = tm->Terrains(); g_editTerrain >= 0 && g_editTerrain < static_cast<int>(terrains.size())) {
        const AutoTileTerrain& et = terrains[static_cast<size_t>(g_editTerrain)];
        const auto mark = [&](int i) {
            if (i < 0 || i >= count || tm->TerrainOfTile(i) != g_editTerrain) return; // 겹친 타일은 앞 지형 것
            const int col = i % cols, row = i / cols; // 칸 열·행 (정수 나눗셈)
            const float cx = static_cast<float>(col), cy = static_cast<float>(row);
            dl->AddRect(ImVec2(o.x + cx * tw + 1, o.y + cy * th + 1), ImVec2(o.x + (cx + 1) * tw - 1, o.y + (cy + 1) * th - 1),
                        IM_COL32(90, 200, 255, 200), 0, 0, 1.5f);
        };
        mark(et.defaultTile);
        for (const AutoTileRule& r : et.rules) mark(r.tile);
    }
    const int sx = ctx.tileBrush % cols, sy = ctx.tileBrush / cols;
    dl->AddRect(ImVec2(o.x + sx * tw, o.y + sy * th), ImVec2(o.x + (sx + 1) * tw, o.y + (sy + 1) * th), IM_COL32(255, 200, 40, 255), 0, 0, 3.0f);
    ImGui::EndChild();
    ImGui::End();
}

} // namespace ce::editor
