// 스프라이트 편집기 (Unity Sprite Editor 대응): 텍스처를 이름 붙은 사각형(슬라이스)으로 자른다.
//   · 격자 자르기 / 자동 자르기(투명으로 떨어진 덩어리) / 전체 하나로 / 끌어서 직접 만들기
//   · 슬라이스마다 이름·사각형·기준점·9-슬라이스 테두리 — 바꾸면 텍스처 애셋에 바로 저장된다
// SpriteRenderer·UIImage 는 이름(sprite)으로 슬라이스를 쓰고, SpriteAnimator 는 슬라이스 순서로 재생한다.
#include <algorithm>
#include <cmath>

#include <imgui.h>
#include <imgui_internal.h>
#include "misc/cpp/imgui_stdlib.h"

#include "EditorContext.h"
#include "Panels.h"
#include "ce/Asset.h"
#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/Sprite2D.h"
#include "ce/Tilemap2D.h"
#include "ce/UI.h"

namespace ce::editor {

namespace {
std::string g_guid;          // 편집 중인 텍스처 (비우면 선택을 따라간다)
bool        g_focus = false;
int         g_selected = -1; // 선택한 슬라이스
bool        g_dirty = false;

// 선택한 오브젝트(스프라이트·UI 이미지·타일맵)나 콘텐츠 브라우저에서 고른 텍스처
std::string TextureFromSelection(EditorContext& ctx)
{
    if (GameObject* o = ctx.Selected()) {
        if (auto* sr = o->GetComponent<SpriteRenderer>(); sr && sr->texture.IsSet()) return sr->texture.guid;
        if (auto* im = o->GetComponent<UIImage>(); im && im->texture.IsSet()) return im->texture.guid;
        if (auto* tm = o->GetComponent<Tilemap>(); tm && tm->tileset.IsSet()) return tm->tileset.guid;
    }
    if (const AssetManager::Entry* e = AssetManager::Find(ctx.selectedAsset); e && e->type == AssetType::Texture) return e->guid;
    return {};
}

void Save(TextureAsset& tex)
{
    if (AssetManager::Save(tex)) CE_LOGI(Editor, "스프라이트 슬라이스 저장: %s (%zu개)", tex.name.c_str(), tex.slices.size());
    g_dirty = false;
}
} // namespace

void OpenSpriteEditor(const std::string& textureGuid)
{
    g_guid = textureGuid;
    g_focus = true;
    g_selected = -1;
}

const std::string& SpriteEditorTexture() { return g_guid; }

void DrawSpriteEditorPanel(bool* open, EditorContext& ctx, GpuContext& gpu)
{
    if (g_focus) {
        ImGui::SetNextWindowFocus();
        g_focus = false;
    }
    if (!ImGui::FindWindowSettingsByID(ImHashStr(kSpriteEditorWindow)))
        if (ImGuiWindow* cb = ImGui::FindWindowByName(kContentBrowserWindow); cb && cb->DockId) ImGui::SetNextWindowDockID(cb->DockId, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kSpriteEditorWindow, open)) {
        ImGui::End();
        return;
    }
    // 대상 텍스처: 직접 고른 것 → 없으면 선택 따라가기
    static bool s_follow = true;
    std::string guid = g_guid;
    if (s_follow) {
        const std::string fromSel = TextureFromSelection(ctx);
        if (!fromSel.empty()) guid = fromSel;
    }
    if (guid != g_guid) {
        g_guid = guid;
        g_selected = -1;
    }
    auto tex = AssetManager::Get<TextureAsset>(AssetRef{ g_guid });
    {
        const AssetManager::Entry* cur = AssetManager::Find(g_guid);
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("##tex", cur ? cur->name.c_str() : "(텍스처 고르기)", ImGuiComboFlags_HeightLarge)) {
            for (const AssetManager::Entry& e : AssetManager::Entries())
                if (e.type == AssetType::Texture && ImGui::Selectable(e.name.c_str(), e.guid == g_guid)) {
                    g_guid = e.guid;
                    g_selected = -1;
                    s_follow = false;
                }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::Checkbox("선택 따라가기", &s_follow);
    }
    if (!tex || !tex->width || !tex->height) {
        ImGui::TextDisabled("텍스처를 고르거나, 텍스처를 쓰는 오브젝트를 선택하세요");
        ImGui::End();
        return;
    }
    // 슬라이스 편집을 실행 취소 기록에 남긴다 (되돌리면 파일에도 바로 저장 — 이 편집기는 즉시 저장 방식)
    ctx.WatchAsset(g_guid, "스프라이트 슬라이스: " + tex->name, true);
    TextureAsset& t = *tex;
    bool changed = false;

    // ── 자르기 도구 ──
    static int s_cellW = 16, s_cellH = 16, s_padX = 0, s_padY = 0;
    static bool s_skipEmpty = true;
    ImGui::SameLine();
    ImGui::TextDisabled("| %ux%u px · 슬라이스 %zu개%s", t.width, t.height, t.slices.size(), g_dirty ? " · 저장 중" : "");
    if (ImGui::Button("격자 자르기")) {
        t.SliceGrid(s_cellW, s_cellH, 0, 0, s_padX, s_padY, s_skipEmpty);
        g_selected = t.slices.empty() ? -1 : 0;
        changed = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt2("칸 크기", &s_cellW);
    s_cellW = std::max(s_cellW, 1);
    s_cellH = std::max(s_cellH, 1);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt2("간격", &s_padX);
    s_padX = std::max(s_padX, 0);
    s_padY = std::max(s_padY, 0);
    ImGui::SameLine();
    ImGui::Checkbox("빈 칸 건너뛰기", &s_skipEmpty);
    ImGui::SameLine();
    if (ImGui::Button("자동 자르기")) {
        t.SliceAuto();
        g_selected = t.slices.empty() ? -1 : 0;
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("투명으로 떨어진 그림 덩어리마다 하나 (아틀라스)");
    ImGui::SameLine();
    if (ImGui::Button("전체 하나로")) {
        t.SliceSingle();
        g_selected = 0;
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("텍스처 전체를 슬라이스 하나로 — 9-슬라이스 패널에");
    ImGui::SameLine();
    if (ImGui::Button("모두 지우기") && !t.slices.empty()) {
        t.slices.clear();
        g_selected = -1;
        changed = true;
    }
    ImGui::SameLine();
    static float s_zoom = 4.0f;
    ImGui::SetNextItemWidth(110);
    ImGui::SliderFloat("##zoom", &s_zoom, 1.0f, 16.0f, "확대 %.0fx");
    g_selected = std::clamp(g_selected, -1, static_cast<int>(t.slices.size()) - 1);

    // ── 오른쪽: 선택한 슬라이스 속성 ──
    const float sideW = 280.0f * ImGui::GetStyle().FontScaleDpi;
    ImGui::BeginChild("##canvas", ImVec2(-sideW, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    {
        uint32_t pw = 0, ph = 0;
        SDL_GPUTexture* gtex = EditorPreviewTexture(gpu, AssetRef{ g_guid }, &pw, &ph);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float z = s_zoom;
        const ImVec2 size(static_cast<float>(t.width) * z, static_cast<float>(t.height) * z);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float ck = 8.0f * std::max(1.0f, std::floor(z / 2.0f));
        const int ckx = static_cast<int>(std::ceil(size.x / ck)), cky = static_cast<int>(std::ceil(size.y / ck));
        for (int iy = 0; iy < cky; ++iy)
            for (int ix = 0; ix < ckx; ++ix) {
                const float x = static_cast<float>(ix) * ck, y = static_cast<float>(iy) * ck;
                dl->AddRectFilled(ImVec2(o.x + x, o.y + y), ImVec2(o.x + std::min(x + ck, size.x), o.y + std::min(y + ck, size.y)),
                                  ((ix + iy) & 1) ? IM_COL32(70, 70, 70, 255) : IM_COL32(52, 52, 52, 255));
            }
        const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
        if (gtex) {
            if (pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
            dl->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(gtex)), o, ImVec2(o.x + size.x, o.y + size.y));
            if (pio.DrawCallback_ResetRenderState) dl->AddCallback(pio.DrawCallback_ResetRenderState, nullptr);
        }
        ImGui::InvisibleButton("##img", size);
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 mp = ImGui::GetMousePos();
        const int px = std::clamp(static_cast<int>(std::floor((mp.x - o.x) / z)), 0, static_cast<int>(t.width));
        const int py = std::clamp(static_cast<int>(std::floor((mp.y - o.y) / z)), 0, static_cast<int>(t.height));
        // 슬라이스 그리기
        for (size_t i = 0; i < t.slices.size(); ++i) {
            const SpriteSlice& s = t.slices[i];
            const bool sel = static_cast<int>(i) == g_selected;
            const ImVec2 a(o.x + s.x * z, o.y + s.y * z), b(o.x + (s.x + s.w) * z, o.y + (s.y + s.h) * z);
            dl->AddRect(a, b, sel ? IM_COL32(255, 200, 40, 255) : IM_COL32(80, 200, 255, 200), 0, 0, sel ? 2.5f : 1.2f);
            if (s.HasBorder()) { // 9-슬라이스 테두리
                const ImU32 bc = IM_COL32(90, 255, 120, sel ? 255 : 150);
                if (s.borderL) dl->AddLine(ImVec2(a.x + s.borderL * z, a.y), ImVec2(a.x + s.borderL * z, b.y), bc);
                if (s.borderR) dl->AddLine(ImVec2(b.x - s.borderR * z, a.y), ImVec2(b.x - s.borderR * z, b.y), bc);
                if (s.borderT) dl->AddLine(ImVec2(a.x, a.y + s.borderT * z), ImVec2(b.x, a.y + s.borderT * z), bc);
                if (s.borderB) dl->AddLine(ImVec2(a.x, b.y - s.borderB * z), ImVec2(b.x, b.y - s.borderB * z), bc);
            }
            if (sel) { // 기준점
                const ImVec2 pv(a.x + s.pivot.x * (b.x - a.x), b.y - s.pivot.y * (b.y - a.y));
                dl->AddCircle(pv, 4.0f, IM_COL32(255, 80, 80, 255), 12, 2.0f);
            }
            if (z >= 3.0f) dl->AddText(ImVec2(a.x + 2, a.y + 1), IM_COL32(255, 255, 255, sel ? 255 : 150), std::to_string(i).c_str());
        }
        // 클릭 = 선택, 빈 곳에서 끌기 = 새 슬라이스
        static bool s_dragging = false;
        static int s_dx = 0, s_dy = 0;
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            int hit = -1;
            for (size_t i = t.slices.size(); i-- > 0;) {
                const SpriteSlice& s = t.slices[i];
                if (px >= s.x && px < s.x + s.w && py >= s.y && py < s.y + s.h) { hit = static_cast<int>(i); break; }
            }
            if (hit >= 0) {
                g_selected = hit;
            } else {
                s_dragging = true;
                s_dx = px;
                s_dy = py;
            }
        }
        if (s_dragging) {
            const int x0 = std::min(s_dx, px), y0 = std::min(s_dy, py), x1 = std::max(s_dx, px), y1 = std::max(s_dy, py);
            dl->AddRect(ImVec2(o.x + x0 * z, o.y + y0 * z), ImVec2(o.x + x1 * z, o.y + y1 * z), IM_COL32(255, 255, 255, 255), 0, 0, 1.5f);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                s_dragging = false;
                if (x1 - x0 >= 1 && y1 - y0 >= 1) {
                    SpriteSlice s;
                    s.name = t.name + "_" + std::to_string(t.slices.size());
                    s.x = x0; s.y = y0; s.w = x1 - x0; s.h = y1 - y0;
                    t.slices.push_back(std::move(s));
                    g_selected = static_cast<int>(t.slices.size()) - 1;
                    changed = true;
                }
            }
        }
        if (hovered) ImGui::SetTooltip("(%d, %d) px — 클릭 선택 · 빈 곳 끌기로 새 슬라이스", px, py);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##props", ImVec2(0, 0), ImGuiChildFlags_Borders);
    if (g_selected < 0) {
        ImGui::TextDisabled("슬라이스를 고르세요");
        ImGui::TextWrapped("· 쓰는 곳: SpriteRenderer·UIImage 의 '스프라이트(슬라이스)'\n· SpriteAnimator 는 슬라이스 순서(번호)로 재생\n· 9-슬라이스: 테두리를 정하고 그리기 방식을 '9-슬라이스'로");
    } else {
        SpriteSlice& s = t.slices[static_cast<size_t>(g_selected)];
        ImGui::Text("슬라이스 %d", g_selected);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##name", &s.name);
        changed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::TextDisabled("사각형 (x, y, 너비, 높이 px)");
        int r[4] = { s.x, s.y, s.w, s.h };
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragInt4("##rect", r, 0.2f, 0, static_cast<int>(std::max(t.width, t.height)))) {
            s.x = std::clamp(r[0], 0, static_cast<int>(t.width) - 1);
            s.y = std::clamp(r[1], 0, static_cast<int>(t.height) - 1);
            s.w = std::clamp(r[2], 1, static_cast<int>(t.width) - s.x);
            s.h = std::clamp(r[3], 1, static_cast<int>(t.height) - s.y);
        }
        changed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::TextDisabled("기준점 (0,0 = 왼쪽 아래)");
        ImGui::SetNextItemWidth(-1);
        ImGui::DragFloat2("##pivot", &s.pivot.x, 0.01f, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::IsItemDeactivatedAfterEdit();
        if (ImGui::SmallButton("가운데")) { s.pivot = { 0.5f, 0.5f }; changed = true; }
        ImGui::SameLine();
        if (ImGui::SmallButton("아래 가운데")) { s.pivot = { 0.5f, 0.0f }; changed = true; }
        ImGui::SameLine();
        if (ImGui::SmallButton("왼쪽 아래")) { s.pivot = { 0.0f, 0.0f }; changed = true; }
        ImGui::TextDisabled("9-슬라이스 테두리 (왼쪽, 아래, 오른쪽, 위 px)");
        int b[4] = { s.borderL, s.borderB, s.borderR, s.borderT };
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragInt4("##border", b, 0.1f, 0, std::max(s.w, s.h))) {
            s.borderL = std::clamp(b[0], 0, s.w);
            s.borderB = std::clamp(b[1], 0, s.h);
            s.borderR = std::clamp(b[2], 0, s.w - s.borderL);
            s.borderT = std::clamp(b[3], 0, s.h - s.borderB);
        }
        changed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::Spacing();
        if (ImGui::Button("이 슬라이스 지우기")) {
            t.slices.erase(t.slices.begin() + g_selected);
            g_selected = std::min(g_selected, static_cast<int>(t.slices.size()) - 1);
            changed = true;
        }
    }
    ImGui::EndChild();
    if (changed) g_dirty = true;
    // 편집이 끝나면 바로 애셋에 저장 (데이터 드리븐: 씬은 이름으로 참조하므로 다시 자르면 쓰는 곳이 모두 따라간다)
    if (g_dirty && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) Save(t);
    ImGui::End();
}

} // namespace ce::editor
