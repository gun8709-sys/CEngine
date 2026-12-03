#include "ce/MediaComponents.h"
#include "ce/DebugDraw.h"
#include "ce/Log.h"
#include "ce/World.h"

#include <algorithm>
#include <cmath>

namespace ce {

// ─── 리플렉션 등록 ───────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(ModelRenderer, "모델 렌더러")
{
    type.Property(&ModelRenderer::mesh, "mesh", "메시").Accepts(AssetType::Mesh);
    type.Property(&ModelRenderer::tint, "tint", "색 곱하기");
    type.Property(&ModelRenderer::materialOverride, "materialOverride", "머티리얼 덮어쓰기").Accepts(AssetType::Material);
    type.Property(&ModelRenderer::metallic, "metallic", "금속성").Range(0.0f, 1.0f).Speed(0.01f).Category("재질");
    type.Property(&ModelRenderer::roughness, "roughness", "거칠기").Range(0.02f, 1.0f).Speed(0.01f).Category("재질");
    type.Property(&ModelRenderer::showBones, "showBones", "뼈 표시(에디터)");
}

CE_IMPLEMENT_CLASS(Animator, "애니메이터")
{
    type.Property(&Animator::clip, "clip", "애니메이션").Accepts(AssetType::AnimClip);
    type.Property(&Animator::playOnStart, "playOnStart", "시작 시 재생");
    type.Property(&Animator::loop, "loop", "반복");
    type.Property(&Animator::speed, "speed", "속도").Range(-10.0f, 10.0f).Speed(0.01f);
    type.Property(&Animator::previewInEditor, "previewInEditor", "에디터 미리보기");
}

CE_IMPLEMENT_CLASS(ParticleSystemComponent, "파티클 시스템")
{
    type.Property(&ParticleSystemComponent::effect, "effect", "이펙트").Accepts(AssetType::Effect);
    type.Property(&ParticleSystemComponent::playOnStart, "playOnStart", "시작 시 재생");
    type.Property(&ParticleSystemComponent::previewInEditor, "previewInEditor", "에디터 미리보기");
    type.Property(&ParticleSystemComponent::offset, "offset", "위치 오프셋").Speed(0.01f);
}

CE_IMPLEMENT_CLASS(AudioSource, "오디오 소스")
{
    type.Property(&AudioSource::sound, "sound", "사운드").Accepts(AssetType::Sound);
    type.Property(&AudioSource::playOnStart, "playOnStart", "시작 시 재생");
    type.Property(&AudioSource::loop, "loop", "반복");
    type.Property(&AudioSource::volume, "volume", "볼륨").Range(0.0f, 4.0f).Speed(0.01f);
}

// ─── ModelRenderer ──────────────────────────────────────────────────────────

std::shared_ptr<MeshAsset> ModelRenderer::Mesh() const { return runtimeMesh ? runtimeMesh : AssetManager::Get<MeshAsset>(mesh); }

std::shared_ptr<SkeletonAsset> ModelRenderer::Skeleton() const
{
    auto m = Mesh();
    return m ? AssetManager::Get<SkeletonAsset>(m->skeleton) : nullptr;
}

void ModelRenderer::EnsureBindPose()
{
    auto m = Mesh();
    if (!m || !m->IsSkinned()) {
        m_skin.clear();
        m_modelBones.clear();
        m_poseMeshGuid.clear();
        m_poseMesh.reset();
        return;
    }
    if (m_poseMeshGuid == mesh.guid && !m_modelBones.empty() && m_poseMesh.lock() == m) return;
    auto skel = Skeleton();
    if (!skel) return;
    std::vector<Transform> local;
    skel->BindPose(local);
    skel->LocalToModel(local, m_modelBones);
    m_poseMeshGuid = mesh.guid;
    m_poseMesh = m;
    m_skin.clear();
}

void ModelRenderer::SetPose(const std::vector<Mat4>& modelBones)
{
    m_modelBones = modelBones;
    m_poseMeshGuid = mesh.guid;
    m_poseMesh = Mesh();
    m_skin.clear();
}

void ModelRenderer::SetBoneScale(int bone, const Vec3& scale)
{
    if (bone < 0) return;
    if (m_boneScaleMesh.lock() != Mesh()) m_boneScale.clear(); // 다른 메시에 걸었던 번호는 버린다
    m_boneScaleMesh = Mesh();
    for (auto& [b, s] : m_boneScale)
        if (b == bone) {
            s = scale;
            m_skin.clear();
            return;
        }
    m_boneScale.emplace_back(bone, scale);
    m_skin.clear();
}

void ModelRenderer::ClearBoneScales()
{
    m_boneScale.clear();
    m_skin.clear();
}

const std::vector<Mat4>& ModelRenderer::SkinMatrices()
{
    EnsureBindPose();
    if (!m_modelBones.empty()) {
        auto m = Mesh();
        if (!m_boneScale.empty() && m_boneScaleMesh.lock() != m) {
            m_boneScale.clear();
            m_skin.clear();
        }
        // 다시 임포트로 역바인드 수가 바뀌면 캐시가 낡았으므로 다시 채운다
        if (m && (m_skin.empty() || m_skin.size() != m->inverseBind.size())) {
            // 뼈 크기 덮어쓰기: 뼈 i 의 모델 행렬 M 에 대해 D = M * S * M^-1 을 i 와 그 자손 모두에 곱한다
            // (자기 축 기준 크기. 자식은 위치와 크기를 함께 물려받아 회전된 자식에는 전단이 생긴다). 부모 번호가 항상 자기보다 앞이라 앞에서부터 한 번 돌면 된다
            const std::vector<Mat4>* bones = &m_modelBones;
            std::vector<Mat4> scaled;
            auto skel = m_boneScale.empty() ? nullptr : Skeleton();
            if (skel && skel->bones.size() == m_modelBones.size()) {
                scaled = m_modelBones;
                const size_t nb = scaled.size();
                std::vector<char> inSub(nb, 0); // 이번 덮어쓰기 뼈의 서브트리 소속
                for (const auto& [bone, s] : m_boneScale) {
                    if (bone < 0 || static_cast<size_t>(bone) >= nb) continue;
                    const Mat4 d = scaled[bone] * Mat4::Scale(s) * scaled[bone].Inverse();
                    std::fill(inSub.begin(), inSub.end(), char(0));
                    for (size_t b = static_cast<size_t>(bone); b < nb; ++b) {
                        const int p = skel->bones[b].parent;
                        if (b != static_cast<size_t>(bone) && (p < 0 || !inSub[p])) continue;
                        inSub[b] = 1;
                        scaled[b] = d * scaled[b];
                    }
                }
                bones = &scaled;
            }
            // 스켈레톤 뼈 수와 역바인드 수가 다를 수 있다 (다른 스켈레톤 연결·손상). 정점 뼈 인덱스는
            // 역바인드 수 미만으로 검증돼 있으므로 그 수만큼 채우고, 포즈가 없는 뼈는 바인드 포즈(단위 행렬)로
            const size_t n = std::min(bones->size(), m->inverseBind.size());
            m_skin.assign(m->inverseBind.size(), Mat4::Identity());
            for (size_t i = 0; i < n; ++i) m_skin[i] = (*bones)[i] * m->inverseBind[i];
        }
    }
    return m_skin;
}

void ModelRenderer::LocalBounds(Vec3& mn, Vec3& mx) const
{
    if (auto m = Mesh()) {
        mn = m->boundsMin;
        mx = m->boundsMax;
    } else {
        mn = { -0.5f, -0.5f, -0.5f };
        mx = { 0.5f, 0.5f, 0.5f };
    }
}

void ModelRenderer::DrawGizmos(DebugLines& lines, bool selected) const
{
    if (!showBones && !selected) return;
    auto skel = Skeleton();
    if (!skel || m_modelBones.size() != skel->bones.size()) return;
    const Mat4 w = Owner()->WorldMatrix();
    const Color c = showBones ? Color{ 0.3f, 0.9f, 1.0f, 1 } : Color{ 0.3f, 0.9f, 1.0f, 0.35f };
    for (size_t i = 0; i < skel->bones.size(); ++i) {
        const int p = skel->bones[i].parent;
        if (p < 0) continue;
        lines.Line(w.TransformPoint(m_modelBones[p].GetTranslation()), w.TransformPoint(m_modelBones[i].GetTranslation()), c, showBones);
    }
}

// ─── Animator ───────────────────────────────────────────────────────────────

bool Animator::PrepareState(ClipState& s, const SkeletonAsset& skel)
{
    if (!s.clip) return false;
    if (s.skeletonGuid != skel.guid || s.boneMap.size() != skel.bones.size()) {
        s.boneMap = s.clip->BuildBoneMap(skel);
        s.skeletonGuid = skel.guid;
    }
    return true;
}

void Animator::Play(const AssetRef& clipRef, bool loopClip, float blendTime, float playSpeed)
{
    auto c = AssetManager::Get<AnimClipAsset>(clipRef);
    if (!c) {
        CE_LOGW(Asset, "애니메이션을 찾지 못함: %s", clipRef.guid.c_str());
        return;
    }
    if (m_current.clip && blendTime > 0.0f) {
        m_previous = m_current;
        m_blend = 0.0f;
        m_blendTime = blendTime;
    } else {
        m_previous = {};
        m_blend = 1.0f;
    }
    m_current = {};
    m_current.clip = c;
    m_current.loop = loopClip;
    m_current.speed = playSpeed;
    m_time = 0.0f;
    m_playing = true;
    Evaluate();
}

void Animator::Stop() { m_playing = false; }

void Animator::SetTime(float t)
{
    m_current.time = t;
    m_time = t;
    m_blend = 1.0f;
    m_previous = {};
    Evaluate();
}

void Animator::BeginPlay()
{
    m_current = {};
    m_previous = {};
    m_playing = false;
    if (playOnStart && clip.IsSet()) Play(clip, loop, 0.0f, speed);
}

void Animator::Tick(float dt) { Advance(dt); }

void Animator::EditorTick(float dt)
{
    if (!previewInEditor) {
        if (m_editorStarted) { // 미리보기를 끄면 바인드 포즈로
            m_editorStarted = false;
            m_playing = false;
            m_current = {};
            if (auto* mr = Owner()->GetComponent<ModelRenderer>()) mr->SetPose({});
        }
        if (m_playing) Advance(dt); // 앙상블 미리보기 등 코드가 재생시킨 경우
        return;
    }
    if (!m_editorStarted || (m_current.clip && m_current.clip->guid != clip.guid)) {
        m_editorStarted = true;
        if (clip.IsSet()) Play(clip, loop, 0.0f, speed);
    }
    m_current.speed = speed;
    Advance(dt);
}

void Animator::Advance(float dt)
{
    if (!m_playing || !m_current.clip) return;
    auto step = [](ClipState& s, float d) {
        if (!s.clip) return;
        s.time += d * s.speed;
        const float len = std::max(s.clip->duration, 1e-4f);
        if (s.loop) {
            s.time = std::fmod(s.time, len);
            if (s.time < 0) s.time += len;
        } else {
            s.time = std::clamp(s.time, 0.0f, len);
        }
    };
    step(m_current, dt);
    step(m_previous, dt);
    m_time = m_current.time;
    if (m_blend < 1.0f) {
        m_blend = m_blendTime > 0 ? std::min(1.0f, m_blend + dt / m_blendTime) : 1.0f;
        if (m_blend >= 1.0f) m_previous = {};
    }
    Evaluate();
}

void Animator::Evaluate()
{
    auto* mr = Owner()->GetComponent<ModelRenderer>();
    if (!mr) return;
    auto skel = mr->Skeleton();
    if (!skel || !m_current.clip) return;
    skel->BindPose(m_local);
    if (PrepareState(m_current, *skel)) m_current.clip->Sample(m_current.time, m_current.boneMap, m_local);
    if (m_previous.clip && m_blend < 1.0f && PrepareState(m_previous, *skel)) {
        skel->BindPose(m_prevLocal);
        m_previous.clip->Sample(m_previous.time, m_previous.boneMap, m_prevLocal);
        for (size_t i = 0; i < m_local.size(); ++i) m_local[i] = Lerp(m_prevLocal[i], m_local[i], m_blend);
    }
    skel->LocalToModel(m_local, m_model);
    mr->SetPose(m_model);
}

// ─── ParticleSystemComponent ────────────────────────────────────────────────

ParticleSystemComponent::~ParticleSystemComponent()
{
    // 에디터에서 컴포넌트·오브젝트를 지우면 EndPlay 가 없으므로 여기서 인스턴스를 지운다
    // (남겨 두면 autoDestroy=false 라 영영 안 지워지고, 같은 ID 오브젝트가 되살아나면 다시 따라간다)
    Stop(true);
}

void ParticleSystemComponent::Play()
{
    World* w = GetWorld();
    auto fx = AssetManager::Get<EffectAsset>(effect);
    if (!w || !fx) return;
    Stop(true);
    EffectInstance* inst = w->Effects().Spawn(fx, Owner()->WorldMatrix(), Owner()->Id(), offset, false);
    m_instance = inst ? inst->id : 0;
    m_effectGuid = effect.guid;
}

void ParticleSystemComponent::Stop(bool clear)
{
    if (World* w = GetWorld(); w && m_instance) {
        if (clear) w->Effects().Destroy(m_instance);
        else if (EffectInstance* i = w->Effects().Find(m_instance)) {
            i->Stop(false);
            i->autoDestroy = true;
        }
    }
    m_instance = 0;
}

void ParticleSystemComponent::BeginPlay()
{
    m_instance = 0;
    if (playOnStart) Play();
}

void ParticleSystemComponent::EndPlay() { Stop(true); }

void ParticleSystemComponent::EditorTick(float)
{
    World* w = GetWorld();
    if (!w) return;
    EffectInstance* inst = m_instance ? w->Effects().Find(m_instance) : nullptr;
    if (!previewInEditor) {
        if (inst) Stop(true);
        return;
    }
    // 이펙트가 바뀌었거나 아직 없으면 (다시) 시작. 반복이 아닌 이펙트는 끝나면 다시 튼다
    if (!inst || m_effectGuid != effect.guid || (inst->IsFinished())) Play();
    else if (inst) inst->offset = offset;
}

void ParticleSystemComponent::DrawGizmos(DebugLines& lines, bool selected) const
{
    const Vec3 p = Owner()->WorldMatrix().TransformPoint(offset);
    const Color c = selected ? Color{ 1.0f, 0.6f, 0.9f, 1 } : Color{ 0.8f, 0.5f, 0.75f, 0.8f };
    lines.Circle(p, { 0.25f, 0, 0 }, { 0, 0.25f, 0 }, c, 12);
    lines.Circle(p, { 0.25f, 0, 0 }, { 0, 0, 0.25f }, c, 12);
}

// ─── AudioSource ────────────────────────────────────────────────────────────

void AudioSource::Play()
{
    Stop();
    if (auto s = AssetManager::Get<SoundAsset>(sound)) m_voice = Audio::Play(s, volume, loop, GetWorld());
}

void AudioSource::Stop()
{
    if (m_voice) Audio::Stop(m_voice);
    m_voice = 0;
}

void AudioSource::BeginPlay()
{
    m_voice = 0;
    if (playOnStart) Play();
}

void AudioSource::EndPlay() { Stop(); }

void AudioSource::DrawGizmos(DebugLines& lines, bool selected) const
{
    const Vec3 p = Owner()->WorldPosition();
    const Color c = selected ? Color{ 0.5f, 1.0f, 0.9f, 1 } : Color{ 0.4f, 0.8f, 0.7f, 0.8f };
    // 스피커 모양
    lines.Box(Mat4::Identity(), p - Vec3{ 0.08f, 0.08f, 0.08f }, p + Vec3{ 0.08f, 0.08f, 0.08f }, c);
    for (int i = 1; i <= 2; ++i) {
        const float r = 0.12f * static_cast<float>(i) + 0.06f;
        lines.Circle(p + Vec3{ 0.1f, 0, 0 }, { 0, r, 0 }, { 0, 0, r }, c, 10);
    }
}

} // namespace ce
