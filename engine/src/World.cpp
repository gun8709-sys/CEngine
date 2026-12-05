#include "ce/World.h"
#include "ce/Audio.h"
#include "ce/Components.h"
#include "ce/Log.h"
#include "ce/Physics2D.h"
#include "ce/Serialization.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <optional>
#include <random>

namespace ce {

World::World() : m_physics2D(std::make_unique<PhysicsWorld2D>()) {}
World::~World()
{
    if (Is(WorldFlags::Playing)) EndPlay();
    Clear();
}

uint64_t World::NewId()
{
    static std::mt19937_64 rng(SDL_GetPerformanceCounter() ^ 0x9E3779B97F4A7C15ull);
    uint64_t id = 0;
    while (id == 0) id = rng();
    return id;
}

GameObject* World::CreateGameObject(const std::string& objName, GameObject* parent)
{
    return CreateWithId(0, objName, parent);
}

GameObject* World::CreateWithId(uint64_t id, const std::string& objName, GameObject* parent, bool beginPlay)
{
    auto obj = std::make_unique<GameObject>();
    obj->m_id = id ? id : NewId();
    obj->name = objName;
    obj->m_world = this;
    obj->m_parent = parent;
    GameObject* raw = obj.get();
    SiblingsOf(parent).push_back(std::move(obj));
    if (Is(WorldFlags::Playing) && beginPlay) {
        // 플레이 중 생성(스폰). BeginPlay 안에서 자기 자신을 지워도 반환 전까지는 해제되지 않게 미룬다
        DeferScope defer(*this);
        BeginPlayObject(*raw);
    }
    return raw;
}

void World::BeginPlaySpawned(GameObject& root)
{
    if (!Is(WorldFlags::Playing) || root.m_world != this) return;
    DeferScope defer(*this); // 순회 중 해제 방지 (Tick 밖에서 불려도 안전)
    BeginPlayObject(root);
}

std::vector<std::unique_ptr<GameObject>>& World::SiblingsOf(GameObject* parent)
{
    return parent ? parent->m_children : m_roots;
}

int World::SiblingIndex(const GameObject* obj) const
{
    const auto& list = obj->m_parent ? obj->m_parent->m_children : m_roots;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].get() == obj) return static_cast<int>(i);
    return -1;
}

std::unique_ptr<GameObject> World::Detach(GameObject* obj)
{
    auto& list = SiblingsOf(obj->m_parent);
    auto it = std::find_if(list.begin(), list.end(), [&](const auto& p) { return p.get() == obj; });
    if (it == list.end()) return nullptr;
    std::unique_ptr<GameObject> owned = std::move(*it);
    list.erase(it);
    return owned;
}

bool World::SetParent(GameObject* obj, GameObject* parent, int index, bool keepWorldTransform)
{
    if (!obj || obj == parent || obj->m_world != this) return false;
    if (parent && parent->IsDescendantOf(obj)) return false;
    // Tick·정리 순회 중에 형제 벡터를 바꾸면 다음 형제를 건너뛰거나 같은 오브젝트를 두 번 돌므로 순회 뒤로 미룬다
    if (Is(WorldFlags::Ticking) || Is(WorldFlags::Flushing)) {
        m_pendingReparent.push_back({ obj, parent, index, keepWorldTransform });
        return true;
    }
    return SetParentNow(obj, parent, index, keepWorldTransform);
}

bool World::SetParentNow(GameObject* obj, GameObject* parent, int index, bool keepWorldTransform)
{
    if (!obj || obj == parent) return false;
    if (parent && parent->IsDescendantOf(obj)) return false; // 미룬 사이 관계가 바뀌었을 수 있어 다시 검사
    const Mat4 world = obj->WorldMatrix();
    // 같은 부모 안에서 뒤로 옮길 때는 자기 자리가 빠지므로 인덱스 보정
    if (obj->m_parent == parent && index >= 0 && SiblingIndex(obj) < index) --index;
    std::unique_ptr<GameObject> owned = Detach(obj);
    if (!owned) return false;
    owned->m_parent = parent;
    auto& list = SiblingsOf(parent);
    if (index < 0 || index > static_cast<int>(list.size())) list.push_back(std::move(owned));
    else list.insert(list.begin() + index, std::move(owned));
    if (keepWorldTransform) obj->SetWorldMatrix(world);
    return true;
}

namespace {
// 순회 중 EndPlay 가 컴포넌트·자식을 추가해도 안전하도록 인덱스로 돈다
void EndPlayRecursive(GameObject& obj)
{
    for (size_t i = 0; i < obj.Components().size(); ++i) obj.Components()[i]->EndPlay();
    for (size_t i = 0; i < obj.Children().size(); ++i) EndPlayRecursive(*obj.Children()[i]);
}
} // namespace

void World::Destroy(GameObject* obj)
{
    if (!obj || obj->m_world != this) return;
    if (Is(WorldFlags::Playing)) {
        if (obj->IsPendingDestroy()) return;
        obj->SetEngineFlag(GameObjectFlags::PendingDestroy, true);
        m_pendingDestroy.push_back(obj);
        // GC: 지우기로 한 순간부터 ObjectPtr 은 nullptr (실제 해제는 프레임 끝). 서브트리·컴포넌트까지
        const std::function<void(GameObject&)> markKill = [&](GameObject& o) {
            o.MarkPendingKill();
            for (const auto& c : o.Components()) c->MarkPendingKill();
            for (const auto& ch : o.Children()) markKill(*ch);
        };
        markKill(*obj);
        if (!Is(WorldFlags::Ticking)) FlushDestroyed(); // 정리 중(Flushing)이면 FlushDestroyed 가 바로 돌아오고 바깥 반복이 처리
        return;
    }
    Detach(obj); // unique_ptr 소멸로 자식까지 제거
}

void World::FlushDestroyed()
{
    // 재진입 금지: EndPlay 안의 Destroy·RemoveComponent 는 대기열에만 넣고, 대기열이 빌 때까지 여기서 반복한다
    if (Is(WorldFlags::Flushing)) return;
    Set(WorldFlags::Flushing, true);
    while (Is(WorldFlags::ComponentRemovals) || !m_pendingDestroy.empty() || !m_pendingReparent.empty()) {
        ApplyPendingReparents();
        RemovePendingComponents();
        DestroyPendingObjects();
    }
    Set(WorldFlags::Flushing, false);
}

void World::ApplyPendingReparents()
{
    std::vector<PendingReparent> list;
    list.swap(m_pendingReparent);
    for (const PendingReparent& r : list) {
        if (r.obj->IsPendingDestroy() || (r.parent && r.parent->IsPendingDestroy())) continue; // 곧 사라질 대상
        SetParentNow(r.obj, r.parent, r.index, r.keepWorldTransform);
    }
}

void World::RemovePendingComponents()
{
    if (!Is(WorldFlags::ComponentRemovals)) return;
    Set(WorldFlags::ComponentRemovals, false);
    ForEach([&](GameObject& o) {
        if (!o.HasAnyFlags(GameObjectFlags::HasPendingRemovals)) return true;
        o.SetEngineFlag(GameObjectFlags::HasPendingRemovals, false);
        for (size_t i = 0; i < o.m_components.size();) {
            if (!o.m_components[i]->IsPendingRemove()) {
                ++i;
                continue;
            }
            std::unique_ptr<Component> c = std::move(o.m_components[i]);
            o.m_components.erase(o.m_components.begin() + static_cast<std::ptrdiff_t>(i));
            if (Is(WorldFlags::Playing) && o.HasBegunPlay()) c->EndPlay(); // 여기서의 Destroy 는 대기열로 (오브젝트는 아직 살아 있음)
        }
        return true;
    });
}

void World::DestroyPendingObjects()
{
    if (m_pendingDestroy.empty()) return;
    std::vector<GameObject*> list;
    list.swap(m_pendingDestroy);
    // 아직 아무것도 지우지 않았으니 모두 살아 있다: 조상이 대기열에 있는 것은 조상과 함께 지워지므로 미리 뺀다
    std::vector<GameObject*> roots;
    for (GameObject* obj : list) {
        bool ancestorQueued = false;
        for (GameObject* other : list)
            if (other != obj && obj->IsDescendantOf(other)) ancestorQueued = true;
        if (!ancestorQueued) roots.push_back(obj);
    }
    for (GameObject* obj : roots) {
        if (Is(WorldFlags::Playing) && obj->HasBegunPlay()) EndPlayRecursive(*obj);
        // EndPlay 중 새로 예약된 것 중 이 오브젝트(또는 자손)는 함께 지워지므로 대기열에서 뺀다 (지운 뒤 접근 방지)
        std::erase_if(m_pendingDestroy, [&](GameObject* p) { return p == obj || p->IsDescendantOf(obj); });
        // EndPlay 중 예약된 SetParent 도 지워질 오브젝트를 가리키면 뺀다 (해제 뒤 ApplyPendingReparents 접근 방지)
        const auto dying = [&](GameObject* p) { return p && (p == obj || p->IsDescendantOf(obj)); };
        std::erase_if(m_pendingReparent, [&](const PendingReparent& r) { return dying(r.obj) || dying(r.parent); });
        // 컴포넌트 구성과 상관없이 이 서브트리의 2D 몸체를 모두 없앤다
        // (조인트 상대로만 쓰인 빈 오브젝트·충돌체가 꺼진 오브젝트의 몸체가 남아 해제된 오브젝트를 가리키지 않게)
        m_physics2D->ForgetSubtree(*obj);
        Detach(obj);
    }
}

void World::Clear()
{
    m_pendingDestroy.clear();
    m_pendingReparent.clear();
    Set(WorldFlags::ComponentRemovals, false);
    m_roots.clear();
    m_effects.Clear(); // 되돌리기(WorldFromString→Clear) 뒤 같은 ID 오브젝트를 따라가는 고아 인스턴스가 남지 않게
    m_ui.Reset();      // 지운 오브젝트를 가리키던 UI 상태도 비운다
    m_events.Reset();  // 지운 컴포넌트를 가리키던 구독도 비운다
    if (m_physics2D->Running()) m_physics2D->Start(*this); // 지운 오브젝트의 몸체를 버리고 새로
}

GameObject* World::Find(uint64_t id) const
{
    if (id == 0) return nullptr;
    GameObject* found = nullptr;
    ForEach([&](GameObject& o) {
        if (o.Id() == id) found = &o;
        return found == nullptr;
    });
    return found;
}

GameObject* World::FindByName(const std::string& objName) const
{
    GameObject* found = nullptr;
    ForEach([&](GameObject& o) {
        if (!found && o.name == objName) found = &o;
        return found == nullptr;
    });
    return found;
}

namespace {
bool ForEachImpl(const std::vector<std::unique_ptr<GameObject>>& list, const std::function<bool(GameObject&)>& fn)
{
    // 순회 중 생성으로 벡터가 커져도 안전하게 인덱스로 돈다
    for (size_t i = 0; i < list.size(); ++i) {
        GameObject& o = *list[i];
        if (fn(o)) ForEachImpl(o.Children(), fn);
    }
    return true;
}
} // namespace

void World::ForEach(const std::function<bool(GameObject&)>& fn) const { ForEachImpl(m_roots, fn); }

size_t World::ObjectCount() const
{
    size_t n = 0;
    ForEach([&](GameObject&) { ++n; return true; });
    return n;
}

std::vector<GameObject*> World::FindObjectsWithFlags(GameObjectFlags f, bool all) const
{
    std::vector<GameObject*> out;
    ForEach([&](GameObject& go) {
        if (all ? go.HasAllFlags(f) : go.HasAnyFlags(f)) out.push_back(&go);
        return true;
    });
    return out;
}

int World::ReplaceComponentTypes(const std::function<const TypeInfo*(const TypeInfo&)>& remap)
{
    // 먼저 대상을 모은다 (BeginPlay 가 컴포넌트·오브젝트를 더하거나 지워도 순회가 깨지지 않게)
    struct Target
    {
        GameObject*     owner;
        Component*      component;
        const TypeInfo* type;
    };
    std::vector<Target> targets;
    ForEach([&](GameObject& go) {
        for (const auto& c : go.m_components) {
            if (c->IsPendingRemove()) continue;
            const TypeInfo* nt = remap(c->GetType());
            if (nt && nt != &c->GetType() && nt->factory && nt->IsA(Component::StaticType())) targets.push_back({ &go, c.get(), nt });
        }
        return true;
    });
    if (targets.empty()) return 0;
    std::optional<DeferScope> defer;
    if (Is(WorldFlags::Playing)) defer.emplace(*this);
    // 세 단계로 한다 — ① 모두 EndPlay ② 모두 바꿔 끼움 ③ 모두 BeginPlay.
    // 한 개씩 하면 먼저 BeginPlay 한 새 컴포넌트가 GetComponent 로 아직 안 바뀐 이전 객체를 잡아 두었다가 곧 지워져 매달린다
    struct Swap
    {
        GameObject*                owner;
        Component*                 oldComp;
        std::unique_ptr<Component> fresh;
        bool                       live;
    };
    std::vector<Swap> swaps;
    auto findIn = [](GameObject& go, const Component* c) {
        return std::find_if(go.m_components.begin(), go.m_components.end(), [&](const auto& p) { return p.get() == c; });
    };
    for (const Target& t : targets) {
        GameObject& go = *t.owner;
        if (go.IsPendingDestroy()) continue;
        auto it = findIn(go, t.component);
        if (it == go.m_components.end() || (*it)->IsPendingRemove()) continue; // 앞선 EndPlay 가 지웠다
        std::unique_ptr<Component> fresh(static_cast<Component*>(t.type->factory()));
        fresh->m_owner = &go;
        Serialization::CopyProperties(**it, *fresh);
        const bool live = Is(WorldFlags::Playing) && go.HasBegunPlay();
        if (live) (*it)->EndPlay(); // 다른 정리 경로(RemovePendingComponents)처럼 enabled 와 상관없이 (꺼 둔 컴포넌트도 구독·물리 정리)
        swaps.push_back({ &go, t.component, std::move(fresh), live });
    }
    std::vector<std::unique_ptr<Component>> olds;
    std::vector<std::pair<Component*, Component*>> pairs; // (이전, 새)
    std::vector<std::pair<GameObject*, Component*>> started;
    for (Swap& s : swaps) {
        auto it = findIn(*s.owner, s.oldComp); // EndPlay 가 벡터를 바꿨을 수 있으니 다시 찾는다
        if (it == s.owner->m_components.end()) continue;
        olds.push_back(std::move(*it));
        *it = std::move(s.fresh);
        pairs.emplace_back(olds.back().get(), it->get());
        if (s.live) started.emplace_back(s.owner, it->get());
    }
    const int replaced = static_cast<int>(olds.size());
    for (const auto& [go, comp] : started) {
        auto it = findIn(*go, comp); // 앞선 BeginPlay 가 지웠을 수 있다
        if (it != go->m_components.end() && !(*it)->IsPendingRemove() && comp->enabled) comp->BeginPlay();
    }
    // 실행 상태(Transient)는 BeginPlay 뒤에 이어받는다 — BeginPlay 가 지금 위치 등으로 다시 잡은 기준값을 이전 값으로 되돌린다.
    // 새 객체가 앞선 BeginPlay 로 지워졌어도(DeferScope 로 아직 살아 있음) 복사는 무해하다
    for (const auto& [prev, now] : pairs) Serialization::CopyTransientProperties(*prev, *now);
    olds.clear(); // 이전 객체 소멸 (이전 DLL 은 내리지 않으므로 소멸자 코드는 유효)
    return replaced;
}

void World::BeginPlayObject(GameObject& obj)
{
    if (obj.HasBegunPlay()) return;
    // 예전 씬·코드로 만든 오브젝트도 필수 컴포넌트를 갖추고 시작 (BeginPlay 전이라 아래 반복에서 함께 시작된다)
    for (size_t i = 0; i < obj.m_components.size(); ++i) obj.AddRequiredComponents(obj.m_components[i]->GetType());
    obj.SetEngineFlag(GameObjectFlags::BegunPlay, true);
    // BeginPlay 중 AddComponent 로 붙은 것은 AddComponent 가 이미 BeginPlay 하므로 시작 시점 개수만 돈다
    const size_t n = obj.m_components.size();
    for (size_t i = 0; i < n; ++i)
        if (obj.m_components[i]->enabled) obj.m_components[i]->BeginPlay();
    for (size_t i = 0; i < obj.m_children.size(); ++i) BeginPlayObject(*obj.m_children[i]);
}

void World::BeginPlay()
{
    if (Is(WorldFlags::Playing)) return;
    Set(WorldFlags::Playing, true);
    m_time = 0.0;
    m_ui.Reset();
    m_events.Reset();
    m_physics2D->Start(*this); // 컴포넌트 BeginPlay 가 몸체를 만든다
    Set(WorldFlags::Ticking, true); // BeginPlay 안의 Destroy·RemoveComponent 는 순회가 끝난 뒤 정리
    for (size_t i = 0; i < m_roots.size(); ++i) BeginPlayObject(*m_roots[i]);
    Set(WorldFlags::Ticking, false);
    FlushDestroyed();
    CE_LOGI(Scene, "[%s] BeginPlay (오브젝트 %zu개)", name.c_str(), ObjectCount());
}

void World::Tick(float dt)
{
    if (!Is(WorldFlags::Playing)) return;
    Set(WorldFlags::Ticking, true);
    m_time += dt;
    m_ui.Update(*this); // UI 클릭 이벤트를 먼저 (핸들러 안의 Destroy 는 프레임 끝으로 미뤄진다)
    m_events.SetTime(m_time);
    m_events.Update(dt);   // 지연 실행 이벤트 동작
    m_physics2D->Step(dt); // 2D 물리 → 충돌 알림 → 컴포넌트 Tick 순 (Unity FixedUpdate → Update)
    ForEach([&](GameObject& o) {
        if (!o.active || o.IsPendingDestroy()) return false; // 비활성 오브젝트는 하위까지 쉰다
        for (size_t i = 0; i < o.m_components.size(); ++i) {
            Component* c = o.m_components[i].get();
            if (c->enabled && !c->IsPendingRemove()) c->Tick(dt); // 제거 예약된 것은 건너뜀
        }
        return true;
    });
    Set(WorldFlags::Ticking, false);
    FlushDestroyed(); // 예약된 컴포넌트 제거 + 오브젝트 제거
    m_effects.Update(*this, dt);
}

void World::TickEditor(float dt)
{
    if (Is(WorldFlags::Playing)) return;
    ForEach([&](GameObject& o) {
        if (!o.active) return false;
        for (size_t i = 0; i < o.m_components.size(); ++i)
            if (o.m_components[i]->enabled) o.m_components[i]->EditorTick(dt);
        return true;
    });
    m_effects.Update(*this, dt);
}

void World::EndPlay()
{
    if (!Is(WorldFlags::Playing)) return;
    // 순회 중 EndPlay 안의 Destroy·RemoveComponent 가 m_roots 를 바꾸지 않도록 대기열에만 넣게 한다
    Set(WorldFlags::Flushing, true);
    for (size_t i = 0; i < m_roots.size(); ++i) EndPlayRecursive(*m_roots[i]);
    Set(WorldFlags::Flushing, false);
    Set(WorldFlags::Playing, false);
    FlushDestroyed(); // 예약분 정리 (플레이가 끝났으니 EndPlay 를 다시 부르지 않고 제거만)
    // 같은 월드로 다시 BeginPlay 할 수 있게 시작 표시를 지운다
    ForEach([](GameObject& o) {
        o.SetEngineFlag(GameObjectFlags::BegunPlay, false);
        return true;
    });
    m_physics2D->Stop();
    m_events.Reset();
    m_effects.Clear();
    m_ui.Reset();
    Audio::StopOwner(this); // 이 월드가 낸 소리만 끈다
    CE_LOGI(Scene, "[%s] EndPlay (%.2f초 플레이)", name.c_str(), m_time);
}

bool World::GetActiveCamera(Camera& out) const
{
    const CameraComponent* best = nullptr;
    ForEach([&](GameObject& o) {
        if (!o.active) return false;
        if (auto* cam = o.GetComponent<CameraComponent>(); cam && cam->enabled) {
            if (!best || (cam->primary && !best->primary)) best = cam;
        }
        return true;
    });
    if (!best) return false;
    best->ApplyTo(out);
    return true;
}

} // namespace ce

namespace ce {

CE_IMPLEMENT_CLASS(WorldSettings, "월드 설정")
{
    type.hiddenInEditor = true;
    type.Property(&WorldSettings::skyZenith, "skyZenith", "하늘 위쪽 색").Category("하늘·주변광");
    type.Property(&WorldSettings::skyHorizon, "skyHorizon", "지평선 색").Category("하늘·주변광");
    type.Property(&WorldSettings::groundColor, "groundColor", "지면 반사색").Category("하늘·주변광");
    type.Property(&WorldSettings::ambientIntensity, "ambientIntensity", "주변광 세기").Range(0.0f, 10.0f).Speed(0.01f).Category("하늘·주변광");
    type.Property(&WorldSettings::sunDiskSize, "sunDiskSize", "태양 크기").Range(0.0f, 10.0f).Speed(0.01f).Category("하늘·주변광");
    type.Property(&WorldSettings::fogColor, "fogColor", "안개 색").Category("안개");
    type.Property(&WorldSettings::fogDensity, "fogDensity", "안개 밀도").Range(0.0f, 1.0f).Speed(0.0005f).Category("안개");
    type.Property(&WorldSettings::shadows, "shadows", "그림자").Category("그림자");
    type.Property(&WorldSettings::shadowDistance, "shadowDistance", "그림자 거리(m)").Range(5.0f, 500.0f).Speed(0.5f).Category("그림자");
    type.Property(&WorldSettings::shadowBias, "shadowBias", "깊이 바이어스").Range(0.0f, 0.02f).Speed(0.0001f).Category("그림자");
    type.Property(&WorldSettings::shadowSoftness, "shadowSoftness", "부드러움").Range(0.0f, 5.0f).Speed(0.01f).Category("그림자");
    type.Property(&WorldSettings::exposure, "exposure", "노출").Range(0.01f, 16.0f).Speed(0.01f).Category("포스트 프로세스");
    type.Property(&WorldSettings::bloomIntensity, "bloomIntensity", "블룸 세기").Range(0.0f, 5.0f).Speed(0.01f).Category("포스트 프로세스");
    type.Property(&WorldSettings::bloomThreshold, "bloomThreshold", "블룸 임계값").Range(0.0f, 20.0f).Speed(0.01f).Category("포스트 프로세스");
    type.EnumProperty(&WorldSettings::tonemapper, "tonemapper", "톤매핑",
                      { { 0, "ACES", "ACES (3D)" }, { 1, "None", "없음 (2D·원본 색)" }, { 2, "AgX", "AgX (Blender 근사)" } })
        .Category("포스트 프로세스");
    type.Property(&WorldSettings::agxLookContrast, "agxLookContrast", "AgX 룩 대비").Range(0.5f, 2.0f).Speed(0.01f).Tooltip("1 = AgX 기본, 1.2 = Blender Medium High Contrast").Category("포스트 프로세스");
    type.Property(&WorldSettings::solidBackground, "solidBackground", "단색 배경").Tooltip("하늘 대신 단색으로 채운다 (2D)").Category("배경");
    type.Property(&WorldSettings::backgroundColor, "backgroundColor", "배경색").Category("배경");
    type.Property(&WorldSettings::backgroundGradient, "backgroundGradient", "배경 그라데이션").Tooltip("단색 배경을 위→아래 세로 그라데이션으로").Category("배경");
    type.Property(&WorldSettings::backgroundColorBottom, "backgroundColorBottom", "배경색(아래)").Category("배경");
    type.Property(&WorldSettings::lodEnabled, "lodEnabled", "LOD 사용").Category("최적화");
    type.Property(&WorldSettings::lodDistanceScale, "lodDistanceScale", "LOD 거리 배율").Range(0.05f, 20.0f).Speed(0.01f).Category("최적화");
    type.Property(&WorldSettings::killZ, "killZ", "KillZ").Speed(0.5f).Tooltip("플레이어가 이 높이 아래로 떨어지면 시작 위치로").Category("게임");
    type.Property(&WorldSettings::gravity2D, "gravity2D", "2D 중력(m/s²)").Speed(0.05f).Category("게임");
    type.Property(&WorldSettings::layerNames, "layerNames", "2D 충돌 레이어 이름").Category("게임").Tooltip("쉼표로 구분, 0번부터 (충돌체의 레이어·부딪힐 레이어에 쓰인다)");
}

} // namespace ce
