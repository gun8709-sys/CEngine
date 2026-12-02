#include "ce/GameObject.h"
#include "ce/World.h"

#include <algorithm>
#include <optional>

namespace ce {

CE_IMPLEMENT_CLASS(Component, "컴포넌트")
{
    type.hiddenInEditor = true;
    type.Property(&Component::enabled, "enabled", "사용");
}

CE_IMPLEMENT_CLASS(GameObject, "게임 오브젝트")
{
    type.hiddenInEditor = true;
    // name·active 는 Details 상단 헤더에서 따로 그린다. 직렬화는 리플렉션으로 일괄 처리
    type.Property(&GameObject::name, "name", "이름");
    type.Property(&GameObject::active, "active", "활성");
    type.Property(&GameObject::position, "position", "위치").Category("Transform").Speed(0.05f);
    type.Property(&GameObject::rotation, "rotation", "회전").Category("Transform").Speed(0.5f);
    type.Property(&GameObject::scale, "scale", "스케일").Category("Transform").Speed(0.02f);
}

World* Component::GetWorld() const { return m_owner ? m_owner->GetWorld() : nullptr; }

bool GameObject::IsActiveInHierarchy() const
{
    for (const GameObject* o = this; o; o = o->m_parent)
        if (!o->active) return false;
    return true;
}

bool GameObject::IsDescendantOf(const GameObject* other) const
{
    for (const GameObject* o = m_parent; o; o = o->m_parent)
        if (o == other) return true;
    return false;
}

Mat4 GameObject::WorldMatrix() const
{
    const Mat4 local = LocalMatrix();
    return m_parent ? m_parent->WorldMatrix() * local : local;
}

void GameObject::SetWorldMatrix(const Mat4& world)
{
    const Mat4 local = m_parent ? m_parent->WorldMatrix().Inverse() * world : world;
    local.Decompose(position, rotation, scale);
}

Component* GameObject::AddComponent(const TypeInfo& type)
{
    if (!type.factory || !type.IsA(Component::StaticType())) return nullptr;
    std::unique_ptr<Component> c(static_cast<Component*>(type.factory()));
    c->m_owner = this;
    Component* raw = c.get();
    m_components.push_back(std::move(c));
    // 플레이 중에 붙인 컴포넌트는 바로 BeginPlay (Unity AddComponent 동작)
    // Tick 밖이면 BeginPlay 안의 Destroy·RemoveComponent 를 끝난 뒤로 미룬다 (호출 중 자기 오브젝트 해제 방지)
    if (m_world && m_world->IsPlaying() && HasBegunPlay() && raw->enabled) {
        World::DeferScope defer(*m_world);
        raw->BeginPlay();
    }
    return raw;
}

Component* GameObject::AddComponentWithRequirements(const TypeInfo& type, const std::function<void(Component*)>& configure)
{
    // 필수 컴포넌트를 다 붙일 때까지 이 오브젝트가 해제되지 않게 정리를 미룬다
    std::optional<World::DeferScope> defer;
    if (m_world && m_world->IsPlaying()) defer.emplace(*m_world);
    Component* c = AddComponent(type);
    if (c) {
        AddRequiredComponents(type);
        if (configure) configure(c);
        for (const TypeInfo* t = &type; t; t = t->super) // 가장 구체적인 타입의 초기화 하나만
            if (t->onAdded) {
                t->onAdded(c);
                break;
            }
    }
    return c;
}

int GameObject::AddRequiredComponents(const TypeInfo& type, int depth)
{
    if (depth > 8) return 0; // 서로 요구하는 잘못된 선언 방지
    int added = 0;
    for (const TypeInfo* t = &type; t; t = t->super)
        for (const ComponentRequirement& r : t->requirements) {
            bool has = false;
            for (const auto& c : m_components)
                if (!c->IsPendingRemove() && c->GetType().IsA(*r.type)) has = true;
            if (has) continue;
            const TypeInfo& make = r.defaultType ? *r.defaultType : *r.type;
            Component* nc = AddComponent(make);
            if (!nc) continue;
            if (r.init) r.init(nc);
            ++added;
            added += AddRequiredComponents(make, depth + 1);
        }
    return added;
}

void GameObject::RemoveComponent(Component* component)
{
    auto it = std::find_if(m_components.begin(), m_components.end(), [&](const auto& c) { return c.get() == component; });
    if (it == m_components.end()) return;
    if (m_world && m_world->IsPlaying()) {
        // 플레이 중: 예약만 하고 월드가 EndPlay 후 제거 (Tick·EndPlay 도중 벡터 변경·자기 삭제 방지)
        if (component->IsPendingRemove()) return;
        component->SetEngineFlag(ComponentFlags::PendingRemove, true);
        SetEngineFlag(GameObjectFlags::HasPendingRemovals, true);
        m_world->Set(WorldFlags::ComponentRemovals, true);
        if (!m_world->Is(WorldFlags::Ticking)) m_world->FlushDestroyed(); // Tick 밖이면 바로 정리 (FlushDestroyed 중이면 그쪽 반복에서 처리)
        return;
    }
    m_components.erase(it);
}

std::vector<Component*> GameObject::FindComponentsWithFlags(ComponentFlags f, bool all) const
{
    std::vector<Component*> out;
    for (const auto& c : m_components)
        if (all ? c->HasAllFlags(f) : c->HasAnyFlags(f)) out.push_back(c.get());
    return out;
}

void GameObject::MoveComponent(Component* component, int newIndex)
{
    auto it = std::find_if(m_components.begin(), m_components.end(), [&](const auto& c) { return c.get() == component; });
    if (it == m_components.end()) return;
    std::unique_ptr<Component> c = std::move(*it);
    m_components.erase(it);
    newIndex = std::clamp(newIndex, 0, static_cast<int>(m_components.size()));
    m_components.insert(m_components.begin() + newIndex, std::move(c));
}

} // namespace ce
