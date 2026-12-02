#include "ce/Reflection.h"
#include "ce/Asset.h"
#include "ce/Components.h"
#include "ce/Ensemble.h"
#include "ce/MediaComponents.h"
#include "ce/Sprite2D.h"
#include "ce/Physics2D.h"
#include "ce/Tilemap2D.h"
#include "ce/Events.h"
#include "ce/GameObject.h"
#include "ce/Object.h"
#include "ce/World.h"
#include "ce/Project.h"
#include "ce/Video.h"

#include "ce/GC.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace ce {

namespace {
std::vector<TypeInfo*>& AllTypes()
{
    static std::vector<TypeInfo*> s;
    return s;
}
std::unordered_map<std::string, TypeInfo*>& TypeMap()
{
    static std::unordered_map<std::string, TypeInfo*> s;
    return s;
}
} // namespace

namespace {
bool g_moduleScope = false;
TypeRegistry::ModuleLoadResult g_moduleLoad;

// 클래스 기본 오브젝트 표 (TypeInfo* → CDO). 정적 소멸 순서에 얽히지 않게 지우지 않는 힙 객체로 둔다
struct DefaultTable
{
    std::mutex                                     mutex;
    std::unordered_map<const TypeInfo*, Object*>   map;
};
DefaultTable& Defaults()
{
    static auto* s = new DefaultTable();
    return *s;
}
} // namespace

void TypeRegistry::Register(TypeInfo& type)
{
    auto& map = TypeMap();
    auto it = map.find(type.name);
    if (it != map.end()) {
        if (!g_moduleScope || it->second == &type) return;
        // 핫 리로드: 같은 이름의 이전 모듈 타입을 새 정의로 바꾼다 (목록 순서 유지)
        TypeInfo* old = it->second;
        it->second = &type;
        for (TypeInfo*& t : AllTypes())
            if (t == old) t = &type;
        g_moduleLoad.registered.push_back(&type);
        g_moduleLoad.replaced.emplace_back(old, &type);
        return;
    }
    map[type.name] = &type;
    AllTypes().push_back(&type);
    if (g_moduleScope) g_moduleLoad.registered.push_back(&type);
}

void TypeRegistry::BeginModuleLoad()
{
    g_moduleScope = true;
    g_moduleLoad = {};
}

TypeRegistry::ModuleLoadResult TypeRegistry::EndModuleLoad(bool commit, const std::function<bool(const TypeInfo*)>& rollbackFilter)
{
    g_moduleScope = false;
    ModuleLoadResult r = std::move(g_moduleLoad);
    g_moduleLoad = {};
    if (commit) return r;
    // 되돌리기. 로드에 실패한 DLL 은 이미 내려가 있을 수 있으므로 새 TypeInfo 는 역참조하지 않는다 (포인터 값만 비교).
    // rollbackFilter 가 false 인 타입(모듈 초기화 중 처음 등록된 엔진 타입 등)은 그대로 둔다
    auto& map = TypeMap();
    auto& all = AllTypes();
    auto owned = [&](const TypeInfo* t) { return !rollbackFilter || rollbackFilter(t); };
    for (auto it = r.replaced.rbegin(); it != r.replaced.rend(); ++it) {
        if (!owned(it->second)) continue;
        auto* old = const_cast<TypeInfo*>(it->first); // 이전 모듈 (내리지 않으므로 유효)
        map[old->name] = old;
        for (TypeInfo*& t : all)
            if (t == it->second) t = old;
    }
    for (TypeInfo* t : r.registered) {
        if (!owned(t)) continue;
        {
            // 내려간 DLL 의 CDO 는 vtable 이 사라진 메모리를 가리킨다. 다음 DLL 이 같은 주소에 올라와 TypeInfo 주소가 겹쳐도
            // 낡은 CDO 를 돌려주지 않게 표에서 뺀다. GC 목록에도 남아 있으면 마크·집계(Describe 등)가 가상 함수를 불러
            // 죽으므로 포인터 값으로 찾아 목록에서만 뺀다 (객체는 역참조·소멸하지 않음 — 메모리는 의도적으로 남긴다)
            Object* stale = nullptr;
            {
                DefaultTable& d = Defaults();
                std::lock_guard<std::mutex> lock(d.mutex);
                if (auto dit = d.map.find(t); dit != d.map.end()) {
                    stale = dit->second;
                    d.map.erase(dit);
                }
            }
            if (stale) GC::detail::Forget(stale);
        }
        bool wasReplacement = false;
        for (const auto& p : r.replaced) wasReplacement = wasReplacement || p.second == t;
        if (wasReplacement) continue;
        for (auto mit = map.begin(); mit != map.end(); ++mit)
            if (mit->second == t) {
                map.erase(mit);
                break;
            }
        all.erase(std::remove(all.begin(), all.end(), t), all.end());
    }
    return {};
}

bool TypeRegistry::Unregister(const TypeInfo& type)
{
    auto& map = TypeMap();
    auto it = map.find(type.name);
    if (it == map.end() || it->second != &type) return false;
    map.erase(it);
    auto& all = AllTypes();
    all.erase(std::remove(all.begin(), all.end(), &type), all.end());
    return true;
}

const TypeInfo* TypeRegistry::Find(const std::string& name)
{
    auto& map = TypeMap();
    auto it = map.find(name);
    return it != map.end() ? it->second : nullptr;
}

const std::vector<TypeInfo*>& TypeRegistry::All() { return AllTypes(); }

// ─── 클래스 기본 오브젝트 (CDO) ──────────────────────────────────────────────
// 지연 생성: 처음 DefaultObject() 를 부를 때 factory 로 만든다 (보통 첫 씬 저장·스냅샷 때).
// 프로그램 끝까지 지우지 않는다 — 정적 소멸 순서(타입 정보·GC 목록·전역 설정)에 얽히지 않게 의도적으로 남긴다.
// TypeInfo 는 MakeTypeInfo 가 값으로 돌려주므로 구조체 안에 포인터를 두지 않고 여기 표에 둔다
const Object* TypeInfo::DefaultObject() const
{
    DefaultTable& d = Defaults();
    std::lock_guard<std::mutex> lock(d.mutex);
    if (auto it = d.map.find(this); it != d.map.end()) return it->second;
    Object* cdo = factory ? factory() : nullptr; // 추상 타입은 nullptr (그 타입의 실제 객체는 늘 구체 타입이라 쓰일 일 없음)
    d.map[this] = cdo;
    return cdo;
}

bool TypeInfo::HasDefaultObject() const
{
    DefaultTable& d = Defaults();
    std::lock_guard<std::mutex> lock(d.mutex);
    return d.map.count(this) != 0;
}

// ─── Object (GC 등록) ───────────────────────────────────────────────────────
Object::Object() : m_gcIndex(GC::detail::Register(this)) {}
Object::Object(const Object& /*other*/) : m_gcIndex(GC::detail::Register(this)) {}
Object::~Object() { GC::detail::Unregister(this, m_gcIndex); }
void Object::AddToRoot() { GC::detail::SetRooted(m_gcIndex, true); }
void Object::RemoveFromRoot() { GC::detail::SetRooted(m_gcIndex, false); }
bool Object::IsRooted() const { return GC::detail::IsRooted(m_gcIndex); }
void Object::MarkPendingKill() { GC::detail::SetPendingKill(m_gcIndex); }
bool Object::IsPendingKill() const { return GC::detail::IsPendingKill(m_gcIndex); }

TypeInfo& Object::StaticType()
{
    static TypeInfo s_type = [] {
        TypeInfo t;
        t.name = "Object";
        t.displayName = "오브젝트";
        t.hiddenInEditor = true;
        return t;
    }();
    static const bool s_registered = (TypeRegistry::Register(s_type), true);
    (void)s_registered;
    return s_type;
}

void RegisterEngineTypes()
{
    // StaticType() 을 한 번씩 불러 등록한다 (정적 라이브러리 링크 시 등록 코드가 빠지지 않게)
    Object::StaticType();
    GameObject::StaticType();
    Component::StaticType();
    MeshRenderer::StaticType();
    BoxCollider::StaticType();
    DirectionalLight::StaticType();
    CameraComponent::StaticType();
    PointLight::StaticType();
    FirstPersonController::StaticType();
    Rotator::StaticType();
    Oscillator::StaticType();
    // 2D
    SpriteRenderer::StaticType();
    SpriteAnimator::StaticType();
    PlatformerController2D::StaticType();
    CameraFollow2D::StaticType();
    Rigidbody2D::StaticType();
    Collider2D::StaticType();
    BoxCollider2D::StaticType();
    CircleCollider2D::StaticType();
    CapsuleCollider2D::StaticType();
    Collectible2D::StaticType();
    Tilemap::StaticType();
    Joint2D::StaticType();
    HingeJoint2D::StaticType();
    DistanceJoint2D::StaticType();
    WheelJoint2D::StaticType();
    EventSender::StaticType();
    TriggerEvent2D::StaticType();
    EventResponse::StaticType();
    TilemapCollider2D::StaticType();
    // 게임 UI
    UICanvas::StaticType();
    UIRect::StaticType();
    UIImage::StaticType();
    UIText::StaticType();
    UIButton::StaticType();
    UIProgressBar::StaticType();
    UILayout::StaticType();
    WorldSettings::StaticType();
    ProjectSettings::StaticType();
    // 애셋
    Asset::StaticType();
    MeshAsset::StaticType();
    SkeletonAsset::StaticType();
    AnimClipAsset::StaticType();
    SoundAsset::StaticType();
    EffectAsset::StaticType();
    EnsembleAsset::StaticType();
    TextureAsset::StaticType();
    MaterialAsset::StaticType();
    VideoAsset::StaticType();
    // 애셋 컴포넌트
    ModelRenderer::StaticType();
    Animator::StaticType();
    ParticleSystemComponent::StaticType();
    AudioSource::StaticType();
    EnsemblePlayer::StaticType();
    VideoPlayer::StaticType();
    // 앙상블 태스크 (새 태스크 종류는 여기에 추가)
    EnsembleTask::StaticType();
    PlayAnimationTask::StaticType();
    SpawnEffectTask::StaticType();
    PlaySoundTask::StaticType();
    LogEventTask::StaticType();
    SteamAchievementTask::StaticType();
}

} // namespace ce
