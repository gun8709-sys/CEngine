#include "ce/Ensemble.h"
#include "ce/CrashReporter.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"
#include "ce/World.h"
#include "JsonUtil.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ce {

using detail::json;

// ─── 리플렉션 등록 ───────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(EnsembleTask, "태스크")
{
    type.hiddenInEditor = true;
    type.Property(&EnsembleTask::start, "start", "시작(초)").Range(0.0f, 3600.0f).Speed(0.01f);
    type.Property(&EnsembleTask::duration, "duration", "길이(초)").Range(0.0f, 3600.0f).Speed(0.01f);
}

CE_IMPLEMENT_CLASS(PlayAnimationTask, "애니메이션 재생")
{
    type.hiddenInEditor = true;
    type.Property(&PlayAnimationTask::clip, "clip", "애니메이션").Accepts(AssetType::AnimClip);
    type.Property(&PlayAnimationTask::speed, "speed", "속도").Range(-10.0f, 10.0f).Speed(0.01f);
    type.Property(&PlayAnimationTask::loop, "loop", "반복");
    type.Property(&PlayAnimationTask::blendIn, "blendIn", "블렌드 시간(초)").Range(0.0f, 5.0f).Speed(0.01f);
    type.Property(&PlayAnimationTask::fitDurationToClip, "fitDurationToClip", "길이를 클립에 맞춤");
}

CE_IMPLEMENT_CLASS(SpawnEffectTask, "이펙트 생성")
{
    type.hiddenInEditor = true;
    type.Property(&SpawnEffectTask::effect, "effect", "이펙트").Accepts(AssetType::Effect);
    type.Property(&SpawnEffectTask::offset, "offset", "위치 오프셋").Speed(0.01f);
    type.Property(&SpawnEffectTask::attachToTarget, "attachToTarget", "대상 따라가기");
    type.Property(&SpawnEffectTask::stopAtEnd, "stopAtEnd", "끝나면 방출 중지");
}

CE_IMPLEMENT_CLASS(PlaySoundTask, "사운드 재생")
{
    type.hiddenInEditor = true;
    type.Property(&PlaySoundTask::sound, "sound", "사운드").Accepts(AssetType::Sound);
    type.Property(&PlaySoundTask::volume, "volume", "볼륨").Range(0.0f, 4.0f).Speed(0.01f);
    type.Property(&PlaySoundTask::stopAtEnd, "stopAtEnd", "끝나면 멈춤");
}

CE_IMPLEMENT_CLASS(LogEventTask, "로그 이벤트")
{
    type.hiddenInEditor = true;
    type.Property(&LogEventTask::message, "message", "메시지");
}

CE_IMPLEMENT_CLASS(EnsembleAsset, "앙상블")
{
    type.hiddenInEditor = true;
    type.Property(&EnsembleAsset::duration, "duration", "전체 길이(초)").Range(0.1f, 3600.0f).Speed(0.01f);
    type.Property(&EnsembleAsset::loop, "loop", "반복");
}

CE_IMPLEMENT_CLASS(EnsemblePlayer, "앙상블 플레이어")
{
    type.Property(&EnsemblePlayer::ensemble, "ensemble", "앙상블").Accepts(AssetType::Ensemble);
    type.Property(&EnsemblePlayer::playOnStart, "playOnStart", "시작 시 재생");
    type.Property(&EnsemblePlayer::loop, "loop", "반복").Tooltip("앙상블 애셋의 반복 설정과 OR");
    type.Property(&EnsemblePlayer::speed, "speed", "속도").Range(0.0f, 10.0f).Speed(0.01f);
}

const char* EnsembleTrackKindName(EnsembleTrackKind k)
{
    switch (k) {
    case EnsembleTrackKind::Animation: return "애니메이션";
    case EnsembleTrackKind::Effect: return "이펙트";
    case EnsembleTrackKind::Sound: return "사운드";
    case EnsembleTrackKind::Event: return "이벤트";
    default: return "?";
    }
}

namespace {
const char* KindKey(EnsembleTrackKind k)
{
    switch (k) {
    case EnsembleTrackKind::Animation: return "Animation";
    case EnsembleTrackKind::Effect: return "Effect";
    case EnsembleTrackKind::Sound: return "Sound";
    default: return "Event";
    }
}
EnsembleTrackKind KindFromKey(const std::string& s)
{
    if (s == "Animation") return EnsembleTrackKind::Animation;
    if (s == "Effect") return EnsembleTrackKind::Effect;
    if (s == "Sound") return EnsembleTrackKind::Sound;
    return EnsembleTrackKind::Event;
}
std::string AssetLabel(const AssetRef& r, const char* none)
{
    if (const auto* e = AssetManager::Find(r.guid)) return e->name;
    return none;
}
} // namespace

// ─── 태스크 동작 ────────────────────────────────────────────────────────────

std::string EnsembleTask::Label() const { return GetType().displayName; }

void PlayAnimationTask::OnBegin(EnsembleContext& ctx)
{
    if (!ctx.target) return;
    if (auto* anim = ctx.target->GetComponent<Animator>()) anim->Play(clip, loop, ctx.preview ? 0.0f : blendIn, speed);
}

void PlayAnimationTask::OnUpdate(EnsembleContext& ctx, float localTime)
{
    // 미리보기(스크럽) 중에는 앙상블 시간에 정확히 맞춘다
    if (!ctx.preview || !ctx.target) return;
    if (auto* anim = ctx.target->GetComponent<Animator>()) anim->SetTime(localTime * speed);
}

std::string PlayAnimationTask::Label() const { return AssetLabel(clip, "(클립 없음)"); }

void SpawnEffectTask::OnBegin(EnsembleContext& ctx)
{
    auto fx = AssetManager::Get<EffectAsset>(effect);
    if (!fx || !ctx.world || !ctx.target) return;
    const Mat4 m = ctx.target->WorldMatrix();
    Mat4 emitter = m;
    const Vec3 p = m.TransformPoint(offset);
    emitter.m[12] = p.x;
    emitter.m[13] = p.y;
    emitter.m[14] = p.z;
    EffectInstance* inst = ctx.world->Effects().Spawn(fx, emitter, attachToTarget ? ctx.target->Id() : 0, offset, true);
    EnsembleTaskState& st = ctx.State(this);
    st.effect = inst ? inst->id : 0;
    st.stopOnEnd = stopAtEnd;
}

void SpawnEffectTask::OnEnd(EnsembleContext& ctx)
{
    EnsembleTaskState& st = ctx.State(this);
    if (stopAtEnd && ctx.world && st.effect)
        if (EffectInstance* i = ctx.world->Effects().Find(st.effect)) i->Stop(false);
    st.effect = 0;
}

std::string SpawnEffectTask::Label() const { return AssetLabel(effect, "(이펙트 없음)"); }

void PlaySoundTask::OnBegin(EnsembleContext& ctx)
{
    if (auto s = AssetManager::Get<SoundAsset>(sound)) {
        EnsembleTaskState& st = ctx.State(this);
        st.voice = Audio::Play(s, volume, false, ctx.world);
        st.stopOnEnd = stopAtEnd;
    }
}

void PlaySoundTask::OnEnd(EnsembleContext& ctx)
{
    EnsembleTaskState& st = ctx.State(this);
    if (stopAtEnd && st.voice) Audio::Stop(st.voice);
    st.voice = 0;
}

std::string PlaySoundTask::Label() const { return AssetLabel(sound, "(사운드 없음)"); }

void LogEventTask::OnBegin(EnsembleContext& ctx)
{
    CE_LOGI(Ensemble, "이벤트 %s (t=%.2f, 대상 %s)", message.c_str(), static_cast<double>(ctx.time),
                ctx.target ? ctx.target->name.c_str() : "-");
}

// ─── 앙상블 애셋 직렬화 ─────────────────────────────────────────────────────

void EnsembleAsset::WriteData(std::string& jsonData, std::vector<uint8_t>&) const
{
    json j;
    detail::WriteProperties(*this, j);
    json tr = json::array();
    for (const EnsembleTrack& t : tracks) {
        json tj = { { "name", t.name }, { "kind", KindKey(t.kind) }, { "muted", t.muted } };
        json tasks = json::array();
        for (const auto& task : t.tasks) {
            json kj;
            kj["type"] = task->GetType().name;
            detail::WriteProperties(*task, kj);
            tasks.push_back(std::move(kj));
        }
        tj["tasks"] = std::move(tasks);
        tr.push_back(std::move(tj));
    }
    j["tracks"] = std::move(tr);
    jsonData = j.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool EnsembleAsset::ReadData(const std::string& jsonData, const uint8_t*, size_t)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    detail::ReadProperties(*this, j);
    MarkTasksChanged(); // 태스크 객체가 새로 만들어진다 → 재생 중인 상태는 옛 주소를 키로 갖고 있으므로 무효
    tracks.clear();
    for (const json& tj : detail::JsonArray(j, "tracks")) {
        if (!tj.is_object()) continue; // 손상된 항목은 건너뜀
        EnsembleTrack t;
        t.name = detail::JsonValue(tj, "name", "Track");
        t.kind = KindFromKey(detail::JsonValue(tj, "kind", ""));
        t.muted = detail::JsonValue(tj, "muted", false);
        for (const json& kj : detail::JsonArray(tj, "tasks")) {
            if (!kj.is_object()) continue;
            const std::string typeName = detail::JsonValue(kj, "type", "");
            const TypeInfo* type = TypeRegistry::Find(typeName);
            if (!type || !type->factory || !type->IsA(EnsembleTask::StaticType())) {
                CE_LOGW(Ensemble, "알 수 없는 앙상블 태스크 '%s' — 건너뜀", typeName.c_str());
                continue;
            }
            std::unique_ptr<EnsembleTask> task(static_cast<EnsembleTask*>(type->factory()));
            detail::ReadProperties(*task, kj);
            t.tasks.push_back(std::move(task));
        }
        tracks.push_back(std::move(t));
    }
    return true;
}

void EnsembleAsset::MarkTasksChanged()
{
    static std::atomic<uint32_t> s_next{ 0 };
    structureRevision = ++s_next; // 0 은 "아직 없음"
}

std::string EnsembleAsset::UndoState() const
{
    std::string data;
    std::vector<uint8_t> none;
    WriteData(data, none);
    return data;
}

bool EnsembleAsset::RestoreUndoState(const std::string& state) { return ReadData(state, nullptr, 0); }

std::vector<const TypeInfo*> EnsembleAsset::TaskTypesFor(EnsembleTrackKind kind)
{
    std::vector<const TypeInfo*> out;
    for (const TypeInfo* t : TypeRegistry::All()) {
        if (!t->factory || !t->IsA(EnsembleTask::StaticType())) continue;
        std::unique_ptr<EnsembleTask> probe(static_cast<EnsembleTask*>(t->factory()));
        if (probe->Kind() == kind) out.push_back(t);
    }
    return out;
}

// ─── 플레이어 ───────────────────────────────────────────────────────────────

namespace {
// 태스크 객체 없이 상태 값만으로 정리: 실행 중이던 소리·이펙트를 (끝날 때 멈추는 설정이면) 멈춘다
void EndOrphanStates(EnsembleContext& ctx)
{
    int orphans = 0;
    for (auto& kv : ctx.states) {
        EnsembleTaskState& st = kv.second;
        if (!st.active) continue;
        ++orphans;
        if (st.stopOnEnd && st.voice) Audio::Stop(st.voice);
        if (st.stopOnEnd && st.effect && ctx.world)
            if (EffectInstance* i = ctx.world->Effects().Find(st.effect)) i->Stop(false);
    }
    if (orphans) CE_LOGD(Ensemble, "태스크 구조가 바뀌어 실행 중이던 상태 %d개를 정리", orphans);
    ctx.states.clear();
}
} // namespace

void EnsembleEndAll(const EnsembleAsset* asset, EnsembleContext& ctx)
{
    // 상태가 지금 애셋 구조에서 만들어졌을 때만 태스크 객체의 OnEnd 를 부른다 (키 주소를 역참조하지 않고 애셋 쪽 포인터로만 찾는다)
    if (asset && ctx.stateAsset == asset && ctx.stateRevision == asset->structureRevision)
        for (const EnsembleTrack& tr : asset->tracks)
            for (const auto& task : tr.tasks) {
                auto it = ctx.states.find(task.get());
                if (it == ctx.states.end() || !it->second.active) continue;
                task->OnEnd(ctx);
                ctx.states.erase(it);
            }
    EndOrphanStates(ctx);
}

void EnsemblePlayer::EndAll() { EnsembleEndAll(m_asset.get(), m_ctx); }

void EnsemblePlayer::Advance(float newTime)
{
    if (m_asset) EnsembleAdvance(*m_asset, m_ctx, newTime);
}

void EnsembleAdvance(const EnsembleAsset& asset, EnsembleContext& m_ctx, float newTime)
{
    // 애셋이 바뀌었거나 다시 읽혀 태스크가 새로 만들어졌으면 옛 상태는 정리하고 지금 시각부터 이어서 (이미 끝난 태스크는 다시 시작 안 함)
    if (m_ctx.stateAsset != &asset || m_ctx.stateRevision != asset.structureRevision) {
        EndOrphanStates(m_ctx);
        m_ctx.stateAsset = &asset;
        m_ctx.stateRevision = asset.structureRevision;
    }
    if (newTime < m_ctx.time) { // 뒤로 감기(스크럽·반복): 실행 중인 태스크를 끝내고 처음부터
        EnsembleEndAll(&asset, m_ctx);
        m_ctx.time = -1.0f;
    }
    const float prev = m_ctx.time;
    m_ctx.time = newTime;
    for (const EnsembleTrack& tr : asset.tracks) {
        if (tr.muted) continue;
        for (const auto& taskPtr : tr.tasks) {
            EnsembleTask& task = *taskPtr;
            EnsembleTaskState& st = m_ctx.State(&task);
            const float end = task.End();
            // 시작 시각을 지났고 이번 재생에서 아직 실행 안 했으면 시작 (큰 시간 점프로 통째 건너뛴 경우도 시작→끝)
            if (!st.active && !st.done && newTime >= task.start && prev < end) {
                st.active = true;
                task.OnBegin(m_ctx);
            }
            if (st.active) {
                task.OnUpdate(m_ctx, std::min(newTime, end) - task.start);
                if (newTime >= end) {
                    task.OnEnd(m_ctx);
                    st.active = false;
                    st.done = true;
                }
            }
        }
    }
}

void EnsemblePlayer::Play()
{
    EndAll();
    m_asset = AssetManager::Get<EnsembleAsset>(ensemble);
    if (!m_asset) {
        CE_LOGW(Ensemble, "'%s': 앙상블 애셋을 찾지 못해 재생하지 않음 (%s)", Owner()->name.c_str(), ensemble.guid.c_str());
        return;
    }
    CE_LOGD(Ensemble, "재생: %s (대상 %s)", m_asset->name.c_str(), Owner()->name.c_str());
    Crash::Breadcrumb("Ensemble", "play " + m_asset->name);
    m_ctx.world = GetWorld();
    m_ctx.target = Owner();
    m_ctx.preview = false;
    m_ctx.time = -1.0f;
    m_playing = true;
    Advance(0.0f);
}

void EnsemblePlayer::Stop()
{
    if (m_playing && m_asset) CE_LOGD(Ensemble, "정지: %s (t=%.2f)", m_asset->name.c_str(), static_cast<double>(m_ctx.time));
    EndAll();
    m_playing = false;
}

void EnsemblePlayer::BeginPlay()
{
    m_playing = false;
    if (playOnStart) Play();
}

void EnsemblePlayer::EndPlay() { Stop(); }

void EnsemblePlayer::Tick(float dt)
{
    if (!m_playing || !m_asset) return;
    const float len = std::max(m_asset->duration, 0.01f);
    float t = m_ctx.time + dt * speed;
    if (t >= len) {
        Advance(len);
        if (loop || m_asset->loop) {
            EndAll();
            m_ctx.time = -1.0f;
            Advance(std::fmod(t, len));
        } else {
            EndAll();
            m_playing = false;
        }
        return;
    }
    Advance(t);
}

void EnsemblePlayer::PreviewSeek(const std::shared_ptr<EnsembleAsset>& asset, float t)
{
    if (m_asset != asset) {
        EndAll();
        m_asset = asset;
        m_ctx.time = -1.0f;
    }
    m_ctx.world = GetWorld();
    m_ctx.target = Owner();
    m_ctx.preview = true;
    Advance(t);
}

void EnsemblePlayer::PreviewStop()
{
    EndAll();
    m_ctx.time = -1.0f;
    m_asset.reset();
    if (auto* anim = Owner()->GetComponent<Animator>()) anim->Stop();
}

} // namespace ce

// ─── Steam 업적 태스크 (확장 예시: 새 태스크 종류는 이렇게 추가한다) ──────────────

#include "ce/Steam.h"

namespace ce {

CE_IMPLEMENT_CLASS(SteamAchievementTask, "Steam 업적 달성")
{
    type.hiddenInEditor = true;
    type.Property(&SteamAchievementTask::achievement, "achievement", "업적 API 이름").Tooltip("Steamworks 관리 페이지의 업적 API 이름 (예: ACH_WIN_ONE_GAME)");
    type.Property(&SteamAchievementTask::stat, "stat", "통계 API 이름(선택)");
    type.Property(&SteamAchievementTask::statValue, "statValue", "통계 값");
}

void SteamAchievementTask::OnBegin(EnsembleContext& ctx)
{
    if (ctx.preview) { // 에디터 미리보기에서는 실제로 달성하지 않는다
        CE_LOGI(Ensemble, "[미리보기] Steam 업적: %s", achievement.c_str());
        return;
    }
    if (!stat.empty()) Steam::SetStatInt(stat.c_str(), statValue);
    if (!achievement.empty()) Steam::UnlockAchievement(achievement.c_str());
    else if (!stat.empty()) Steam::StoreStats();
}

} // namespace ce
