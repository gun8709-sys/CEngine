#include "AssetWidgets.h"
#include "EditorContext.h"

#include <string>

namespace ce::editor {

ImU32 AssetTypeColor(AssetType t)
{
    switch (t) {
    case AssetType::Mesh: return IM_COL32(70, 150, 230, 255);
    case AssetType::Skeleton: return IM_COL32(200, 200, 80, 255);
    case AssetType::AnimClip: return IM_COL32(90, 200, 120, 255);
    case AssetType::Sound: return IM_COL32(60, 190, 200, 255);
    case AssetType::Effect: return IM_COL32(230, 120, 60, 255);
    case AssetType::Ensemble: return IM_COL32(180, 110, 220, 255);
    case AssetType::Texture: return IM_COL32(200, 90, 140, 255);
    case AssetType::Material: return IM_COL32(120, 170, 90, 255);
    case AssetType::Video: return IM_COL32(220, 70, 70, 255);
    default: return IM_COL32(120, 120, 120, 255);
    }
}

const char* AssetTypeShort(AssetType t)
{
    switch (t) {
    case AssetType::Mesh: return "M";
    case AssetType::Skeleton: return "Sk";
    case AssetType::AnimClip: return "A";
    case AssetType::Sound: return "S";
    case AssetType::Effect: return "Fx";
    case AssetType::Ensemble: return "En";
    case AssetType::Texture: return "Tx";
    case AssetType::Material: return "Mt";
    case AssetType::Video: return "Vd";
    default: return "?";
    }
}

void DrawAssetIcon(ImDrawList* dl, ImVec2 mn, ImVec2 mx, AssetType t)
{
    dl->AddRectFilled(mn, mx, AssetTypeColor(t), 4.0f);
    dl->AddRect(mn, mx, IM_COL32(0, 0, 0, 120), 4.0f);
    const char* s = AssetTypeShort(t);
    const ImVec2 ts = ImGui::CalcTextSize(s);
    dl->AddText(ImVec2((mn.x + mx.x - ts.x) * 0.5f, (mn.y + mx.y - ts.y) * 0.5f), IM_COL32(255, 255, 255, 235), s);
}

void AssetDragSource(const AssetManager::Entry& e)
{
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        ImGui::SetDragDropPayload(kAssetPayload, e.guid.c_str(), e.guid.size() + 1);
        ImGui::Text("%s  (%s)", e.name.c_str(), AssetTypeName(e.type));
        ImGui::EndDragDropSource();
    }
}

bool AcceptAssetDrop(AssetType type, std::string& outGuid)
{
    bool ok = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* peek = ImGui::GetDragDropPayload(); peek && peek->IsDataType(kAssetPayload)) {
            const std::string guid(static_cast<const char*>(peek->Data));
            const AssetManager::Entry* e = AssetManager::Find(guid);
            if (e && (type == AssetType::Unknown || e->type == type)) {
                if (ImGui::AcceptDragDropPayload(kAssetPayload)) {
                    outGuid = guid;
                    ok = true;
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
    return ok;
}

bool AssetPicker(const char* id, AssetRef& ref, AssetType type)
{
    bool changed = false;
    ImGui::PushID(id);
    const AssetManager::Entry* cur = AssetManager::Find(ref.guid);
    std::string label = cur ? cur->name : (ref.IsSet() ? "(찾을 수 없음)" : "(없음)");
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h, h));
    DrawAssetIcon(ImGui::GetWindowDrawList(), ImVec2(p.x + 1, p.y + 1), ImVec2(p.x + h - 1, p.y + h - 1), type);
    ImGui::SameLine(0, 4);
    if (ImGui::Button((label + "##pick").c_str(), ImVec2(-1, 0))) ImGui::OpenPopup("##assetlist");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s 애셋 — 클릭해서 고르거나 콘텐츠 브라우저에서 끌어다 놓기", AssetTypeName(type));
    std::string dropped;
    if (AcceptAssetDrop(type, dropped) && dropped != ref.guid) {
        ref.guid = dropped;
        changed = true;
    }
    if (ImGui::BeginPopup("##assetlist")) {
        static char filter[64] = "";
        if (ImGui::IsWindowAppearing()) {
            filter[0] = 0;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(240);
        ImGui::InputTextWithHint("##f", "검색...", filter, sizeof(filter));
        if (ImGui::Selectable("(없음)", !ref.IsSet())) {
            changed = ref.IsSet();
            ref.guid.clear();
        }
        for (const AssetManager::Entry& e : AssetManager::Entries()) {
            if (e.type != type) continue;
            if (filter[0] && !SDL_strcasestr(e.name.c_str(), filter)) continue;
            std::string item = e.relDir.empty() ? e.name : e.relDir + "/" + e.name;
            if (ImGui::Selectable((item + "##" + e.guid).c_str(), e.guid == ref.guid) && e.guid != ref.guid) {
                ref.guid = e.guid;
                changed = true;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

} // namespace ce::editor
