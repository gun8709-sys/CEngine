#include "Panels.h"
#include "AssetWidgets.h"
#include "EditorContext.h"
#include "Packager.h"
#include "ce/Audio.h"
#include "ce/Ensemble.h"
#include "ce/MediaComponents.h"
#include "ce/Components.h"
#include "ce/Physics2D.h"
#include "ce/Project.h"
#include "ce/Sprite2D.h"
#include "ce/Video.h"
#include "ce/World.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <cinttypes>
#include <cstdarg>
#include <set>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <string>

namespace ce::editor {

namespace {

char g_filter[128] = "";
char g_addFilter[64] = "";

bool MatchFilter(const char* text)
{
    if (!g_filter[0]) return true;
    std::string h = text, n = g_filter;
    for (char& c : h) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

// 위젯 하나로 값을 바꿀 때 실행 취소 스냅샷을 "바뀌기 직전 값" 으로 한 번만 남긴다.
// 드래그하는 동안(같은 위젯이 활성인 동안)은 추가 스냅샷을 찍지 않는다.
// 애셋 편집 모드: 씬 실행 취소 대신 g_assetChanged 표시만 (애셋은 "저장" 버튼으로 파일에 기록)
bool g_assetMode = false;
bool g_assetChanged = false;
const char* g_editLabel = "속성"; // 지금 그리는 속성 이름 (실행 취소 항목 이름에 쓴다)

template <class T, class F>
bool Edit(EditorContext& ctx, T& field, F&& widget)
{
    const T before = field;
    const bool changed = widget(field);
    const ImGuiID id = ImGui::GetItemID();
    if (g_assetMode) {
        if (changed) g_assetChanged = true;
        return changed;
    }
    if (changed && ctx.ActiveEditId() != id) {
        const T after = field;
        field = before;
        ctx.BeginChange(std::string("속성: ") + g_editLabel);
        field = after;
        ctx.SetActiveEditId(id);
    }
    if (ctx.ActiveEditId() == id && !ImGui::IsItemActive() && !ImGui::IsAnyItemActive()) ctx.SetActiveEditId(0);
    if (changed) ctx.MarkDirty();
    return changed;
}

// 속성 이름 칸 (왼쪽 열)
void LabelCell(const char* label, const char* tooltip)
{
    g_editLabel = label;
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// UE 스타일 X/Y/Z 색 띠가 붙은 3축 드래그
bool Vec3Widget(EditorContext& ctx, Vec3& v, float speed, float mn, float mx, const Vec3* resetValue)
{
    bool changed = false;
    const ImU32 axisCol[3] = { IM_COL32(200, 60, 60, 255), IM_COL32(80, 170, 60, 255), IM_COL32(60, 100, 210, 255) };
    const float resetW = resetValue ? ImGui::GetFrameHeight() : 0.0f;
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    const float w = (ImGui::GetContentRegionAvail().x - resetW - spacing * (resetValue ? 3 : 2)) / 3.0f;
    for (int i = 0; i < 3; ++i) {
        ImGui::PushID(i);
        if (i) ImGui::SameLine(0, spacing);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemWidth(w);
        changed |= Edit(ctx, v[i], [&](float& f) {
            return ImGui::DragFloat("##v", &f, speed, mn, mx, "%.3f", mn < mx ? ImGuiSliderFlags_AlwaysClamp : 0);
        });
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + 3, p.y + ImGui::GetFrameHeight()), axisCol[i], 2.0f);
        ImGui::PopID();
    }
    if (resetValue) {
        ImGui::SameLine(0, spacing);
        // 되돌리기 아이콘 (원호 + 화살촉) — 폰트에 ↺ 글리프가 없어 직접 그린다
        const bool pressed = ImGui::Button("##reset", ImVec2(resetW, 0));
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
            const ImVec2 c((rmin.x + rmax.x) * 0.5f, (rmin.y + rmax.y) * 0.5f);
            const float rad = (rmax.y - rmin.y) * 0.26f;
            const ImU32 col = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            dl->PathArcTo(c, rad, -kPi * 0.15f, kPi * 1.45f, 16);
            dl->PathStroke(col, 0, 1.6f);
            const ImVec2 tip(c.x + rad * std::cos(-kPi * 0.15f), c.y + rad * std::sin(-kPi * 0.15f));
            dl->AddTriangleFilled(ImVec2(tip.x - rad * 0.55f, tip.y - rad * 0.15f), ImVec2(tip.x + rad * 0.45f, tip.y - rad * 0.55f),
                                  ImVec2(tip.x + rad * 0.2f, tip.y + rad * 0.5f), col);
        }
        if (pressed && !(v == *resetValue)) {
            ctx.BeginChange(std::string("기본값으로: ") + g_editLabel);
            v = *resetValue;
            ctx.MarkDirty();
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("기본값으로");
    }
    return changed;
}

bool DrawProperty(EditorContext& ctx, Object& obj, const PropertyInfo& p)
{
    if (!MatchFilter(p.displayName)) return false;
    ImGui::PushID(p.name);
    LabelCell(p.displayName, p.tooltip);
    const bool clamp = p.min < p.max;
    bool changed = false;
    switch (p.type) {
    case PropertyType::Bool:
        changed = Edit(ctx, p.Get<bool>(&obj), [](bool& b) { return ImGui::Checkbox("##p", &b); });
        break;
    case PropertyType::Int:
        if (p.intWidget == 1 || p.intWidget == 2) { // 충돌 레이어 (이름은 월드 설정 layerNames)
            const std::vector<std::string> names = PhysicsWorld2D::LayerNames(ctx.ActiveWorld());
            const auto nameOf = [&](int b) { return (b >= 0 && b < static_cast<int>(names.size()) && !names[b].empty()) ? names[b] : std::to_string(b); };
            changed = Edit(ctx, p.Get<int>(&obj), [&](int& v) {
                bool ch = false;
                ImGui::SetNextItemWidth(-1);
                if (p.intWidget == 1) {
                    if (ImGui::BeginCombo("##p", (std::to_string(v) + ": " + nameOf(v)).c_str())) {
                        for (int b = 0; b < std::max<int>(static_cast<int>(names.size()), 1); ++b)
                            if (ImGui::Selectable((std::to_string(b) + ": " + nameOf(b)).c_str(), v == b)) { v = b; ch = true; }
                        ImGui::EndCombo();
                    }
                } else {
                    std::string preview;
                    if (v == -1) preview = "모두";
                    else if (v == 0) preview = "없음";
                    else
                        for (int b = 0; b < 32; ++b)
                            if (v & (1 << b)) preview += (preview.empty() ? "" : ", ") + nameOf(b);
                    if (ImGui::BeginCombo("##p", preview.c_str())) {
                        if (ImGui::Selectable("모두", v == -1, ImGuiSelectableFlags_NoAutoClosePopups)) { v = -1; ch = true; }
                        if (ImGui::Selectable("없음", v == 0, ImGuiSelectableFlags_NoAutoClosePopups)) { v = 0; ch = true; }
                        ImGui::Separator();
                        for (int b = 0; b < static_cast<int>(names.size()); ++b) {
                            bool on = (v & (1 << b)) != 0;
                            if (ImGui::Checkbox((std::to_string(b) + ": " + nameOf(b)).c_str(), &on)) {
                                v = on ? (v | (1 << b)) : (v & ~(1 << b));
                                ch = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                }
                return ch;
            });
            break;
        }
        changed = Edit(ctx, p.Get<int>(&obj), [&](int& i) {
            return ImGui::DragInt("##p", &i, std::max(p.speed, 0.1f), static_cast<int>(p.min), static_cast<int>(p.max), "%d",
                                  clamp ? ImGuiSliderFlags_AlwaysClamp : 0);
        });
        break;
    case PropertyType::Float:
        changed = Edit(ctx, p.Get<float>(&obj), [&](float& f) {
            return ImGui::DragFloat("##p", &f, p.speed, p.min, p.max, "%.3f", clamp ? ImGuiSliderFlags_AlwaysClamp : 0);
        });
        break;
    case PropertyType::Vec3:
        changed = Vec3Widget(ctx, p.Get<Vec3>(&obj), p.speed, p.min, p.max, nullptr);
        break;
    case PropertyType::Vec2:
        changed = Edit(ctx, p.Get<Vec2>(&obj), [&](Vec2& v) { return ImGui::DragFloat2("##p", v.Data(), p.speed, p.min, p.max, "%.3f", clamp ? ImGuiSliderFlags_AlwaysClamp : 0); });
        break;
    case PropertyType::Color:
        changed = Edit(ctx, p.Get<Color>(&obj), [](Color& c) {
            return ImGui::ColorEdit4("##p", c.Data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar);
        });
        break;
    case PropertyType::String:
        if (p.sliceSource) { // 텍스처 슬라이스 이름 고르기 (스프라이트 편집기에서 자른 것)
            std::shared_ptr<TextureAsset> tex;
            if (const PropertyInfo* tp = obj.GetType().FindProperty(p.sliceSource); tp && tp->type == PropertyType::Asset)
                tex = AssetManager::Get<TextureAsset>(tp->Get<AssetRef>(&obj));
            if (tex && !tex->slices.empty()) {
                changed = Edit(ctx, p.Get<std::string>(&obj), [&](std::string& s) {
                    bool ch = false;
                    ImGui::SetNextItemWidth(-30);
                    if (ImGui::BeginCombo("##p", s.empty() ? "(칸 번호 사용)" : s.c_str(), ImGuiComboFlags_HeightLarge)) {
                        if (ImGui::Selectable("(칸 번호 사용)", s.empty())) { s.clear(); ch = true; }
                        for (const SpriteSlice& sl : tex->slices)
                            if (ImGui::Selectable(sl.name.c_str(), s == sl.name)) { s = sl.name; ch = true; }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("편집")) OpenSpriteEditor(tex->guid);
                    return ch;
                });
                break;
            }
        }
        if (obj.GetType().IsA(PolygonCollider2D::StaticType()) && std::string(p.name) == "points") {
            auto& pc = static_cast<PolygonCollider2D&>(obj);
            // 맞추기 버튼은 Edit 밖에서 따로 실행 취소 한 단위로 (직전 타이핑 묶음에 섞이지 않게)
            const bool hasSprite = pc.Owner() && pc.Owner()->GetComponent<SpriteRenderer>();
            ImGui::BeginDisabled(!hasSprite);
            if (ImGui::SmallButton("스프라이트 외곽에 맞추기")) {
                const std::string before = pc.points;
                if (pc.FitToSprite()) { // 플레이 중이면 모양도 다시 만든다
                    const std::string after = pc.points;
                    if (!g_assetMode) {
                        pc.points = before;
                        ctx.BeginChange("속성: 2D 다각형 외곽 맞추기");
                        pc.points = after;
                        ctx.SetActiveEditId(0);
                        ctx.MarkDirty();
                    } else {
                        g_assetChanged = true;
                    }
                    changed = true;
                }
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(hasSprite ? "현재 칸 그림의 불투명 외곽을 따라 점을 다시 만든다" : "같은 오브젝트에 SpriteRenderer 가 있어야 한다");
            std::vector<std::vector<Vec2>> pieces;
            bool simple = true;
            const bool ok = pc.Pieces(pieces, &simple);
            ImGui::SameLine();
            if (!ok) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "점이 잘못됨 (\"x y; x y; ...\" 3점 이상)");
            else if (!simple) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "변 교차 → 볼록 껍질 %zu조각", pieces.size());
            else ImGui::TextDisabled("볼록 조각 %zu개", pieces.size());
            const bool typed = Edit(ctx, p.Get<std::string>(&obj), [&](std::string& s) {
                return ImGui::InputTextMultiline("##p", &s, ImVec2(-1, ImGui::GetTextLineHeight() * 4));
            });
            if (typed) pc.RebuildIfPlaying(); // PIE 중 직접 고친 점도 바로 반영
            changed = changed || typed;
            break;
        }
        changed = Edit(ctx, p.Get<std::string>(&obj), [&](std::string& s) {
            return p.multiline ? ImGui::InputTextMultiline("##p", &s, ImVec2(-1, ImGui::GetTextLineHeight() * 4)) : ImGui::InputText("##p", &s);
        });
        break;
    case PropertyType::Asset:
        changed = Edit(ctx, p.Get<AssetRef>(&obj), [&](AssetRef& r) { return AssetPicker("##p", r, p.assetType); });
        break;
    case PropertyType::Enum: {
        changed = Edit(ctx, p.Get<int>(&obj), [&](int& v) {
            const char* preview = "?";
            for (const EnumEntry& e : p.enumEntries)
                if (e.value == v) preview = e.displayName;
            bool ch = false;
            if (ImGui::BeginCombo("##p", preview)) {
                for (const EnumEntry& e : p.enumEntries)
                    if (ImGui::Selectable(e.displayName, e.value == v) && e.value != v) {
                        v = e.value;
                        ch = true;
                    }
                ImGui::EndCombo();
            }
            return ch;
        });
        break;
    }
    }
    ImGui::PopID();
    return changed;
}

// 카테고리별로 묶어 속성 표 그리기. skip 에 있는 이름은 건너뜀
void DrawPropertyTable(EditorContext& ctx, Object& obj, std::initializer_list<const char*> skip = {})
{
    const ImGuiTableFlags tf = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("##props", 2, tf)) return;
    ImGui::TableSetupColumn("이름", ImGuiTableColumnFlags_WidthStretch, 0.38f);
    ImGui::TableSetupColumn("값", ImGuiTableColumnFlags_WidthStretch, 0.62f);
    const char* currentCategory = nullptr;
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        if (p.hidden) return;
        for (const char* s : skip)
            if (SDL_strcmp(s, p.name) == 0) return;
        if (p.category && (!currentCategory || SDL_strcmp(currentCategory, p.category) != 0) && MatchFilter(p.displayName)) {
            currentCategory = p.category;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", p.category);
        }
        DrawProperty(ctx, obj, p);
    });
    ImGui::EndTable();
}

void DrawTransform(EditorContext& ctx, GameObject& o)
{
    if (!ImGui::CollapsingHeader("Transform (트랜스폼)", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const ImGuiTableFlags tf = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("##transform", 2, tf)) return;
    ImGui::TableSetupColumn("이름", ImGuiTableColumnFlags_WidthStretch, 0.38f);
    ImGui::TableSetupColumn("값", ImGuiTableColumnFlags_WidthStretch, 0.62f);
    static const Vec3 zero{ 0, 0, 0 }, one{ 1, 1, 1 };
    struct Row { const char* label; Vec3* v; float speed; const Vec3* reset; };
    const Row rows[] = { { "위치", &o.position, 0.05f, &zero }, { "회전", &o.rotation, 0.5f, &zero }, { "스케일", &o.scale, 0.02f, &one } };
    for (const Row& r : rows) {
        if (!MatchFilter(r.label)) continue;
        ImGui::PushID(r.label);
        LabelCell(r.label, nullptr);
        Vec3Widget(ctx, *r.v, r.speed, 0.0f, 0.0f, r.reset);
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (o.Parent()) ImGui::TextDisabled("부모 '%s' 기준 로컬 값", o.Parent()->name.c_str());
}

void ResetToDefaults(Component& c)
{
    if (!c.GetType().factory) return;
    std::unique_ptr<Object> fresh(c.GetType().factory());
    c.GetType().ForEachProperty([&](const PropertyInfo& p) {
        if (p.hidden) return; // 칠한 타일 같은 데이터는 초기화하지 않는다
        switch (p.type) {
        case PropertyType::Bool:   p.Get<bool>(&c) = p.Get<bool>(fresh.get()); break;
        case PropertyType::Int:
        case PropertyType::Enum:   p.Get<int>(&c) = p.Get<int>(fresh.get()); break;
        case PropertyType::Float:  p.Get<float>(&c) = p.Get<float>(fresh.get()); break;
        case PropertyType::Vec3:   p.Get<Vec3>(&c) = p.Get<Vec3>(fresh.get()); break;
        case PropertyType::Vec2:   p.Get<Vec2>(&c) = p.Get<Vec2>(fresh.get()); break;
        case PropertyType::Color:  p.Get<Color>(&c) = p.Get<Color>(fresh.get()); break;
        case PropertyType::String: p.Get<std::string>(&c) = p.Get<std::string>(fresh.get()); break;
        case PropertyType::Asset:  p.Get<AssetRef>(&c) = p.Get<AssetRef>(fresh.get()); break;
        }
    });
}

void DrawComponents(EditorContext& ctx, GameObject& o)
{
    Component* toRemove = nullptr;
    Component* toMove = nullptr;
    int moveTo = 0;
    const auto& comps = o.Components();
    for (size_t i = 0; i < comps.size(); ++i) {
        Component& c = *comps[i];
        ImGui::PushID(&c);
        char header[128];
        SDL_snprintf(header, sizeof(header), "%s%s###comp", c.GetType().displayName, c.enabled ? "" : "  (꺼짐)");
        const bool open = ImGui::CollapsingHeader(header, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s (우클릭: 메뉴)", c.GetType().name);
        bool openMenu = ImGui::IsItemClicked(ImGuiMouseButton_Right);
        // 헤더 오른쪽 끝 메뉴 버튼
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        if (ImGui::SmallButton("...")) openMenu = true;
        if (openMenu) ImGui::OpenPopup("##compmenu");
        if (ImGui::BeginPopup("##compmenu")) {
            ImGui::TextDisabled("%s", c.GetType().displayName);
            ImGui::Separator();
            if (ImGui::MenuItem("위로", nullptr, false, i > 0)) { toMove = &c; moveTo = static_cast<int>(i) - 1; }
            if (ImGui::MenuItem("아래로", nullptr, false, i + 1 < comps.size())) { toMove = &c; moveTo = static_cast<int>(i) + 1; }
            if (ImGui::MenuItem("기본값으로 초기화")) {
                ctx.BeginChange(std::string("컴포넌트 초기화: ") + c.GetType().displayName);
                ResetToDefaults(c);
                ctx.MarkDirty();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("컴포넌트 제거")) toRemove = &c;
            ImGui::EndPopup();
        }
        if (open) {
            ImGui::Indent(4.0f);
            DrawPropertyTable(ctx, c);
            ImGui::Unindent(4.0f);
            ImGui::Spacing();
        }
        ImGui::PopID();
    }
    if (toMove) {
        ctx.BeginChange(std::string("컴포넌트 순서: ") + toMove->GetType().displayName);
        o.MoveComponent(toMove, moveTo);
        ctx.MarkDirty();
    }
    if (toRemove) {
        ctx.BeginChange(std::string("컴포넌트 제거: ") + toRemove->GetType().displayName);
        o.RemoveComponent(toRemove);
        ctx.MarkDirty();
    }

    // 컴포넌트 추가 (Unity Add Component / UE + Add)
    ImGui::Spacing();
    const float bw = std::min(ImGui::GetContentRegionAvail().x, 260.0f * ImGui::GetStyle().FontScaleDpi);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - bw) * 0.5f);
    if (ImGui::Button("+ 컴포넌트 추가", ImVec2(bw, 0))) {
        g_addFilter[0] = 0;
        ImGui::OpenPopup("##addcomp");
    }
    if (ImGui::BeginPopup("##addcomp")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(220);
        ImGui::InputTextWithHint("##addsearch", "검색...", g_addFilter, sizeof(g_addFilter));
        std::string f = g_addFilter;
        for (char& ch : f) ch = static_cast<char>(SDL_tolower(static_cast<unsigned char>(ch)));
        for (const TypeInfo* t : TypeRegistry::All()) {
            if (t->hiddenInEditor || !t->factory || !t->IsA(Component::StaticType())) continue;
            std::string key = std::string(t->displayName) + " " + t->name;
            for (char& ch : key) ch = static_cast<char>(SDL_tolower(static_cast<unsigned char>(ch)));
            if (!f.empty() && key.find(f) == std::string::npos) continue;
            char label[128];
            SDL_snprintf(label, sizeof(label), "%s  (%s)", t->displayName, t->name);
            if (ImGui::Selectable(label)) {
                ctx.BeginChange(std::string("컴포넌트 추가: ") + t->displayName);
                o.AddComponentWithRequirements(*t); // 필수 컴포넌트도 함께 (빈 오브젝트에 하나만 붙여도 동작)
                ctx.MarkDirty();
            }
        }
        ImGui::EndPopup();
    }
}

void DrawWorldSettings(EditorContext& ctx, World& w)
{
    ImGui::TextDisabled("선택된 오브젝트가 없습니다 — 월드 설정");
    ImGui::Spacing();
    if (!ImGui::CollapsingHeader("World Settings (월드 설정)", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const ImGuiTableFlags tf = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("##world", 2, tf)) return;
    ImGui::TableSetupColumn("이름", ImGuiTableColumnFlags_WidthStretch, 0.38f);
    ImGui::TableSetupColumn("값", ImGuiTableColumnFlags_WidthStretch, 0.62f);
    LabelCell("씬 이름", nullptr);
    Edit(ctx, w.name, [](std::string& s) { return ImGui::InputText("##name", &s); });
    ImGui::EndTable();
    DrawPropertyTable(ctx, w.settings);
}

// ─── 애셋 인스펙터 (콘텐츠 브라우저에서 애셋 선택 시) ─────────────────────────


void InfoRow(const char* label, const char* fmt, ...)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", label);
    ImGui::TableNextColumn();
    va_list args;
    va_start(args, fmt);
    ImGui::TextV(fmt, args);
    va_end(args);
}

// 이 스켈레톤을 공유하는 메시·애니메이션 목록 (스켈레톤 공유 확인용)
void DrawSkeletonUsers(const std::string& skelGuid)
{
    int meshes = 0, anims = 0;
    for (const AssetManager::Entry& e : AssetManager::Entries())
        if (e.skeleton == skelGuid) (e.type == AssetType::Mesh ? meshes : anims)++;
    ImGui::SeparatorText("이 스켈레톤을 공유하는 애셋");
    ImGui::TextDisabled("메시 %d개 · 애니메이션 %d개 — 같은 스켈레톤의 애니메이션은 어느 메시에든 재생된다", meshes, anims);
    for (const AssetManager::Entry& e : AssetManager::Entries()) {
        if (e.skeleton != skelGuid) continue;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight();
        ImGui::Dummy(ImVec2(h, h));
        DrawAssetIcon(ImGui::GetWindowDrawList(), p, ImVec2(p.x + h, p.y + h), e.type);
        ImGui::SameLine();
        ImGui::Selectable((e.name + "##u" + e.guid).c_str());
        AssetDragSource(e);
    }
}

void DrawAssetInspector(EditorContext& ctx, const std::string& guid)
{
    const AssetManager::Entry* e = AssetManager::Find(guid);
    auto asset = AssetManager::Load(guid);
    if (!e || !asset) {
        ImGui::TextDisabled("애셋을 읽지 못했습니다");
        return;
    }
    // 이 애셋의 속성 편집을 실행 취소 기록에 남긴다 (저장은 아래 "저장" 버튼)
    ctx.WatchAsset(guid, "애셋 속성: " + e->name, false);
    {
        const float h = ImGui::GetFrameHeight() * 1.6f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(h, h));
        DrawAssetIcon(ImGui::GetWindowDrawList(), p, ImVec2(p.x + h, p.y + h), e->type);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::Text("%s%s", e->name.c_str(), ctx.dirtyAssets.count(guid) ? " *" : "");
        const std::string where = e->relDir.empty() ? std::string("content/") : "content/" + e->relDir;
        ImGui::TextDisabled("%s · %s", AssetTypeName(e->type), where.c_str());
        ImGui::EndGroup();
    }
    ImGui::Separator();

    const ImGuiTableFlags tf = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
    switch (e->type) {
    case AssetType::Mesh: {
        auto m = std::static_pointer_cast<MeshAsset>(asset);
        if (ImGui::BeginTable("##mi", 2, tf)) {
            InfoRow("정점", "%zu", m->vertices.size());
            InfoRow("삼각형", "%zu", m->indices.size() / 3);
            InfoRow("재질", "%zu", m->submeshes.size());
            InfoRow("크기", "%.2f x %.2f x %.2f m", static_cast<double>(m->boundsMax.x - m->boundsMin.x),
                    static_cast<double>(m->boundsMax.y - m->boundsMin.y), static_cast<double>(m->boundsMax.z - m->boundsMin.z));
            const AssetManager::Entry* sk = AssetManager::Find(m->skeleton.guid);
            InfoRow("스켈레톤", "%s", m->IsSkinned() ? (sk ? sk->name.c_str() : "(찾을 수 없음)") : "없음 (정적 메시)");
            ImGui::EndTable();
        }
        ImGui::SeparatorText("재질 색");
        for (SubMesh& sm : m->submeshes)
            if (ImGui::ColorEdit3(sm.name.c_str(), sm.color.Data())) ctx.dirtyAssets.insert(guid);
        if (m->IsSkinned()) DrawSkeletonUsers(m->skeleton.guid);
        break;
    }
    case AssetType::Skeleton: {
        auto s = std::static_pointer_cast<SkeletonAsset>(asset);
        ImGui::Text("뼈 %zu개", s->bones.size());
        DrawSkeletonUsers(guid);
        ImGui::SeparatorText("뼈 계층");
        if (ImGui::BeginChild("##bones", ImVec2(0, 220), ImGuiChildFlags_Borders)) {
            for (size_t i = 0; i < s->bones.size(); ++i) {
                int depth = 0;
                for (int p = s->bones[i].parent; p >= 0; p = s->bones[p].parent) ++depth;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + depth * 12.0f);
                ImGui::Text("%s", s->bones[i].name.c_str());
            }
        }
        ImGui::EndChild();
        break;
    }
    case AssetType::AnimClip: {
        auto a = std::static_pointer_cast<AnimClipAsset>(asset);
        if (ImGui::BeginTable("##ai", 2, tf)) {
            InfoRow("길이", "%.2f초", static_cast<double>(a->duration));
            InfoRow("프레임", "%u (%.0f fps)", a->frameCount, static_cast<double>(a->frameRate));
            InfoRow("뼈 트랙", "%zu", a->trackBones.size());
            const AssetManager::Entry* sk = AssetManager::Find(a->skeleton.guid);
            InfoRow("스켈레톤", "%s", sk ? sk->name.c_str() : "(찾을 수 없음)");
            ImGui::EndTable();
        }
        ImGui::TextDisabled("애니메이터의 애니메이션 칸이나 앙상블 태스크로 끌어다 놓아 사용");
        break;
    }
    case AssetType::Sound: {
        auto s = std::static_pointer_cast<SoundAsset>(asset);
        if (DrawReflectedProperties(ctx, *s, true)) {
            ctx.dirtyAssets.insert(guid);
            s->decoded = false; // 원본 파일 이름이 바뀌었을 수 있으니 재생 때 다시 디코딩
        }
        ImGui::Text("길이 %.2f초 · %d Hz · %d ch%s", static_cast<double>(s->Length()), s->sampleRate, s->channels,
                    s->decoded ? "" : " (디코딩 안 됨)");
        static Audio::VoiceId s_preview = 0;
        if (ImGui::Button("▶ 재생")) {
            Audio::Stop(s_preview);
            s_preview = Audio::Play(s, 1.0f, false, nullptr);
        }
        ImGui::SameLine();
        if (ImGui::Button("■ 정지")) Audio::Stop(s_preview);
        if (!Audio::IsAvailable()) ImGui::TextDisabled("오디오 장치 없음");
        break;
    }
    case AssetType::Effect: {
        auto fx = std::static_pointer_cast<EffectAsset>(asset);
        // 같은 애셋 객체를 쓰는 이펙트들이 바뀐 값으로 즉시 재생된다
        if (DrawReflectedProperties(ctx, *fx, true)) ctx.dirtyAssets.insert(guid);
        if (ImGui::Button("뷰포트에서 한 번 재생")) {
            EffectInstance* inst = ctx.ActiveWorld().Effects().Spawn(fx, Mat4::Translation(ctx.spawnPoint + Vec3{ 0, 0.5f, 0 }), 0, {}, true);
            if (inst && fx->loop) inst->Stop(false), inst->Play(); // 반복 이펙트는 한 주기만
        }
        ImGui::SameLine();
        ImGui::TextDisabled("입자 %zu개", ctx.ActiveWorld().Effects().ParticleCount());
        break;
    }
    case AssetType::Ensemble: {
        auto en = std::static_pointer_cast<EnsembleAsset>(asset);
        ImGui::Text("길이 %.2f초 · 트랙 %zu개", static_cast<double>(en->duration), en->tracks.size());
        if (ImGui::Button("앙상블 편집기 열기")) {
            ctx.openEnsemble = guid;
            ctx.showEnsembleEditor = true;
        }
        break;
    }
    case AssetType::Texture: {
        auto tex = std::static_pointer_cast<TextureAsset>(asset);
        ImGui::Text("%u x %u  ·  %s", tex->width, tex->height, tex->srgb ? "색 (sRGB)" : "데이터 (선형)");
        if (DrawReflectedProperties(ctx, *tex, true)) {
            ++tex->revision; // 렌더러가 GPU 텍스처를 다시 만든다
            ctx.dirtyAssets.insert(guid);
        }
        break;
    }
    case AssetType::Video: {
        auto v = std::static_pointer_cast<VideoAsset>(asset);
        if (DrawReflectedProperties(ctx, *v, true)) ctx.dirtyAssets.insert(guid);
        ImGui::Text("%d x %d · %.1f초 · %.0f fps%s", v->width, v->height, static_cast<double>(v->duration), static_cast<double>(v->frameRate),
                    v->hasAudio ? " · 소리" : "");
        // 패키징 압축 미리 시험 (백그라운드): Saved/VideoPack/<이름>.mp4 로 압축해 용량·첫 프레임 로드 시간 비교
        struct PackTest
        {
            std::mutex mutex;
            std::thread thread;
            bool running = false;
            std::string guid, result;
            ~PackTest()
            {
                if (thread.joinable()) thread.join();
            }
        };
        static PackTest s_test;
        bool running = false;
        std::string result;
        {
            std::lock_guard<std::mutex> lock(s_test.mutex);
            running = s_test.running;
            if (s_test.guid == guid) result = s_test.result;
        }
        if (!running && s_test.thread.joinable()) s_test.thread.join();
        ImGui::BeginDisabled(running || !Video::IsSupported());
        if (ImGui::Button(running ? "압축 시험 중..." : "패키징 압축 미리 시험")) {
            const std::string src = v->SourcePath();
            const std::string dst = Project::SavedDir() + "/VideoPack/" + v->name + "_" + v->guid.substr(0, 8) + ".mp4";
            SDL_CreateDirectory((Project::SavedDir() + "/VideoPack").c_str());
            const VideoPackSettings ps{ static_cast<int>(v->compression), v->maxHeight, v->audioKbps };
            {
                std::lock_guard<std::mutex> lock(s_test.mutex);
                s_test.running = true;
                s_test.guid = guid;
                s_test.result.clear();
            }
            s_test.thread = std::thread([src, dst, ps] {
                VideoPackResult r;
                PackVideo(src, dst, ps, r);
                std::lock_guard<std::mutex> lock(s_test.mutex);
                s_test.result = r.note;
                s_test.running = false;
            });
        }
        ImGui::EndDisabled();
        ctx.uiRects["video_pack_test"] = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y };
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("패키징과 같은 설정으로 압축해 용량과 로드 시간(열기 + 첫 프레임)을 원본과 비교한다");
        if (!result.empty()) ImGui::TextWrapped("%s", result.c_str());
        ImGui::TextDisabled("씬에 배치 = 동영상 화면(평면 + VideoPlayer). UI 에 쓰려면 UIImage 오브젝트에 VideoPlayer 추가");
        break;
    }
    case AssetType::Material: {
        auto mat = std::static_pointer_cast<MaterialAsset>(asset);
        // 같은 애셋 객체를 쓰는 모든 오브젝트에 즉시 반영된다
        if (DrawReflectedProperties(ctx, *mat, true)) ctx.dirtyAssets.insert(guid);
        ImGui::TextDisabled("뷰포트의 오브젝트에 끌어다 놓으면 머티리얼이 지정됩니다");
        break;
    }
    default: break;
    }

    ImGui::Spacing();
    ImGui::Separator();
    const bool dirty = ctx.dirtyAssets.count(guid) > 0;
    ImGui::BeginDisabled(!dirty);
    if (ImGui::Button("저장")) {
        if (AssetManager::Save(*asset)) ctx.dirtyAssets.erase(guid);
    }
    ImGui::EndDisabled();
    if (e->type == AssetType::Mesh || e->type == AssetType::Effect || e->type == AssetType::Sound || e->type == AssetType::Video) {
        ImGui::SameLine();
        if (ImGui::Button("씬에 배치")) ctx.PlaceAsset(guid, ctx.spawnPoint);
    }
}

} // namespace

bool DrawReflectedProperties(EditorContext& ctx, Object& obj, bool assetMode, std::initializer_list<const char*> skip)
{
    const bool prevMode = g_assetMode, prevChanged = g_assetChanged;
    g_assetMode = assetMode;
    g_assetChanged = false;
    DrawPropertyTable(ctx, obj, skip);
    const bool changed = g_assetChanged;
    g_assetMode = prevMode;
    g_assetChanged = prevChanged || changed;
    return changed;
}

void DrawDetailsPanel(bool* open, EditorContext& ctx)
{
    if (!ImGui::Begin(kDetailsWindow, open)) {
        ImGui::End();
        return;
    }
    const bool pie = ctx.IsPlayingInEditor();
    if (pie) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.45f, 0.25f, 0.05f, 0.6f));
        ImGui::BeginChild("##piebanner", ImVec2(0, ImGui::GetFrameHeightWithSpacing() * 1.9f), ImGuiChildFlags_Borders);
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.5f, 1), "플레이 중 — 여기서 바꾼 값은 정지하면 사라집니다");
        GameObject* sel = ctx.Selected();
        ImGui::BeginDisabled(!sel);
        if (ImGui::SmallButton("이 오브젝트 값을 에디터에 유지")) ctx.KeepPlayChanges(sel);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("선택 오브젝트의 현재(플레이 중) 트랜스폼·컴포넌트 값을 에디터 월드에 복사 (UE 'Keep Simulation Changes')");
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##DetailsSearch", "디테일 검색", g_filter, sizeof(g_filter));
    ImGui::Separator();

    GameObject* o = ctx.Selected();
    if (!o && !ctx.selectedAsset.empty()) {
        DrawAssetInspector(ctx, ctx.selectedAsset);
        ImGui::End();
        return;
    }
    if (!o) {
        DrawWorldSettings(ctx, ctx.ActiveWorld());
        ImGui::End();
        return;
    }

    // 헤더: 활성 체크 + 이름 + ID (Unity Inspector 맨 위 줄)
    ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(o->Id())));
    g_editLabel = "활성";
    Edit(ctx, o->active, [](bool& b) { return ImGui::Checkbox("##active", &b); });
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("활성 (끄면 자식까지 그리지도, 갱신하지도 않음)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    g_editLabel = "이름";
    Edit(ctx, o->name, [](std::string& s) { return ImGui::InputText("##name", &s); });
    ImGui::TextDisabled("ID %016" PRIx64 " · 자식 %zu · 컴포넌트 %zu", o->Id(), o->Children().size(), o->Components().size());
    ImGui::Spacing();

    DrawTransform(ctx, *o);
    DrawComponents(ctx, *o);
    ImGui::PopID();
    ImGui::End();
}

} // namespace ce::editor
