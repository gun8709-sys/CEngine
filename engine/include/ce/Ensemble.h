#pragma once
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ce/Asset.h"
#include "ce/Audio.h"
#include "ce/GameObject.h"

// ─────────────────────────────────────────────────────────────────────────────
// 앙상블: 애니메이션·이펙트·사운드(이후 더 많은 종류)를 트랙별 타이밍에 맞춰 재생하는 연출 애셋.
//   EnsembleAsset ─ tracks[] ─ tasks[] (EnsembleTask 파생 리플렉션 객체)
//   EnsemblePlayer 컴포넌트가 대상 오브젝트에서 재생한다.
//
// 새 태스크 종류 추가 방법 (확장 지점):
//   class ShakeCameraTask : public EnsembleTask {
//       CE_CLASS(ShakeCameraTask, EnsembleTask)
//   public:
//       float strength = 1;
//       EnsembleTrackKind Kind() const override { return EnsembleTrackKind::Event; }
//       void OnBegin(EnsembleContext& ctx) override { ... }
//   };
//   CE_IMPLEMENT_CLASS(ShakeCameraTask, "카메라 흔들기") { type.Property(&ShakeCameraTask::strength, "strength", "세기"); }
//   + RegisterEngineTypes() 에 ShakeCameraTask::StaticType() 추가
// → 에디터 앙상블 편집기의 "태스크 추가" 메뉴·속성 편집·저장이 자동으로 된다.
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

class World;
class EnsembleTask;

enum class EnsembleTrackKind : int { Animation = 0, Effect = 1, Sound = 2, Event = 3, Count };
const char* EnsembleTrackKindName(EnsembleTrackKind k);

// 태스크가 실행 중 쓰는 상태 (재생 인스턴스마다 따로)
struct EnsembleTaskState
{
    bool           active = false;
    bool           done = false; // 이번 재생에서 이미 끝남
    Audio::VoiceId voice = 0;
    uint32_t       effect = 0;
    bool           stopOnEnd = false; // 끝날 때 voice·effect 를 멈춰야 하는가 (태스크 객체가 사라진 뒤에도 상태만으로 정리하려고 복사)
};

struct EnsembleContext
{
    World*      world = nullptr;
    GameObject* target = nullptr;  // 재생 대상 (EnsemblePlayer 소유 오브젝트)
    bool        preview = false;   // 에디터 미리보기 중
    float       time = 0.0f;       // 앙상블 시간
    // states 키(태스크 주소)가 가리키는 애셋·구조 버전. 애셋이 다시 읽혀(실행 취소 등) 태스크가 새로 만들어지면
    // 옛 키는 사라진 객체를 가리키므로 역참조하지 않고 상태 값만으로 정리한다 (EnsembleEndAll·EnsembleAdvance)
    const void* stateAsset = nullptr;
    uint32_t    stateRevision = 0;
    std::unordered_map<const EnsembleTask*, EnsembleTaskState> states;
    EnsembleTaskState& State(const EnsembleTask* t) { return states[t]; }
};

class EnsembleTask : public Object
{
    CE_CLASS(EnsembleTask, Object)
public:
    float start = 0.0f;    // 초
    float duration = 1.0f; // 초 (0 이면 순간 실행)

    virtual EnsembleTrackKind Kind() const = 0;
    virtual void OnBegin(EnsembleContext& /*ctx*/) {}
    virtual void OnUpdate(EnsembleContext& /*ctx*/, float /*localTime*/) {}
    virtual void OnEnd(EnsembleContext& /*ctx*/) {}
    virtual std::string Label() const; // 타임라인 막대에 표시할 글
    float End() const { return start + duration; }
};

// 애니메이션 재생 (대상의 Animator)
class PlayAnimationTask : public EnsembleTask
{
    CE_CLASS(PlayAnimationTask, EnsembleTask)
public:
    AssetRef clip;
    float    speed = 1.0f;
    bool     loop = false;
    float    blendIn = 0.15f;
    bool     fitDurationToClip = true; // 편집기에서 길이를 클립 길이에 맞춤

    EnsembleTrackKind Kind() const override { return EnsembleTrackKind::Animation; }
    void OnBegin(EnsembleContext& ctx) override;
    void OnUpdate(EnsembleContext& ctx, float localTime) override;
    std::string Label() const override;
};

// 이펙트 생성 (대상 위치 + 오프셋, 따라가기 선택)
class SpawnEffectTask : public EnsembleTask
{
    CE_CLASS(SpawnEffectTask, EnsembleTask)
public:
    AssetRef effect;
    Vec3     offset{ 0, 1, 0 };
    bool     attachToTarget = true;
    bool     stopAtEnd = true; // 태스크가 끝나면 방출 중지

    EnsembleTrackKind Kind() const override { return EnsembleTrackKind::Effect; }
    void OnBegin(EnsembleContext& ctx) override;
    void OnEnd(EnsembleContext& ctx) override;
    std::string Label() const override;
};

// 사운드 재생
class PlaySoundTask : public EnsembleTask
{
    CE_CLASS(PlaySoundTask, EnsembleTask)
public:
    AssetRef sound;
    float    volume = 1.0f;
    bool     stopAtEnd = false;

    EnsembleTrackKind Kind() const override { return EnsembleTrackKind::Sound; }
    void OnBegin(EnsembleContext& ctx) override;
    void OnEnd(EnsembleContext& ctx) override;
    std::string Label() const override;
};

// 범용 이벤트: 로그 출력 (게임 코드 이벤트 연결 자리 — 이후 "이벤트 이름" 으로 스크립트 호출 예정)
class LogEventTask : public EnsembleTask
{
    CE_CLASS(LogEventTask, EnsembleTask)
public:
    std::string message = "이벤트";
    EnsembleTrackKind Kind() const override { return EnsembleTrackKind::Event; }
    void OnBegin(EnsembleContext& ctx) override;
    std::string Label() const override { return message; }
};

// Steam 업적·통계 (출시 연동 예시). 미리보기에서는 로그만
class SteamAchievementTask : public EnsembleTask
{
    CE_CLASS(SteamAchievementTask, EnsembleTask)
public:
    std::string achievement = "ACH_WIN_ONE_GAME";
    std::string stat;
    int         statValue = 1;
    EnsembleTrackKind Kind() const override { return EnsembleTrackKind::Event; }
    void OnBegin(EnsembleContext& ctx) override;
    std::string Label() const override { return "Steam: " + achievement; }
};

struct EnsembleTrack
{
    std::string                                name = "Track";
    EnsembleTrackKind                          kind = EnsembleTrackKind::Animation;
    bool                                       muted = false;
    std::vector<std::unique_ptr<EnsembleTask>> tasks;
};

class EnsembleAsset : public Asset
{
    CE_CLASS(EnsembleAsset, Asset)
public:
    EnsembleAsset() { MarkTasksChanged(); }
    AssetType Type() const override { return AssetType::Ensemble; }
    void WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const override;
    bool ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize) override;
    std::string UndoState() const override;
    bool        RestoreUndoState(const std::string& state) override;

    float                      duration = 3.0f;
    bool                       loop = false;
    std::vector<EnsembleTrack> tracks;
    uint32_t                   structureRevision = 0; // 태스크 객체를 새로 만들 때마다 증가 (ReadData·RestoreUndoState). 편집기가 태스크를 지우거나 바꾸면 MarkTasksChanged()
    void                       MarkTasksChanged(); // 전역 증가 값으로 바꿔 다른 애셋과도 겹치지 않게

    // 이 트랙 종류에 넣을 수 있는 태스크 타입들 (리플렉션 등록 목록에서 자동 수집)
    static std::vector<const TypeInfo*> TaskTypesFor(EnsembleTrackKind kind);
};

// 앙상블 시간을 newTime 으로 진행 (지난 태스크 시작·끝 처리). 뒤로 가면 모두 끝내고 처음부터. 플레이어·에디터 미리보기 공용
void EnsembleAdvance(const EnsembleAsset& asset, EnsembleContext& ctx, float newTime);
// 실행 중인 태스크를 모두 끝내고 상태를 비운다. 애셋에 없는(사라진) 태스크의 상태도 소리·이펙트를 멈춰 정리한다
void EnsembleEndAll(const EnsembleAsset* asset, EnsembleContext& ctx);

// 앙상블을 소유 오브젝트에서 재생 (UE Level Sequence Player / Unity PlayableDirector 대응)
class EnsemblePlayer : public Component
{
    CE_CLASS(EnsemblePlayer, Component)
public:
    AssetRef ensemble;
    bool     playOnStart = true;
    bool     loop = false;
    float    speed = 1.0f;

    void  Play();
    void  Stop();
    bool  IsPlaying() const { return m_playing; }
    float Time() const { return m_ctx.time; }
    // 에디터 미리보기용: 지정 앙상블(편집 중 사본)을 시간 t 로 맞춘다 (지나친 태스크 시작/끝 처리)
    void  PreviewSeek(const std::shared_ptr<EnsembleAsset>& asset, float t);
    void  PreviewStop();

    void BeginPlay() override;
    void Tick(float dt) override;
    void EndPlay() override;

private:
    void Advance(float newTime);
    void EndAll();

    std::shared_ptr<EnsembleAsset> m_asset;
    EnsembleContext                m_ctx;
    bool                           m_playing = false;
};

} // namespace ce
