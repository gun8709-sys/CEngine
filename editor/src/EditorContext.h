#pragma once
#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "ce/World.h"

namespace ce { class Tilemap; }

namespace ce::editor {

// 플레이 방식 (UE 플레이 버튼 옆 드롭다운 대응)
enum class PlayMode : int
{
    Viewport = 0,   // 에디터 Viewport 안에서 플레이 (PIE) — 1차 목표
    Standalone = 1, // ce_game.exe 독립 창
    Pip = 2,        // ce_game.exe --pip (투명 오버레이 창)
    Tray = 3,       // ce_game.exe --tray (트레이 상주, Ctrl+좌우 클릭 드래그로 PIP)
};
const char* PlayModeName(PlayMode m);

struct PlaySettings
{
    PlayMode mode = PlayMode::Viewport;
    // Standalone
    int  resW = 1280, resH = 720;
    bool fullscreen = false;
    // PIP / 트레이
    bool pipLockSize = false;
    bool pipMinimizeButton = true;
    bool pipCloseButton = true;
    bool pipButtonsLeft = false;
    bool pipOrbitCamera = false; // 씬 카메라 대신 원점 주위를 도는 카메라
    // 외부 실행(Standalone/PIP/트레이)을 시작하자마자 그 창의 렌더를 녹화 (--record)
    bool recordExternal = false;
};

enum class GizmoOp : int { Translate, Rotate, Scale };

// 타일맵 칠하기 도구 (타일 팔레트에서 고르고 Viewport 에서 칠한다)
enum class TileTool { None, Brush, Erase, Rect };

// 새로 만들 오브젝트 종류 ("게임 오브젝트" 메뉴, Hierarchy + 버튼)
enum class CreateKind { Empty, Cube, Sphere, Plane, Cylinder, Light, Camera, Player, Sprite, Player2D, Camera2D, Ground2D, Crate2D, Ball2D, Trigger2D, Tilemap2D,
                        UICanvas, UIPanel, UIText, UIButton, UIProgressBar }; // UI 는 맨 뒤 (UICanvas 이상 = UI)

// 에디터 상태 한곳 모음 (UE UEditorEngine 의 월드·선택·트랜잭션·PIE 부분 대응).
// 패널들은 이 객체만 보고 그린다.
class EditorContext
{
public:
    EditorContext();
    ~EditorContext();

    // ─── 월드 ───
    World&       EditorWorld() { return *m_editorWorld; }
    World*       PlayWorld() { return m_playWorld.get(); }
    // 지금 보여 줄 월드: PIE 중이면 플레이 월드, 아니면 에디터 월드
    World&       ActiveWorld() { return m_playWorld ? *m_playWorld : *m_editorWorld; }
    bool         IsPlayingInEditor() const { return m_playWorld != nullptr; }
    bool         IsPaused() const { return m_paused; }
    // 에디터 월드가 통째로 바뀔 때(새 씬·씬 열기)마다 1씩 증가 — 월드 포인터를 들고 있는 쪽(앙상블 미리보기 등)이 무효화를 알아챈다
    uint64_t     WorldGeneration() const { return m_worldGeneration; }

    // ─── 선택 (ID 로 기억 → PIE 복제 월드에서도 같은 오브젝트가 선택된다) ───
    GameObject*  Selected();
    uint64_t     SelectedId() const { return m_selectedId; }
    void         Select(GameObject* obj) { m_selectedId = obj ? obj->Id() : 0; if (obj) selectedAsset.clear(); }
    void         SelectId(uint64_t id) { m_selectedId = id; }

    // ─── 실행 취소 (UE 트랜잭션 버퍼 대응) ───
    // 씬 변경(월드 스냅샷)과 애셋 변경(애셋 상태)을 한 기록에 시간 순으로 쌓는다. 항목마다 이름이 붙는다.
    // BeginChange: 바뀌기 직전 상태를 저장한다. PIE 중에는 아무것도 안 함 (플레이 월드 변경은 정지 시 사라짐).
    // 아무것도 바뀌지 않은 항목(같은 값으로 끌기, 같은 칸 다시 칠하기 등)은 EndFrame 에서 저절로 지워진다.
    void BeginChange(const std::string& label = "편집");
    void Undo();
    void Redo();
    bool CanUndo() const { return !m_undo.empty() && !IsPlayingInEditor(); }
    bool CanRedo() const { return !m_redo.empty() && !IsPlayingInEditor(); }
    const char* UndoLabel() const { return m_undo.empty() ? "" : m_undo.back().label.c_str(); }
    const char* RedoLabel() const { return m_redo.empty() ? "" : m_redo.back().label.c_str(); }
    // 기록 목록 (실행 취소 기록 패널·MCP). 오래된 것부터: [0, AppliedCount()) = 적용됨, 그 뒤 = 다시 실행할 수 있는 것
    struct HistoryItem { std::string label; std::string asset; size_t bytes = 0; uint64_t timeMs = 0; };
    std::vector<HistoryItem> History() const;
    int    AppliedCount() const { return static_cast<int>(m_undo.size()); }
    // 기록의 한 지점으로 이동 (count = 그 지점까지 적용된 항목 수, 0 = 맨 처음 상태)
    void   JumpTo(int count);
    size_t HistoryBytes() const;
    void   ClearHistory();
    void MarkDirty() { if (!IsPlayingInEditor()) m_dirty = true; }
    bool IsDirty() const { return m_dirty; }
    // 속성 위젯 하나를 드래그하는 동안 스냅샷을 한 번만 찍기 위한 활성 위젯 ID
    unsigned int ActiveEditId() const { return m_activeEditId; }
    void         SetActiveEditId(unsigned int id) { m_activeEditId = id; }
    // Undo/Redo 할 때마다 증가 (진행 중인 기즈모 끌기 등이 새 실행 취소 단위를 시작하도록)
    uint64_t     HistoryGeneration() const { return m_historyGen; }

    // 애셋 편집 실행 취소: 애셋을 편집하는 패널이 매 프레임(편집 전에) 부른다. 편집이 끝나면(마우스·위젯을 놓으면)
    // 바뀐 상태를 비교해 기록에 남긴다. autoSave = 되돌릴 때 파일에도 바로 저장 (스프라이트 편집기처럼 즉시 저장하는 편집기)
    void WatchAsset(const std::string& guid, const std::string& label, bool autoSave);
    // 패널 밖(MCP 등)에서 애셋을 바꿨을 때: 바뀌기 전 상태(Asset::UndoState)를 넘겨 기록
    void RecordAssetChange(const std::string& guid, const std::string& label, std::string before, bool autoSave);
    // 매 프레임 끝. busy = 마우스 왼쪽을 누르고 있거나 위젯을 편집 중 (그동안은 한 편집이 끝나지 않은 것),
    // input = 이번 프레임에 마우스·키 입력이 있었는지 (없으면 감시 애셋 비교를 가끔만 한다)
    void EndFrame(bool busy, bool input = true);
    // 편집기가 기록에 남기지 않을 자동 보정(앙상블 길이 맞춤 등)을 한 뒤: 지금 상태를 감시 기준으로
    void RebaselineAsset(const std::string& guid);
    // 감시 중인 애셋의 끝나지 않은 편집을 지금 기록 (자동 보정 직전 등)
    void CommitAssetEdit(const std::string& guid);
    // 애셋을 되돌리기 직전·직후에 불림 (앙상블 미리보기 정지 등). after=false 면 직전
    std::function<void(const std::string& guid, bool after)> onAssetRestore;
    // 실행 취소로 바뀐, 아직 파일에 저장하지 않은 애셋 (Details·앙상블 편집기의 "저장" 버튼 활성화)
    std::set<std::string> dirtyAssets;

    // ─── 씬 파일 ───
    const std::string& ScenePath() const { return m_scenePath; }
    void NewScene(bool demo);
    bool OpenScene(const std::string& path);
    bool SaveScene(); // 경로가 없으면 false (호출 측이 다른 이름으로 저장 대화상자를 띄움)
    bool SaveSceneAs(const std::string& path);
    std::string DefaultSceneDir() const;

    // 파일 대화상자(SDL, 다른 스레드에서 콜백)의 결과를 다음 프레임에 처리
    enum class DialogAction { None, Open, SaveAs, Cancelled };
    void ShowOpenDialog(SDL_Window* parent);
    void ShowSaveAsDialog(SDL_Window* parent);
    struct DialogOutcome { DialogAction action = DialogAction::None; bool ok = false; };
    DialogOutcome PollDialogResult(); // 이번 프레임에 끝난 대화상자 결과 (취소는 Cancelled)

    // ─── 플레이 ───
    PlaySettings play;
    void Play();          // play.mode 에 따라 PIE 또는 외부 실행
    void StartPIE();
    void StopPIE(bool leakCheck = true); // leakCheck: 끝난 뒤 누수 검사 (씬 열기·새 씬·종료 때는 건너뛴다 — 전체 GC 비용)
    // PIE 누수 검사: 멈출 때 전체 GC 를 돌고, 플레이 중 만든 GC 오브젝트·GameObject·컴포넌트가 남았으면 경고 (UE 의 PIE 월드 누수 검사 대응)
    struct PieLeakReport
    {
        bool                     ran = false;
        size_t                   count = 0;
        std::vector<std::string> leaks; // "이름 — 루트 경로" (GC 소유 앞 8개만 경로, 최대 50줄)
        bool                     truncated = false;
    };
    bool          gcLeakCheckOnStop = true;
    PieLeakReport lastPieLeaks;
    uint64_t      PieBirthMark() const { return m_pieBirthMark; }
    // 지난 PIE (시작~정지 사이에 만든 것) 기준으로 지금 다시 검사 (lastPieLeaks 갱신). 플레이 중이거나 PIE 기록이 없으면 false + error
    bool          RunPieLeakCheck(std::string* error = nullptr);
    // GC 조사 대상 찾기: 오브젝트 ID·이름 (component 를 주면 그 타입 컴포넌트), 없으면 캐시에 든 애셋 GUID·이름
    // "asset:이름" 이면 애셋만. 같은 이름 애셋이 여럿이면 실패하고 error 에 GUID 목록
    Object*       FindGcTarget(const std::string& key, const std::string& component = {}, int componentIndex = -1, std::string* error = nullptr);
    void StopAll(bool leakCheck = true);     // PIE + 외부 실행 프로세스 모두
    void SetPaused(bool p) { m_paused = p; }
    void StepFrame() { m_stepOnce = true; }
    void TickPlay(float dt);
    bool LaunchExternal(PlayMode mode);
    int  ExternalProcessCount() const { return static_cast<int>(m_processes.size()); }
    void PollExternalProcesses();
    // PIE 마우스 잡기 (Viewport 클릭 시 잡고, Shift+F1·Esc·포커스 상실 시 놓는다)
    void CapturePieMouse(SDL_Window* window);
    void ReleasePieMouse();
    bool IsPieMouseCaptured() const { return m_pieCaptured != nullptr; }
    // PIE 중 선택 오브젝트의 현재 값을 에디터 월드에 반영 (UE "변경 유지" 대응)
    bool KeepPlayChanges(GameObject* playObj);

    // ─── 편집 동작 ───
    GameObject* CreateObject(CreateKind kind, GameObject* parent);
    void DeleteSelected();
    bool DuplicateSelected(); // 실패하면 false (실행 취소 항목도 남기지 않음)
    void CopySelected();
    void Paste();
    bool HasClipboard() const { return !m_clipboard.empty(); }
    // 오브젝트를 다른 부모/위치로 (Hierarchy 드래그 앤 드롭). parent=nullptr 이면 루트
    void Reparent(GameObject* obj, GameObject* parent, int index);

    // ─── 뷰포트 관련 요청 ───
    GizmoOp gizmoOp = GizmoOp::Translate;
    bool    gizmoLocal = false;
    bool    snapEnabled = false;
    float   snapTranslate = 0.5f;
    float   snapRotate = 15.0f;
    float   snapScale = 0.1f;
    bool    showGrid = true;
    bool    view2D = false;     // 뷰포트 2D 보기 (XY 평면 직교). 직교 주 카메라가 있는 씬을 열면 자동으로 켠다
    bool    showGizmoIcons = true;
    TileTool tileTool = TileTool::None; // None 이 아니고 타일맵이 선택돼 있으면 Viewport 왼쪽 클릭이 칠하기
    int      tileBrush = 0;               // 칠할 타일 번호
    // 자동 타일 지형으로 칠하기: 지형은 타일맵 오브젝트 + 이름으로 기억한다 (번호는 지형 삭제·순서 변경·실행 취소로 바뀔 수 있다).
    // tileTerrain 은 TileTerrainFor 가 맞춰 두는 번호 캐시 (0 이상이면 그 지형으로 칠한다)
    int         tileTerrain = -1;
    uint64_t    tileTerrainOwner = 0;
    std::string tileTerrainName;
    void SetTileTerrain(const Tilemap* tm, int index); // tm 이 없거나 index < 0 이면 끔
    int  TileTerrainFor(const Tilemap& tm);            // 이 타일맵에서 칠할 지형 번호 (-1 = 일반 칠하기)
    // 지난 프레임 Viewport 이미지 위치(ImGui 화면 좌표)와 카메라 — MCP 가 월드 점을 화면 점으로 바꿀 때 (시연 녹화·자동 시험)
    float    viewportRect[4] = { 0, 0, 0, 0 };
    Camera   viewportCamera;
    // 패널이 그린 버튼·항목의 화면 사각형 (x, y, w, h — 데스크톱 픽셀). MCP editor_ui_rect 로 마우스 자동 조작·시연 녹화에 쓴다
    std::map<std::string, std::array<float, 4>> uiRects;
    std::string focusWindowRequest; // 다음 프레임에 앞으로 가져올 패널 창 이름 (MCP panel_focus)
    std::string pendingTestCrash;   // MCP debug_crash: 다음 프레임에 일으킬 시험용 크래시 종류
    bool    focusRequested = false; // 선택 오브젝트로 카메라 이동 (F, 더블클릭)
    bool    capturePieOnStart = true; // PIE 시작 즉시 게임이 마우스를 잡는다 (UE 기본 동작)
    bool    pendingPieCapture = false;  // Viewport 패널이 다음 프레임에 처리

    // ─── 개발용 동영상 녹화 (EditorApp 이 처리) ───
    //   Viewport : 뷰포트 렌더 결과만 (에디터 UI 없음, PIE 게임 화면)
    //   Editor   : 에디터 창 전체 (패널·앙상블 편집기 등 UI 포함, 창 밖으로 뺀 패널은 제외)
    // 화면 캡처가 아니라 GPU 렌더 결과를 직접 인코딩하므로 에디터에 포커스가 없거나 다른 창에 가려져도 녹화된다.
    enum class RecordTarget : int { Viewport, Editor };
    struct RecordState
    {
        RecordTarget target = RecordTarget::Viewport;
        int          fps = 30;
        bool         toggleRequested = false; // 툴바·단축키 → EditorApp
        bool         active = false;          // 이하 EditorApp 이 매 프레임 채움
        double       seconds = 0.0;
        std::string  path;                    // 진행 중이거나 마지막으로 저장한 파일
    } record;
    uint64_t renameRequestId = 0;   // Hierarchy 에서 이름 바꾸기 시작 (F2)
    Vec3    spawnPoint{ 0, 0, 0 };  // 새 오브젝트 놓을 자리 (Viewport 가 매 프레임 카메라 앞 바닥 지점으로 갱신)

    // ─── 애셋 ───
    std::string selectedAsset;   // 콘텐츠 브라우저에서 선택한 애셋 GUID (Details 가 애셋 속성을 보여 줌)
    std::string openEnsemble;    // 앙상블 편집기에 열린 애셋 GUID
    bool        showEnsembleEditor = false;
    std::vector<std::string> pendingDroppedFiles; // OS 에서 끌어다 놓은 파일 (다음 프레임에 가져오기)
    void SelectAsset(const std::string& guid) { selectedAsset = guid; if (!guid.empty()) m_selectedId = 0; }
    // 애셋을 씬에 배치 (메시→모델 렌더러(+애니메이터), 이펙트→파티클, 사운드→오디오 소스). 만든 오브젝트 반환
    GameObject* PlaceAsset(const std::string& guid, const Vec3& at);

private:
    void RestoreSnapshot(const std::string& snapshot);
    std::string MakeSnapshot() const;

    struct HistoryEntry
    {
        std::string label;
        std::string asset;      // 비어 있으면 씬(월드) 항목, 아니면 애셋 GUID
        std::string state;      // 월드 스냅샷 또는 Asset::UndoState
        uint64_t    selected = 0;
        bool        dirty = false;    // 이 상태일 때 씬이 저장 안 된 상태였는지 (씬 항목만)
        bool        autoSave = false; // 애셋 항목: 되돌리면 바로 파일에 저장
        uint64_t    timeMs = 0;
    };
    void PushEntry(HistoryEntry e);       // 실행 취소 쪽에 쌓고 다시 실행 목록을 비운다
    bool Capture(const HistoryEntry& like, HistoryEntry& out) const; // 같은 대상의 지금 상태
    bool Apply(const HistoryEntry& e);    // 대상을 e 상태로
    void TrimHistory();
    void CommitWatches();                 // 감시 중인 애셋의 끝난 편집을 기록
    void VerifyUnverified();              // 확인 전 씬 항목 중 아무것도 안 바꾼 것 지우기
    void VerifyBeforeHistoryOp(bool evenIfBusy); // 기록을 바꾸기 전에 확인 전 항목부터 정리 (PIE 중·편집 중에는 하지 않음)
    void CancelLastChange(bool wasDirty); // 방금 BeginChange 한 것을 없던 일로 (실패한 붙여넣기 등)
    void MarkHistoryUnsaved();

    struct AssetWatch { std::string label; std::string baseline; bool autoSave = false; uint64_t frame = 0; };
    std::map<std::string, AssetWatch> m_watches;
    bool CommitWatch(const std::string& guid, AssetWatch& w); // 바뀌었으면 기록 (true)
    uint64_t               m_frame = 0;
    bool                   m_wasBusy = false;
    int                    m_unverified = 0;  // 아직 "정말 바뀌었나" 확인하지 않은 씬 항목 수 (맨 위부터)
    std::vector<HistoryEntry> m_redoBackup;   // 확인 전 항목이 아무것도 안 바꿨으면 되살릴 다시 실행 목록

    std::unique_ptr<World> m_editorWorld;
    std::unique_ptr<World> m_playWorld;
    uint64_t               m_worldGeneration = 0;
    bool                   m_paused = false;
    bool                   m_stepOnce = false;
    uint64_t               m_selectedId = 0;
    uint64_t               m_pieBirthMark = 0;
    uint64_t               m_pieStopMark = 0;
    SDL_Window*            m_pieCaptured = nullptr;

    std::vector<HistoryEntry> m_undo;
    std::vector<HistoryEntry> m_redo;
    bool                   m_dirty = false;
    unsigned int           m_activeEditId = 0;
    bool                   m_editBusy = false; // 지난 프레임에 위젯·마우스로 편집 중이었는가 (편집 중에는 헛편집 확인을 미룬다)
    uint64_t               m_historyGen = 0;

    std::string            m_scenePath;
    std::string            m_clipboard;

    std::mutex             m_dialogMutex;
    DialogAction           m_dialogAction = DialogAction::None;
    std::string            m_dialogPath;

    std::vector<SDL_Process*> m_processes;
};

} // namespace ce::editor
