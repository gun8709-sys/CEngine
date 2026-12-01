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

void TypeRegistry::Register(TypeInfo& type)
{
    auto& map = TypeMap();
    if (map.count(type.name)) return;
    map[type.name] = &type;
    AllTypes().push_back(&type);
}

const TypeInfo* TypeRegistry::Find(const std::string& name)
{
    auto& map = TypeMap();
    auto it = map.find(name);
    return it != map.end() ? it->second : nullptr;
}

const std::vector<TypeInfo*>& TypeRegistry::All() { return AllTypes(); }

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
    // 애셋 컴포넌트
    ModelRenderer::StaticType();
    Animator::StaticType();
    ParticleSystemComponent::StaticType();
    AudioSource::StaticType();
    EnsemblePlayer::StaticType();
    // 앙상블 태스크 (새 태스크 종류는 여기에 추가)
    EnsembleTask::StaticType();
    PlayAnimationTask::StaticType();
    SpawnEffectTask::StaticType();
    PlaySoundTask::StaticType();
    LogEventTask::StaticType();
    SteamAchievementTask::StaticType();
}

} // namespace ce
