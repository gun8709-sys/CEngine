#include "Panels.h"
#include "EditorContext.h"
#include "EditorViewportClient.h"
#include "ViewportRenderer.h"
#include "AssetWidgets.h"
#include "HotReload.h"
#include "EngineSettings.h"
#include "ce/Components.h"
#include "ce/InputSim.h"
#include "ce/MediaComponents.h"
#include "ce/Sprite2D.h"
#include "ce/Tilemap2D.h"
#include "ce/Log.h"

#include "imgui.h"
#include "ImGuizmo.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace ce::editor {

namespace {
void DrawCompileButton(EditorContext& ctx);

// ─── 피킹: 마우스 광선과 오브젝트 경계 상자 교차 ────────────────────────────

bool RayAabb(const Vec3& o, const Vec3& d, const Vec3& mn, const Vec3& mx, float& tHit)
{
    float t0 = 0.0f, t1 = 1e30f;
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d[i]) < 1e-12f) {
            if (o[i] < mn[i] || o[i] > mx[i]) return false;
            continue;
        }
        float a = (mn[i] - o[i]) / d[i], b = (mx[i] - o[i]) / d[i];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) return false;
    }
    tHit = t0;
    return true;
}

// 메시가 없는 오브젝트(빛·카메라·빈 오브젝트)도 아이콘 크기만큼 집을 수 있게
void PickBounds(const GameObject& o, Vec3& mn, Vec3& mx, bool& localSpace)
{
    if (auto* mr = o.GetComponent<MeshRenderer>(); mr && mr->enabled) {
        mr->LocalBounds(mn, mx);
        localSpace = true;
        return;
    }
    if (auto* md = o.GetComponent<ModelRenderer>(); md && md->enabled && md->mesh.IsSet()) {
        md->LocalBounds(mn, mx);
        localSpace = true;
        return;
    }
    for (const auto& c : o.Components()) // 스프라이트 등 그 밖의 그리는 컴포넌트
        if (c->enabled && c->GetLocalBounds(mn, mx)) {
            localSpace = true;
            return;
        }
    localSpace = false;
    const Vec3 p = o.WorldPosition();
    if (auto* fpc = o.GetComponent<FirstPersonController>()) {
        mn = p - Vec3{ fpc->radius, 0, fpc->radius };
        mx = p + Vec3{ fpc->radius, fpc->height, fpc->radius };
        return;
    }
    const float r = 0.35f;
    mn = p - Vec3{ r, r, r };
    mx = p + Vec3{ r, r, r };
}

GameObject* Pick(World& world, const Camera& cam, float aspect, float u, float v, Vec3* outHit = nullptr)
{
    const float x = u * 2.0f - 1.0f, y = 1.0f - v * 2.0f;
    const Mat4 inv = cam.ViewProjMatrix(aspect).Inverse();
    const Vec3 nearP = inv.TransformPoint({ x, y, 0.0f });
    const Vec3 farP = inv.TransformPoint({ x, y, 1.0f });
    const Vec3 dir = Normalize(farP - nearP);

    GameObject* best = nullptr;
    float bestT = 1e30f;
    int bestPrio = INT_MIN;
    world.ForEach([&](GameObject& o) {
        if (!o.active) return false;
        Vec3 mn, mx;
        bool local = false;
        PickBounds(o, mn, mx, local);
        float t = 0.0f;
        bool hit;
        if (local) {
            // 광선을 로컬 공간으로 옮겨 검사 (방향은 정규화하지 않아 t 가 월드 거리와 같다)
            const Mat4 invM = o.WorldMatrix().Inverse();
            hit = RayAabb(invM.TransformPoint(nearP), invM.TransformDir(dir), mn, mx, t);
        } else {
            hit = RayAabb(nearP, dir, mn, mx, t);
            t += 0.01f; // 같은 거리면 메시 우선
        }
        // 같은 평면의 2D 스프라이트끼리는 위에 그려지는 것(그리기 순서 큰 것, 같으면 계층 뒤쪽)을 고른다
        const auto* spr = o.GetComponent<SpriteRenderer>();
        const int prio = spr ? spr->sortingOrder : INT_MIN;
        if (hit && (t < bestT - 1e-4f || (std::fabs(t - bestT) <= 1e-4f && prio >= bestPrio))) {
            bestT = t;
            bestPrio = prio;
            best = &o;
        }
        return true;
    });
    if (best && outHit) *outHit = nearP + dir * bestT;
    return best;
}

// 충돌체 외곽선(굵은 선) 클릭 후보: 마우스가 선 굵기 안(+여유)에 있는 가장 가까운 선
struct LineHit
{
    GameObject* obj = nullptr;
    float       dist = 1e30f; // 선 중심까지 렌더 픽셀
    float       ndcZ = 1.0f;  // 가장 가까운 점의 깊이
};
LineHit PickCollisionLine(World& world, const Camera& cam, float px, float py, float rw, float rh, float widthPx, bool showMeshColliders,
                          float pixelScale)
{
    const Mat4 viewProj = cam.ViewProjMatrix(rw / rh); // 렌더와 같은 가로세로 비
    const float tolerance = std::max(widthPx * 0.5f + 3.0f * pixelScale, 5.0f * pixelScale); // 렌더 픽셀 (여유는 화면 픽셀 기준)
    static DebugLines s_tmp;
    LineHit best;
    best.dist = tolerance;
    world.ForEach([&](GameObject& o) {
        if (!o.active) return false;
        for (const auto& c : o.Components()) {
            if (!c->enabled || !c->IsCollisionGizmo()) continue;
            s_tmp.Clear();
            s_tmp.collisionWidth = widthPx;
            s_tmp.showMeshColliders = showMeshColliders;
            c->DrawGizmos(s_tmp, false); // 선택 여부와 무관한 외곽선만 (다각형 조각 나눔선 등 제외)
            const auto test = [&](const ThickLine& l) {
                float z = 1.0f;
                const float d = ThickLineScreenDistance(l, viewProj, rw, rh, px, py, &z);
                if (d <= best.dist) {
                    best.dist = d;
                    best.ndcZ = z;
                    best.obj = &o;
                }
            };
            for (const ThickLine& l : s_tmp.thickDepth) test(l);
            for (const ThickLine& l : s_tmp.thickOverlay) test(l);
            if (widthPx <= 1.0f) // 굵기 1 이하면 충돌선이 보통 선으로 들어간다
                for (const auto* v : { &s_tmp.depthTested, &s_tmp.overlay })
                    for (size_t i = 0; i + 1 < v->size(); i += 2)
                        test({ { (*v)[i].x, (*v)[i].y, (*v)[i].z }, { (*v)[i + 1].x, (*v)[i + 1].y, (*v)[i + 1].z }, {}, 1.0f });
        }
        return true;
    });
    return best;
}

// 화면 중앙 광선이 바닥(y=0)과 만나는 점 — 새 오브젝트 놓을 자리
Vec3 ComputeSpawnPoint(const Camera& cam)
{
    const Vec3 p = cam.Position(), f = cam.ForwardVec();
    if (f.y < -0.05f) {
        const float t = -p.y / f.y;
        if (t > 0.0f && t < 40.0f) return p + f * t;
    }
    Vec3 q = p + f * 8.0f;
    q.y = std::max(q.y, 0.0f);
    return q;
}

// 툴바 토글 버튼 (선택 상태면 강조색)
bool ToolButton(const char* label, bool active, const char* tooltip = nullptr)
{
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(label);
    if (active) ImGui::PopStyleColor();
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);
    return pressed;
}

void DrawToolbar(EditorContext& ctx)
{
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 4));
    if (ToolButton("이동", ctx.gizmoOp == GizmoOp::Translate, "이동 기즈모 (W)")) ctx.gizmoOp = GizmoOp::Translate;
    ImGui::SameLine();
    if (ToolButton("회전", ctx.gizmoOp == GizmoOp::Rotate, "회전 기즈모 (E)")) ctx.gizmoOp = GizmoOp::Rotate;
    ImGui::SameLine();
    if (ToolButton("스케일", ctx.gizmoOp == GizmoOp::Scale, "스케일 기즈모 (R)")) ctx.gizmoOp = GizmoOp::Scale;
    ImGui::SameLine();
    if (ToolButton(ctx.gizmoLocal ? "로컬" : "월드", false, "기즈모 좌표계 전환 (로컬/월드)")) ctx.gizmoLocal = !ctx.gizmoLocal;
    ImGui::SameLine();
    if (ToolButton("스냅", ctx.snapEnabled, "격자 스냅 켜기/끄기 (우클릭: 간격 설정)")) ctx.snapEnabled = !ctx.snapEnabled;
    if (ImGui::BeginPopupContextItem("##SnapSettings")) {
        ImGui::SetNextItemWidth(120);
        ImGui::DragFloat("이동 간격(m)", &ctx.snapTranslate, 0.05f, 0.01f, 100.0f, "%.2f");
        ImGui::SetNextItemWidth(120);
        ImGui::DragFloat("회전 간격(도)", &ctx.snapRotate, 0.5f, 1.0f, 180.0f, "%.0f");
        ImGui::SetNextItemWidth(120);
        ImGui::DragFloat("스케일 간격", &ctx.snapScale, 0.01f, 0.01f, 10.0f, "%.2f");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ToolButton("2D", ctx.view2D, "2D 보기: XY 평면을 정면 직교로 (우클릭·가운데 끌기 이동, 휠 확대)")) ctx.view2D = !ctx.view2D;
    ImGui::SameLine();
    if (ToolButton("격자", ctx.showGrid, "바닥 격자 표시")) ctx.showGrid = !ctx.showGrid;
    ImGui::SameLine();
    if (ToolButton("아이콘", ctx.showGizmoIcons, "빛·카메라·충돌체 등 보조선 표시")) ctx.showGizmoIcons = !ctx.showGizmoIcons;
    const float toolsEnd = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x; // 왼쪽 도구 끝 (플레이 컨트롤이 겹치지 않게)

    // 가운데: 플레이 컨트롤
    const float playWidth = (HotReload::GetStatus().state != HotReload::State::Unavailable ? 470.0f : 330.0f) * ImGui::GetStyle().FontScaleDpi; // + 컴파일 버튼
    const float center = (ImGui::GetWindowContentRegionMax().x - playWidth) * 0.5f;
    ImGui::SameLine(std::max(center, toolsEnd + 16.0f));
    DrawPlayControls(ctx);
    DrawCompileButton(ctx);
    ImGui::PopStyleVar();
}

// ─── 타일 칠하기 ─────────────────────────────────────────────────────────────
// 마우스 아래 칸 = 카메라 광선과 타일맵 평면(오브젝트 로컬 z=0)의 교점. 한 번의 누르기~떼기 = 실행 취소 한 단위
void TilePaintInViewport(EditorContext& ctx, Tilemap& tm, const Camera& cam, float aspect, ImVec2 origin, ImVec2 avail, bool hovered,
                         ImDrawList* dl)
{
    static bool s_stroke = false;
    static bool s_erase = false;
    static int  s_lastX = 0, s_lastY = 0, s_startX = 0, s_startY = 0;
    static uint64_t s_historyGen = 0;
    static uint64_t s_ownerId = 0;
    static int      s_lastFrame = -1;
    if (s_historyGen != ctx.HistoryGeneration()) { // 끌기 도중 실행 취소 → 끌기 끝
        s_historyGen = ctx.HistoryGeneration();
        s_stroke = false;
    }
    // 지난 프레임에 불리지 않았거나(칠하던 타일맵이 지워짐·선택 해제) 다른 타일맵이면 끌기 끝 — 옛 시작점으로 칠하지 않게
    const int frame = ImGui::GetFrameCount();
    if (s_lastFrame != frame - 1 || s_ownerId != tm.Owner()->Id()) s_stroke = false;
    s_lastFrame = frame;
    s_ownerId = tm.Owner()->Id();
    const Mat4 world = tm.Owner()->WorldMatrix();
    const Mat4 viewProj = cam.ViewProjMatrix(aspect);
    const ImGuiIO& io = ImGui::GetIO();

    // 마우스 → 칸
    int cx = 0, cy = 0;
    bool onPlane = false;
    {
        const ImVec2 mp = ImGui::GetMousePos();
        const float x = (mp.x - origin.x) / avail.x * 2.0f - 1.0f, y = 1.0f - (mp.y - origin.y) / avail.y * 2.0f;
        const Mat4 inv = viewProj.Inverse();
        const Vec3 n0 = inv.TransformPoint({ x, y, 0.0f }), n1 = inv.TransformPoint({ x, y, 1.0f });
        const Vec3 d = n1 - n0;
        const Vec3 p0 = world.GetTranslation();
        const Vec3 nz = Normalize(world.GetAxis(2));
        const float denom = Dot(d, nz);
        if (std::fabs(denom) > 1e-6f) {
            const float t = Dot(p0 - n0, nz) / denom;
            const Vec3 hit = n0 + d * t;
            const Vec3 local = world.Inverse().TransformPoint(hit);
            tm.CellAt(local.x, local.y, cx, cy);
            onPlane = t >= 0.0f;
        }
    }
    const auto toScreen = [&](float lx, float ly) {
        const Vec3 c = viewProj.TransformPoint(world.TransformPoint({ lx, ly, 0.0f }));
        return ImVec2(origin.x + (c.x * 0.5f + 0.5f) * avail.x, origin.y + (0.5f - c.y * 0.5f) * avail.y);
    };
    const auto drawCells = [&](int x0, int y0, int x1, int y1, ImU32 col) {
        if (x0 > x1) std::swap(x0, x1);
        if (y0 > y1) std::swap(y0, y1);
        const float cs = tm.cellSize;
        const ImVec2 a = toScreen(static_cast<float>(x0) * cs, static_cast<float>(y0) * cs);
        const ImVec2 b = toScreen(static_cast<float>(x1 + 1) * cs, static_cast<float>(y0) * cs);
        const ImVec2 c = toScreen(static_cast<float>(x1 + 1) * cs, static_cast<float>(y1 + 1) * cs);
        const ImVec2 d = toScreen(static_cast<float>(x0) * cs, static_cast<float>(y1 + 1) * cs);
        dl->AddQuadFilled(a, b, c, d, (col & 0x00ffffffu) | 0x40000000u);
        dl->AddQuad(a, b, c, d, col, 2.0f);
    };

    const bool erase = ctx.tileTool == TileTool::Erase || io.KeyShift;
    // 자동 타일: 칠할 지형 (다른 타일맵에서 고른 지형·지워진 지형이면 -1). 지형이 하나라도 있으면
    // 일반 타일을 칠하거나 지울 때도 이웃 지형 칸을 다시 맞춘다
    const int  terrain = ctx.TileTerrainFor(tm);
    const bool hasTerrains = !tm.Terrains().empty();
    const auto paintCell = [&](int x, int y, bool eraseCell) -> bool {
        if (!hasTerrains) return tm.SetTile(x, y, eraseCell ? -1 : ctx.tileBrush);
        const bool useTerrain = terrain >= 0 && !eraseCell;
        return tm.PaintCells({ { x, y, eraseCell ? -1 : useTerrain ? terrain : ctx.tileBrush, useTerrain } }) > 0;
    };
    const auto paintRect = [&](int x0, int y0, int x1, int y1, bool eraseRect) -> bool {
        if (hasTerrains && (eraseRect || terrain >= 0)) return tm.FillRectTerrain(x0, y0, x1, y1, eraseRect ? -1 : terrain) > 0;
        bool changed = tm.FillRect(x0, y0, x1, y1, eraseRect ? -1 : ctx.tileBrush) > 0;
        if (changed && hasTerrains)
            tm.RefreshTerrain(std::min(x0, x1) - 1, std::min(y0, y1) - 1, std::max(x0, x1) + 1, std::max(y0, y1) + 1);
        return changed;
    };
    if (hovered && onPlane && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        if (io.KeyCtrl) { // 스포이트 — 자동 타일 모드면 칸의 지형을, 아니면 타일 번호를 고른다
            const int t = tm.GetTile(cx, cy);
            if (t >= 0) {
                if (terrain >= 0 && tm.TerrainOfTile(t) >= 0) ctx.SetTileTerrain(&tm, tm.TerrainOfTile(t));
                else {
                    ctx.tileBrush = t;
                    ctx.SetTileTerrain(nullptr, -1);
                }
                if (ctx.tileTool == TileTool::Erase) ctx.tileTool = TileTool::Brush;
            }
        } else {
            ctx.BeginChange(erase ? "타일 지우기" : ctx.tileTool == TileTool::Rect ? "타일 사각형 칠하기" : "타일 칠하기");
            s_stroke = true;
            s_erase = erase;
            s_startX = s_lastX = cx;
            s_startY = s_lastY = cy;
            if (ctx.tileTool != TileTool::Rect && paintCell(cx, cy, erase)) ctx.MarkDirty();
        }
    }
    if (s_stroke) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (ctx.tileTool == TileTool::Rect) {
                drawCells(s_startX, s_startY, cx, cy, s_erase ? IM_COL32(255, 90, 80, 255) : IM_COL32(255, 200, 40, 255));
            } else if (cx != s_lastX || cy != s_lastY) {
                // 빠르게 끌어도 칸이 비지 않게 직선으로 잇는다 (브레젠험)
                int x = s_lastX, y = s_lastY;
                const int dx = std::abs(cx - x), dy = -std::abs(cy - y), sx = x < cx ? 1 : -1, sy = y < cy ? 1 : -1;
                int err = dx + dy;
                bool changed = false;
                for (int guard = 0; guard < 4096; ++guard) {
                    changed |= paintCell(x, y, s_erase);
                    if (x == cx && y == cy) break;
                    const int e2 = 2 * err;
                    if (e2 >= dy) { err += dy; x += sx; }
                    if (e2 <= dx) { err += dx; y += sy; }
                }
                if (changed) ctx.MarkDirty();
                s_lastX = cx;
                s_lastY = cy;
            }
        } else {
            if (ctx.tileTool == TileTool::Rect && paintRect(s_startX, s_startY, cx, cy, s_erase)) ctx.MarkDirty();
            s_stroke = false;
        }
    }
    if (hovered && onPlane && !s_stroke) drawCells(cx, cy, cx, cy, erase ? IM_COL32(255, 90, 80, 255) : IM_COL32(255, 255, 255, 220));

    // 안내
    const char* toolName = ctx.tileTool == TileTool::Brush ? "브러시" : ctx.tileTool == TileTool::Erase ? "지우개" : "사각형";
    char what[96];
    if (const int tt = ctx.TileTerrainFor(tm); tt >= 0) SDL_snprintf(what, sizeof(what), "자동 타일 '%s'", tm.Terrains()[static_cast<size_t>(tt)].name.c_str());
    else SDL_snprintf(what, sizeof(what), "타일 %d", ctx.tileBrush);
    char hint[260];
    SDL_snprintf(hint, sizeof(hint), "타일 칠하기 (%s · %s) — 왼쪽 칠하기 · Shift 지우기 · Ctrl+클릭 스포이트 · 칸 (%d, %d)", toolName, what, cx, cy);
    const ImVec2 ts = ImGui::CalcTextSize(hint);
    const ImVec2 p(origin.x + (avail.x - ts.x) * 0.5f, origin.y + 30.0f);
    dl->AddRectFilled(ImVec2(p.x - 8, p.y - 3), ImVec2(p.x + ts.x + 8, p.y + ts.y + 3), IM_COL32(20, 60, 110, 200), 4.0f);
    dl->AddText(p, IM_COL32(255, 255, 255, 255), hint);
}

// 핫 리로드 컴파일 버튼 (UE 툴바 Compile 대응). C++ 프로젝트 에디터에서만 보인다
void DrawCompileButton(EditorContext& ctx)
{
    const HotReload::Status& hr = HotReload::GetStatus();
    if (hr.state == HotReload::State::Unavailable) return;
    ImGui::SameLine();
    const bool compiling = hr.state == HotReload::State::Compiling;
    ImVec4 col = ImGui::GetStyleColorVec4(ImGuiCol_Button);
    if (compiling) col = ImVec4(0.55f, 0.45f, 0.10f, 1);
    else if (hr.state == HotReload::State::Failed) col = ImVec4(0.55f, 0.16f, 0.14f, 1);
    else if (hr.sourcesChanged) col = ImVec4(0.45f, 0.38f, 0.12f, 1);
    ImGui::PushStyleColor(ImGuiCol_Button, col);
    static const char* kSpin[] = { "|", "/", "-", "\\" };
    char label[64];
    if (compiling) SDL_snprintf(label, sizeof(label), "%s 컴파일 중###HotReloadCompile", kSpin[(SDL_GetTicks() / 120) % 4]);
    else SDL_snprintf(label, sizeof(label), "%s컴파일###HotReloadCompile", hr.liveCoding ? "● " : "");
    ImGui::BeginDisabled(compiling);
    if (ImGui::Button(label)) HotReload::Compile("툴바");
    ImGui::EndDisabled();
    ImGui::PopStyleColor();
    ctx.uiRects["hot_reload_compile"] = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y };
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("C++ 모듈 컴파일 + 핫 리로드 (Ctrl+Alt+F11)\n라이브 코딩: %s\n%s%s", hr.liveCoding ? "켬 (●, 소스 저장 시 자동)" : "끔",
                          hr.message.c_str(), hr.sourcesChanged ? "\n소스가 바뀌었습니다" : "");
    ImGui::SameLine(0, 2);
    if (ImGui::Button("▼###HotReloadMenu")) ImGui::OpenPopup("##HotReloadPopup");
    if (ImGui::BeginPopup("##HotReloadPopup")) {
        bool live = hr.liveCoding;
        if (ImGui::Checkbox("라이브 코딩 (소스 저장 시 자동 컴파일·적용)", &live)) HotReload::SetLiveCoding(live);
        ImGui::TextDisabled("적용 %d회 · 마지막 빌드 %.1f초", hr.reloadCount, hr.lastBuildSeconds);
        ImGui::TextDisabled("모듈 클래스: %d개", static_cast<int>(hr.moduleTypes.size()));
        for (const std::string& t : hr.moduleTypes) ImGui::BulletText("%s", t.c_str());
        ImGui::EndPopup();
    }
}

} // namespace

void DrawPlayControls(EditorContext& ctx)
{
    const bool pie = ctx.IsPlayingInEditor();
    const bool external = ctx.ExternalProcessCount() > 0;

    if (!pie) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.42f, 0.18f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.55f, 0.24f, 1));
        if (ImGui::Button("▶ 플레이")) ctx.Play();
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s 로 플레이 (Alt+P)\n오른쪽 ▼ 에서 플레이 방식 선택", PlayModeName(ctx.play.mode));
    } else {
        if (ToolButton(ctx.IsPaused() ? "▶ 계속" : "Ⅱ 일시정지", ctx.IsPaused(), "일시정지/계속 (Pause)")) ctx.SetPaused(!ctx.IsPaused());
        if (ctx.IsPaused()) {
            ImGui::SameLine();
            if (ImGui::Button("한 프레임")) ctx.StepFrame();
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!pie && !external);
    ImGui::PushStyleColor(ImGuiCol_Button, (pie || external) ? ImVec4(0.55f, 0.16f, 0.14f, 1) : ImGui::GetStyleColorVec4(ImGuiCol_Button));
    if (ImGui::Button("■ 정지")) ctx.StopAll();
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("플레이 정지 (Esc) — 외부 실행 창(Standalone/PIP/트레이)도 닫는다");
    ImGui::EndDisabled();

    ImGui::SameLine();
    char modeLabel[96];
    SDL_snprintf(modeLabel, sizeof(modeLabel), "%s ▼###PlayMode", PlayModeName(ctx.play.mode));
    if (ImGui::Button(modeLabel)) ImGui::OpenPopup("##PlayModePopup");
    if (ImGui::BeginPopup("##PlayModePopup")) {
        ImGui::TextDisabled("플레이 방식");
        for (int m = 0; m < 4; ++m) {
            const PlayMode pm = static_cast<PlayMode>(m);
            if (ImGui::RadioButton(PlayModeName(pm), ctx.play.mode == pm)) ctx.play.mode = pm;
        }
        ImGui::Checkbox("PIE 시작 시 마우스 잡기", &ctx.capturePieOnStart);
        ImGui::Separator();
        ImGui::TextDisabled("독립 창 (Standalone)");
        ImGui::SetNextItemWidth(150);
        ImGui::InputInt2("해상도", &ctx.play.resW);
        ImGui::Checkbox("전체 화면", &ctx.play.fullscreen);
        ImGui::Separator();
        ImGui::TextDisabled("PIP / 트레이");
        ImGui::Checkbox("크기 조절 잠금", &ctx.play.pipLockSize);
        ImGui::Checkbox("최소화(_) 버튼", &ctx.play.pipMinimizeButton);
        ImGui::Checkbox("닫기(X) 버튼", &ctx.play.pipCloseButton);
        ImGui::Checkbox("버튼을 왼쪽 위에", &ctx.play.pipButtonsLeft);
        ImGui::Checkbox("궤도 카메라 (씬 카메라 대신)", &ctx.play.pipOrbitCamera);
        ImGui::Separator();
        ImGui::Checkbox("외부 실행 창 녹화 (개발용)", &ctx.play.recordExternal);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("Standalone/PIP/트레이 창의 렌더 결과를 시작부터 MP4 로 녹화\n실행 중에는 Ctrl+Alt+F9 로 시작/정지");
        ImGui::Separator();
        ImGui::TextDisabled("외부 실행은 현재 씬을 임시 저장해 ce_game.exe 로 띄웁니다");
        if (ImGui::MenuItem("지금 이 방식으로 실행")) {
            ImGui::CloseCurrentPopup();
            ctx.Play();
        }
        ImGui::EndPopup();
    }
    if (external) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.5f, 0.85f, 0.5f, 1), "외부 실행 %d", ctx.ExternalProcessCount());
    }

    // 개발용 녹화
    ImGui::SameLine();
    auto& rec = ctx.record;
    char recLabel[64];
    if (rec.active) {
        const int s = static_cast<int>(rec.seconds);
        SDL_snprintf(recLabel, sizeof(recLabel), "■ 녹화 중 %02d:%02d###Rec", s / 60, s % 60);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.12f, 0.12f, 1));
    } else {
        SDL_snprintf(recLabel, sizeof(recLabel), "● 녹화###Rec");
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Button));
    }
    if (ImGui::Button(recLabel)) rec.toggleRequested = true;
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("개발용 동영상 녹화 (Ctrl+Alt+F9 — 에디터에 포커스가 없어도 동작)\n대상: %s\n%s",
                          rec.target == EditorContext::RecordTarget::Viewport ? "뷰포트 렌더" : "에디터 창 전체",
                          rec.path.empty() ? "저장 위치: Saved/Recordings" : rec.path.c_str());
    ImGui::SameLine(0, 2);
    if (ImGui::ArrowButton("##RecOptions", ImGuiDir_Down)) ImGui::OpenPopup("##RecPopup");
    if (ImGui::BeginPopup("##RecPopup")) {
        ImGui::TextDisabled("녹화 대상");
        ImGui::BeginDisabled(rec.active);
        if (ImGui::RadioButton("뷰포트 렌더 (게임 화면)", rec.target == EditorContext::RecordTarget::Viewport)) rec.target = EditorContext::RecordTarget::Viewport;
        if (ImGui::RadioButton("에디터 창 전체 (UI 포함)", rec.target == EditorContext::RecordTarget::Editor)) rec.target = EditorContext::RecordTarget::Editor;
        ImGui::SetNextItemWidth(120);
        ImGui::SliderInt("FPS", &rec.fps, 10, 60);
        ImGui::EndDisabled();
        if (!rec.path.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s", rec.path.c_str());
            if (!rec.active && ImGui::MenuItem("녹화 폴더 열기")) {
                const std::string dir = rec.path.substr(0, rec.path.find_last_of('/'));
                SDL_OpenURL(("file:///" + dir).c_str());
            }
        }
        ImGui::EndPopup();
    }
}

void DrawViewportPanel(bool* open, EditorContext& ctx, ViewportFrame& frame)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool visible = ImGui::Begin(kViewportWindow, open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    frame.visible = visible;
    EditorViewportClient& client = *frame.client;
    const bool pie = ctx.IsPlayingInEditor();

    if (!visible) {
        client.StopNavigation(); // 패널이 가려지면 커서 잠금 해제
        ImGui::End();
        return;
    }

    // --- 툴바 ---
    ImGui::SetCursorPos(ImVec2(6, ImGui::GetCursorPosY() + 4)); // 탭 막대 아래부터
    ImGui::BeginGroup();
    DrawToolbar(ctx);
    ImGui::EndGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2);

    // --- 씬 이미지 ---
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    // 렌더 타깃은 프레임버퍼 픽셀 기준 (고DPI 화면에서 흐려지지 않게)
    const ImVec2 fb = ImGui::GetWindowViewport()->FramebufferScale;
    {
        // 보조선 굵기 배율 = 창의 표시 배율 (픽셀 밀도 × 콘텐츠 배율). Windows 150% → 1.5, macOS Retina → 2.
        // FramebufferScale 은 Windows 에서 항상 1 이라 쓰지 않는다 (UI 도 콘텐츠 배율로 키운다)
        const ImGuiViewport* wvp = ImGui::GetWindowViewport();
        SDL_Window* win = SDL_GetWindowFromID(static_cast<SDL_WindowID>(reinterpret_cast<intptr_t>(wvp->PlatformHandle)));
        const float ds = win ? SDL_GetWindowDisplayScale(win) : 0.0f;
        frame.pixelScale = ds > 0.0f ? ds : (fb.x > 0.0f ? fb.x : 1.0f);
    }
    frame.wantW = static_cast<uint32_t>(std::lround(std::max(avail.x, 1.0f) * (fb.x > 0 ? fb.x : 1.0f)));
    frame.wantH = static_cast<uint32_t>(std::lround(std::max(avail.y, 1.0f) * (fb.y > 0 ? fb.y : 1.0f)));
    const float aspect = avail.y > 0 ? avail.x / avail.y : 1.0f;

    // 이번 프레임 카메라: PIE 면 씬의 활성 카메라, 아니면 에디터 카메라
    World& world = ctx.ActiveWorld();
    frame.usingGameCamera = pie && world.GetActiveCamera(frame.camera);
    if (!frame.usingGameCamera) frame.camera = client.Camera();
    client.Set2D(ctx.view2D);
    ctx.spawnPoint = client.Is2D() ? Vec3{ client.Camera().pos[0], client.Camera().pos[1], 0.0f } : ComputeSpawnPoint(client.Camera());

    if (!frame.renderer->Texture() || avail.x <= 0 || avail.y <= 0) {
        ImGui::End();
        return;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(frame.renderer->Texture())), avail);
    const bool hovered = ImGui::IsItemHovered();
    client.SetViewportRect(origin.x, origin.y, avail.x, avail.y);
    ctx.viewportRect[0] = origin.x;
    ctx.viewportRect[1] = origin.y;
    ctx.viewportRect[2] = avail.x;
    ctx.viewportRect[3] = avail.y;
    ctx.viewportCamera = frame.camera;
    // 콘텐츠 브라우저에서 애셋을 끌어다 놓으면 마우스 아래 바닥에 배치
    {
        std::string dropGuid;
        if (AcceptAssetDrop(AssetType::Unknown, dropGuid)) {
            const ImVec2 mp = ImGui::GetMousePos();
            const float x = (mp.x - origin.x) / avail.x * 2.0f - 1.0f, y = 1.0f - (mp.y - origin.y) / avail.y * 2.0f;
            const Mat4 inv = frame.camera.ViewProjMatrix(aspect).Inverse();
            const Vec3 n0 = inv.TransformPoint({ x, y, 0.0f }), n1 = inv.TransformPoint({ x, y, 1.0f });
            const Vec3 d = Normalize(n1 - n0);
            Vec3 at = n0 + d * 8.0f;
            if (frame.camera.orthographic && std::fabs(d.z) > 1e-3f) at = n0 + d * (-n0.z / d.z); // 2D: z=0 평면
            else if (d.y < -1e-3f) at = n0 + d * (-n0.y / d.y);
            const AssetManager::Entry* de = AssetManager::Find(dropGuid);
            if (de && de->type == AssetType::Material) {
                // 머티리얼은 마우스 아래 오브젝트에 지정 (UE 처럼)
                if (GameObject* target = Pick(world, frame.camera, aspect, (mp.x - origin.x) / avail.x, (mp.y - origin.y) / avail.y)) {
                    ctx.BeginChange("머티리얼 지정: " + target->name);
                    if (auto* mr = target->GetComponent<MeshRenderer>()) mr->material.guid = dropGuid;
                    else if (auto* md = target->GetComponent<ModelRenderer>()) md->materialOverride.guid = dropGuid;
                    ctx.Select(target);
                    ctx.MarkDirty();
                }
            } else {
                ctx.PlaceAsset(dropGuid, at);
            }
        }
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // 에디터 카메라 조작 (PIE 중에는 쉰다)
    client.Tick(pie ? EditorMode::Play : EditorMode::Edit, hovered, ImGui::GetIO().DeltaTime);

    // --- 기즈모 (선택 오브젝트). PIE 중에도 마우스를 놓은 상태(Shift+F1)면 움직일 수 있다 ---
    static bool s_gizmoWasUsing = false;
    GameObject* sel = ctx.Selected();
    bool gizmoHot = false;
    // 타일 칠하기 중이면 기즈모 대신 칠하기 (게임 카메라 화면 제외)
    Tilemap* paintMap = (sel && ctx.tileTool != TileTool::None && !frame.usingGameCamera) ? sel->GetComponent<Tilemap>() : nullptr;
    if (paintMap) {
        sel = nullptr; // 아래 기즈모 건너뜀
        TilePaintInViewport(ctx, *paintMap, frame.camera, aspect, origin, avail, hovered && !client.IsBusy(), dl);
    }
    // 게임 카메라 화면(PIE)에는 기즈모를 띄우지 않는다 — 편집은 Hierarchy/Details 로
    if (sel && !frame.usingGameCamera && !(pie && ctx.IsPieMouseCaptured()) && !client.IsBusy()) {
        ImGuizmo::SetOrthographic(frame.camera.orthographic);
        ImGuizmo::SetDrawlist(dl);
        ImGuizmo::SetRect(origin.x, origin.y, avail.x, avail.y);
        const Mat4 view = frame.camera.ViewMatrix();
        const Mat4 proj = frame.camera.ProjMatrix(aspect);
        Mat4 m = sel->WorldMatrix();
        const ImGuizmo::OPERATION op = ctx.gizmoOp == GizmoOp::Translate ? ImGuizmo::TRANSLATE
                                     : ctx.gizmoOp == GizmoOp::Rotate    ? ImGuizmo::ROTATE
                                                                         : ImGuizmo::SCALE;
        // 스케일은 항상 로컬 축
        const ImGuizmo::MODE mode = (ctx.gizmoLocal || ctx.gizmoOp == GizmoOp::Scale) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
        float snap[3] = {};
        const float s = ctx.gizmoOp == GizmoOp::Translate ? ctx.snapTranslate : ctx.gizmoOp == GizmoOp::Rotate ? ctx.snapRotate : ctx.snapScale;
        snap[0] = snap[1] = snap[2] = s;
        const bool snapping = ctx.snapEnabled != ImGui::GetIO().KeyCtrl; // Ctrl 누르면 반대로
        const Vec3 oldP = sel->position, oldR = sel->rotation, oldS = sel->scale;
        // 끌기 도중 Undo/Redo 가 일어나면 이어지는 끌기는 새 실행 취소 단위로 시작한다
        static uint64_t s_gizmoHistoryGen = 0;
        if (s_gizmoHistoryGen != ctx.HistoryGeneration()) {
            s_gizmoHistoryGen = ctx.HistoryGeneration();
            s_gizmoWasUsing = false;
        }
        if (ImGuizmo::Manipulate(view.m, proj.m, op, mode, m.m, nullptr, snapping ? snap : nullptr)) {
            sel->SetWorldMatrix(m);
            if (!s_gizmoWasUsing) {
                // 바뀌기 전 값으로 스냅샷을 남기고 다시 적용 (실행 취소 단위 = 한 번의 끌기)
                const Vec3 nP = sel->position, nR = sel->rotation, nS = sel->scale;
                sel->position = oldP; sel->rotation = oldR; sel->scale = oldS;
                ctx.BeginChange(std::string(op == ImGuizmo::TRANSLATE ? "이동: " : op == ImGuizmo::ROTATE ? "회전: " : "크기: ") + sel->name);
                sel->position = nP; sel->rotation = nR; sel->scale = nS;
            }
            ctx.MarkDirty();
        }
        s_gizmoWasUsing = ImGuizmo::IsUsing();
        gizmoHot = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
    } else {
        s_gizmoWasUsing = false;
    }

    // PIE 시작 직후 자동 마우스 잡기
    if (pie && ctx.pendingPieCapture) {
        ctx.pendingPieCapture = false;
        const ImGuiViewport* vp = ImGui::GetWindowViewport();
        ctx.CapturePieMouse(SDL_GetWindowFromID(static_cast<SDL_WindowID>(reinterpret_cast<intptr_t>(vp->PlatformHandle))));
    }
    // --- 게임 UI 포인터 (PIE): 마우스를 잡았으면 화면 가운데(조준점), 아니면 뷰포트 안 커서 위치 ---
    if (pie) {
        UISystem& ui = world.UI();
        const float rw = static_cast<float>(frame.renderer->Width()), rh = static_cast<float>(frame.renderer->Height());
        float simX = 0, simY = 0;
        bool simDown = false;
        if (InputSim::GetPointer(simX, simY, simDown)) {
            ui.SetPointer(simX, simY, simDown, true, rw, rh); // MCP input_mouse 가상 포인터 (렌더 픽셀)
        } else if (ctx.IsPieMouseCaptured()) {
            ui.SetPointer(rw * 0.5f, rh * 0.5f, (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0, true, rw, rh);
            if (ui.WantsCursor()) ctx.ReleasePieMouse(); // 메뉴 캔버스(커서 표시)가 켜지면 마우스를 놓는다
        } else if (hovered && avail.x > 0 && avail.y > 0) {
            const ImVec2 mp = ImGui::GetMousePos();
            ui.SetPointer((mp.x - origin.x) / avail.x * rw, (mp.y - origin.y) / avail.y * rh, ImGui::IsMouseDown(ImGuiMouseButton_Left), true, rw, rh);
        } else {
            ui.SetPointer(0, 0, false, false, rw, rh);
        }
    }
    // --- 클릭: 편집 중이면 선택, PIE 중이면 마우스 잡기 (UI 위 클릭·커서 표시 캔버스일 때는 잡지 않음) ---
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !gizmoHot && !paintMap && !client.IsBusy() && !ImGui::GetIO().KeyAlt) {
        if (pie) {
            if (world.UI().IsPointerOverUI() || world.UI().WantsCursor()) {
                // UI 가 클릭을 받는다
            } else {
                const ImGuiViewport* vp = ImGui::GetWindowViewport();
                ctx.CapturePieMouse(SDL_GetWindowFromID(static_cast<SDL_WindowID>(reinterpret_cast<intptr_t>(vp->PlatformHandle))));
            }
        } else {
            const ImVec2 mp = ImGui::GetMousePos();
            // 게임 UI 가 위에 그려지므로 UI 영역을 먼저 고른다 (맨 위 것부터)
            const float rw = static_cast<float>(frame.renderer->Width()), rh = static_cast<float>(frame.renderer->Height());
            const float px = (mp.x - origin.x) / avail.x * rw, py = (mp.y - origin.y) / avail.y * rh;
            static std::vector<UINode> s_nodes;
            UISystem::Layout(world, rw, rh, s_nodes);
            GameObject* uiHit = nullptr;
            for (size_t i = s_nodes.size(); i-- > 0;)
                if (s_nodes[i].Contains(px, py) && s_nodes[i].obj->GetComponent<UIRect>()) {
                    uiHit = s_nodes[i].obj;
                    break;
                }
            // 그다음 충돌체 외곽선 (보조선이 보일 때만) 과 경계 상자를 비교한다
            Vec3 boundsAt;
            GameObject* boundsHit = uiHit ? nullptr : Pick(world, frame.camera, aspect, (mp.x - origin.x) / avail.x, (mp.y - origin.y) / avail.y, &boundsAt);
            GameObject* lineHit = nullptr;
            if (!uiHit && ctx.showGizmoIcons) {
                const EngineSettings& es = EngineSettings::Get();
                const float widthPx = es.collisionLineWidth * frame.pixelScale; // 설정은 화면(논리) 픽셀, 판정은 렌더 픽셀
                const LineHit lh = PickCollisionLine(world, frame.camera, px, py, rw, rh, widthPx, es.showMeshColliders, frame.pixelScale);
                lineHit = lh.obj;
                if (lineHit && boundsHit && boundsHit != lineHit) {
                    // 앞 물체에 가려진 선은 고르지 않는다 (카메라 앞쪽 거리 비교, 5cm 여유 — 2D 같은 평면은 통과)
                    const Mat4 vp = frame.camera.ViewProjMatrix(rw / rh);
                    const Vec3 lineAt = vp.Inverse().TransformPoint({ px / rw * 2.0f - 1.0f, 1.0f - py / rh * 2.0f, lh.ndcZ });
                    const Vec3 camPos = frame.camera.Position(), fwd = frame.camera.ForwardVec();
                    const bool occluded = Dot(lineAt - camPos, fwd) > Dot(boundsAt - camPos, fwd) + 0.05f;
                    // 다른 물체 위에서는 여유 없이 선 굵기 안을 눌렀을 때만 (바닥·타일맵 선이 위 물체 클릭을 가로채지 않게)
                    const bool loose = lh.dist > widthPx * 0.5f + frame.pixelScale;
                    if (occluded || loose) lineHit = nullptr;
                }
            }
            ctx.Select(uiHit ? uiHit : lineHit ? lineHit : boundsHit);
        }
    }
    if (hovered && !pie && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ctx.Selected()) ctx.focusRequested = true;

    // --- 오버레이 ---
    const float line = ImGui::GetTextLineHeightWithSpacing();
    char info[160];
    SDL_snprintf(info, sizeof(info), "%s | %s | %ux%u%s", pie ? (frame.usingGameCamera ? "게임 카메라" : "에디터 카메라 (씬에 카메라 없음)") : (client.Is2D() ? "2D 직교" : "원근"),
                 frame.backendName, frame.renderer->Width(), frame.renderer->Height(), ctx.IsPaused() ? " | 일시정지" : "");
    dl->AddText(ImVec2(origin.x + 8, origin.y + 6), IM_COL32(230, 230, 230, 200), info);
    if (pie) {
        // UE PIE 처럼 뷰포트 테두리 강조 + 조작 안내
        dl->AddRect(origin, ImVec2(origin.x + avail.x, origin.y + avail.y), IM_COL32(255, 150, 30, 255), 0.0f, 0, 3.0f);
        const char* hint = ctx.IsPieMouseCaptured() ? "플레이 중 — WASD 이동 · 마우스 시점 · Space 점프 · Shift+F1 마우스 놓기 · Esc 정지"
                                                    : "플레이 중 — 뷰포트를 클릭하면 조작 시작 · Esc 정지 (변경 사항은 정지하면 사라집니다)";
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        const ImVec2 p(origin.x + (avail.x - ts.x) * 0.5f, origin.y + avail.y - line - 8);
        dl->AddRectFilled(ImVec2(p.x - 8, p.y - 3), ImVec2(p.x + ts.x + 8, p.y + ts.y + 3), IM_COL32(0, 0, 0, 150), 4.0f);
        dl->AddText(p, IM_COL32(255, 200, 120, 255), hint);
    } else {
        char help[200];
        if (client.Is2D())
            SDL_snprintf(help, sizeof(help), "우클릭·가운데 끌기 이동 · 휠 확대/축소 · F 초점 | 보이는 높이 %.1f m",
                         static_cast<double>(client.Camera().orthoHalfHeight * 2.0f));
        else
            SDL_snprintf(help, sizeof(help), "우클릭+WASD 비행 · 휠 앞뒤 · 가운데 끌기 팬 · Alt+왼쪽 궤도 · F 초점 | 속도 %.1f m/s",
                         static_cast<double>(client.Speed()));
        dl->AddText(ImVec2(origin.x + 8, origin.y + avail.y - line - 4), IM_COL32(220, 220, 220, 150), help);
    }
    ImGui::End();
}

} // namespace ce::editor
