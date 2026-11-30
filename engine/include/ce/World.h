#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ce/Camera.h"
#include "ce/Effects.h"
#include "ce/GameObject.h"

namespace ce {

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
    std::string name = "Untitled";
    Color       backgroundColor{ 0.36f, 0.48f, 0.64f, 1.0f };
    Color       ambientColor{ 0.30f, 0.32f, 0.38f, 1.0f };
    float       killZ = -50.0f; // 이 높이 아래로 떨어진 플레이어는 시작 위치로 (UE KillZ)

    // --- 계층 ---
    GameObject* CreateGameObject(const std::string& objName = "GameObject", GameObject* parent = nullptr);
    // 플레이 중이면 프레임 끝에 제거, 아니면 즉시 제거 (자식 포함)
    void        Destroy(GameObject* obj);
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

    // --- 게임 수명 주기 ---
    void BeginPlay();
    void Tick(float dt);
    void EndPlay();
    bool IsPlaying() const { return m_playing; }
    // 에디터 미리보기: 컴포넌트 EditorTick + 이펙트 진행 (플레이 중이 아닐 때 에디터가 매 프레임 호출)
    void TickEditor(float dt);

    EffectSystem&       Effects() { return m_effects; }
    const EffectSystem& Effects() const { return m_effects; }
    double TimeSeconds() const { return m_time; }

    // 활성 카메라(주 카메라 컴포넌트) 시점. 없으면 false
    bool GetActiveCamera(Camera& out) const;

    // 직렬화용: 지정 ID 로 생성 (0 이면 새 ID)
    GameObject* CreateWithId(uint64_t id, const std::string& objName, GameObject* parent);
    static uint64_t NewId();

private:
    std::vector<std::unique_ptr<GameObject>>& SiblingsOf(GameObject* parent);
    std::unique_ptr<GameObject> Detach(GameObject* obj);
    void BeginPlayObject(GameObject& obj);
    void FlushDestroyed();

    std::vector<std::unique_ptr<GameObject>> m_roots;
    bool   m_playing = false;
    bool   m_ticking = false;
    double m_time = 0.0;
    std::vector<GameObject*> m_pendingDestroy;
    EffectSystem m_effects;
};

} // namespace ce
