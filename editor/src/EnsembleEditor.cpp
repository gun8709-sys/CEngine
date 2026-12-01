#include "AssetWidgets.h"
#include "EditorContext.h"
#include "Panels.h"
#include "ce/Ensemble.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>

namespace ce::editor {

namespace {

struct EnsembleEditorState
{
    std::shared_ptr<EnsembleAsset> asset;
    std::string                    guid;
    bool                           dirty = false;
    EditorContext*                 ctx = nullptr; // 저장 시 실행 취소 쪽 "저장 안 됨" 표시도 지우려고
    // 미리보기
    bool            playing = false;
    float           time = 0.0f;
    float           lastAppliedTime = -1.0f;
    uint64_t        targetId = 0;
    EnsembleContext pctx;
    uint64_t        worldGeneration = 0; // pctx 가 가리키는 에디터 월드의 세대 (EditorContext::WorldGeneration)
    // 편집
    float  pixelsPerSecond = 160.0f;
    int    selTrack = -1, selTask = -1;
    bool   dragging = false;
    bool   resizing = false;
    float  dragOrigStart = 0.0f, dragOrigDur = 0.0f;
    float  dragMouseX = 0.0f;
    int    menuTrack = -1;
    float  menuTime = 0.0f;
    int    taskMenuTrack = -1, taskMenuTask = -1;
};
EnsembleEditorState g_e;

constexpr float kHeaderW = 190.0f;
constexpr float kRowH = 30.0f;
constexpr float kRulerH = 24.0f;

ImU32 KindColor(EnsembleTrackKind k, int alpha = 255)
{
    switch (k) {
    case EnsembleTrackKind::Animation: return IM_COL32(90, 200, 120, alpha);
    case EnsembleTrackKind::Effect: return IM_COL32(230, 120, 60, alpha);
    case EnsembleTrackKind::Sound: return IM_COL32(60, 190, 200, alpha);
    default: return IM_COL32(180, 180, 180, alpha);
    }
}

GameObject* PreviewTarget(EditorContext& ctx) { return ctx.EditorWorld().Find(g_e.targetId); }

void StopPreview(EditorContext& ctx)
{
    // 씬 열기·새 씬으로 월드가 바뀌었으면 pctx 의 월드·대상 포인터는 이미 해제된 것.
    // 그때는 월드·대상 없이 끝낸다 (이펙트 ID 는 월드마다 1 부터라 새 월드의 엉뚱한 이펙트를 멈출 수 있다. 사운드는 전역이라 그대로 정지)
    const bool sameWorld = g_e.worldGeneration == ctx.WorldGeneration();
    g_e.pctx.world = sameWorld ? &ctx.EditorWorld() : nullptr;
    g_e.pctx.target = sameWorld ? PreviewTarget(ctx) : nullptr;
    if (g_e.asset) EnsembleEndAll(g_e.asset.get(), g_e.pctx);
    g_e.pctx = EnsembleContext{};
    g_e.worldGeneration = ctx.WorldGeneration();
    if (GameObject* t = PreviewTarget(ctx)) {
        if (auto* anim = t->GetComponent<Animator>()) anim->Stop();
        if (auto* mr = t->GetComponent<ModelRenderer>()) mr->SetPose({}); // 바인드 포즈로
    }
    g_e.playing = false;
    g_e.lastAppliedTime = -1.0f;
}

void ApplyPreview(EditorContext& ctx)
{
    if (!g_e.asset || ctx.IsPlayingInEditor()) return;
    GameObject* target = PreviewTarget(ctx);
    if (!target) return;
    if (g_e.time == g_e.lastAppliedTime) return;
    g_e.pctx.world = &ctx.EditorWorld();
    g_e.pctx.target = target;
    g_e.pctx.preview = true;
    EnsembleAdvance(*g_e.asset, g_e.pctx, g_e.time);
    g_e.lastAppliedTime = g_e.time;
}

float Snap(float t) { return ImGui::GetIO().KeyShift ? t : std::round(t * 20.0f) / 20.0f; } // 0.05초 (Shift: 자유)

void Open(EditorContext& ctx, const std::string& guid)
{
    if (g_e.guid == guid && g_e.asset) return;
    StopPreview(ctx);
    g_e = EnsembleEditorState{};
    g_e.worldGeneration = ctx.WorldGeneration();
    g_e.guid = guid;
    g_e.asset = AssetManager::Get<EnsembleAsset>(AssetRef{ guid });
    g_e.dirty = ctx.dirtyAssets.count(guid) > 0; // 실행 취소로 바뀌고 아직 저장 안 한 애셋
}

void DrawToolbar(EditorContext& ctx)
{
    EnsembleAsset& a = *g_e.asset;
    ImGui::Text("%s%s", a.name.c_str(), g_e.dirty ? " *" : "");
    ImGui::SameLine();
    ImGui::BeginDisabled(!g_e.dirty);
    if (ImGui::Button("저장")) {
        if (AssetManager::Save(a)) {
            g_e.dirty = false;
            ctx.dirtyAssets.erase(g_e.guid);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    // 미리보기 대상: 선택 오브젝트
    GameObject* sel = ctx.IsPlayingInEditor() ? nullptr : ctx.Selected();
    if (sel && sel->Id() != g_e.targetId && !g_e.playing) {
        StopPreview(ctx);
        g_e.targetId = sel->Id();
    }
    GameObject* target = PreviewTarget(ctx);
    ImGui::BeginDisabled(!target || ctx.IsPlayingInEditor());
    if (ImGui::Button(g_e.playing ? "Ⅱ" : "▶")) {
        if (!g_e.playing && g_e.time >= a.duration) g_e.time = 0.0f;
        g_e.playing = !g_e.playing;
    }
    ImGui::SameLine();
    if (ImGui::Button("■")) {
        StopPreview(ctx);
        g_e.time = 0.0f;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("정지하고 처음으로 (대상 포즈 원래대로)");
    ImGui::SameLine();
    ImGui::Text("%.2f / %.2f 초", static_cast<double>(g_e.time), static_cast<double>(a.duration));
    ImGui::SameLine();
    ImGui::TextDisabled("대상: %s", target ? target->name.c_str() : "(Hierarchy 에서 오브젝트 선택 — 애니메이터·모델 렌더러가 있으면 동작 재생)");

    ImGui::SetNextItemWidth(90);
    float dur = a.duration;
    if (ImGui::DragFloat("길이(초)", &dur, 0.05f, 0.1f, 600.0f, "%.2f")) {
        a.duration = dur;
        g_e.dirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("반복", &a.loop)) g_e.dirty = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120);
    ImGui::SliderFloat("확대", &g_e.pixelsPerSecond, 30.0f, 600.0f, "%.0f px/초");
    ImGui::SameLine();
    if (ImGui::Button("+ 트랙")) ImGui::OpenPopup("##addtrack");
    if (ImGui::BeginPopup("##addtrack")) {
        for (int k = 0; k < static_cast<int>(EnsembleTrackKind::Count); ++k) {
            const auto kind = static_cast<EnsembleTrackKind>(k);
            if (ImGui::MenuItem(EnsembleTrackKindName(kind))) {
                EnsembleTrack t;
                t.kind = kind;
                t.name = EnsembleTrackKindName(kind);
                a.tracks.push_back(std::move(t));
                g_e.dirty = true;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("트랙 빈 곳 우클릭: 태스크 추가 · 막대 끌기: 이동 · 오른쪽 끝 끌기: 길이 · Shift: 스냅 끄기");
}

void DrawTimeline(EditorContext& ctx)
{
    EnsembleAsset& a = *g_e.asset;
    const float pps = g_e.pixelsPerSecond;
    const float scale = ImGui::GetStyle().FontScaleDpi;
    const float headerW = kHeaderW * scale, rowH = kRowH * scale, rulerH = kRulerH * scale;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float laneX = origin.x + headerW;
    const float width = std::max(ImGui::GetContentRegionAvail().x, headerW + a.duration * pps + 40.0f);
    auto timeToX = [&](float t) { return laneX + t * pps; };
    auto xToTime = [&](float x) { return std::max(0.0f, (x - laneX) / pps); };

    // 눈금자
    dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + rulerH), IM_COL32(30, 30, 30, 255));
    const float step = pps >= 300 ? 0.1f : pps >= 120 ? 0.25f : pps >= 60 ? 0.5f : 1.0f;
    // 정수 눈금으로 센다 — float 누적은 오차가 쌓이고, 길이가 아주 길면 t += step 이 멈춰 무한 루프가 된다
    const int ticks = static_cast<int>(a.duration > 0.0f ? std::min((a.duration + 1e-4f) / step, 100000.0f) : 0.0f);
    for (int ti = 0; ti <= ticks; ++ti) {
        const float t = static_cast<float>(ti) * step;
        const float x = timeToX(t);
        const bool major = std::fabs(t - std::round(t)) < 1e-3f;
        dl->AddLine(ImVec2(x, origin.y + (major ? 4 : 14) * scale), ImVec2(x, origin.y + rulerH), IM_COL32(120, 120, 120, 255));
        if (major) {
            char buf[16];
            SDL_snprintf(buf, sizeof(buf), "%.0fs", static_cast<double>(t));
            dl->AddText(ImVec2(x + 3, origin.y + 2), IM_COL32(200, 200, 200, 255), buf);
        }
    }
    dl->AddText(ImVec2(origin.x + 6, origin.y + 4), IM_COL32(150, 150, 150, 255), "트랙");
    // 눈금자 드래그 = 스크럽
    ImGui::SetCursorScreenPos(ImVec2(laneX, origin.y));
    ImGui::InvisibleButton("##ruler", ImVec2(std::max(1.0f, width - headerW), rulerH));
    if (ImGui::IsItemActive()) {
        g_e.time = std::min(xToTime(ImGui::GetIO().MousePos.x), a.duration);
        g_e.playing = false;
    }

    // 트랙 행
    int deleteTrack = -1;
    for (int ti = 0; ti < static_cast<int>(a.tracks.size()); ++ti) {
        EnsembleTrack& tr = a.tracks[ti];
        ImGui::PushID(ti);
        const float y = origin.y + rulerH + ti * rowH;
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + width, y + rowH), ti % 2 ? IM_COL32(40, 40, 40, 255) : IM_COL32(46, 46, 46, 255));
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + 4, y + rowH), KindColor(tr.kind));
        // 머리: 이름 / 음소거 / 삭제
        ImGui::SetCursorScreenPos(ImVec2(origin.x + 8, y + (rowH - ImGui::GetFrameHeight()) * 0.5f));
        ImGui::SetNextItemWidth(headerW - 70 * scale);
        if (ImGui::InputText("##name", &tr.name)) g_e.dirty = true;
        ImGui::SameLine(0, 2);
        if (ImGui::Checkbox("##mute", &tr.muted)) g_e.dirty = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("체크하면 이 트랙 음소거 (%s 트랙)", EnsembleTrackKindName(tr.kind));
        ImGui::SameLine(0, 2);
        if (ImGui::SmallButton("x")) deleteTrack = ti;

        // 레인 배경 (우클릭 → 태스크 추가)
        ImGui::SetCursorScreenPos(ImVec2(laneX, y));
        ImGui::InvisibleButton("##lane", ImVec2(std::max(1.0f, width - headerW), rowH));
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            g_e.menuTrack = ti;
            g_e.menuTime = Snap(xToTime(ImGui::GetIO().MousePos.x));
            ImGui::OpenPopup("##addtask");
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            g_e.selTrack = -1;
            g_e.selTask = -1;
        }
        // 애셋을 레인에 떨어뜨리면 그 자리에 해당 태스크 생성
        std::string dropped;
        if (AcceptAssetDrop(AssetType::Unknown, dropped)) {
            const AssetManager::Entry* de = AssetManager::Find(dropped);
            std::unique_ptr<EnsembleTask> task;
            if (de && de->type == AssetType::AnimClip && tr.kind == EnsembleTrackKind::Animation) {
                auto t = std::make_unique<PlayAnimationTask>();
                t->clip.guid = dropped;
                task = std::move(t);
            } else if (de && de->type == AssetType::Effect && tr.kind == EnsembleTrackKind::Effect) {
                auto t = std::make_unique<SpawnEffectTask>();
                t->effect.guid = dropped;
                task = std::move(t);
            } else if (de && de->type == AssetType::Sound && tr.kind == EnsembleTrackKind::Sound) {
                auto t = std::make_unique<PlaySoundTask>();
                t->sound.guid = dropped;
                if (auto s = AssetManager::Get<SoundAsset>(t->sound)) t->duration = std::max(0.1f, s->Length());
                task = std::move(t);
            }
            if (task) {
                task->start = Snap(xToTime(ImGui::GetIO().MousePos.x));
                tr.tasks.push_back(std::move(task));
                g_e.selTrack = ti;
                g_e.selTask = static_cast<int>(tr.tasks.size()) - 1;
                g_e.dirty = true;
            } else {
                CE_LOGW(Editor, "이 트랙(%s)에는 그 애셋을 놓을 수 없습니다", EnsembleTrackKindName(tr.kind));
            }
        }

        // 태스크 막대
        for (int ki = 0; ki < static_cast<int>(tr.tasks.size()); ++ki) {
            EnsembleTask& task = *tr.tasks[ki];
            ImGui::PushID(ki);
            const float x0 = timeToX(task.start);
            const float w = std::max(task.duration * pps, 8.0f);
            const ImVec2 bmin(x0, y + 3), bmax(x0 + w, y + rowH - 3);
            const bool selected = g_e.selTrack == ti && g_e.selTask == ki;
            dl->AddRectFilled(bmin, bmax, KindColor(tr.kind, tr.muted ? 80 : 200), 4.0f);
            if (selected) dl->AddRect(bmin, bmax, IM_COL32(255, 255, 255, 255), 4.0f, 0, 2.0f);
            dl->PushClipRect(bmin, bmax, true);
            dl->AddText(ImVec2(bmin.x + 5, bmin.y + 3), IM_COL32(15, 15, 15, 255), task.Label().c_str());
            dl->PopClipRect();
            // 몸통: 이동
            const float handle = 6.0f;
            ImGui::SetCursorScreenPos(bmin);
            ImGui::InvisibleButton("##body", ImVec2(std::max(1.0f, w - handle), bmax.y - bmin.y));
            if (ImGui::IsItemActivated()) {
                g_e.selTrack = ti;
                g_e.selTask = ki;
                g_e.dragOrigStart = task.start;
                g_e.dragMouseX = ImGui::GetIO().MousePos.x;
            }
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
                const float ns = Snap(std::max(0.0f, g_e.dragOrigStart + (ImGui::GetIO().MousePos.x - g_e.dragMouseX) / pps));
                if (ns != task.start) {
                    task.start = ns;
                    g_e.dirty = true;
                }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%.2f ~ %.2f 초", task.GetType().displayName, static_cast<double>(task.start), static_cast<double>(task.End()));
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                g_e.taskMenuTrack = ti;
                g_e.taskMenuTask = ki;
                ImGui::OpenPopup("##taskmenu");
            }
            // 오른쪽 끝: 길이
            ImGui::SetCursorScreenPos(ImVec2(bmax.x - handle, bmin.y));
            ImGui::InvisibleButton("##edge", ImVec2(handle, bmax.y - bmin.y));
            if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (ImGui::IsItemActivated()) {
                g_e.selTrack = ti;
                g_e.selTask = ki;
                g_e.dragOrigDur = task.duration;
                g_e.dragMouseX = ImGui::GetIO().MousePos.x;
                if (auto* pa = dynamic_cast<PlayAnimationTask*>(&task)) pa->fitDurationToClip = false;
            }
            if (ImGui::IsItemActive()) {
                const float nd = Snap(std::max(0.0f, g_e.dragOrigDur + (ImGui::GetIO().MousePos.x - g_e.dragMouseX) / pps));
                if (nd != task.duration) {
                    task.duration = nd;
                    g_e.dirty = true;
                }
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }

    // 태스크 추가 메뉴 (이 트랙 종류에 맞는 태스크 타입 — 리플렉션 등록에서 자동 수집)
    if (ImGui::BeginPopup("##addtask")) {
        if (g_e.menuTrack >= 0 && g_e.menuTrack < static_cast<int>(a.tracks.size())) {
            EnsembleTrack& tr = a.tracks[g_e.menuTrack];
            ImGui::TextDisabled("%.2f초에 추가 (%s 트랙)", static_cast<double>(g_e.menuTime), EnsembleTrackKindName(tr.kind));
            for (const TypeInfo* t : EnsembleAsset::TaskTypesFor(tr.kind)) {
                if (ImGui::MenuItem(t->displayName)) {
                    std::unique_ptr<EnsembleTask> task(static_cast<EnsembleTask*>(t->factory()));
                    task->start = g_e.menuTime;
                    tr.tasks.push_back(std::move(task));
                    g_e.selTrack = g_e.menuTrack;
                    g_e.selTask = static_cast<int>(tr.tasks.size()) - 1;
                    g_e.dirty = true;
                }
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##taskmenu")) {
        if (g_e.taskMenuTrack >= 0 && g_e.taskMenuTrack < static_cast<int>(a.tracks.size()) && g_e.taskMenuTask >= 0 &&
            g_e.taskMenuTask < static_cast<int>(a.tracks[g_e.taskMenuTrack].tasks.size())) {
            auto& tasks = a.tracks[g_e.taskMenuTrack].tasks;
            if (ImGui::MenuItem("복제")) {
                const EnsembleTask& src = *tasks[g_e.taskMenuTask];
                std::unique_ptr<EnsembleTask> copy(static_cast<EnsembleTask*>(src.GetType().factory()));
                // 리플렉션 속성 복사
                src.GetType().ForEachProperty([&](const PropertyInfo& p) {
                    switch (p.type) {
                    case PropertyType::Bool: p.Get<bool>(copy.get()) = p.Get<bool>(&src); break;
                    case PropertyType::Int:
                    case PropertyType::Enum: p.Get<int>(copy.get()) = p.Get<int>(&src); break;
                    case PropertyType::Float: p.Get<float>(copy.get()) = p.Get<float>(&src); break;
                    case PropertyType::Vec3: p.Get<Vec3>(copy.get()) = p.Get<Vec3>(&src); break;
                    case PropertyType::Vec2: p.Get<Vec2>(copy.get()) = p.Get<Vec2>(&src); break;
                    case PropertyType::Color: p.Get<Color>(copy.get()) = p.Get<Color>(&src); break;
                    case PropertyType::String: p.Get<std::string>(copy.get()) = p.Get<std::string>(&src); break;
                    case PropertyType::Asset: p.Get<AssetRef>(copy.get()) = p.Get<AssetRef>(&src); break;
                    }
                });
                copy->start = src.End();
                tasks.push_back(std::move(copy));
                g_e.dirty = true;
            }
            if (ImGui::MenuItem("삭제")) {
                StopPreview(ctx);
                tasks.erase(tasks.begin() + g_e.taskMenuTask);
                a.MarkTasksChanged(); // 지운 태스크 주소를 새 태스크가 재사용해도 재생 상태가 섞이지 않게
                g_e.selTrack = g_e.selTask = -1;
                g_e.dirty = true;
            }
        }
        ImGui::EndPopup();
    }

    // 재생 위치 선
    const float px = timeToX(g_e.time);
    const float bottom = origin.y + rulerH + a.tracks.size() * rowH;
    dl->AddLine(ImVec2(px, origin.y), ImVec2(px, bottom), IM_COL32(255, 80, 80, 255), 2.0f);
    dl->AddTriangleFilled(ImVec2(px - 6, origin.y), ImVec2(px + 6, origin.y), ImVec2(px, origin.y + 8), IM_COL32(255, 80, 80, 255));
    // 끝 표시
    const float ex = timeToX(a.duration);
    dl->AddLine(ImVec2(ex, origin.y), ImVec2(ex, bottom), IM_COL32(200, 200, 200, 120), 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(origin.x, bottom + 4));
    ImGui::Dummy(ImVec2(width, 1));

    if (deleteTrack >= 0) {
        StopPreview(ctx);
        a.tracks.erase(a.tracks.begin() + deleteTrack);
        a.MarkTasksChanged();
        g_e.selTrack = g_e.selTask = -1;
        g_e.dirty = true;
    }
}

} // namespace

void DrawEnsembleEditor(bool* open, EditorContext& ctx)
{
    if (!ctx.openEnsemble.empty()) Open(ctx, ctx.openEnsemble);
    g_e.ctx = &ctx; // Open 이 상태를 새로 만들므로 그 뒤에
    // 편집을 실행 취소 기록에 남긴다 (트랙·태스크 추가·이동·속성 모두 — 편집이 끝난 뒤 바뀐 상태를 비교)
    if (g_e.asset && *open) ctx.WatchAsset(g_e.guid, "앙상블: " + g_e.asset->name, false);
    // 에디터 월드가 바뀌었으면(씬 열기·새 씬) 미리보기를 멈춘다
    // (대상 ID 는 이전 씬 것이므로 버린다 — 새 씬의 다른 오브젝트 포즈를 건드리지 않게)
    if (g_e.worldGeneration != ctx.WorldGeneration()) {
        g_e.targetId = 0;
        StopPreview(ctx);
    }
    // 미리보기 진행 (창이 가려져도 진행)
    if (g_e.asset) {
        if (g_e.playing) {
            g_e.time += ImGui::GetIO().DeltaTime;
            if (g_e.time >= g_e.asset->duration) {
                if (g_e.asset->loop) {
                    g_e.time = std::fmod(g_e.time, std::max(g_e.asset->duration, 0.01f));
                } else {
                    g_e.time = g_e.asset->duration;
                    g_e.playing = false;
                }
            }
        }
        // 애니메이션 태스크 길이를 클립에 맞춤 — 기록에 남기지 않는 자동 보정.
        // 편집 중(끌기·입력)에는 미루고, 끝나면 사용자 편집을 먼저 기록한 뒤 보정하고 감시 기준을 다시 잡는다
        // (보정을 편집으로 기록하면 실행 취소 → 다시 보정 → 새 항목이 반복돼 실행 취소가 막힌다)
        const bool editing = ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left);
        bool needFit = false;
        for (EnsembleTrack& tr : g_e.asset->tracks)
            for (auto& t : tr.tasks)
                if (auto* pa = dynamic_cast<PlayAnimationTask*>(t.get()); pa && pa->fitDurationToClip && !pa->loop)
                    if (auto c = AssetManager::Get<AnimClipAsset>(pa->clip))
                        if (std::fabs(c->duration / std::max(std::fabs(pa->speed), 0.01f) - pa->duration) > 1e-4f) needFit = true;
        if (needFit && !editing) {
            ctx.CommitAssetEdit(g_e.guid);
            for (EnsembleTrack& tr : g_e.asset->tracks)
                for (auto& t : tr.tasks)
                    if (auto* pa = dynamic_cast<PlayAnimationTask*>(t.get()); pa && pa->fitDurationToClip && !pa->loop)
                        if (auto c = AssetManager::Get<AnimClipAsset>(pa->clip)) pa->duration = c->duration / std::max(std::fabs(pa->speed), 0.01f);
            ctx.RebaselineAsset(g_e.guid);
            g_e.dirty = true;
            ctx.dirtyAssets.insert(g_e.guid); // Details 의 "저장 안 됨" 표시도 맞춘다
            g_e.lastAppliedTime = -1.0f;
        }
        ApplyPreview(ctx);
    }

    if (!*open) {
        if (g_e.asset) StopPreview(ctx);
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(900, 420), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kEnsembleWindow, open)) {
        ImGui::End();
        return;
    }
    if (!g_e.asset) {
        ImGui::TextDisabled("열린 앙상블이 없습니다 — 콘텐츠 브라우저에서 앙상블을 더블클릭하거나 '+ 새로 만들기 > 앙상블'");
        ImGui::End();
        return;
    }
    DrawToolbar(ctx);
    ImGui::Separator();
    // 속성 영역은 창 높이의 30% (최소 70px) — 나머지는 타임라인
    const float propsH = std::max(70.0f, ImGui::GetContentRegionAvail().y * 0.30f);
    ImGui::BeginChild("##timeline", ImVec2(0, -propsH), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    DrawTimeline(ctx);
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::BeginChild("##taskprops", ImVec2(0, 0));
    EnsembleAsset& a = *g_e.asset;
    if (g_e.selTrack >= 0 && g_e.selTrack < static_cast<int>(a.tracks.size()) && g_e.selTask >= 0 &&
        g_e.selTask < static_cast<int>(a.tracks[g_e.selTrack].tasks.size())) {
        EnsembleTask& task = *a.tracks[g_e.selTrack].tasks[g_e.selTask];
        ImGui::Text("%s", task.GetType().displayName);
        ImGui::SameLine();
        ImGui::TextDisabled("(%s 트랙 '%s')", EnsembleTrackKindName(a.tracks[g_e.selTrack].kind), a.tracks[g_e.selTrack].name.c_str());
        if (DrawReflectedProperties(ctx, task, true)) {
            g_e.dirty = true;
            g_e.lastAppliedTime = -1.0f;
        }
    } else {
        ImGui::TextDisabled("태스크를 클릭하면 여기서 속성을 바꿀 수 있습니다. 애셋을 트랙에 끌어다 놓으면 태스크가 생깁니다.");
    }
    ImGui::EndChild();
    ImGui::End();
}

// MCP·자동화용 접근
std::shared_ptr<EnsembleAsset> EnsembleEditorAsset() { return g_e.asset; }
void EnsembleEditorMarkDirty() { g_e.dirty = true; }
bool EnsembleEditorDirty() { return g_e.asset && g_e.dirty; }
void EnsembleEditorOnAssetRestore(EditorContext& ctx, const std::string& guid, bool after)
{
    if (!g_e.asset || guid != g_e.guid) return;
    if (!after) {
        StopPreview(ctx); // 미리보기 상태가 지금 태스크 객체를 가리키므로 바뀌기 전에 끝낸다
        return;
    }
    g_e.dirty = ctx.dirtyAssets.count(guid) > 0; // 즉시 저장 항목(MCP)이면 파일과 같다
    g_e.dragging = g_e.resizing = false;
    ImGui::ClearActiveID(); // 막대 끌기·입력 중이었다면 끊는다 (옛 값으로 다시 덮어쓰지 않게)
    g_e.lastAppliedTime = -1.0f;
    const int nt = static_cast<int>(g_e.asset->tracks.size());
    if (g_e.selTrack >= nt) g_e.selTrack = g_e.selTask = -1;
    if (g_e.selTrack >= 0 && g_e.selTask >= static_cast<int>(g_e.asset->tracks[static_cast<size_t>(g_e.selTrack)].tasks.size())) g_e.selTask = -1;
    g_e.menuTrack = g_e.taskMenuTrack = g_e.taskMenuTask = -1;
}
bool EnsembleEditorSave()
{
    if (!g_e.asset) return false;
    const bool ok = AssetManager::Save(*g_e.asset);
    if (ok) {
        g_e.dirty = false;
        if (g_e.ctx) g_e.ctx->dirtyAssets.erase(g_e.guid);
    }
    return ok;
}
void EnsembleEditorPreview(EditorContext& ctx, uint64_t targetId, float time, bool play)
{
    if (!g_e.asset) return;
    if (g_e.targetId != targetId || g_e.worldGeneration != ctx.WorldGeneration()) {
        StopPreview(ctx);
        g_e.targetId = targetId;
    }
    g_e.time = time;
    g_e.playing = play;
    g_e.lastAppliedTime = -1.0f;
}

} // namespace ce::editor
