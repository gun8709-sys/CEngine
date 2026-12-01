#include "Panels.h"
#include "EditorContext.h"
#include "ce/Components.h"
#include "ce/Ensemble.h"
#include "ce/MediaComponents.h"
#include "ce/Sprite2D.h"
#include "ce/Physics2D.h"
#include "ce/Tilemap2D.h"
#include "ce/Events.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <string>
#include <unordered_set>
#include <vector>

namespace ce::editor {

namespace {

constexpr const char* kDragPayload = "CE_GAMEOBJECT";

struct DropRequest
{
    GameObject* obj = nullptr;
    GameObject* parent = nullptr;
    int         index = -1;
    bool        valid = false;
};

struct HierarchyState
{
    char        filter[128] = "";
    uint64_t    renamingId = 0;
    std::string renameBuffer;
    bool        renameFocus = false;
    DropRequest drop;              // 트리 순회가 끝난 뒤 적용 (순회 중 구조 변경 금지)
    GameObject* contextTarget = nullptr;
    bool        openContext = false;
};

HierarchyState g_h;

bool ContainsCaseInsensitive(const std::string& hay, const char* needle)
{
    if (!needle || !*needle) return true;
    std::string h = hay, n = needle;
    for (char& c : h) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

bool SubtreeMatches(const GameObject& o, const char* filter)
{
    if (ContainsCaseInsensitive(o.name, filter)) return true;
    for (const auto& c : o.Children())
        if (SubtreeMatches(*c, filter)) return true;
    return false;
}

// 오브젝트 종류를 한눈에 — 대표 컴포넌트로 짧은 타입 표시 (UE Outliner 의 Type 열)
const char* TypeLabel(const GameObject& o)
{
    if (o.GetComponent<FirstPersonController>()) return "플레이어";
    if (o.GetComponent<PlatformerController2D>()) return "2D 플레이어";
    if (o.GetComponent<Tilemap>()) return "타일맵";
    if (o.GetComponent<Joint2D>()) return "조인트";
    if (o.GetComponent<TriggerEvent2D>() || o.GetComponent<EventSender>()) return "이벤트 보내기";
    if (o.GetComponent<EventResponse>() && !o.GetComponent<SpriteRenderer>()) return "이벤트 받기";
    if (o.GetComponent<Collectible2D>()) return "수집 아이템";
    if (auto* rb = o.GetComponent<Rigidbody2D>(); rb && rb->bodyType == BodyType2D::Dynamic) return "2D 물리";
    if (o.GetComponent<SpriteRenderer>())
        return (o.GetComponent<BoxCollider>() || o.GetComponent<Collider2D>()) ? "2D 발판" : "스프라이트";
    if (auto* col = o.GetComponent<Collider2D>()) return col->isTrigger ? "트리거" : "2D 충돌체";
    if (o.GetComponent<EnsemblePlayer>()) return "앙상블";
    if (o.GetComponent<ModelRenderer>()) return o.GetComponent<Animator>() ? "캐릭터" : "모델";
    if (o.GetComponent<ParticleSystemComponent>()) return "이펙트";
    if (o.GetComponent<AudioSource>()) return "사운드";
    if (o.GetComponent<CameraComponent>()) return "카메라";
    if (o.GetComponent<DirectionalLight>()) return "조명";
    if (auto* mr = o.GetComponent<MeshRenderer>()) {
        switch (mr->shape) {
        case MeshShape::Cube: return "정육면체";
        case MeshShape::Sphere: return "구";
        case MeshShape::Plane: return "평면";
        case MeshShape::Cylinder: return "원기둥";
        }
    }
    return o.Children().empty() ? "빈 오브젝트" : "그룹";
}

void BeginRename(GameObject& o)
{
    g_h.renamingId = o.Id();
    g_h.renameBuffer = o.name;
    g_h.renameFocus = true;
}

// 펼친 노드만 평탄화한 행 목록 → ImGuiListClipper 로 화면에 보이는 행만 그린다 (수만 개 오브젝트 대응)
std::unordered_set<uint64_t> g_collapsed; // 접힌 노드 (기본은 펼침)
struct Row { GameObject* o; int depth; };

void BuildRows(GameObject& o, int depth, std::vector<Row>& rows, const char* filter)
{
    const bool filtering = filter[0] != 0;
    if (filtering && !SubtreeMatches(o, filter)) return;
    rows.push_back({ &o, depth });
    if (!o.Children().empty() && (filtering || !g_collapsed.count(o.Id())))
        for (const auto& ch : o.Children()) BuildRows(*ch, depth + 1, rows, filter);
}

void DrawRow(EditorContext& ctx, World& world, GameObject& o, int depth)
{
    const bool filtering = g_h.filter[0] != 0;
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + depth * ImGui::GetStyle().IndentSpacing);
    ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(o.Id())));

    const bool selected = ctx.SelectedId() == o.Id();
    const bool leaf = o.Children().empty();
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAllColumns |
                               ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;
    if (leaf) flags |= ImGuiTreeNodeFlags_Leaf;
    else ImGui::SetNextItemOpen(filtering || !g_collapsed.count(o.Id()), ImGuiCond_Always);

    const bool activeInHierarchy = o.IsActiveInHierarchy();
    if (!activeInHierarchy) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));

    const bool renaming = g_h.renamingId == o.Id();
    const bool open = ImGui::TreeNodeEx("##node", flags, "%s", renaming ? "" : o.name.c_str());
    const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
    if (ImGui::IsItemToggledOpen() && !filtering) {
        if (open) g_collapsed.erase(o.Id());
        else g_collapsed.insert(o.Id());
    }

    // 선택 (펼침 화살표 클릭은 제외)
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) ctx.Select(&o);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        ctx.Select(&o);
        ctx.focusRequested = true;
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        ctx.Select(&o);
        g_h.contextTarget = &o;
        g_h.openContext = true;
    }

    // 드래그 시작
    if (ImGui::BeginDragDropSource()) {
        const uint64_t id = o.Id();
        ImGui::SetDragDropPayload(kDragPayload, &id, sizeof(id));
        ImGui::Text("%s", o.name.c_str());
        ImGui::TextDisabled("위·아래 가장자리: 형제 순서 / 가운데: 자식으로");
        ImGui::EndDragDropSource();
    }
    // 드롭: 행의 위 25% → 앞에, 아래 25% → 뒤에, 가운데 → 자식으로 (Unity 방식)
    if (ImGui::BeginDragDropTarget()) {
        const float y = ImGui::GetMousePos().y;
        const float h = rowMax.y - rowMin.y;
        const int zone = y < rowMin.y + h * 0.25f ? 0 : (y > rowMax.y - h * 0.25f ? 2 : 1);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 col = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
        const float x0 = ImGui::GetWindowPos().x, x1 = x0 + ImGui::GetWindowWidth();
        if (zone == 0) dl->AddLine(ImVec2(x0, rowMin.y), ImVec2(x1, rowMin.y), col, 2.0f);
        else if (zone == 2) dl->AddLine(ImVec2(x0, rowMax.y), ImVec2(x1, rowMax.y), col, 2.0f);
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragPayload, zone != 1 ? ImGuiDragDropFlags_AcceptNoDrawDefaultRect : 0)) {
            uint64_t id = 0;
            std::memcpy(&id, p->Data, sizeof(id));
            GameObject* dragged = world.Find(id);
            if (dragged && dragged != &o) {
                g_h.drop.obj = dragged;
                if (zone == 1) {
                    g_h.drop.parent = &o;
                    g_h.drop.index = -1;
                } else {
                    g_h.drop.parent = o.Parent();
                    g_h.drop.index = world.SiblingIndex(&o) + (zone == 2 ? 1 : 0);
                }
                g_h.drop.valid = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    // 이름 바꾸기 (F2 / 메뉴)
    if (renaming) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        if (g_h.renameFocus) {
            ImGui::SetKeyboardFocusHere();
            g_h.renameFocus = false;
        }
        const bool enter = ImGui::InputText("##rename", &g_h.renameBuffer, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (enter || (ImGui::IsItemDeactivated() && !ImGui::IsKeyPressed(ImGuiKey_Escape))) {
            if (!g_h.renameBuffer.empty() && g_h.renameBuffer != o.name) {
                ctx.BeginChange("이름 바꾸기: " + o.name + " → " + g_h.renameBuffer);
                o.name = g_h.renameBuffer;
                ctx.MarkDirty();
            }
            g_h.renamingId = 0;
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            g_h.renamingId = 0;
        }
    }

    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", TypeLabel(o));
    if (!activeInHierarchy) ImGui::PopStyleColor();

    ImGui::PopID();
}

} // namespace

void DrawCreateObjectMenuItems(EditorContext& ctx, GameObject* parent)
{
    if (ImGui::MenuItem("빈 오브젝트")) ctx.CreateObject(CreateKind::Empty, parent);
    ImGui::Separator();
    if (ImGui::MenuItem("정육면체")) ctx.CreateObject(CreateKind::Cube, parent);
    if (ImGui::MenuItem("구")) ctx.CreateObject(CreateKind::Sphere, parent);
    if (ImGui::MenuItem("평면")) ctx.CreateObject(CreateKind::Plane, parent);
    if (ImGui::MenuItem("원기둥")) ctx.CreateObject(CreateKind::Cylinder, parent);
    ImGui::Separator();
    if (ImGui::MenuItem("방향광")) ctx.CreateObject(CreateKind::Light, parent);
    if (ImGui::MenuItem("카메라")) ctx.CreateObject(CreateKind::Camera, parent);
    if (ImGui::MenuItem("1인칭 플레이어")) ctx.CreateObject(CreateKind::Player, parent);
    if (ImGui::BeginMenu("2D")) {
        if (ImGui::MenuItem("스프라이트")) ctx.CreateObject(CreateKind::Sprite, parent);
        if (ImGui::MenuItem("2D 플레이어 (플랫포머)")) ctx.CreateObject(CreateKind::Player2D, parent);
        if (ImGui::MenuItem("2D 카메라 (직교 + 따라가기)")) ctx.CreateObject(CreateKind::Camera2D, parent);
        if (ImGui::MenuItem("발판 (스프라이트 + 충돌체)")) ctx.CreateObject(CreateKind::Ground2D, parent);
        ImGui::Separator();
        if (ImGui::MenuItem("물리 상자")) ctx.CreateObject(CreateKind::Crate2D, parent);
        if (ImGui::MenuItem("물리 공")) ctx.CreateObject(CreateKind::Ball2D, parent);
        if (ImGui::MenuItem("트리거 영역")) ctx.CreateObject(CreateKind::Trigger2D, parent);
        ImGui::Separator();
        if (ImGui::MenuItem("타일맵 (칠하기 + 충돌체)")) ctx.CreateObject(CreateKind::Tilemap2D, parent);
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::BeginMenu("UI")) {
        if (ImGui::MenuItem("캔버스")) ctx.CreateObject(CreateKind::UICanvas, parent);
        if (ImGui::MenuItem("패널 (이미지)")) ctx.CreateObject(CreateKind::UIPanel, parent);
        if (ImGui::MenuItem("텍스트")) ctx.CreateObject(CreateKind::UIText, parent);
        if (ImGui::MenuItem("버튼")) ctx.CreateObject(CreateKind::UIButton, parent);
        if (ImGui::MenuItem("진행 막대")) ctx.CreateObject(CreateKind::UIProgressBar, parent);
        ImGui::EndMenu();
    }
}

void DrawHierarchyPanel(bool* open, EditorContext& ctx)
{
    if (!ImGui::Begin(kHierarchyWindow, open)) {
        ImGui::End();
        return;
    }
    World& world = ctx.ActiveWorld();

    // 상단: + 생성 / 검색
    if (ImGui::Button("+")) ImGui::OpenPopup("##CreatePopup");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("게임 오브젝트 생성 (선택 오브젝트의 자식이 아닌 루트에 생성)");
    if (ImGui::BeginPopup("##CreatePopup")) {
        DrawCreateObjectMenuItems(ctx, nullptr);
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##HierarchySearch", "검색...", g_h.filter, sizeof(g_h.filter));

    // 씬 이름 줄 (Unity 하이어라키 맨 위 씬 항목)
    {
        const bool pie = ctx.IsPlayingInEditor();
        ImGui::PushStyleColor(ImGuiCol_Text, pie ? ImVec4(1.0f, 0.7f, 0.35f, 1) : ImVec4(0.85f, 0.85f, 0.85f, 1));
        ImGui::Text("%s%s%s", world.name.c_str(), ctx.IsDirty() && !pie ? " *" : "", pie ? "  (플레이 중)" : "");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextDisabled("· 오브젝트 %zu개", world.ObjectCount());
    }

    // 이름 바꾸기 요청 (F2)
    if (ctx.renameRequestId) {
        if (GameObject* o = world.Find(ctx.renameRequestId)) BeginRename(*o);
        ctx.renameRequestId = 0;
    }

    g_h.drop = {};
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("##HierarchyTable", 2, tf, ImGui::GetContentRegionAvail())) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("이름", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("종류", ImGuiTableColumnFlags_WidthFixed, 80.0f * ImGui::GetStyle().FontScaleDpi);
        ImGui::TableHeadersRow();
        static std::vector<Row> s_rows;
        s_rows.clear();
        for (const auto& r : world.Roots()) BuildRows(*r, 0, s_rows, g_h.filter);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(s_rows.size()));
        // 이름 바꾸기 중인 행은 화면 밖이어도 입력이 끊기지 않게 포함
        for (int ri = 0; ri < static_cast<int>(s_rows.size()); ++ri)
            if (s_rows[ri].o->Id() == g_h.renamingId) clipper.IncludeItemByIndex(ri);
        while (clipper.Step())
            for (int ri = clipper.DisplayStart; ri < clipper.DisplayEnd; ++ri) DrawRow(ctx, world, *s_rows[ri].o, s_rows[ri].depth);

        // 빈 공간: 클릭하면 선택 해제, 드롭하면 루트 맨 뒤로, 우클릭하면 생성 메뉴
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const float rest = std::max(ImGui::GetContentRegionAvail().y, ImGui::GetFrameHeight() * 2.0f);
        ImGui::InvisibleButton("##empty", ImVec2(-1, rest));
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) ctx.Select(nullptr);
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragPayload)) {
                uint64_t id = 0;
                std::memcpy(&id, p->Data, sizeof(id));
                if (GameObject* dragged = world.Find(id)) g_h.drop = { dragged, nullptr, -1, true };
            }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            ctx.Select(nullptr);
            g_h.contextTarget = nullptr;
            g_h.openContext = true;
        }
        ImGui::EndTable();
    }

    // 우클릭 메뉴
    if (g_h.openContext) {
        ImGui::OpenPopup("##HierarchyContext");
        g_h.openContext = false;
    }
    if (ImGui::BeginPopup("##HierarchyContext")) {
        GameObject* target = g_h.contextTarget ? world.Find(ctx.SelectedId()) : nullptr;
        if (target) {
            ImGui::TextDisabled("%s", target->name.c_str());
            ImGui::Separator();
            if (ImGui::BeginMenu("자식 생성")) {
                DrawCreateObjectMenuItems(ctx, target);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("이름 바꾸기", "F2")) BeginRename(*target);
            if (ImGui::MenuItem("복제", "Ctrl+D")) ctx.DuplicateSelected();
            if (ImGui::MenuItem("복사", "Ctrl+C")) ctx.CopySelected();
            if (ImGui::MenuItem("붙여넣기", "Ctrl+V", false, ctx.HasClipboard())) ctx.Paste();
            if (ImGui::MenuItem("초점 맞추기", "F")) ctx.focusRequested = true;
            if (ImGui::MenuItem("루트로 꺼내기", nullptr, false, target->Parent() != nullptr)) ctx.Reparent(target, nullptr, -1);
            if (ImGui::MenuItem(target->active ? "비활성화" : "활성화")) {
                ctx.BeginChange(std::string(target->active ? "비활성화: " : "활성화: ") + target->name);
                target->active = !target->active;
                ctx.MarkDirty();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("삭제", "Delete")) ctx.DeleteSelected();
        } else {
            DrawCreateObjectMenuItems(ctx, nullptr);
            ImGui::Separator();
            if (ImGui::MenuItem("붙여넣기", "Ctrl+V", false, ctx.HasClipboard())) ctx.Paste();
        }
        ImGui::EndPopup();
    }

    // 드롭 적용 (트리 순회 후)
    if (g_h.drop.valid) {
        ctx.Reparent(g_h.drop.obj, g_h.drop.parent, g_h.drop.index);
        g_h.drop = {};
    }
    ImGui::End();
}

} // namespace ce::editor
