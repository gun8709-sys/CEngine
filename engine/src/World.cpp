#include "ce/World.h"
#include "ce/Audio.h"
#include "ce/Components.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <random>

namespace ce {

World::World() = default;
World::~World()
{
    if (m_playing) EndPlay();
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

GameObject* World::CreateWithId(uint64_t id, const std::string& objName, GameObject* parent)
{
    auto obj = std::make_unique<GameObject>();
    obj->m_id = id ? id : NewId();
    obj->name = objName;
    obj->m_world = this;
    obj->m_parent = parent;
    GameObject* raw = obj.get();
    SiblingsOf(parent).push_back(std::move(obj));
    if (m_playing) BeginPlayObject(*raw); // 플레이 중 생성(스폰)
    return raw;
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
    if (!obj || obj == parent) return false;
    if (parent && parent->IsDescendantOf(obj)) return false;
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
void EndPlayRecursive(GameObject& obj)
{
    for (const auto& c : obj.Components()) c->EndPlay();
    for (const auto& ch : obj.Children()) EndPlayRecursive(*ch);
}
} // namespace

void World::Destroy(GameObject* obj)
{
    if (!obj || obj->m_world != this) return;
    if (m_playing) {
        if (obj->m_pendingDestroy) return;
        obj->m_pendingDestroy = true;
        m_pendingDestroy.push_back(obj);
        if (!m_ticking) FlushDestroyed();
        return;
    }
    Detach(obj); // unique_ptr 소멸로 자식까지 제거
}

void World::FlushDestroyed()
{
    // 부모가 먼저 지워지면 자식 포인터는 무효가 되므로, 조상이 대기열에 없는 것만 처리
    std::vector<GameObject*> list;
    list.swap(m_pendingDestroy);
    for (GameObject* obj : list) {
        bool ancestorQueued = false;
        for (GameObject* other : list)
            if (other != obj && obj->IsDescendantOf(other)) ancestorQueued = true;
        if (ancestorQueued) continue;
        if (obj->m_begunPlay) EndPlayRecursive(*obj);
        Detach(obj);
    }
}

void World::Clear()
{
    m_pendingDestroy.clear();
    m_roots.clear();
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

void World::BeginPlayObject(GameObject& obj)
{
    if (obj.m_begunPlay) return;
    obj.m_begunPlay = true;
    for (size_t i = 0; i < obj.m_components.size(); ++i)
        if (obj.m_components[i]->enabled) obj.m_components[i]->BeginPlay();
    for (size_t i = 0; i < obj.m_children.size(); ++i) BeginPlayObject(*obj.m_children[i]);
}

void World::BeginPlay()
{
    if (m_playing) return;
    m_playing = true;
    m_time = 0.0;
    m_ui.Reset();
    for (size_t i = 0; i < m_roots.size(); ++i) BeginPlayObject(*m_roots[i]);
    CE_LOG_INFO("[%s] BeginPlay (오브젝트 %zu개)", name.c_str(), ObjectCount());
}

void World::Tick(float dt)
{
    if (!m_playing) return;
    m_ticking = true;
    m_time += dt;
    m_ui.Update(*this); // UI 클릭 이벤트를 먼저 (핸들러 안의 Destroy 는 프레임 끝으로 미뤄진다)
    ForEach([&](GameObject& o) {
        if (!o.active || o.m_pendingDestroy) return false; // 비활성 오브젝트는 하위까지 쉰다
        for (size_t i = 0; i < o.m_components.size(); ++i) {
            Component* c = o.m_components[i].get();
            if (c->enabled) c->Tick(dt);
        }
        return true;
    });
    m_ticking = false;
    FlushDestroyed();
    m_effects.Update(*this, dt);
}

void World::TickEditor(float dt)
{
    if (m_playing) return;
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
    if (!m_playing) return;
    for (const auto& r : m_roots) EndPlayRecursive(*r);
    m_playing = false;
    m_effects.Clear();
    m_ui.Reset();
    Audio::StopOwner(this); // 이 월드가 낸 소리만 끈다
    CE_LOG_INFO("[%s] EndPlay (%.2f초 플레이)", name.c_str(), m_time);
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
    type.Property(&WorldSettings::lodEnabled, "lodEnabled", "LOD 사용").Category("최적화");
    type.Property(&WorldSettings::lodDistanceScale, "lodDistanceScale", "LOD 거리 배율").Range(0.05f, 20.0f).Speed(0.01f).Category("최적화");
    type.Property(&WorldSettings::killZ, "killZ", "KillZ").Speed(0.5f).Tooltip("플레이어가 이 높이 아래로 떨어지면 시작 위치로").Category("게임");
}

} // namespace ce
