#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ce/Camera.h"
#include "ce/Effects.h"
#include "ce/GameObject.h"
#include "ce/Events.h"
#include "ce/UI.h"

namespace ce {

class PhysicsWorld2D;

// 월드 상태 플래그 (하위 16비트 = 엔진 관리, 상위 = 게임 코드 User 비트. GameObjectFlags 와 같은 규칙)
enum class WorldFlags : uint32_t
{
    None              = 0,
    Playing           = 1u << 0, // BeginPlay ~ EndPlay
    Ticking           = 1u << 1, // Tick·BeginPlay·DeferScope 안: Destroy·RemoveComponent 는 미뤄진다
    Flushing          = 1u << 2, // FlushDestroyed 중: Destroy·RemoveComponent 는 대기열에만 넣는다
    ComponentRemovals = 1u << 3, // 제거 예약된 컴포넌트가 있음
    EngineMask        = 0x0000FFFFu,
    User0 = 1u << 16, User1 = 1u << 17, User2 = 1u << 18, User3 = 1u << 19,
    User4 = 1u << 20, User5 = 1u << 21, User6 = 1u << 22, User7 = 1u << 23,
    UserMask          = 0xFFFF0000u,
};
CE_ENUM_FLAGS(WorldFlags)

// 월드 설정 (UE World Settings + 라이팅·포스트 프로세스 기본값). 리플렉션 → Details·직렬화·MCP 자동
enum class Tonemapper : int { ACES = 0, None = 1, AgX = 2 }; // AgX = Blender 4.x 기본 뷰 변환과 같은 곡선 (시안 렌더 색감 일치용)

class WorldSettings : public Object
{
    CE_CLASS(WorldSettings, Object)
public:
    // 하늘·주변광
    Color skyZenith{ 0.18f, 0.34f, 0.62f, 1 };
    Color skyHorizon{ 0.64f, 0.76f, 0.88f, 1 };
    Color groundColor{ 0.32f, 0.30f, 0.27f, 1 };
    float ambientIntensity = 1.0f;
    float sunDiskSize = 1.0f;
    // 안개
    Color fogColor{ 0.64f, 0.76f, 0.88f, 1 };
    float fogDensity = 0.006f;
    // 그림자 (첫 번째 방향광)
    bool  shadows = true;
    float shadowDistance = 40.0f;
    float shadowBias = 0.0012f;
    float shadowSoftness = 1.5f;
    // 포스트 프로세스
    float exposure = 1.0f;
    float bloomIntensity = 0.3f;
    float bloomThreshold = 1.0f; // 이 밝기(선형 HDR)를 넘는 부분만 번진다
    Tonemapper tonemapper = Tonemapper::ACES; // ACES(영화풍, 3D 기본) / 없음(색 그대로, 2D·UI 아트)
    float agxLookContrast = 1.0f;     // AgX 룩 대비 (1 = «AgX Base», Blender «AgX - Medium High Contrast» = 1.2). tonemapper 가 AgX 일 때만 쓴다
    // 배경 (2D): 하늘 대신 단색으로 채운다
    bool  solidBackground = false;
    Color backgroundColor{ 0.12f, 0.13f, 0.17f, 1 };
    bool  backgroundGradient = false; // 단색 배경을 위(backgroundColor)→아래(backgroundColorBottom) 세로 그라데이션으로 (화면 기준)
    Color backgroundColorBottom{ 0.12f, 0.13f, 0.17f, 1 };
    // 최적화
    bool  lodEnabled = true;
    float lodDistanceScale = 1.0f; // 클수록 더 멀리까지 고품질 LOD (UE LOD 거리 배율 대응)
    // 게임
    float killZ = -50.0f; // 이 높이 아래로 떨어진 플레이어는 시작 위치로 (UE KillZ)
    Vec2  gravity2D{ 0.0f, -9.81f }; // 2D 물리 중력 (m/s²)
    std::string layerNames = "Default,Player,Enemy,Item,Ground,Ghost"; // 2D 충돌 레이어 이름 (쉼표 구분, 0번부터)
};

// 씬 = 월드 (Unity Scene + UE UWorld). 루트 게임 오브젝트 목록과 월드 설정을 가진다.
// 에디터 월드를 직렬화→역직렬화해 복제한 것이 PIE 월드이며, 플레이를 멈추면 버린다.
class World
{
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // --- 월드 설정 (World Settings) ---
    std::string   name = "Untitled";
    WorldSettings settings;

    // --- 계층 ---
    GameObject* CreateGameObject(const std::string& objName = "GameObject", GameObject* parent = nullptr);
    // 플레이 중이면 프레임 끝에 제거, 아니면 즉시 제거 (자식 포함)
    void        Destroy(GameObject* obj);
    // 모든 오브젝트·이펙트 인스턴스를 지우고 UI 상태를 초기화 (씬 다시 읽기·되돌리기)
    void        Clear();

    // parent = nullptr 이면 루트로. index < 0 이면 맨 뒤. keepWorldTransform 이면 월드 위치 유지 (Unity 기본 동작)
    // 자기 자신이나 자손 밑으로는 옮기지 않는다 (false 반환)
    bool        SetParent(GameObject* obj, GameObject* parent, int index = -1, bool keepWorldTransform = true);
    int         SiblingIndex(const GameObject* obj) const;
    const std::vector<std::unique_ptr<GameObject>>& Roots() const { return m_roots; }

    GameObject* Find(uint64_t id) const;
    GameObject* FindByName(const std::string& objName) const;
    // 깊이 우선 순회 (부모 → 자식). fn 이 false 를 돌려주면 그 하위는 건너뛴다
    void        ForEach(const std::function<bool(GameObject&)>& fn) const;
    size_t      ObjectCount() const;
    // 플래그 비트를 하나라도(all=true 면 전부) 가진 오브젝트 (깊이 우선 순서)
    std::vector<GameObject*> FindObjectsWithFlags(GameObjectFlags f, bool all = false) const;

    // 핫 리로드: remap 이 새 타입을 돌려주는 컴포넌트를 그 타입의 새 객체로 바꿔 끼운다 (같은 자리, 리플렉션 속성 복사).
    // 플레이 중이면 이전 것은 EndPlay, 새 것은 BeginPlay 를 받는다. 바꾼 개수를 돌려준다
    int         ReplaceComponentTypes(const std::function<const TypeInfo*(const TypeInfo&)>& remap);

    // --- 게임 수명 주기 ---
    void BeginPlay();
    void Tick(float dt);
    void EndPlay();
    bool IsPlaying() const { return HasFlag(m_flags, WorldFlags::Playing); }
    // 에디터 미리보기: 컴포넌트 EditorTick + 이펙트 진행 (플레이 중이 아닐 때 에디터가 매 프레임 호출)
    void TickEditor(float dt);

    // --- 플래그 ---
    WorldFlags GetFlags() const { return m_flags; }
    bool HasAnyFlags(WorldFlags f) const { return HasAnyFlag(m_flags, f); }
    bool HasAllFlags(WorldFlags f) const { return HasFlag(m_flags, f); }
    // User 비트만 기록·해제한다 (엔진 비트는 무시)
    void SetFlags(WorldFlags f) { m_flags |= (f & WorldFlags::UserMask); }
    void ClearFlags(WorldFlags f) { m_flags &= ~(f & WorldFlags::UserMask); }

    EffectSystem&       Effects() { return m_effects; }
    const EffectSystem& Effects() const { return m_effects; }
    // 게임 UI (캔버스 레이아웃·마우스 상호작용·이벤트)
    UISystem&           UI() { return m_ui; }
    const UISystem&     UI() const { return m_ui; }
    // 이벤트 버스 (EventSender·TriggerEvent2D·UIButton·Collectible2D → EventResponse·코드 구독)
    EventBus&           Events() { return m_events; }
    const EventBus&     Events() const { return m_events; }
    // 2D 물리 (플레이 중에만 Running)
    PhysicsWorld2D&       Physics2D() { return *m_physics2D; }
    const PhysicsWorld2D& Physics2D() const { return *m_physics2D; }
    double TimeSeconds() const { return m_time; }

    // 활성 카메라(주 카메라 컴포넌트) 시점. 없으면 false
    bool GetActiveCamera(Camera& out) const;

    // 직렬화용: 지정 ID 로 생성 (0 이면 새 ID). beginPlay=false 면 플레이 중이어도 BeginPlay 를 미룬다
    // (속성·자식을 다 채운 뒤 BeginPlaySpawned 로 한 번에 시작)
    GameObject* CreateWithId(uint64_t id, const std::string& objName, GameObject* parent, bool beginPlay = true);
    // 플레이 중이면 미뤄 둔 서브트리의 BeginPlay 를 실행
    void BeginPlaySpawned(GameObject& root);
    static uint64_t NewId();

private:
    friend class GameObject; // RemoveComponent 의 지연 제거 예약
    std::vector<std::unique_ptr<GameObject>>& SiblingsOf(GameObject* parent);
    std::unique_ptr<GameObject> Detach(GameObject* obj);
    void BeginPlayObject(GameObject& obj);
    bool SetParentNow(GameObject* obj, GameObject* parent, int index, bool keepWorldTransform);
    void ApplyPendingReparents();
    // 프레임 끝 정리: 지연된 컴포넌트 제거 + 오브젝트 제거를 대기열이 빌 때까지 반복 (재진입하지 않음)
    void FlushDestroyed();
    void RemovePendingComponents();
    void DestroyPendingObjects();
    // Tick 밖에서 BeginPlay 를 부를 때 그 안의 Destroy·RemoveComponent 를 끝날 때까지 미룬다 (중첩 안전).
    // 가장 바깥 범위가 끝날 때 한 번에 정리한다
    class DeferScope
    {
    public:
        explicit DeferScope(World& w) : m_w(w), m_prev(w.Is(WorldFlags::Ticking)) { w.Set(WorldFlags::Ticking, true); }
        ~DeferScope()
        {
            m_w.Set(WorldFlags::Ticking, m_prev);
            if (m_prev) return;
            try {
                m_w.FlushDestroyed();
            } catch (...) { // NOLINT(bugprone-empty-catch) 소멸자 밖으로 던지면 terminate. 남은 대기열은 다음 Tick 정리에서 비운다
            }
        }
        DeferScope(const DeferScope&) = delete;
        DeferScope& operator=(const DeferScope&) = delete;
    private:
        World& m_w;
        bool   m_prev;
    };

    std::vector<std::unique_ptr<GameObject>> m_roots;
    WorldFlags m_flags = WorldFlags::None;
    bool Is(WorldFlags f) const { return HasFlag(m_flags, f); }
    void Set(WorldFlags f, bool on) { SetFlag(m_flags, f & WorldFlags::EngineMask, on); }
    double m_time = 0.0;
    std::vector<GameObject*> m_pendingDestroy;
    struct PendingReparent {
        GameObject* obj;
        GameObject* parent;
        int         index;
        bool        keepWorldTransform;
    };
    std::vector<PendingReparent> m_pendingReparent; // Tick·정리 중 SetParent 는 순회 뒤에 적용
    EffectSystem m_effects;
    UISystem     m_ui;
    EventBus     m_events;
    std::unique_ptr<PhysicsWorld2D> m_physics2D;
};

} // namespace ce
