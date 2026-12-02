#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ce/EnumFlags.h"
#include "ce/Math.h"
#include "ce/Object.h"

namespace ce {

class GameObject;
class World;
class DebugLines;
class Collider2D;
struct Collision2D;

// 플래그는 하위 16비트 = 엔진이 관리하는 상태(공개 SetFlags 로는 바뀌지 않음), 상위 16비트 = 게임 코드가 쓰는 User 비트.
// 기록: SetFlags/ClearFlags (User 비트만) · 확인: HasAnyFlags/HasAllFlags/GetFlags · 찾기: World::FindObjectsWithFlags, GameObject::FindComponentsWithFlags.
// 실행 중 상태라 씬 파일에 저장되지 않는다

// 컴포넌트 상태
enum class ComponentFlags : uint32_t
{
    None          = 0,
    PendingRemove = 1u << 0, // 플레이 중 RemoveComponent → 월드가 프레임 끝(또는 즉시 정리 시)에 EndPlay 후 제거
    EngineMask    = 0x0000FFFFu,
    User0 = 1u << 16, User1 = 1u << 17, User2 = 1u << 18, User3 = 1u << 19,
    User4 = 1u << 20, User5 = 1u << 21, User6 = 1u << 22, User7 = 1u << 23,
    UserMask      = 0xFFFF0000u,
};
CE_ENUM_FLAGS(ComponentFlags)

// 게임 오브젝트 상태
enum class GameObjectFlags : uint32_t
{
    None               = 0,
    BegunPlay          = 1u << 0, // BeginPlay 를 받음
    PendingDestroy     = 1u << 1, // 플레이 중 Destroy 예약 (프레임 끝에 정리)
    HasPendingRemovals = 1u << 2, // 제거 예약된 컴포넌트가 있음
    LocalMatrixValid   = 1u << 3, // 로컬 행렬 캐시가 유효 (const LocalMatrix 가 갱신하므로 m_flags 는 mutable)
    EngineMask         = 0x0000FFFFu,
    User0 = 1u << 16, User1 = 1u << 17, User2 = 1u << 18, User3 = 1u << 19,
    User4 = 1u << 20, User5 = 1u << 21, User6 = 1u << 22, User7 = 1u << 23,
    UserMask           = 0xFFFF0000u,
};
CE_ENUM_FLAGS(GameObjectFlags)

// 게임 오브젝트에 붙는 기능 단위 (Unity 의 Component / UE 의 UActorComponent 대응).
// 파생 클래스는 CE_CLASS + CE_IMPLEMENT_CLASS 로 속성을 등록하면 Details 패널·직렬화가 자동으로 된다.
class Component : public Object
{
    CE_CLASS(Component, Object)
public:
    bool enabled = true;

    GameObject* Owner() const { return m_owner; }
    World*      GetWorld() const;

    // 게임 수명 주기 (플레이 중인 월드에서만 불린다. UE BeginPlay/Tick/EndPlay)
    virtual void BeginPlay() {}
    virtual void Tick(float /*dt*/) {}
    virtual void EndPlay() {}
    // 에디터(플레이 아님)에서 매 프레임 — 애니메이션·이펙트 미리보기용 (Unity ExecuteInEditMode 대응)
    virtual void EditorTick(float /*dt*/) {}

    // 2D 물리 알림 (Unity OnCollisionEnter2D·OnTriggerEnter2D 대응). 같은 오브젝트의 모든 컴포넌트가 받는다.
    // 알림 안에서의 Destroy·RemoveComponent 는 프레임 끝으로 미뤄진다
    virtual void OnCollisionEnter2D(const Collision2D& /*collision*/) {}
    virtual void OnCollisionExit2D(const Collision2D& /*collision*/) {}
    virtual void OnTriggerEnter2D(Collider2D* /*other*/) {}
    virtual void OnTriggerExit2D(Collider2D* /*other*/) {}

    // 에디터 뷰포트에 보조선 그리기 (Unity OnDrawGizmos 대응). selected = 소유 오브젝트가 선택됨
    virtual void DrawGizmos(DebugLines& /*lines*/, bool /*selected*/) const {}
    // DrawGizmos 가 충돌 모양을 그리는 컴포넌트 (show.collision 표시·선 클릭 선택 대상)
    virtual bool IsCollisionGizmo() const { return false; }

    // 화면에 그려지는 로컬 공간 경계 상자 (에디터 선택·초점용). 그릴 것이 없으면 false
    virtual bool GetLocalBounds(Vec3& /*mn*/, Vec3& /*mx*/) const { return false; }

    // --- 플래그 ---
    ComponentFlags GetFlags() const { return m_flags; }
    bool HasAnyFlags(ComponentFlags f) const { return HasAnyFlag(m_flags, f); }
    bool HasAllFlags(ComponentFlags f) const { return HasFlag(m_flags, f); }
    // User 비트만 기록·해제한다 (엔진 비트는 무시)
    void SetFlags(ComponentFlags f) { m_flags |= (f & ComponentFlags::UserMask); }
    void ClearFlags(ComponentFlags f) { m_flags &= ~(f & ComponentFlags::UserMask); }
    bool IsPendingRemove() const { return HasFlag(m_flags, ComponentFlags::PendingRemove); }

private:
    friend class GameObject;
    friend class World;
    void SetEngineFlag(ComponentFlags f, bool on) { SetFlag(m_flags, f & ComponentFlags::EngineMask, on); }
    GameObject* m_owner = nullptr;
    ComponentFlags m_flags = ComponentFlags::None;
};

// 씬 계층의 노드 (Unity GameObject + Transform). 부모-자식 트리를 이루고 컴포넌트를 가진다.
// 위치·회전·스케일은 부모 기준(로컬)이며, 회전은 오일러 각(도).
class GameObject : public Object
{
    CE_CLASS(GameObject, Object)
public:
    std::string name = "GameObject";
    bool        active = true;
    Vec3        position{ 0, 0, 0 };
    Vec3        rotation{ 0, 0, 0 };
    Vec3        scale{ 1, 1, 1 };

    uint64_t    Id() const { return m_id; }
    World*      GetWorld() const { return m_world; }
    GameObject* Parent() const { return m_parent; }
    const std::vector<std::unique_ptr<GameObject>>& Children() const { return m_children; }
    bool        IsActiveInHierarchy() const;
    bool        IsDescendantOf(const GameObject* other) const;

    // 로컬 행렬 (위치·회전·스케일이 그대로면 캐시를 돌려줘 sin/cos 재계산을 피한다)
    const Mat4& LocalMatrix() const
    {
        if (!HasFlag(m_flags, GameObjectFlags::LocalMatrixValid) || !(position == m_cachedPos) || !(rotation == m_cachedRot) || !(scale == m_cachedScale)) {
            m_cachedPos = position;
            m_cachedRot = rotation;
            m_cachedScale = scale;
            m_cachedLocal = Mat4::TRS(position, rotation, scale);
            m_flags |= GameObjectFlags::LocalMatrixValid;
        }
        return m_cachedLocal;
    }
    Mat4 WorldMatrix() const;
    Vec3 WorldPosition() const { return WorldMatrix().GetTranslation(); }
    // 월드 행렬을 주면 부모 기준 로컬 값으로 분해해 넣는다 (기즈모 조작, 부모 변경 시 위치 유지)
    void SetWorldMatrix(const Mat4& world);

    // --- 컴포넌트 ---
    Component* AddComponent(const TypeInfo& type);
    template <class T> T* AddComponent() { return static_cast<T*>(AddComponent(T::StaticType())); }
    // 붙이고 필수 컴포넌트까지 채운다 (에디터 "컴포넌트 추가"·MCP 가 쓴다 — 빈 오브젝트에 하나만 붙여도 바로 동작)
    // configure = 필수 컴포넌트를 붙인 뒤, 타입의 onAdded 초기화 전에 부른다 (MCP 가 받은 초기 속성 적용 등)
    Component* AddComponentWithRequirements(const TypeInfo& type, const std::function<void(Component*)>& configure = nullptr);
    // type 이 요구하는 컴포넌트 중 빠진 것을 기본값으로 붙인다 (재귀, 이미 있으면 그대로). 붙인 개수
    int AddRequiredComponents(const TypeInfo& type, int depth = 0);
    template <class T> T* GetComponent() const
    {
        for (const auto& c : m_components)
            if (c->IsA<T>()) return static_cast<T*>(c.get());
        return nullptr;
    }
    template <class T> T* GetComponentInChildren() const
    {
        if (T* c = GetComponent<T>()) return c;
        for (const auto& ch : m_children)
            if (T* c = ch->GetComponentInChildren<T>()) return c;
        return nullptr;
    }
    // 플레이 중에는 바로 지우지 않고 예약만 한다 (Tick 도중 제거로 다음 컴포넌트를 건너뛰거나 실행 중인 자신을 지우는 것 방지).
    // Tick 밖이면 같은 호출 안에서 곧바로 정리되고, Tick 안이면 프레임 끝에 EndPlay 후 제거된다
    void RemoveComponent(Component* component);
    void MoveComponent(Component* component, int newIndex);
    const std::vector<std::unique_ptr<Component>>& Components() const { return m_components; }
    // 컴포넌트 중 플래그 비트를 하나라도(all=true 면 전부) 가진 것
    std::vector<Component*> FindComponentsWithFlags(ComponentFlags f, bool all = false) const;

    // --- 플래그 ---
    GameObjectFlags GetFlags() const { return m_flags; }
    bool HasAnyFlags(GameObjectFlags f) const { return HasAnyFlag(m_flags, f); }
    bool HasAllFlags(GameObjectFlags f) const { return HasFlag(m_flags, f); }
    // User 비트만 기록·해제한다 (엔진 비트는 무시)
    void SetFlags(GameObjectFlags f) { m_flags |= (f & GameObjectFlags::UserMask); }
    void ClearFlags(GameObjectFlags f) { m_flags &= ~(f & GameObjectFlags::UserMask); }
    bool HasBegunPlay() const { return HasFlag(m_flags, GameObjectFlags::BegunPlay); }
    bool IsPendingDestroy() const { return HasFlag(m_flags, GameObjectFlags::PendingDestroy); }

private:
    friend class World;
    void SetEngineFlag(GameObjectFlags f, bool on) const { SetFlag(m_flags, f & GameObjectFlags::EngineMask, on); }
    uint64_t    m_id = 0;
    World*      m_world = nullptr;
    GameObject* m_parent = nullptr;
    mutable GameObjectFlags m_flags = GameObjectFlags::None;
    mutable Vec3 m_cachedPos, m_cachedRot, m_cachedScale;
    mutable Mat4 m_cachedLocal;
    std::vector<std::unique_ptr<GameObject>> m_children;
    std::vector<std::unique_ptr<Component>>  m_components;
};

} // namespace ce
