#pragma once
#include <memory>
#include <utility>
#include <vector>

#include "ce/Asset.h"
#include "ce/Audio.h"
#include "ce/GameObject.h"
#include "ce/WaterShading.h"

// 애셋을 쓰는 컴포넌트: 모델(FBX 메시) 렌더, 스켈레탈 애니메이션, 파티클 이펙트, 사운드

namespace ce {

// 메시 애셋을 그린다 (Unity SkinnedMeshRenderer / UE SkeletalMeshComponent 대응).
// 메시가 스켈레톤을 가지면 같은 오브젝트의 Animator 가 만든 포즈로 스키닝, Animator 가 없으면 바인드 포즈.
class ModelRenderer : public Component
{
    CE_CLASS(ModelRenderer, Component)
public:
    AssetRef mesh;
    Color    tint{ 1, 1, 1, 1 };   // 재질 색에 곱한다
    float    metallic = 0.0f;      // PBR (FBX 재질 공통 값)
    float    roughness = 0.6f;
    AssetRef materialOverride;     // 지정하면 모든 서브메시에 이 머티리얼
    bool     showBones = false;    // 에디터 보조선으로 뼈 표시

    // ── 런타임 전용 (저장·리플렉션 안 함): 코드가 만든 절차적 메시·텍스처를 애셋 파일 없이 그린다 ──
    std::shared_ptr<MeshAsset>    runtimeMesh;    // 있으면 mesh 대신. 정점을 바꾸면 runtimeMesh->revision 을 올린다
    std::shared_ptr<TextureAsset> runtimeTexture; // 있으면 베이스 컬러 맵 (머티리얼 맵 대신, 텍스처 알파는 반투명 패스에서만 쓰인다)
    bool     unlit = false;        // 조명 없이 색·텍스처 그대로 (화면 캡처를 붙인 메시 등)
    // 반투명: 켜져 있으면 불투명 모델·스프라이트 뒤에 알파 합성으로 그린다 (tint.a·머티리얼·텍스처 알파 사용, 깊이 쓰기·그림자 없음, 시선 깊이로 먼 것부터).
    // 그리기 순서는 불투명 → 스프라이트 → 반투명 모델 → 파티클 고정 (서로 깊이 정렬하지 않는다).
    // 물 부피가 있는 프레임에서는 inWater 가 켜진 반투명만 물 앞(HDR 패스)에 그려 물 흡수·굴절을 받고,
    // 나머지 반투명(유리 등)·스프라이트·파티클은 물 합성 뒤에 스프라이트 → 반투명 모델 → 파티클 순으로 그린다
    bool     translucent = false;
    bool     inWater = false;      // 물 부피 안의 물체 (부유 입자·배치 고스트 등): 물 합성 앞에서 그려 물색에 물들게 한다 (translucent 와 함께 쓴다)
    bool     castShadows = true;
    // 물 부피 (런타임 전용): 켜면 이 모델은 불투명 패스가 아니라 «물 패스»(불투명·물 속 반투명이 그려진 뒤)에서 그려진다.
    // 메시는 닫힌 물 덩어리의 겉껍질(바깥 법선, 윗면 정점 uv.x = 1 / 옆면·바닥 uv.x = 0). 굴절·두께 흡수·프레넬 반사·코스틱은 WaterShading 으로 정한다.
    // 렌더러는 물을 그리기 전 HDR 색을 복사해 뒤 장면으로 쓰고 깊이 텍스처는 직접 샘플한다 — 깊이는 샘플 가능한 텍스처(CreateDepthTexture)여야 한다 (아니면 일반 반투명으로 그린다)
    bool          water = false;
    WaterShading  waterShading;

    std::shared_ptr<MeshAsset>     Mesh() const;
    std::shared_ptr<SkeletonAsset> Skeleton() const;
    // 렌더러용 스키닝 행렬 (뼈 수만큼). 정적 메시면 비어 있음
    const std::vector<Mat4>& SkinMatrices();
    // Animator 가 계산한 모델 공간 뼈 행렬을 넣는다
    void SetPose(const std::vector<Mat4>& modelBones);
    // 개발 도구: 뼈에 축별 크기를 곱한다 (저장 안 함, 자식 뼈도 따라감). 비균등 스케일 스키닝 확인용 — 콘솔 model.bonescale
    void SetBoneScale(int bone, const Vec3& scale);
    void ClearBoneScales();
    size_t BoneScaleCount() const { return m_boneScale.size(); }
    void LocalBounds(Vec3& mn, Vec3& mx) const;
    void DrawGizmos(DebugLines& lines, bool selected) const override;

private:
    void EnsureBindPose();
    std::vector<Mat4> m_skin;
    std::vector<Mat4> m_modelBones;
    std::string       m_poseMeshGuid; // 포즈가 계산된 메시 (메시가 바뀌면 바인드 포즈로 다시)
    std::weak_ptr<MeshAsset> m_poseMesh; // 같은 GUID 를 다시 임포트하면 새 인스턴스 — 뼈 수가 바뀔 수 있어 다시 계산
    std::vector<std::pair<int, Vec3>> m_boneScale; // SetBoneScale (뼈 번호, 크기)
    std::weak_ptr<MeshAsset> m_boneScaleMesh; // 덮어쓰기를 건 메시 — 메시를 바꾸거나 다시 임포트하면 뼈 번호가 어긋나므로 해제
};

// 애니메이션 재생기 (UE AnimSingleNode / Unity Animation 대응). 같은 오브젝트의 ModelRenderer 에 포즈를 넣는다.
// 클립은 뼈 "이름"으로 대응하므로 같은 스켈레톤(또는 같은 뼈 이름)을 쓰는 모든 메시에 재생된다.
class Animator : public Component
{
    CE_CLASS(Animator, Component)
public:
    AssetRef clip;
    bool     playOnStart = true;
    bool     loop = true;
    float    speed = 1.0f;
    bool     previewInEditor = false; // 에디터에서도 재생해 보기

    // 코드·앙상블에서 재생. blendTime 동안 이전 동작에서 부드럽게 넘어간다
    void  Play(const AssetRef& clipRef, bool loopClip, float blendTime = 0.15f, float playSpeed = 1.0f);
    void  Stop();
    bool  IsPlaying() const { return m_playing; }
    float CurrentTime() const { return m_time; }
    // 지정 시간의 포즈를 바로 적용 (앙상블 미리보기 스크럽)
    void  SetTime(float t);

    void BeginPlay() override;
    void Tick(float dt) override;
    void EditorTick(float dt) override;

private:
    void Advance(float dt);
    void Evaluate();

    struct ClipState
    {
        std::shared_ptr<AnimClipAsset> clip;
        std::vector<int>               boneMap;
        std::string                    skeletonGuid;
        float                          time = 0.0f;
        bool                           loop = true;
        float                          speed = 1.0f;
    };
    bool PrepareState(ClipState& s, const SkeletonAsset& skel);

    ClipState              m_current;
    ClipState              m_previous;     // 블렌드 아웃 중인 이전 동작
    float                  m_blend = 1.0f; // 0 → 1
    float                  m_blendTime = 0.0f;
    float                  m_time = 0.0f;
    bool                   m_playing = false;
    bool                   m_editorStarted = false;
    std::vector<Transform> m_local, m_prevLocal;
    std::vector<Mat4>      m_model;
};

// 이펙트 애셋 재생 (Unity ParticleSystem / UE Niagara 컴포넌트 대응)
class ParticleSystemComponent : public Component
{
    CE_CLASS(ParticleSystemComponent, Component)
public:
    AssetRef effect;
    bool     playOnStart = true;
    bool     previewInEditor = true;
    Vec3     offset{ 0, 0, 0 };

    // 컴포넌트 제거·오브젝트 삭제(에디터 포함, EndPlay 가 안 불리는 경우)에도 자기 인스턴스를 지운다
    ~ParticleSystemComponent() override;
    void Play();
    void Stop(bool clear);
    void BeginPlay() override;
    void EndPlay() override;
    void EditorTick(float dt) override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;

private:
    uint32_t    m_instance = 0;
    std::string m_effectGuid; // 미리보기 중인 이펙트 (바뀌면 다시 시작)
};

// 사운드 재생 (Unity AudioSource 대응)
class AudioSource : public Component
{
    CE_CLASS(AudioSource, Component)
public:
    AssetRef sound;
    bool     playOnStart = true;
    bool     loop = false;
    float    volume = 1.0f;

    void Play();
    void Stop();
    void BeginPlay() override;
    void EndPlay() override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;

private:
    Audio::VoiceId m_voice = 0;
};

} // namespace ce
