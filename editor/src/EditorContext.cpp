#include "EditorContext.h"
#include "ce/Asset.h"
#include "ce/Components.h"
#include "ce/CrashReporter.h"
#include "ce/Sprite2D.h"
#include "ce/Physics2D.h"
#include "ce/Tilemap2D.h"
#include "ce/DemoScene.h"
#include "ce/Input.h"
#include "ce/Log.h"
#include "ce/Project.h"
#include "ce/Serialization.h"
#include "ce/GC.h"
#include "ce/dev/SceneTools.h"

#include <algorithm>

namespace ce::editor {

namespace {
constexpr size_t kMaxUndo = 300;
constexpr size_t kMaxUndoBytes = size_t(512) << 20; // 실행 취소 + 다시 실행 기록 합계 상한 (512MB)

std::string WithSceneExt(std::string p)
{
    if (p.size() < 6 || p.compare(p.size() - 6, 6, ".scene") != 0) p += ".scene";
    return p;
}

std::string FileStem(const std::string& path)
{
    size_t s = path.find_last_of("/\\");
    std::string f = s == std::string::npos ? path : path.substr(s + 1);
    size_t d = f.find_last_of('.');
    return d == std::string::npos ? f : f.substr(0, d);
}

// "Cube" → "Cube (1)", "Cube (1)" → "Cube (2)" — 형제 중 겹치지 않는 이름
std::string UniqueSiblingName(World& world, GameObject* parent, const std::string& name)
{
    std::string base = name;
    if (size_t p = base.rfind(" ("); p != std::string::npos && !base.empty() && base.back() == ')') base = base.substr(0, p);
    const auto& siblings = parent ? parent->Children() : world.Roots();
    for (int n = 1;; ++n) {
        std::string candidate = base + " (" + std::to_string(n) + ")";
        bool used = false;
        for (const auto& s : siblings)
            if (s->name == candidate) used = true;
        if (!used) return candidate;
    }
}

void CopyProperties(const Object& src, Object& dst)
{
    if (&src.GetType() != &dst.GetType()) return;
    src.GetType().ForEachProperty([&](const PropertyInfo& p) {
        switch (p.type) {
        case PropertyType::Bool:   p.Get<bool>(&dst) = p.Get<bool>(&src); break;
        case PropertyType::Int:
        case PropertyType::Enum:   p.Get<int>(&dst) = p.Get<int>(&src); break;
        case PropertyType::Float:  p.Get<float>(&dst) = p.Get<float>(&src); break;
        case PropertyType::Vec3:   p.Get<Vec3>(&dst) = p.Get<Vec3>(&src); break;
        case PropertyType::Vec2:   p.Get<Vec2>(&dst) = p.Get<Vec2>(&src); break;
        case PropertyType::Color:  p.Get<Color>(&dst) = p.Get<Color>(&src); break;
        case PropertyType::String: p.Get<std::string>(&dst) = p.Get<std::string>(&src); break;
        case PropertyType::Asset:  p.Get<AssetRef>(&dst) = p.Get<AssetRef>(&src); break;
        }
    });
}
} // namespace

const char* PlayModeName(PlayMode m)
{
    switch (m) {
    case PlayMode::Viewport:   return "뷰포트 (PIE)";
    case PlayMode::Standalone: return "독립 창 (Standalone)";
    case PlayMode::Pip:        return "PIP 모드";
    case PlayMode::Tray:       return "트레이 모드";
    }
    return "?";
}

EditorContext::EditorContext() : m_editorWorld(std::make_unique<World>()) {}

EditorContext::~EditorContext()
{
    try {
        StopAll(false);
    } catch (...) { // NOLINT(bugprone-empty-catch) 종료 중 외부 프로세스 정리 실패는 무시 (소멸자 밖으로 던지면 terminate)
    }
}

GameObject* EditorContext::Selected() { return ActiveWorld().Find(m_selectedId); }

// ─── 실행 취소 ──────────────────────────────────────────────────────────────

std::string EditorContext::MakeSnapshot() const { return Serialization::WorldToString(*m_editorWorld, false); }

void EditorContext::RestoreSnapshot(const std::string& snapshot)
{
    Serialization::WorldFromString(*m_editorWorld, snapshot);
}

void EditorContext::PushEntry(HistoryEntry e)
{
    e.timeMs = SDL_GetTicks();
    m_undo.push_back(std::move(e));
    m_redo.clear();
    TrimHistory();
}

void EditorContext::TrimHistory()
{
    // 개수와 메모리 둘 다 제한 (큰 씬은 스냅샷 하나가 수 MB). 가장 오래된 것부터 버린다. 마지막 하나는 남긴다
    size_t bytes = HistoryBytes();
    size_t drop = 0;
    while (m_undo.size() - drop > 1 && (m_undo.size() - drop > kMaxUndo || bytes > kMaxUndoBytes)) {
        bytes -= m_undo[drop].state.size() + m_undo[drop].label.size();
        ++drop;
    }
    if (drop) m_undo.erase(m_undo.begin(), m_undo.begin() + static_cast<long>(drop));
    // 확인 전 항목까지 잘렸으면 "모두 헛편집" 판단이 불완전하므로 옛 다시 실행 목록은 되살리지 않는다
    if (drop && m_undo.size() < static_cast<size_t>(std::max(m_unverified, 0))) m_redoBackup.clear();
    m_unverified = std::min(m_unverified, static_cast<int>(m_undo.size()));
}

size_t EditorContext::HistoryBytes() const
{
    size_t n = 0;
    for (const auto& e : m_undo) n += e.state.size() + e.label.size();
    for (const auto& e : m_redo) n += e.state.size() + e.label.size();
    return n;
}

void EditorContext::SetTileTerrain(const Tilemap* tm, int index)
{
    if (!tm || index < 0 || index >= static_cast<int>(tm->Terrains().size())) {
        tileTerrain = -1;
        tileTerrainOwner = 0;
        tileTerrainName.clear();
        return;
    }
    tileTerrain = index;
    tileTerrainOwner = tm->Owner() ? tm->Owner()->Id() : 0;
    tileTerrainName = tm->Terrains()[static_cast<size_t>(index)].name;
}

int EditorContext::TileTerrainFor(const Tilemap& tm)
{
    const uint64_t owner = tm.Owner() ? tm.Owner()->Id() : 0;
    if (tileTerrainName.empty() || owner != tileTerrainOwner) return tileTerrain = -1; // 다른 타일맵에서 고른 지형
    const auto& terrains = tm.Terrains();
    if (tileTerrain >= 0 && tileTerrain < static_cast<int>(terrains.size()) && terrains[static_cast<size_t>(tileTerrain)].name == tileTerrainName)
        return tileTerrain;
    tileTerrain = tm.FindTerrain(tileTerrainName); // 지형 삭제·순서 변경·실행 취소 뒤 이름으로 다시 찾는다 (없으면 끔)
    return tileTerrain;
}

void EditorContext::BeginChange(const std::string& label)
{
    if (IsPlayingInEditor()) return;
    CommitWatches(); // 애셋 편집이 먼저 끝났으면 그것부터 순서대로
    HistoryEntry e;
    e.label = label;
    e.state = MakeSnapshot();
    e.selected = m_selectedId;
    e.dirty = m_dirty;
    // 확인 전(아무것도 안 바꿨을 수도 있는) 첫 항목이면 다시 실행 목록을 잠시 보관한다 (PushEntry 가 어차피 비우므로 옮긴다)
    if (m_unverified == 0) m_redoBackup = std::move(m_redo);
    ++m_unverified;
    PushEntry(std::move(e));
    m_dirty = true;
}

void EditorContext::CancelLastChange(bool wasDirty)
{
    if (IsPlayingInEditor() || m_unverified <= 0 || m_undo.empty() || !m_undo.back().asset.empty()) return;
    m_undo.pop_back();
    if (--m_unverified == 0) {
        m_redo = std::move(m_redoBackup);
        m_redoBackup.clear();
    }
    m_dirty = wasDirty && m_dirty; // 그 사이 저장했으면 지금 상태 = 파일
}

bool EditorContext::Capture(const HistoryEntry& like, HistoryEntry& out) const
{
    out = HistoryEntry{};
    out.label = like.label;
    out.asset = like.asset;
    out.autoSave = like.autoSave;
    out.timeMs = like.timeMs;
    if (like.asset.empty()) {
        out.state = MakeSnapshot();
        out.selected = m_selectedId;
        out.dirty = m_dirty;
        return true;
    }
    auto a = AssetManager::Get<Asset>(AssetRef{ like.asset });
    if (!a) return false;
    out.state = a->UndoState();
    return true;
}

bool EditorContext::Apply(const HistoryEntry& e)
{
    if (e.asset.empty()) {
        RestoreSnapshot(e.state);
        m_selectedId = e.selected;
        m_dirty = e.dirty;
        return true;
    }
    auto a = AssetManager::Get<Asset>(AssetRef{ e.asset });
    if (!a) return false;
    if (onAssetRestore) onAssetRestore(e.asset, false);
    const bool ok = a->RestoreUndoState(e.state);
    if (ok) {
        // 즉시 저장 애셋은 파일에도. 저장이 실패하면 "저장 안 됨" 으로 남겨 다시 저장할 수 있게
        if (!e.autoSave || !AssetManager::Save(*a)) dirtyAssets.insert(e.asset);
        else dirtyAssets.erase(e.asset);
    }
    if (onAssetRestore) onAssetRestore(e.asset, true);
    // 편집기가 복원 직후 손본 것(선택 맞추기 등)까지 포함해 감시 기준을 다시 잡는다
    if (auto it = m_watches.find(e.asset); it != m_watches.end()) it->second.baseline = a->UndoState();
    return ok;
}

void EditorContext::Undo()
{
    VerifyBeforeHistoryOp(true); // 아무것도 안 바꾼 맨 위 항목을 되돌리거나 다시 실행 목록을 잃지 않게
    if (!CanUndo()) return;
    CommitWatches();
    m_unverified = 0;
    m_redoBackup.clear();
    while (!m_undo.empty()) {
        HistoryEntry e = std::move(m_undo.back());
        m_undo.pop_back();
        HistoryEntry now;
        if (!Capture(e, now) || !Apply(e)) { // 애셋이 지워졌으면 그 항목은 버리고 다음 것
            CE_LOGW(Editor, "실행 취소 건너뜀: '%s' (애셋을 찾지 못함)", e.label.c_str());
            continue;
        }
        CE_LOGI(Editor, "실행 취소: %s", e.label.c_str());
        m_redo.push_back(std::move(now));
        break;
    }
    m_activeEditId = 0;
    ++m_historyGen;
}

void EditorContext::Redo()
{
    VerifyBeforeHistoryOp(true);
    if (!CanRedo()) return;
    CommitWatches();
    m_unverified = 0;
    m_redoBackup.clear();
    while (!m_redo.empty()) {
        HistoryEntry e = std::move(m_redo.back());
        m_redo.pop_back();
        HistoryEntry now;
        if (!Capture(e, now) || !Apply(e)) {
            CE_LOGW(Editor, "다시 실행 건너뜀: '%s' (애셋을 찾지 못함)", e.label.c_str());
            continue;
        }
        CE_LOGI(Editor, "다시 실행: %s", e.label.c_str());
        m_undo.push_back(std::move(now));
        break;
    }
    m_activeEditId = 0;
    ++m_historyGen;
}

void EditorContext::JumpTo(int count)
{
    count = std::clamp(count, 0, static_cast<int>(m_undo.size() + m_redo.size()));
    while (static_cast<int>(m_undo.size()) > count && CanUndo()) Undo();
    while (static_cast<int>(m_undo.size()) < count && CanRedo()) Redo();
}

std::vector<EditorContext::HistoryItem> EditorContext::History() const
{
    std::vector<HistoryItem> out;
    out.reserve(m_undo.size() + m_redo.size());
    auto add = [&](const HistoryEntry& e) { out.push_back({ e.label, e.asset, e.state.size(), e.timeMs }); };
    for (const auto& e : m_undo) add(e);
    for (auto it = m_redo.rbegin(); it != m_redo.rend(); ++it) add(*it);
    return out;
}

// 저장한 뒤에는 기록의 다른 모든 지점이 "파일과 다른 상태" 다
void EditorContext::MarkHistoryUnsaved()
{
    for (auto& e : m_undo) e.dirty = true;
    for (auto& e : m_redo) e.dirty = true;
    for (auto& e : m_redoBackup) e.dirty = true;
}

void EditorContext::ClearHistory()
{
    m_undo.clear();
    m_redo.clear();
    m_redoBackup.clear();
    m_unverified = 0;
    m_activeEditId = 0;
    ++m_historyGen;
}

// ─── 애셋 편집 감시 ─────────────────────────────────────────────────────────

void EditorContext::WatchAsset(const std::string& guid, const std::string& label, bool autoSave)
{
    if (guid.empty()) return;
    auto it = m_watches.find(guid);
    if (it == m_watches.end()) {
        auto a = AssetManager::Get<Asset>(AssetRef{ guid });
        if (!a) return;
        it = m_watches.emplace(guid, AssetWatch{ label, a->UndoState(), autoSave, m_frame }).first;
        return;
    }
    AssetWatch& w = it->second;
    if (w.frame == m_frame) {
        // 같은 프레임에 두 패널이 같은 애셋을 보면: 이름은 먼저 부른 쪽, 즉시 저장은 모두 즉시 저장일 때만
        // (Details 처럼 "저장" 버튼으로 저장하는 편집이 실행 취소로 몰래 파일에 쓰이지 않게)
        w.autoSave = w.autoSave && autoSave;
        return;
    }
    w.label = label;
    w.autoSave = autoSave;
    w.frame = m_frame;
}

void EditorContext::CommitAssetEdit(const std::string& guid)
{
    if (auto it = m_watches.find(guid); it != m_watches.end()) CommitWatch(it->first, it->second);
}

void EditorContext::RebaselineAsset(const std::string& guid)
{
    auto it = m_watches.find(guid);
    if (it == m_watches.end()) return;
    if (auto a = AssetManager::Get<Asset>(AssetRef{ guid })) it->second.baseline = a->UndoState();
}

void EditorContext::RecordAssetChange(const std::string& guid, const std::string& label, std::string before, bool autoSave)
{
    auto a = AssetManager::Get<Asset>(AssetRef{ guid });
    if (!a) return;
    std::string now = a->UndoState();
    if (now == before) return;
    VerifyBeforeHistoryOp(false); // 같은 Poll 에서 앞서 찍은 헛편집 씬 항목을 정리한 뒤 기록
    // 이 애셋을 패널이 감시 중이면 감시 기준을 먼저 옮긴다 — 안 그러면 CommitWatches 가 이 변경을 한 번 더 기록한다.
    // 패널에서 끝나지 않은 편집(기준 ≠ before)이 있었다면 그것은 따로 앞 항목으로 남긴다
    if (auto it = m_watches.find(guid); it != m_watches.end()) {
        if (it->second.baseline != before) {
            HistoryEntry p;
            p.label = it->second.label;
            p.asset = guid;
            p.state = std::move(it->second.baseline);
            p.autoSave = it->second.autoSave;
            PushEntry(std::move(p));
        }
        it->second.baseline = now;
    }
    CommitWatches(); // 다른 애셋의 끝난 편집
    HistoryEntry e;
    e.label = label;
    e.asset = guid;
    e.state = std::move(before);
    e.autoSave = autoSave;
    m_unverified = 0;
    m_redoBackup.clear();
    PushEntry(std::move(e));
}

bool EditorContext::CommitWatch(const std::string& guid, AssetWatch& w)
{
    auto a = AssetManager::Get<Asset>(AssetRef{ guid });
    if (!a) return false;
    std::string now = a->UndoState();
    if (now == w.baseline) return false;
    VerifyBeforeHistoryOp(false);
    HistoryEntry e;
    e.label = w.label;
    e.asset = guid;
    e.state = std::move(w.baseline);
    e.autoSave = w.autoSave;
    w.baseline = std::move(now);
    m_unverified = 0;
    m_redoBackup.clear();
    PushEntry(std::move(e));
    return true;
}

void EditorContext::CommitWatches()
{
    for (auto& [guid, w] : m_watches) CommitWatch(guid, w);
}

void EditorContext::VerifyUnverified()
{
    // 확인 전 씬 항목(맨 위부터 연속): "바뀐 뒤 상태" 와 같으면 아무것도 안 바뀐 것 → 지운다.
    // 항목 k 에는 바뀌기 전 상태가 있으므로, k 의 바뀐 뒤 상태 = 그 위 항목의 상태 (맨 위는 지금 월드)
    if (m_unverified <= 0) return;
    std::string after = MakeSnapshot();
    const int n = std::min(m_unverified, static_cast<int>(m_undo.size()));
    int removed = 0;
    int keptAbove = -1; // 지운 항목 바로 위에 남긴 항목 (그 항목의 "바뀌기 전 상태" 가 지운 항목의 상태와 같아진다)
    for (int c = 0, k = static_cast<int>(m_undo.size()) - 1; c < n && k >= 0; ++c, --k) {
        HistoryEntry& e = m_undo[static_cast<size_t>(k)];
        if (!e.asset.empty()) break;
        if (e.state == after) {
            // 저장 상태도 지운 항목 것을 이어받는다 (위에 남긴 항목이 없으면 지금 상태가 곧 그 상태)
            if (keptAbove >= 0) m_undo[static_cast<size_t>(keptAbove)].dirty = e.dirty;
            else m_dirty = e.dirty && m_dirty; // 그 사이 저장했으면 지금 = 파일
            m_undo.erase(m_undo.begin() + k);
            if (keptAbove > k) --keptAbove;
            ++removed;
        } else {
            after = e.state;
            keptAbove = k;
        }
    }
    if (removed == n) m_redo = std::move(m_redoBackup); // 모두 헛편집: 다시 실행 목록을 되살린다
    m_unverified = 0;
    m_redoBackup.clear();
}

void EditorContext::VerifyBeforeHistoryOp(bool evenIfBusy)
{
    // 끌기·브러시 도중이면 아직 안 바뀐 항목이 곧 바뀔 수 있다 → 지우면 그 편집이 기록에서 빠진다
    if (!evenIfBusy && m_editBusy) return;
    if (!IsPlayingInEditor()) VerifyUnverified(); // EndFrame 과 같은 규칙: 씬 확인은 에디터 월드를 편집할 때만
}

void EditorContext::EndFrame(bool busy, bool input)
{
    m_editBusy = busy;
    if (!busy) m_activeEditId = 0; // 위젯을 놓았으면 다음 편집은 새 실행 취소 단위
    if (!busy) {
        if (!IsPlayingInEditor()) VerifyUnverified(); // 씬 확인은 에디터 월드를 편집할 때만
        // 끝난 애셋 편집 (애셋은 플레이 중에 바꿔도 남으므로 PIE 중에도 기록):
        // 입력이 있었던 프레임·편집이 막 끝난 프레임·가끔(코드로 바뀐 경우)만 비교 (매 프레임 직렬화 비용 줄이기)
        if (input || m_wasBusy || m_frame % 30 == 0) CommitWatches();
    }
    m_wasBusy = busy;
    // 이번 프레임에 아무 패널도 감시하지 않은 애셋은 놓는다 (다시 열면 그때 상태가 기준).
    // 놓기 전에 끝나지 않은 편집도 기록한다 (입력 중 다른 애셋·오브젝트를 고른 경우 등 — 안 그러면 기록 없이 사라진다)
    for (auto it = m_watches.begin(); it != m_watches.end();) {
        if (it->second.frame != m_frame) {
            CommitWatch(it->first, it->second);
            it = m_watches.erase(it);
        } else {
            ++it;
        }
    }
    ++m_frame;
}

// ─── 씬 파일 ────────────────────────────────────────────────────────────────

std::string EditorContext::DefaultSceneDir() const { return Project::ContentDir() + "/scenes"; }

void EditorContext::NewScene(bool demo)
{
    StopAll(false);
    if (demo) BuildDemoWorld(*m_editorWorld);
    else {
        m_editorWorld->Clear();
        m_editorWorld->name = "Untitled";
        // 빈 씬도 빛과 카메라는 있어야 플레이 시 무언가 보인다 (Unity 새 씬과 같음)
        GameObject* light = m_editorWorld->CreateGameObject("Directional Light");
        light->position = { 0, 5, 0 };
        light->rotation = { -50, -30, 0 };
        light->AddComponent<DirectionalLight>();
        GameObject* cam = m_editorWorld->CreateGameObject("Main Camera");
        cam->position = { 0, 2, 8 };
        cam->rotation = { -10, 0, 0 };
        cam->AddComponent<CameraComponent>();
    }
    m_scenePath.clear();
    m_selectedId = 0;
    m_dirty = false;
    ClearHistory();
    ++m_worldGeneration;
    CE_LOGI(Editor, "새 씬 (%s)", demo ? "데모" : "빈 씬");
    Crash::Breadcrumb("Editor", demo ? "새 씬 (데모)" : "새 씬");
}

bool EditorContext::OpenScene(const std::string& path)
{
    StopAll(false);
    Crash::Breadcrumb("Editor", "씬 열기 " + path);
    auto w = std::make_unique<World>();
    std::string err;
    if (!Serialization::LoadWorld(*w, path, &err)) {
        CE_LOGW(Editor, "씬 열기 실패: %s (%s)", path.c_str(), err.c_str());
        return false;
    }
    m_editorWorld = std::move(w);
    ++m_worldGeneration;
    m_scenePath = path;
    // 직교 주 카메라가 있는 씬(2D)이면 뷰포트를 2D 보기로, 아니면 3D 로
    Camera probe;
    view2D = m_editorWorld->GetActiveCamera(probe) && probe.orthographic;
    m_selectedId = 0;
    m_dirty = false;
    ClearHistory();
    CE_LOGD(Editor, "씬 열기 완료: %s (루트 오브젝트 %zu개)", path.c_str(), m_editorWorld->Roots().size());
    return true;
}

bool EditorContext::SaveScene()
{
    if (m_scenePath.empty()) return false;
    Crash::Breadcrumb("Editor", "씬 저장 " + m_scenePath);
    if (!Serialization::SaveWorld(*m_editorWorld, m_scenePath)) return false;
    m_dirty = false;
    MarkHistoryUnsaved();
    return true;
}

bool EditorContext::SaveSceneAs(const std::string& path)
{
    const std::string p = WithSceneExt(path);
    Crash::Breadcrumb("Editor", "씬 다른 이름으로 저장 " + p);
    if (m_editorWorld->name.empty() || m_editorWorld->name == "Untitled") m_editorWorld->name = FileStem(p);
    if (!Serialization::SaveWorld(*m_editorWorld, p)) return false;
    m_scenePath = p;
    m_dirty = false;
    MarkHistoryUnsaved();
    return true;
}

namespace {
const SDL_DialogFileFilter kSceneFilter[] = { { "CustomEngine 씬 (*.scene)", "scene" } };

struct DialogRequest { EditorContext* ctx; EditorContext::DialogAction action; };
} // namespace

void EditorContext::ShowOpenDialog(SDL_Window* parent)
{
    std::string dir = DefaultSceneDir();
    std::replace(dir.begin(), dir.end(), '/', '\\');
    auto* req = new DialogRequest{ this, DialogAction::Open };
    SDL_ShowOpenFileDialog(
        [](void* ud, const char* const* files, int) {
            auto* r = static_cast<DialogRequest*>(ud);
            if (files && files[0]) {
                std::lock_guard<std::mutex> lock(r->ctx->m_dialogMutex);
                r->ctx->m_dialogAction = r->action;
                r->ctx->m_dialogPath = files[0];
            }
            delete r;
        },
        req, parent, kSceneFilter, 1, dir.c_str(), false);
}

void EditorContext::ShowSaveAsDialog(SDL_Window* parent)
{
    std::string dir = m_scenePath.empty() ? DefaultSceneDir() + "/" + m_editorWorld->name + ".scene" : m_scenePath;
    std::replace(dir.begin(), dir.end(), '/', '\\');
    auto* req = new DialogRequest{ this, DialogAction::SaveAs };
    SDL_ShowSaveFileDialog(
        [](void* ud, const char* const* files, int) {
            auto* r = static_cast<DialogRequest*>(ud);
            {
                std::lock_guard<std::mutex> lock(r->ctx->m_dialogMutex);
                if (files && files[0]) {
                    r->ctx->m_dialogAction = r->action;
                    r->ctx->m_dialogPath = files[0];
                } else {
                    r->ctx->m_dialogAction = DialogAction::Cancelled; // 저장 뒤 이어 할 동작(종료 등)을 버리게 알린다
                }
            }
            delete r;
        },
        req, parent, kSceneFilter, 1, dir.c_str());
}

EditorContext::DialogOutcome EditorContext::PollDialogResult()
{
    DialogAction action;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(m_dialogMutex);
        action = m_dialogAction;
        path = m_dialogPath;
        m_dialogAction = DialogAction::None;
    }
    DialogOutcome out{ action, false };
    if (action == DialogAction::Open) out.ok = OpenScene(path);
    else if (action == DialogAction::SaveAs) out.ok = SaveSceneAs(path);
    return out;
}

// ─── 플레이 ─────────────────────────────────────────────────────────────────

void EditorContext::Play()
{
    if (play.mode == PlayMode::Viewport) StartPIE();
    else LaunchExternal(play.mode);
}

void EditorContext::StartPIE()
{
    if (m_playWorld) return;
    m_pieBirthMark = GC::BirthMark(); // 이 뒤에 만든 것 = 플레이 중 만든 것 (멈출 때 누수 검사)
    // 에디터 월드를 직렬화→역직렬화해 복제 (UE 의 PIE 월드 복제와 같은 개념). 에디터 월드는 건드리지 않는다
    auto w = std::make_unique<World>();
    if (!Serialization::WorldFromString(*w, Serialization::WorldToString(*m_editorWorld, false))) {
        CE_LOGE(Editor, "PIE 월드 복제 실패");
        return;
    }
    VerifyUnverified(); // 플레이 전 편집의 확인을 끝낸다 (플레이 중에는 확인하지 않음)
    CommitWatches();
    m_playWorld = std::move(w);
    m_paused = false;
    m_activeEditId = 0;
    Input::SetEnabled(false);
    CE_LOGI(Editor, "▶ 뷰포트에서 플레이 시작 (PIE)");
    Crash::Breadcrumb("Editor", "PIE 시작");
    pendingPieCapture = capturePieOnStart;
    m_playWorld->BeginPlay();
}

bool EditorContext::RunPieLeakCheck(std::string* error)
{
    const auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (IsPlayingInEditor()) return fail("플레이 중에는 검사할 수 없습니다 (멈춘 뒤 검사)");
    if (m_pieStopMark == 0) return fail("아직 PIE 를 멈춘 적이 없습니다");
    // 에디터 월드 소속 오브젝트는 PIE 와 무관 (예: 플레이 중 핫 리로드가 에디터 월드 컴포넌트를 새로 만든다)
    World* editorWorld = m_editorWorld.get();
    const auto ignore = [editorWorld](const Object* o) {
        const GameObject* go = o->Cast<GameObject>();
        if (const auto* c = o->Cast<Component>()) go = c->Owner();
        return go && go->GetWorld() == editorWorld;
    };
    const auto leaks = GC::FindLeaksSince(m_pieBirthMark, m_pieStopMark, ignore, 8);
    lastPieLeaks = {};
    lastPieLeaks.ran = true;
    lastPieLeaks.count = leaks.size();
    constexpr size_t kMaxListed = 50; // 결과가 커져도 MCP 응답·로그가 넘치지 않게
    for (const GC::Leak& l : leaks) {
        if (lastPieLeaks.leaks.size() >= kMaxListed) {
            lastPieLeaks.truncated = true;
            break;
        }
        lastPieLeaks.leaks.push_back(l.path.empty() ? l.name : l.name + " — " + GC::FormatPath(l.path));
    }
    if (leaks.empty()) {
        CE_LOGD(GC, "PIE 누수 검사: 플레이 중 만든 오브젝트가 모두 정리됨");
        return true;
    }
    CE_LOGW(GC, "PIE 누수 의심 %zu개 — 플레이를 멈춘 뒤에도 플레이 중 만든 오브젝트가 남아 있음 (MCP gc_leaks · 콘솔 gc.leaks)", leaks.size());
    for (size_t i = 0; i < lastPieLeaks.leaks.size() && i < 8; ++i) CE_LOGW(GC, "  %s", lastPieLeaks.leaks[i].c_str());
    return true;
}

Object* EditorContext::FindGcTarget(const std::string& key, const std::string& component, int componentIndex, std::string* error)
{
    const auto fail = [&](const std::string& why) -> Object* {
        if (error) *error = why;
        return nullptr;
    };
    if (key.empty()) return fail("대상을 지정하세요");
    const bool assetOnly = key.rfind("asset:", 0) == 0; // 오브젝트와 이름이 겹치는 애셋을 고를 때
    const std::string name = assetOnly ? key.substr(6) : key;
    if (!assetOnly) {
        if (GameObject* go = dev::FindObjectByIdOrName(ActiveWorld(), name)) {
            if (componentIndex >= 0) {
                if (static_cast<size_t>(componentIndex) < go->Components().size()) return go->Components()[static_cast<size_t>(componentIndex)].get();
                return fail("componentIndex 범위 밖");
            }
            if (component.empty()) return go;
            const TypeInfo* type = TypeRegistry::Find(component);
            for (const auto& c : go->Components())
                if (type ? c->GetType().IsA(*type) : c->GetType().name == component) return c.get(); // 같은 타입이 여럿이면 첫 번째 (componentIndex 로 고른다)
            return fail("컴포넌트를 찾지 못했습니다: " + component);
        }
    }
    // 캐시에 든 애셋 (불러오지 않는다 — 조사하려고 불러오면 결과가 바뀐다)
    std::vector<Object*> found;
    GC::ForEachObject([&](const GC::ObjectInfo& i) {
        if (const auto* a = i.obj->Cast<Asset>(); a && (a->guid == name || a->name == name)) found.push_back(i.obj);
    });
    if (found.empty()) return fail("대상을 찾지 못했습니다 (오브젝트 ID·이름, 또는 캐시에 올라온 애셋 GUID·이름 — 'asset:이름' 으로 애셋만): " + name);
    if (found.size() > 1) {
        std::string list;
        for (Object* o : found) list += "\n  " + static_cast<Asset*>(o)->guid + " " + GC::Describe(*o);
        return fail("이름이 같은 애셋이 여럿입니다 — GUID 로 지정하세요:" + list);
    }
    return found[0];
}

void EditorContext::StopPIE(bool leakCheck)
{
    if (!m_playWorld) return;
    ReleasePieMouse();
    Crash::Breadcrumb("Editor", "PIE 정지");
    m_playWorld->EndPlay();
    m_playWorld.reset();
    m_paused = false;
    m_activeEditId = 0;
    Input::SetEnabled(false);
    CE_LOGI(Editor, "■ 플레이 정지 — 에디터 월드로 복귀");
    m_pieStopMark = GC::BirthMark(); // 누수 검사 범위 끝 (이 뒤에 에디터에서 만든 것은 PIE 와 무관)
    if (leakCheck && gcLeakCheckOnStop) RunPieLeakCheck();
}

// ce_game 의 "Local\CE_GameQuit_<pid>" 이벤트를 켜서 정상 종료를 요청한다 (정의는 파일 끝 — windows.h 매크로를 이 파일 앞쪽에 퍼뜨리지 않으려고)
bool RequestGameQuit(Sint64 pid);

void EditorContext::StopAll(bool leakCheck)
{
    StopPIE(leakCheck);
    // 먼저 정상 종료를 요청한다 (게임이 Shutdown 을 돌아 트레이 아이콘 제거·녹화 mp4 마무리).
    // 2초 안에 안 끝난 것만 강제 종료 — 강제 종료(TerminateProcess)는 Shutdown 을 건너뛴다
    bool requested = false;
    for (SDL_Process* p : m_processes) {
        const Sint64 pid = SDL_GetNumberProperty(SDL_GetProcessProperties(p), SDL_PROP_PROCESS_PID_NUMBER, 0);
        const bool ok = pid > 0 && RequestGameQuit(pid);
        CE_LOGD(Editor, "외부 실행 pid %lld 에 정상 종료 요청 %s", static_cast<long long>(pid), ok ? "보냄" : "실패");
        if (ok) requested = true;
    }
    if (requested) {
        const Uint64 deadline = SDL_GetTicks() + 2000;
        for (SDL_Process* p : m_processes)
            while (!SDL_WaitProcess(p, false, nullptr) && SDL_GetTicks() < deadline) SDL_Delay(10);
    }
    for (SDL_Process* p : m_processes) {
        if (!SDL_WaitProcess(p, false, nullptr)) {
            CE_LOGW(Editor, "외부 실행(pid %lld)이 정상 종료 요청에 응답하지 않아 강제 종료합니다",
                    static_cast<long long>(SDL_GetNumberProperty(SDL_GetProcessProperties(p), SDL_PROP_PROCESS_PID_NUMBER, 0)));
            SDL_KillProcess(p, true);
        }
        SDL_WaitProcess(p, true, nullptr);
        SDL_DestroyProcess(p);
    }
    if (!m_processes.empty()) CE_LOGI(Editor, "외부 실행 %zu개 종료", m_processes.size());
    m_processes.clear();
}

void EditorContext::TickPlay(float dt)
{
    if (m_playWorld && (!m_paused || m_stepOnce)) m_playWorld->Tick(m_stepOnce && m_paused ? 1.0f / 60.0f : dt);
    m_stepOnce = false;
    Input::EndFrame();
}

void EditorContext::CapturePieMouse(SDL_Window* window)
{
    if (!m_playWorld || !window || m_pieCaptured) return;
    if (!SDL_SetWindowRelativeMouseMode(window, true)) CE_LOGW(Editor, "마우스 잡기 실패: %s", SDL_GetError());
    CE_LOGI(Editor, "PIE 마우스 잡음 (Shift+F1 로 놓기)");
    m_pieCaptured = window;
    Input::SetEnabled(true);
}

void EditorContext::ReleasePieMouse()
{
    if (m_pieCaptured) SDL_SetWindowRelativeMouseMode(m_pieCaptured, false);
    m_pieCaptured = nullptr;
    Input::SetEnabled(false);
}

bool EditorContext::LaunchExternal(PlayMode mode)
{
    const char* base = SDL_GetBasePath();
    if (!base) return false;
    const std::string exe = std::string(base) + Project::GameExeName(); // 엔진: ce_game.exe, 프로젝트 빌드: <이름>.exe
    if (!SDL_GetPathInfo(exe.c_str(), nullptr)) {
        CE_LOGE(Editor, "게임 실행 파일을 찾지 못했습니다: %s", exe.c_str());
        return false;
    }
    // 저장하지 않은 편집도 그대로 플레이되도록 현재 에디터 월드를 임시 씬으로 저장해 넘긴다
    std::string savedDir = SavedDir(); // <프로젝트>/Saved/
    if (!savedDir.empty() && savedDir.back() == '/') savedDir.pop_back();
    SDL_CreateDirectory(savedDir.c_str());
    const char* tag = mode == PlayMode::Pip ? "Pip" : mode == PlayMode::Tray ? "Tray" : "Standalone";
    const std::string scene = savedDir + "/PlayTemp_" + tag + ".scene";
    if (!Serialization::SaveWorld(*m_editorWorld, scene)) return false;

    std::vector<std::string> args = { exe, "--project", Project::ProjectFile(), "--scene", scene };
    if (mode == PlayMode::Standalone) {
        args.push_back("--res");
        args.push_back(std::to_string(play.resW) + "x" + std::to_string(play.resH));
        if (play.fullscreen) args.push_back("--fullscreen");
        args.push_back("--title");
        args.push_back("CustomEngine Game (Standalone)");
    } else {
        args.push_back(mode == PlayMode::Pip ? "--pip" : "--tray");
        if (play.pipLockSize) args.push_back("--lock-size");
        std::string buttons;
        if (play.pipMinimizeButton) buttons += "min";
        if (play.pipCloseButton) buttons += buttons.empty() ? "close" : ",close";
        args.push_back("--pip-buttons");
        args.push_back(buttons.empty() ? "none" : buttons);
        if (play.pipButtonsLeft) args.push_back("--pip-buttons-left");
        if (play.pipOrbitCamera) args.push_back("--pip-orbit");
    }
    if (play.recordExternal) args.push_back("--record"); // 경로 생략 = 실행 파일 옆 Saved/Recordings
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_Process* p = SDL_CreateProcess(argv.data(), false);
    if (!p) {
        CE_LOGE(Editor, "%s 실행 실패: %s", PlayModeName(mode), SDL_GetError());
        return false;
    }
    m_processes.push_back(p);
    const Sint64 pid = SDL_GetNumberProperty(SDL_GetProcessProperties(p), SDL_PROP_PROCESS_PID_NUMBER, 0);
    CE_LOGI(Editor, "▶ %s 실행 (씬 %s, pid %lld)", PlayModeName(mode), scene.c_str(), static_cast<long long>(pid));
    std::string cmd;
    for (const std::string& a : args) cmd += (cmd.empty() ? "" : " ") + a;
    CE_LOGD(Editor, "실행 인자: %s", cmd.c_str());
    Crash::Breadcrumb("Editor", std::string("외부 실행 ") + PlayModeName(mode));
    return true;
}

void EditorContext::PollExternalProcesses()
{
    for (size_t i = 0; i < m_processes.size();) {
        int code = 0;
        if (SDL_WaitProcess(m_processes[i], false, &code)) {
            if (code == 0) CE_LOGI(Editor, "외부 실행 종료 (코드 0)");
            else // 크래시면 게임이 남긴 보고서를 가리킨다 (도움말 > 크래시 보고서, MCP crash_list)
                CE_LOGW(Editor, "외부 실행이 비정상 종료 (코드 %d / 0x%08X). 크래시 보고서: %s", code, static_cast<unsigned>(code), Crash::CrashesDir().c_str());
            SDL_DestroyProcess(m_processes[i]);
            m_processes.erase(m_processes.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

bool EditorContext::KeepPlayChanges(GameObject* playObj)
{
    if (!m_playWorld || !playObj) return false;
    GameObject* edObj = m_editorWorld->Find(playObj->Id());
    if (!edObj) {
        CE_LOGW(Editor, "'%s' 는 플레이 중 생성된 오브젝트라 에디터 월드에 없습니다", playObj->name.c_str());
        return false;
    }
    HistoryEntry e; // PIE 중이라 BeginChange 대신 직접 (에디터 월드 스냅샷)
    m_unverified = 0; // 이 항목은 PIE 중 직접 찍은 것이라 "헛편집" 확인 대상이 아니다
    m_redoBackup.clear();
    e.label = "플레이 중 값 유지: " + playObj->name;
    e.state = MakeSnapshot();
    e.selected = m_selectedId;
    e.dirty = m_dirty;
    PushEntry(std::move(e));
    CopyProperties(*playObj, *edObj);
    const auto& pc = playObj->Components();
    const auto& ec = edObj->Components();
    for (size_t i = 0; i < pc.size() && i < ec.size(); ++i) CopyProperties(*pc[i], *ec[i]);
    m_dirty = true;
    CE_LOGI(Editor, "'%s' 플레이 중 값 → 에디터 월드에 반영", playObj->name.c_str());
    return true;
}

// ─── 편집 동작 ──────────────────────────────────────────────────────────────

GameObject* EditorContext::CreateObject(CreateKind kind, GameObject* parent)
{
    World& w = ActiveWorld();
    const char* names[] = { "GameObject", "Cube", "Sphere", "Plane", "Cylinder", "Directional Light", "Camera", "Player",
                            "Sprite", "Player2D", "Camera2D", "Ground2D", "Crate", "Ball", "Trigger", "Tilemap",
                            "Canvas", "Panel", "Text", "Button", "Progress Bar" };
    BeginChange(std::string("만들기: ") + names[static_cast<int>(kind)]);
    const bool isUI = kind >= CreateKind::UICanvas;
    // UI 요소는 캔버스 아래에 둔다: 부모 쪽에 캔버스가 없으면 캔버스를 먼저 만든다 (Unity 와 같은 동작)
    if (isUI && kind != CreateKind::UICanvas) {
        bool underCanvas = false;
        for (GameObject* p = parent; p; p = p->Parent())
            if (p->GetComponent<UICanvas>()) underCanvas = true;
        if (!underCanvas) {
            GameObject* canvas = nullptr;
            for (const auto& r : w.Roots())
                if (r->GetComponent<UICanvas>()) { canvas = r.get(); break; }
            if (!canvas) {
                canvas = w.CreateGameObject("Canvas", nullptr);
                canvas->AddComponent<UICanvas>();
            }
            parent = canvas;
        }
    }
    GameObject* o = w.CreateGameObject(names[static_cast<int>(kind)], parent);
    if (!parent && !isUI) o->position = spawnPoint;
    auto addRect = [&](Vec2 size) {
        auto* r = o->AddComponent<UIRect>();
        r->size = size;
        return r;
    };

    auto addMesh = [&](MeshShape shape) {
        o->AddComponent<MeshRenderer>()->shape = shape;
        auto* col = o->AddComponent<BoxCollider>();
        if (shape == MeshShape::Plane) {
            col->center = { 0, -0.5f, 0 };
            o->scale = { 10, 1, 10 };
        } else if (!parent) {
            o->position.y += 0.5f; // 바닥 위에 놓이게
        }
    };
    switch (kind) {
    case CreateKind::Empty: break;
    case CreateKind::Cube: addMesh(MeshShape::Cube); break;
    case CreateKind::Sphere: addMesh(MeshShape::Sphere); break;
    case CreateKind::Plane: addMesh(MeshShape::Plane); break;
    case CreateKind::Cylinder: addMesh(MeshShape::Cylinder); break;
    case CreateKind::Light:
        o->AddComponent<DirectionalLight>();
        o->rotation = { -50, -30, 0 };
        if (!parent) o->position.y += 4.0f;
        break;
    case CreateKind::Camera:
        o->AddComponent<CameraComponent>();
        if (!parent) o->position.y += 1.5f;
        break;
    case CreateKind::Player: {
        o->AddComponent<FirstPersonController>();
        GameObject* cam = w.CreateGameObject("Main Camera", o);
        cam->position = { 0, 1.7f, 0 };
        cam->AddComponent<CameraComponent>();
        break;
    }
    case CreateKind::Sprite: o->AddComponent<SpriteRenderer>(); break;
    case CreateKind::Player2D: { // 2D 플랫포머 캐릭터: 스프라이트 + 이동 (발 아래 기준점). 시트를 쓰면 SpriteAnimator 를 붙인다
        auto* sr = o->AddComponent<SpriteRenderer>();
        sr->pivot = { 0.5f, 0.0f };
        sr->size = { 0.8f, 1.0f };
        sr->color = { 0.35f, 0.75f, 1.0f, 1.0f };
        o->AddComponent<PlatformerController2D>();
        // 물체를 밀고 트리거에 닿도록 키네마틱 몸체 + 같은 크기 충돌체
        o->AddComponent<Rigidbody2D>()->bodyType = BodyType2D::Kinematic;
        auto* col = o->AddComponent<BoxCollider2D>();
        col->size = { 0.7f, 1.0f };
        col->offset = { 0.0f, 0.5f };
        break;
    }
    case CreateKind::Camera2D: { // 직교 카메라 (XY 평면을 -Z 방향으로 본다)
        auto* cam = o->AddComponent<CameraComponent>();
        cam->projection = CameraProjection::Orthographic;
        cam->orthoSize = 6.0f;
        o->AddComponent<CameraFollow2D>()->target = "Player2D";
        o->position.z = 10.0f;
        o->rotation = { 0, 0, 0 };
        break;
    }
    case CreateKind::Ground2D: { // 발판: 타일 반복 스프라이트 + 같은 크기 상자 충돌체 (텍스처를 넣으면 늘지 않고 반복)
        auto* sr = o->AddComponent<SpriteRenderer>();
        sr->color = { 0.45f, 0.36f, 0.28f, 1.0f };
        sr->size = { 8.0f, 1.0f };
        sr->tiled = true;
        o->AddComponent<BoxCollider2D>()->size = { 8.0f, 1.0f };
        break;
    }
    case CreateKind::Crate2D: { // 물리 상자: 동적 강체 + 상자 충돌체
        auto* sr = o->AddComponent<SpriteRenderer>();
        sr->size = { 1.0f, 1.0f };
        sr->color = { 0.73f, 0.47f, 0.25f, 1.0f };
        o->AddComponent<Rigidbody2D>();
        o->AddComponent<BoxCollider2D>();
        break;
    }
    case CreateKind::Ball2D: { // 물리 공: 동적 강체 + 원 충돌체 (조금 튕김)
        auto* sr = o->AddComponent<SpriteRenderer>();
        sr->size = { 1.0f, 1.0f };
        sr->color = { 0.94f, 0.35f, 0.31f, 1.0f };
        o->AddComponent<Rigidbody2D>();
        o->AddComponent<CircleCollider2D>()->restitution = 0.5f;
        break;
    }
    case CreateKind::Tilemap2D: // 타일맵 + 충돌체 (타일셋은 Details 에서 지정, 칠하기는 타일 팔레트)
        o->AddComponent<Tilemap>();
        o->AddComponent<TilemapCollider2D>();
        o->position = { std::floor(o->position.x), std::floor(o->position.y), 0.0f };
        tileTool = TileTool::Brush;
        break;
    case CreateKind::Trigger2D: // 트리거 영역 (보이지 않음): 들어옴·나감 알림만
        o->AddComponent<BoxCollider2D>()->isTrigger = true;
        break;
    case CreateKind::UICanvas: o->AddComponent<UICanvas>(); break;
    case CreateKind::UIPanel: {
        addRect({ 600, 400 });
        auto* img = o->AddComponent<UIImage>();
        img->color = { 0.08f, 0.09f, 0.12f, 0.85f };
        img->cornerRadius = 16.0f;
        break;
    }
    case CreateKind::UIText: {
        addRect({ 400, 60 });
        o->AddComponent<UIText>();
        break;
    }
    case CreateKind::UIButton: {
        addRect({ 280, 72 });
        o->AddComponent<UIButton>();
        GameObject* label = w.CreateGameObject("Text", o);
        auto* lr = label->AddComponent<UIRect>(); // 버튼 영역을 꽉 채움
        lr->anchorMin = { 0, 0 };
        lr->anchorMax = { 1, 1 };
        lr->size = { 0, 0 };
        auto* t = label->AddComponent<UIText>();
        t->text = "버튼";
        t->fontSize = 30.0f;
        t->wrap = false;
        break;
    }
    case CreateKind::UIProgressBar: {
        addRect({ 400, 28 });
        o->AddComponent<UIProgressBar>();
        break;
    }
    }
    // 이름이 겹치면 번호를 붙인다
    const auto& siblings = parent ? parent->Children() : w.Roots();
    for (const auto& s : siblings)
        if (s.get() != o && s->name == o->name) {
            o->name = UniqueSiblingName(w, parent, o->name);
            break;
        }
    Select(o);
    MarkDirty();
    return o;
}

void EditorContext::DeleteSelected()
{
    GameObject* sel = Selected();
    if (!sel) return;
    BeginChange("삭제: " + sel->name);
    CE_LOGI(Editor, "삭제: %s", sel->name.c_str());
    ActiveWorld().Destroy(sel);
    m_selectedId = 0;
    MarkDirty();
}

bool EditorContext::DuplicateSelected()
{
    GameObject* sel = Selected();
    if (!sel) return false;
    World& w = ActiveWorld();
    const bool wasDirty = m_dirty;
    BeginChange("복제: " + sel->name);
    const std::string text = Serialization::ObjectsToString({ sel });
    GameObject* parent = sel->Parent();
    const int index = w.SiblingIndex(sel);
    auto created = Serialization::ObjectsFromString(w, text, parent, true);
    if (created.empty()) {
        CancelLastChange(wasDirty); // 아무것도 안 바뀌었으니 방금 찍은 실행 취소 항목을 없던 일로
        return false;
    }
    GameObject* dup = created.front();
    dup->name = UniqueSiblingName(w, parent, sel->name);
    w.SetParent(dup, parent, index + 1, false);
    Select(dup);
    MarkDirty();
    return true;
}

void EditorContext::CopySelected()
{
    if (GameObject* sel = Selected()) {
        m_clipboard = Serialization::ObjectsToString({ sel });
        SDL_SetClipboardText(m_clipboard.c_str()); // 다른 에디터 인스턴스로도 붙여 넣을 수 있게
    }
}

void EditorContext::Paste()
{
    std::string text = m_clipboard;
    if (char* sys = SDL_GetClipboardText()) {
        if (SDL_strstr(sys, "CustomEngine.Objects")) text = sys;
        SDL_free(sys);
    }
    if (text.empty()) return;
    World& w = ActiveWorld();
    const bool wasDirty = m_dirty;
    BeginChange("붙여넣기");
    GameObject* sel = Selected();
    GameObject* parent = sel ? sel->Parent() : nullptr;
    auto created = Serialization::ObjectsFromString(w, text, parent, true);
    if (created.empty()) {
        CancelLastChange(wasDirty); // 아무것도 안 바뀌었으니 방금 찍은 실행 취소 항목을 없던 일로
        return;
    }
    if (sel) w.SetParent(created.front(), parent, w.SiblingIndex(sel) + 1, false);
    Select(created.front());
    MarkDirty();
}

void EditorContext::Reparent(GameObject* obj, GameObject* parent, int index)
{
    if (!obj || obj == parent || (parent && parent->IsDescendantOf(obj))) return;
    BeginChange("계층 이동: " + obj->name);
    ActiveWorld().SetParent(obj, parent, index, true);
    MarkDirty();
}

} // namespace ce::editor

// ─── 애셋 배치 ──────────────────────────────────────────────────────────────

#include "ce/Asset.h"
#include "ce/Ensemble.h"
#include "ce/MediaComponents.h"
#include "ce/Video.h"

namespace ce::editor {

GameObject* EditorContext::PlaceAsset(const std::string& guid, const Vec3& at)
{
    const AssetManager::Entry* e = AssetManager::Find(guid);
    if (!e) return nullptr;
    World& w = ActiveWorld();
    if (e->type != AssetType::Mesh && e->type != AssetType::Effect && e->type != AssetType::Sound && e->type != AssetType::Ensemble &&
        e->type != AssetType::Texture && e->type != AssetType::Video)
        return nullptr;
    BeginChange("배치: " + e->name);
    GameObject* o = w.CreateGameObject(e->name);
    o->position = at;
    switch (e->type) {
    case AssetType::Mesh: {
        auto* mr = o->AddComponent<ModelRenderer>();
        mr->mesh.guid = guid;
        if (auto mesh = AssetManager::Get<MeshAsset>(AssetRef{ guid }); mesh && mesh->IsSkinned()) {
            auto* anim = o->AddComponent<Animator>();
            // 같은 스켈레톤으로 임포트된 첫 애니메이션을 기본 클립으로
            for (const AssetManager::Entry& a : AssetManager::Entries())
                if (a.type == AssetType::AnimClip && a.skeleton == mesh->skeleton.guid) {
                    anim->clip.guid = a.guid;
                    break;
                }
            anim->previewInEditor = true;
        }
        break;
    }
    case AssetType::Effect: {
        auto* ps = o->AddComponent<ParticleSystemComponent>();
        ps->effect.guid = guid;
        break;
    }
    case AssetType::Sound: {
        auto* as = o->AddComponent<AudioSource>();
        as->sound.guid = guid;
        break;
    }
    case AssetType::Ensemble: {
        auto* ep = o->AddComponent<EnsemblePlayer>();
        ep->ensemble.guid = guid;
        break;
    }
    case AssetType::Video: { // 동영상 → 세워 둔 화면 (평면 + VideoPlayer, 에디터 미리보기 켬)
        auto v = AssetManager::Get<VideoAsset>(AssetRef{ guid });
        const float aspect = v && v->height > 0 ? static_cast<float>(v->width) / static_cast<float>(v->height) : 16.0f / 9.0f;
        auto* mr = o->AddComponent<MeshRenderer>();
        mr->shape = MeshShape::Plane;
        o->rotation = { 90.0f, 0.0f, 0.0f };
        o->scale = { 2.0f * aspect, 1.0f, 2.0f };
        o->position = at + Vec3{ 0, 1.2f, 0 };
        auto* vp = o->AddComponent<VideoPlayer>();
        vp->video.guid = guid;
        vp->previewInEditor = true;
        break;
    }
    case AssetType::Texture: { // 텍스처 → 2D 스프라이트
        auto* sr = o->AddComponent<SpriteRenderer>();
        sr->texture.guid = guid;
        break;
    }
    default: break;
    }
    Select(o);
    MarkDirty();
    CE_LOGI(Editor, "배치: %s (%s)", e->name.c_str(), AssetTypeName(e->type));
    return o;
}

} // namespace ce::editor

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cwchar>
#endif

namespace ce::editor {

bool RequestGameQuit(Sint64 pid)
{
#ifdef _WIN32
    wchar_t name[64];
    swprintf(name, 64, L"Local\\CE_GameQuit_%lld", static_cast<long long>(pid));
    // 게임이 이미 만든 이벤트를 연다. 아직 없으면(막 실행해 초기화 전) 요청할 수 없으니 false → 강제 종료
    HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    if (!ev) return false;
    const bool ok = SetEvent(ev) != FALSE;
    CloseHandle(ev);
    return ok;
#else
    (void)pid;
    return false;
#endif
}

} // namespace ce::editor
