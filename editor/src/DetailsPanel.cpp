#include "Panels.h"
#include "EditorContext.h"
#include "ce/Components.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <cinttypes>
#include <cmath>
#include <memory>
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
template <class T, class F>
bool Edit(EditorContext& ctx, T& field, F&& widget)
{
    const T before = field;
    const bool changed = widget(field);
    const ImGuiID id = ImGui::GetItemID();
    if (changed && ctx.ActiveEditId() != id) {
        const T after = field;
        field = before;
        ctx.BeginChange();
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
            ctx.BeginChange();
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
    case PropertyType::Color:
        changed = Edit(ctx, p.Get<Color>(&obj), [](Color& c) {
            return ImGui::ColorEdit4("##p", c.Data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar);
        });
        break;
    case PropertyType::String:
        changed = Edit(ctx, p.Get<std::string>(&obj), [](std::string& s) { return ImGui::InputText("##p", &s); });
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
        switch (p.type) {
        case PropertyType::Bool:   p.Get<bool>(&c) = p.Get<bool>(fresh.get()); break;
        case PropertyType::Int:
        case PropertyType::Enum:   p.Get<int>(&c) = p.Get<int>(fresh.get()); break;
        case PropertyType::Float:  p.Get<float>(&c) = p.Get<float>(fresh.get()); break;
        case PropertyType::Vec3:   p.Get<Vec3>(&c) = p.Get<Vec3>(fresh.get()); break;
        case PropertyType::Color:  p.Get<Color>(&c) = p.Get<Color>(fresh.get()); break;
        case PropertyType::String: p.Get<std::string>(&c) = p.Get<std::string>(fresh.get()); break;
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
                ctx.BeginChange();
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
        ctx.BeginChange();
        o.MoveComponent(toMove, moveTo);
        ctx.MarkDirty();
    }
    if (toRemove) {
        ctx.BeginChange();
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
                ctx.BeginChange();
                o.AddComponent(*t);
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
    LabelCell("배경(하늘)색", nullptr);
    Edit(ctx, w.backgroundColor, [](Color& c) { return ImGui::ColorEdit3("##bg", c.Data(), ImGuiColorEditFlags_Float); });
    LabelCell("주변광", "그림자 쪽 밝기");
    Edit(ctx, w.ambientColor, [](Color& c) { return ImGui::ColorEdit3("##amb", c.Data(), ImGuiColorEditFlags_Float); });
    LabelCell("KillZ", "플레이어가 이 높이 아래로 떨어지면 시작 위치로");
    Edit(ctx, w.killZ, [](float& f) { return ImGui::DragFloat("##killz", &f, 0.5f); });
    ImGui::EndTable();
}

} // namespace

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
    if (!o) {
        DrawWorldSettings(ctx, ctx.ActiveWorld());
        ImGui::End();
        return;
    }

    // 헤더: 활성 체크 + 이름 + ID (Unity Inspector 맨 위 줄)
    ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(o->Id())));
    Edit(ctx, o->active, [](bool& b) { return ImGui::Checkbox("##active", &b); });
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("활성 (끄면 자식까지 그리지도, 갱신하지도 않음)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    Edit(ctx, o->name, [](std::string& s) { return ImGui::InputText("##name", &s); });
    ImGui::TextDisabled("ID %016" PRIx64 " · 자식 %zu · 컴포넌트 %zu", o->Id(), o->Children().size(), o->Components().size());
    ImGui::Spacing();

    DrawTransform(ctx, *o);
    DrawComponents(ctx, *o);
    ImGui::PopID();
    ImGui::End();
}

} // namespace ce::editor
