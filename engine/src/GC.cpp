#include "ce/GC.h"
#include "ce/AssetRef.h"
#include "ce/Log.h"
#include "ce/Profiler.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// 증분 도달 가능성 GC (설계 설명은 docs/GC.md)
//
// 주기 = 루트 훑기(Roots) → 마크(Mark) → 정리(Sweep). 각 단계는 GC::Tick 한 번에 Config::budgetMs 만큼만 진행하고
// 다음 프레임에 이어 간다. 오브젝트 표시는 "주기 번호(epoch)" 로 한다: slot.markEpoch == g_epoch 면 이번 주기에 살아 있음.
// 주기가 바뀌면 번호만 올리므로 표시를 지우는 단계가 필요 없다.
//
// 증분 마크의 위험: 마크가 프레임 사이로 쪼개지는 동안 게임 코드가 참조를 바꾼다.
//   (1) 이미 검사(검정)한 오브젝트에 아직 표시 안 된(흰) 오브젝트 참조를 새로 넣고, 원래 그 흰 오브젝트를 가리키던 곳은 지운다
//       → 흰 오브젝트가 닿는데도 지워진다.  ⇒ 쓰기 장벽: ObjectPtr 대입이 GC::MarkAlive(대상) 을 불러 대상을 회색으로 만든다 (Dijkstra).
//   (2) 주기 도중 새로 만든 오브젝트는 루트 훑기를 이미 지난 번호일 수 있다. ⇒ "검정으로 할당": 주기 중 생성된 것은 이번 주기 살림.
//   (3) 애셋 참조는 AssetRef(GUID 문자열) 대입이라 장벽을 걸 수 없다. ⇒ 애셋은 Cache 소유라 잘못 내려도 다음 Load 때 다시 읽을 뿐이고,
//       AssetManager::Load 의 캐시 적중이 MarkAlive 를 불러 이번 주기에 실제로 쓰인 애셋은 살린다(읽기 장벽). 내리기 직전에도
//       캐시 쪽에서 밖에서 잡혔는지(shared_ptr) 다시 확인한다.
// 참조가 지워져 생긴 쓰레기는 이번 주기에 살아남을 수 있다(floating garbage) — 다음 주기에 정리된다. 안전 쪽으로 틀린다.
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

namespace {

constexpr uint32_t kBlockSize = 4096;
constexpr uint32_t kMaxBlocks = 4096; // 최대 1,677만 개
constexpr uint32_t kNoIndex = 0xFFFFFFFFu;

struct Slot
{
    std::atomic<Object*>  obj{ nullptr };
    std::atomic<uint32_t> serial{ 1 };    // 항목이 비워질 때마다 증가 → 낡은 ObjectPtr 은 nullptr
    std::atomic<uint32_t> markEpoch{ 0 };
    std::atomic<uint8_t>  ownership{ 0 };
    std::atomic<bool>     rooted{ false };
    std::atomic<bool>     pendingKill{ false };
};

struct GcState
{
    std::recursive_mutex  mutex; // 목록·빈칸·회색 스택·카운터. 마크 중 사용자 코드가 오브젝트를 만들어도 되게 재귀 허용
    std::atomic<Slot*>    blocks[kMaxBlocks] = {};
    std::atomic<uint32_t> count{ 0 };    // 쓴 적 있는 항목 수 (최대 번호 + 1)
    std::vector<uint32_t> freeList;
    std::atomic<uint32_t> epoch{ 1 };
    std::atomic<uint8_t>  phase{ static_cast<uint8_t>(GC::Phase::Idle) };

    struct Gray { uint32_t index; uint32_t serial; };
    std::vector<Gray> gray;
    uint32_t cursor = 0;

    GC::Config config;
    bool       envApplied = false;
    float      timer = 0.0f;

    // 카운터
    size_t live = 0, gcOwned = 0, cacheOwned = 0, rooted = 0;
    GC::Stats stats;          // 지난 주기 결과
    size_t   curMarked = 0, curFreed = 0, curEvicted = 0;
    uint32_t curSteps = 0;
    double   curTotalMs = 0.0, curMaxStepMs = 0.0;

    std::vector<std::pair<int, GC::RootProvider>> providers;
    int nextProviderId = 1;
    Object* (*assetResolver)(const std::string&) = nullptr;
    bool (*cacheEvictor)(Object*) = nullptr;
};

// 정적 소멸 순서에 얽히지 않도록 끝까지 남긴다 (프로그램 종료 때 전역 Object 소멸자가 Unregister 를 부른다)
GcState& G()
{
    static GcState* s = new GcState();
    return *s;
}

GC::Phase PhaseNow() { return static_cast<GC::Phase>(G().phase.load(std::memory_order_relaxed)); }

Slot* SlotAt(uint32_t index)
{
    GcState& g = G();
    if (index == kNoIndex || index >= g.count.load(std::memory_order_acquire)) return nullptr;
    Slot* block = g.blocks[index / kBlockSize].load(std::memory_order_acquire);
    return block ? &block[index % kBlockSize] : nullptr;
}

// 잠금을 잡은 채로 부른다. 표시되지 않았으면 표시하고, push 면 회색(검사 대기)으로
void MarkLocked(uint32_t index, Slot& s, bool push)
{
    GcState& g = G();
    const uint32_t e = g.epoch.load(std::memory_order_relaxed);
    if (s.markEpoch.load(std::memory_order_relaxed) == e) return;
    s.markEpoch.store(e, std::memory_order_relaxed);
    ++g.curMarked;
    if (push) g.gray.push_back({ index, s.serial.load(std::memory_order_relaxed) });
}

void MarkObject(const Object* obj, bool push)
{
    if (!obj) return;
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    const uint32_t index = obj->GcIndex();
    Slot* s = SlotAt(index);
    if (!s || s->obj.load(std::memory_order_relaxed) != obj) return; // 등록되지 않았거나 이미 해제
    if (s->pendingKill.load(std::memory_order_relaxed)) return;      // 지울 대상은 따라가지 않는다
    MarkLocked(index, *s, push);
}

// 한 오브젝트가 가리키는 것들을 회색으로
void Scan(const Object& obj)
{
    GcCollector c;
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        if (p.type == PropertyType::Asset) c.AddAsset(p.Get<AssetRef>(&obj).guid);
    });
    obj.AddReferencedObjects(c);
}

double NowMs() { return static_cast<double>(SDL_GetTicksNS()) * 1e-6; }

void ApplyEnvOnce()
{
    GcState& g = G();
    if (g.envApplied) return;
    g.envApplied = true;
    if (const char* env = SDL_getenv("CE_GC")) {
        if (!GC::ApplyConfigString(env)) CE_LOGW(GC, "환경 변수 CE_GC 일부 항목을 이해하지 못함: %s", env);
    }
}

void StartCycle()
{
    GcState& g = G();
    std::vector<GC::RootProvider> providers;
    {
        std::lock_guard<std::recursive_mutex> lock(g.mutex);
        if (PhaseNow() != GC::Phase::Idle) return;
        uint32_t e = g.epoch.load() + 1;
        if (e == 0) e = 1; // 0 은 "표시 안 됨" 초깃값
        g.epoch.store(e);
        g.gray.clear();
        g.cursor = 0;
        g.curMarked = g.curFreed = g.curEvicted = 0;
        g.curSteps = 0;
        g.curTotalMs = g.curMaxStepMs = 0.0;
        g.phase.store(static_cast<uint8_t>(GC::Phase::Roots));
        for (auto& p : g.providers) providers.push_back(p.second);
    }
    // 추가 루트 (캐시 밖에서 잡힌 애셋, 에디터의 저장 안 한 애셋 등). 콜백 안에서 잠금을 다시 잡는다
    GcCollector c;
    for (auto& fn : providers)
        if (fn) fn(c);
    CE_LOGD(GC, "GC 주기 시작 (번호 %u, 오브젝트 %zu개)", g.epoch.load(), g.live);
}

void FinishCycle()
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    g.phase.store(static_cast<uint8_t>(GC::Phase::Idle));
    g.timer = 0.0f;
    g.stats.cycles++;
    g.stats.lastMarked = g.curMarked;
    g.stats.lastFreed = g.curFreed;
    g.stats.lastEvicted = g.curEvicted;
    g.stats.lastSteps = g.curSteps;
    g.stats.lastTotalMs = g.curTotalMs;
    g.stats.lastMaxStepMs = g.curMaxStepMs;
    g.gray.clear();
    g.gray.shrink_to_fit();
    CE_LOGI(GC, "GC 주기 끝: 도달 %zu, 해제 %zu, 캐시에서 내린 애셋 %zu (단계 %u, 합 %.2fms, 최대 단계 %.2fms)", g.curMarked, g.curFreed,
            g.curEvicted, g.curSteps, g.curTotalMs, g.curMaxStepMs);
}

// 예산(ms) 안에서 진행. budgetMs <= 0 이면 끝까지
void Step(double budgetMs)
{
    GcState& g = G();
    if (PhaseNow() == GC::Phase::Idle) return;
    const double start = NowMs();
    const bool unlimited = budgetMs <= 0.0;
    auto outOfTime = [&] { return !unlimited && NowMs() - start >= budgetMs; };

    // 1) 루트 훑기: External(다른 소유자가 살려 둔 것)·AddToRoot 된 것을 회색으로
    if (PhaseNow() == GC::Phase::Roots) {
        std::lock_guard<std::recursive_mutex> lock(g.mutex);
        const uint32_t n = g.count.load();
        while (g.cursor < n) {
            const uint32_t end = std::min(n, g.cursor + 256);
            for (; g.cursor < end; ++g.cursor) {
                Slot* s = SlotAt(g.cursor);
                if (!s || !s->obj.load(std::memory_order_relaxed) || s->pendingKill.load(std::memory_order_relaxed)) continue;
                if (s->rooted.load(std::memory_order_relaxed) ||
                    static_cast<GcOwnership>(s->ownership.load(std::memory_order_relaxed)) == GcOwnership::External)
                    MarkLocked(g.cursor, *s, true);
            }
            if (outOfTime()) break;
        }
        if (g.cursor >= n) {
            g.phase.store(static_cast<uint8_t>(GC::Phase::Mark));
            g.cursor = 0;
        }
    }

    // 2) 마크: 회색을 꺼내 가리키는 것을 회색으로 (검사한 것은 검정)
    if (PhaseNow() == GC::Phase::Mark && !outOfTime()) {
        int sinceCheck = 0;
        for (;;) {
            Object* obj = nullptr;
            {
                std::lock_guard<std::recursive_mutex> lock(g.mutex);
                while (!g.gray.empty() && !obj) {
                    const GcState::Gray item = g.gray.back();
                    g.gray.pop_back();
                    Slot* s = SlotAt(item.index);
                    // 회색이 된 뒤 소유자가 지웠으면(번호가 바뀜) 건너뛴다
                    if (s && s->serial.load(std::memory_order_relaxed) == item.serial) obj = s->obj.load(std::memory_order_relaxed);
                }
                if (!obj) {
                    g.phase.store(static_cast<uint8_t>(GC::Phase::Sweep));
                    g.cursor = 0;
                    break;
                }
            }
            Scan(*obj);
            if (++sinceCheck >= 32) {
                sinceCheck = 0;
                if (outOfTime()) break;
            }
        }
    }

    // 3) 정리: 표시 안 된(또는 지울 대상) GC 소유는 delete, Cache 소유는 캐시에서 내림
    if (PhaseNow() == GC::Phase::Sweep && !outOfTime()) {
        for (;;) {
            struct Victim { uint32_t index; uint32_t serial; Object* obj; GcOwnership own; };
            std::vector<Victim> victims;
            bool done = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g.mutex);
                const uint32_t n = g.count.load();
                const uint32_t e = g.epoch.load();
                const uint32_t end = std::min(n, g.cursor + 256);
                for (; g.cursor < end; ++g.cursor) {
                    Slot* s = SlotAt(g.cursor);
                    Object* o = s ? s->obj.load(std::memory_order_relaxed) : nullptr;
                    if (!o) continue;
                    const auto own = static_cast<GcOwnership>(s->ownership.load(std::memory_order_relaxed));
                    if (own == GcOwnership::External) continue;
                    const bool dead = s->markEpoch.load(std::memory_order_relaxed) != e || s->pendingKill.load(std::memory_order_relaxed);
                    if (dead) victims.push_back({ g.cursor, s->serial.load(std::memory_order_relaxed), o, own });
                }
                done = g.cursor >= n;
            }
            // 잠금 밖에서 지운다: 소멸자가 Unregister(잠금)·애셋 캐시를 건드리기 때문
            for (const Victim& v : victims) {
                Slot* s = SlotAt(v.index);
                if (!s || s->serial.load() != v.serial || s->obj.load() != v.obj) continue; // 앞 항목 소멸 중에 같이 지워짐
                if (v.own == GcOwnership::Gc) {
                    delete v.obj;
                    ++g.curFreed;
                } else if (G().cacheEvictor && G().cacheEvictor(v.obj)) {
                    ++g.curEvicted;
                }
            }
            if (done) {
                FinishCycle();
                break;
            }
            if (outOfTime()) break;
        }
    }

    const double ms = NowMs() - start;
    {
        std::lock_guard<std::recursive_mutex> lock(g.mutex);
        g.curSteps++;
        g.curTotalMs += ms;
        g.curMaxStepMs = std::max(g.curMaxStepMs, ms);
        if (PhaseNow() == GC::Phase::Idle) { // 이 단계에서 끝났으면 FinishCycle 이 기록한 값에 마지막 단계를 반영
            g.stats.lastSteps = g.curSteps;
            g.stats.lastTotalMs = g.curTotalMs;
            g.stats.lastMaxStepMs = g.curMaxStepMs;
        }
    }
    Profiler::Add("GC", ms);
}

} // namespace

// ─── 수집기 ─────────────────────────────────────────────────────────────────

void GcCollector::Add(const Object* obj) { MarkObject(obj, true); }

void GcCollector::AddAsset(const std::string& guid)
{
    if (guid.empty() || !G().assetResolver) return;
    if (Object* a = G().assetResolver(guid)) Add(a);
}

namespace GC {

void SetConfig(const Config& c)
{
    std::lock_guard<std::recursive_mutex> lock(G().mutex);
    G().config = c;
    G().config.intervalSeconds = std::max(0.0f, c.intervalSeconds);
    G().config.budgetMs = std::max(0.05f, c.budgetMs);
}

const Config& GetConfig() { return G().config; }

bool ApplyConfigString(const char* spec)
{
    if (!spec) return true;
    Config c = GetConfig();
    bool ok = true;
    std::string s(spec);
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t comma = s.find(',', pos);
        if (comma == std::string::npos) comma = s.size();
        const std::string item = s.substr(pos, comma - pos);
        pos = comma + 1;
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq == std::string::npos) {
            ok = false;
            continue;
        }
        const std::string key = item.substr(0, eq);
        const double v = SDL_strtod(item.c_str() + eq + 1, nullptr);
        if (key == "interval") c.intervalSeconds = static_cast<float>(v);
        else if (key == "budget") c.budgetMs = static_cast<float>(v);
        else if (key == "enabled") c.enabled = v != 0.0;
        else ok = false;
    }
    SetConfig(c);
    return ok;
}

void Tick(float dt)
{
    ApplyEnvOnce();
    GcState& g = G();
    if (!g.config.enabled) return;
    if (PhaseNow() == Phase::Idle) {
        g.timer += dt;
        if (g.timer < g.config.intervalSeconds) return;
        StartCycle();
    }
    Step(static_cast<double>(g.config.budgetMs));
}

void Collect(bool full)
{
    ApplyEnvOnce();
    if (PhaseNow() == Phase::Idle) StartCycle();
    if (full) {
        CE_PROFILE_SCOPE("GC 전체");
        while (PhaseNow() != Phase::Idle) Step(0.0);
    }
}

bool IsCollecting() { return PhaseNow() != Phase::Idle; }

Stats GetStats()
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    Stats s = g.stats;
    s.phase = PhaseNow();
    s.liveObjects = g.live;
    s.gcObjects = g.gcOwned;
    s.cachedObjects = g.cacheOwned;
    s.rootObjects = g.rooted;
    s.secondsUntilNext = s.phase == Phase::Idle ? std::max(0.0f, g.config.intervalSeconds - g.timer) : 0.0f;
    return s;
}

Object* NewObjectOfType(const TypeInfo& type)
{
    if (!type.factory) return nullptr;
    Object* obj = type.factory();
    detail::AdoptNew(obj);
    return obj;
}

int AddRootProvider(RootProvider fn)
{
    std::lock_guard<std::recursive_mutex> lock(G().mutex);
    const int id = G().nextProviderId++;
    G().providers.emplace_back(id, std::move(fn));
    return id;
}

void RemoveRootProvider(int id)
{
    std::lock_guard<std::recursive_mutex> lock(G().mutex);
    auto& p = G().providers;
    p.erase(std::remove_if(p.begin(), p.end(), [id](const auto& e) { return e.first == id; }), p.end());
}

void SetAssetResolver(Object* (*resolver)(const std::string& guid)) { G().assetResolver = resolver; }
void SetCacheEvictor(bool (*evictor)(Object* obj)) { G().cacheEvictor = evictor; }

void MarkAlive(const Object* obj)
{
    if (!obj) return;
    const Phase p = PhaseNow();
    if (p == Phase::Idle) return; // 마크 중이 아니면 장벽 비용 없음
    // 정리 중에는 회색으로 넣지 않고 표시만 (마크가 끝났으므로 이번 주기 정리 대상에서 빠지게만 한다)
    MarkObject(obj, p != Phase::Sweep);
}

namespace detail {

uint32_t Register(Object* obj)
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    uint32_t index;
    if (!g.freeList.empty()) {
        index = g.freeList.back();
        g.freeList.pop_back();
    } else {
        index = g.count.load();
        const uint32_t b = index / kBlockSize;
        if (b >= kMaxBlocks) {
            CE_LOGE(GC, "GC 오브젝트 목록이 가득 참 (%u개) — 이 오브젝트는 GC 밖에서만 산다", kMaxBlocks * kBlockSize);
            return kNoIndex;
        }
        if (!g.blocks[b].load()) g.blocks[b].store(new Slot[kBlockSize]);
        g.count.store(index + 1, std::memory_order_release);
    }
    Slot& s = *SlotAt(index);
    s.ownership.store(static_cast<uint8_t>(GcOwnership::External), std::memory_order_relaxed);
    s.rooted.store(false, std::memory_order_relaxed);
    s.pendingKill.store(false, std::memory_order_relaxed);
    // 주기 도중 생성 = 검정으로 할당 (이번 주기에는 살린다)
    s.markEpoch.store(PhaseNow() != Phase::Idle ? g.epoch.load() : 0, std::memory_order_relaxed);
    s.obj.store(obj, std::memory_order_release);
    ++g.live;
    return index;
}

void Unregister(Object* obj, uint32_t index)
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    Slot* s = SlotAt(index);
    if (!s || s->obj.load() != obj) return;
    switch (static_cast<GcOwnership>(s->ownership.load())) {
    case GcOwnership::Gc: --g.gcOwned; break;
    case GcOwnership::Cache: --g.cacheOwned; break;
    default: break;
    }
    if (s->rooted.load()) --g.rooted;
    s->obj.store(nullptr, std::memory_order_release);
    uint32_t serial = s->serial.load() + 1;
    if (serial == 0) serial = 1;
    s->serial.store(serial, std::memory_order_release);
    s->rooted.store(false);
    s->pendingKill.store(false);
    --g.live;
    g.freeList.push_back(index);
}

void SetOwnership(uint32_t index, GcOwnership o)
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    Slot* s = SlotAt(index);
    if (!s || !s->obj.load()) return;
    const auto prev = static_cast<GcOwnership>(s->ownership.load());
    if (prev == o) return;
    if (prev == GcOwnership::Gc) --g.gcOwned;
    if (prev == GcOwnership::Cache) --g.cacheOwned;
    if (o == GcOwnership::Gc) ++g.gcOwned;
    if (o == GcOwnership::Cache) ++g.cacheOwned;
    s->ownership.store(static_cast<uint8_t>(o));
    // 주기 도중 소유가 바뀌면(예: 막 캐시에 넣은 애셋) 이번 주기에는 살린다
    if (PhaseNow() != Phase::Idle) s->markEpoch.store(g.epoch.load());
}

void SetRooted(uint32_t index, bool rooted)
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    Slot* s = SlotAt(index);
    if (!s || !s->obj.load() || s->rooted.load() == rooted) return;
    s->rooted.store(rooted);
    if (rooted) {
        ++g.rooted;
        // 마크 도중 루트가 되면 바로 회색으로 (루트 훑기가 이미 지나간 자리일 수 있다)
        if (PhaseNow() == Phase::Roots || PhaseNow() == Phase::Mark) MarkLocked(index, *s, true);
        else if (PhaseNow() == Phase::Sweep) MarkLocked(index, *s, false);
    } else {
        --g.rooted; // 이번 주기에 이미 표시됐으면 이번에는 살아남는다 (다음 주기에 판정)
    }
}

bool IsRooted(uint32_t index)
{
    Slot* s = SlotAt(index);
    return s && s->rooted.load(std::memory_order_relaxed);
}

void SetPendingKill(uint32_t index)
{
    Slot* s = SlotAt(index);
    if (s && s->obj.load()) s->pendingKill.store(true);
}

bool IsPendingKill(uint32_t index)
{
    Slot* s = SlotAt(index);
    return s && s->pendingKill.load(std::memory_order_relaxed);
}

uint32_t Serial(uint32_t index)
{
    Slot* s = SlotAt(index);
    return s ? s->serial.load(std::memory_order_acquire) : 0;
}

Object* Resolve(uint32_t index, uint32_t serial)
{
    Slot* s = SlotAt(index);
    if (!s || s->serial.load(std::memory_order_acquire) != serial) return nullptr;
    Object* o = s->obj.load(std::memory_order_acquire);
    if (!o || s->pendingKill.load(std::memory_order_relaxed)) return nullptr;
    // 정리 중: 이번 주기 쓰레기로 판정된(표시 안 된) GC·캐시 오브젝트는 곧 지워지므로 내주지 않는다 (되살림 방지)
    if (PhaseNow() == Phase::Sweep && static_cast<GcOwnership>(s->ownership.load(std::memory_order_relaxed)) != GcOwnership::External &&
        s->markEpoch.load(std::memory_order_relaxed) != G().epoch.load(std::memory_order_relaxed))
        return nullptr;
    return o;
}

void AdoptNew(Object* obj)
{
    if (obj) SetOwnership(obj->GcIndex(), GcOwnership::Gc);
}

} // namespace detail
} // namespace GC
} // namespace ce

// ─── 자체 시험 (MCP gc_selftest) ─────────────────────────────────────────────

namespace ce {

namespace {
// 시험용 노드: 다음 노드를 강한 참조로 가리킨다
class GcTestNode : public Object
{
    CE_CLASS(GcTestNode, Object)
public:
    ObjectPtr<GcTestNode> next;
    void AddReferencedObjects(GcCollector& c) const override { c.Add(next); }
};
} // namespace

CE_IMPLEMENT_CLASS(GcTestNode, "GC 시험 노드") { type.hiddenInEditor = true; }

namespace GC {

bool SelfTest(std::string& report)
{
    bool ok = true;
    auto check = [&](bool cond, const char* what) {
        report += (cond ? "통과: " : "실패: ");
        report += what;
        report += '\n';
        ok = ok && cond;
    };
    Collect(true); // 진행 중인 주기를 마무리
    const Config saved = GetConfig();

    // 1) 루트에서 닿는 사슬은 살고, 닿지 않는 것은 지워진다
    auto* root = NewObject<GcTestNode>();
    root->AddToRoot();
    auto* a = NewObject<GcTestNode>();
    auto* b = NewObject<GcTestNode>();
    root->next = a;
    a->next = b;
    auto* orphan = NewObject<GcTestNode>();
    orphan->next = NewObject<GcTestNode>();
    ObjectPtr<GcTestNode> wRoot = root, wA = a, wB = b, wOrphan = orphan, wOrphanNext = orphan->next.Get();
    Collect(true);
    check(wRoot && wA && wB, "루트 → a → b 사슬 유지");
    check(!wOrphan && !wOrphanNext, "닿지 않는 오브젝트 2개 해제, 약한 참조 nullptr");

    // 2) 증분: 주기 도중 만든 오브젝트·쓰기 장벽으로 새로 연결한 오브젝트는 이번 주기에 살아남는다
    auto* late = NewObject<GcTestNode>(); // 주기 시작 전에 만든, 아직 아무도 안 가리키는 오브젝트
    ObjectPtr<GcTestNode> wLate = late;
    Config c = saved;
    c.enabled = true;
    c.budgetMs = 0.05f;
    SetConfig(c);
    Collect(false); // 증분 시작
    auto* born = NewObject<GcTestNode>(); // 주기 중 생성 = 검정
    ObjectPtr<GcTestNode> wBorn = born;
    wB->next = late; // 쓰기 장벽: 마크 중 새 참조
    uint32_t steps = 0;
    while (IsCollecting() && steps < 100000) {
        Tick(0.0f);
        ++steps;
    }
    check(!IsCollecting(), "증분 주기가 끝남");
    check(wLate.Get() != nullptr, "쓰기 장벽으로 연결한 오브젝트 유지");
    check(wBorn.Get() != nullptr, "주기 중 생성한 오브젝트는 이번 주기 유지");
    report += "증분 단계 수: " + std::to_string(steps) + "\n";
    Collect(true); // born 은 아무도 안 가리키므로 다음 주기에 해제
    check(!wBorn, "다음 주기에 미아(born) 해제");
    check(wLate.Get() != nullptr, "b → late 연결 유지");

    // 3) MarkPendingKill: 참조가 있어도 지운다. 그 아래 사슬도 닿지 않게 되어 함께 해제
    wA->MarkPendingKill();
    check(!wA, "pending-kill 즉시 약한 참조 nullptr");
    Collect(true);
    check(!wA && !wB && !wLate, "pending-kill 오브젝트와 그 아래 사슬 해제");
    check(wRoot && !wRoot->next, "루트의 참조는 nullptr 로 읽힘");

    // 4) 루트 해제 → 모두 정리
    wRoot->RemoveFromRoot();
    Collect(true);
    check(!wRoot, "루트 해제 후 정리");

    SetConfig(saved);
    const Stats s = GetStats();
    report += "오브젝트 " + std::to_string(s.liveObjects) + "개, GC 소유 " + std::to_string(s.gcObjects) + "개, 캐시 애셋 " +
              std::to_string(s.cachedObjects) + "개\n";
    return ok;
}

} // namespace GC
} // namespace ce
