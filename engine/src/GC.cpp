#include "ce/GC.h"
#include "ce/AssetRef.h"
#include "ce/Log.h"
#include "ce/Profiler.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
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
    std::atomic<uint64_t> birth{ 0 };     // 생성 순번 (누수 검사용)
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
    size_t (*cacheBytes)() = nullptr;
    uint64_t    birthSeq = 0;        // 지금까지 만든 오브젝트 수
    float       pressureTimer = 0.0f; // 메모리 예산 확인 간격
    size_t      lastCacheBytes = 0;
    size_t      pressureFloor = 0;    // 예산을 넘은 채 주기가 끝났으면 이만큼 더 늘어야 다시 앞당긴다 (계속 도는 것 방지)
    uint64_t    pressureCycles = 0;
    const char* curTrigger = "";
    const char* lastTrigger = "";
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

void StartCycle(const char* why)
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
        g.curTrigger = why;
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
    g.lastTrigger = g.curTrigger;
    g.gray.clear();
    g.gray.shrink_to_fit();
    CE_LOGI(GC, "GC 주기 끝 (%s): 도달 %zu, 해제 %zu, 캐시에서 내린 애셋 %zu (단계 %u, 합 %.2fms, 최대 단계 %.2fms)", g.curTrigger, g.curMarked, g.curFreed,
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

void GcCollector::Add(const Object* obj)
{
    if (m_visitor) {
        if (obj) (*m_visitor)(obj);
        return;
    }
    MarkObject(obj, true);
}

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
    G().config.cacheBudgetMB = std::max(0.0f, c.cacheBudgetMB);
    G().pressureFloor = 0; // 예산을 바꾸면 억제 기준도 처음부터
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
        else if (key == "cacheBudget") c.cacheBudgetMB = static_cast<float>(v);
        else ok = false;
    }
    SetConfig(c);
    return ok;
}

// 주기가 끝난 뒤: 그래도 예산을 넘으면 (닿는 애셋이 많음) 4분의 1(최소 16MB) 이상 더 늘 때까지 앞당기지 않는다 — 매초 도는 것 방지
static void UpdatePressureFloor()
{
    GcState& g = G();
    if (!g.cacheBytes || g.config.cacheBudgetMB <= 0.0f) return;
    g.lastCacheBytes = g.cacheBytes();
    const auto budget = static_cast<size_t>(static_cast<double>(g.config.cacheBudgetMB) * 1024.0 * 1024.0);
    g.pressureFloor = g.lastCacheBytes > budget ? g.lastCacheBytes + std::max<size_t>(budget / 4, size_t{ 16 } << 20) : 0;
    g.pressureTimer = 0.0f;
}

void Tick(float dt)
{
    ApplyEnvOnce();
    GcState& g = G();
    if (!g.config.enabled) return;
    if (PhaseNow() == Phase::Idle) {
        g.timer += dt;
        g.pressureTimer += dt;
        if (g.timer >= g.config.intervalSeconds) {
            StartCycle("주기");
        } else if (g.cacheBytes && g.config.cacheBudgetMB > 0.0f && g.pressureTimer >= 1.0f) {
            // 메모리 예산: 1초마다 캐시 크기를 재서 넘으면 주기를 앞당긴다
            g.pressureTimer = 0.0f;
            g.lastCacheBytes = g.cacheBytes();
            const auto budget = static_cast<size_t>(static_cast<double>(g.config.cacheBudgetMB) * 1024.0 * 1024.0);
            if (g.lastCacheBytes <= budget) g.pressureFloor = 0;
            else if (g.lastCacheBytes > g.pressureFloor) {
                CE_LOGI(GC, "애셋 캐시 %.2fMB 가 예산 %gMB 를 넘어 GC 를 앞당김", static_cast<double>(g.lastCacheBytes) / (1024.0 * 1024.0),
                        static_cast<double>(g.config.cacheBudgetMB));
                ++g.pressureCycles;
                StartCycle("메모리");
            }
        }
        if (PhaseNow() == Phase::Idle) return;
    }
    Step(static_cast<double>(g.config.budgetMs));
    if (PhaseNow() == Phase::Idle) UpdatePressureFloor();
}

void Collect(bool full)
{
    ApplyEnvOnce();
    if (PhaseNow() == Phase::Idle) StartCycle("수동");
    if (full) {
        CE_PROFILE_SCOPE("GC 전체");
        while (PhaseNow() != Phase::Idle) Step(0.0);
        UpdatePressureFloor();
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
    s.cacheBytes = g.lastCacheBytes;
    s.pressureCycles = g.pressureCycles;
    s.lastTrigger = g.lastTrigger;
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
void SetCacheBytesProvider(size_t (*provider)()) { G().cacheBytes = provider; }

// ─── 조사 도구 ───────────────────────────────────────────────────────────────

uint64_t BirthMark()
{
    std::lock_guard<std::recursive_mutex> lock(G().mutex);
    return G().birthSeq;
}

void ForEachObject(const std::function<void(const ObjectInfo&)>& fn)
{
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    const uint32_t n = g.count.load();
    for (uint32_t i = 0; i < n; ++i) {
        Slot* s = SlotAt(i);
        Object* o = s ? s->obj.load(std::memory_order_relaxed) : nullptr;
        if (!o) continue;
        ObjectInfo info;
        info.obj = o;
        info.ownership = static_cast<GcOwnership>(s->ownership.load(std::memory_order_relaxed));
        info.rooted = s->rooted.load(std::memory_order_relaxed);
        info.pendingKill = s->pendingKill.load(std::memory_order_relaxed);
        info.birth = s->birth.load(std::memory_order_relaxed);
        fn(info);
    }
}

namespace {
// 등록돼 있고 GC 가 지금 "살아 있다" 고 볼 오브젝트인가 (수집기가 넘긴 포인터를 믿기 전에 확인).
// 정리(스윕) 중에는 Resolve 와 같은 규칙: 이번 주기에 표시되지 않은 GC·캐시 오브젝트는 곧 지워지므로 죽은 것으로 본다
bool IsLiveLocked(const Object* o)
{
    if (!o) return false;
    Slot* s = SlotAt(o->GcIndex());
    if (!s || s->obj.load(std::memory_order_relaxed) != o || s->pendingKill.load(std::memory_order_relaxed)) return false;
    if (PhaseNow() == Phase::Sweep && static_cast<GcOwnership>(s->ownership.load(std::memory_order_relaxed)) != GcOwnership::External &&
        s->markEpoch.load(std::memory_order_relaxed) != G().epoch.load(std::memory_order_relaxed))
        return false;
    return true;
}

// 마크와 같은 간선을 돈다. via = 속성 이름(리플렉션 Asset 속성) 또는 nullptr(AddReferencedObjects). 문자열을 만들지 않는다
void ForEachEdge(const Object& obj, const std::function<void(const Object*, const char*)>& fn)
{
    GcState& g = G();
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        if (p.type != PropertyType::Asset || !g.assetResolver) return;
        const std::string& guid = p.Get<AssetRef>(&obj).guid;
        if (guid.empty()) return;
        if (Object* a = g.assetResolver(guid)) fn(a, p.name);
    });
    const GcCollector::Visitor v = [&](const Object* child) { fn(child, nullptr); };
    GcCollector c(&v);
    obj.AddReferencedObjects(c);
}

constexpr const char* kViaExternal = "C++ 소유 (External)";
constexpr const char* kViaRooted = "AddToRoot";
constexpr const char* kViaProvider = "루트 제공자 (캐시 밖에서 잡힘·저장 안 한 애셋 등)";
} // namespace

std::vector<bool> FindRootPaths(const std::vector<const Object*>& targets, std::vector<std::vector<PathStep>>& out)
{
    out.assign(targets.size(), {});
    std::vector<bool> found(targets.size(), false);
    GcState& g = G();
    // 탐색 내내 목록 잠금 (메인 스레드 디버그용 — 간선마다 잠그지 않는다)
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    struct Node { const Object* parent; const char* via; bool property; };
    std::unordered_map<const Object*, Node> seen;
    std::deque<const Object*> queue;
    const auto addRoot = [&](const Object* o, const char* via) {
        if (!o || seen.count(o) || !IsLiveLocked(o)) return;
        seen.emplace(o, Node{ nullptr, via, false });
        queue.push_back(o);
    };
    // 루트: AddToRoot · External(C++ 소유) · 루트 제공자 (마크와 같은 규칙 — 지울 대상은 루트가 아니다)
    const uint32_t n = g.count.load();
    for (uint32_t i = 0; i < n; ++i) {
        Slot* s = SlotAt(i);
        Object* o = s ? s->obj.load(std::memory_order_relaxed) : nullptr;
        if (!o || s->pendingKill.load(std::memory_order_relaxed)) continue;
        if (s->rooted.load(std::memory_order_relaxed)) addRoot(o, kViaRooted);
        else if (static_cast<GcOwnership>(s->ownership.load(std::memory_order_relaxed)) == GcOwnership::External) addRoot(o, kViaExternal);
    }
    const GcCollector::Visitor rootVisitor = [&](const Object* o) { addRoot(o, kViaProvider); };
    GcCollector rc(&rootVisitor);
    for (auto& p : g.providers)
        if (p.second) p.second(rc);
    // 너비 우선 한 번으로 모든 대상의 가장 짧은 경로 (대상을 모두 찾으면 멈춘다)
    size_t remaining = 0;
    std::unordered_map<const Object*, size_t> wanted;
    for (size_t i = 0; i < targets.size(); ++i)
        if (targets[i] && IsLiveLocked(targets[i]) && wanted.emplace(targets[i], i).second && !seen.count(targets[i])) ++remaining; // 루트인 대상은 이미 찾음
    while (!queue.empty() && remaining > 0) {
        const Object* o = queue.front();
        queue.pop_front();
        ForEachEdge(*o, [&](const Object* child, const char* prop) {
            if (!child || seen.count(child) || !IsLiveLocked(child)) return;
            seen.emplace(child, Node{ o, prop ? prop : "AddReferencedObjects", prop != nullptr });
            queue.push_back(child);
            if (wanted.count(child)) --remaining;
        });
    }
    for (size_t i = 0; i < targets.size(); ++i) {
        if (!targets[i] || !seen.count(targets[i])) continue;
        auto& path = out[i];
        for (const Object* o = targets[i]; o;) {
            const Node& nd = seen.at(o);
            path.push_back({ o, nd.property ? std::string("속성 ") + nd.via : std::string(nd.via) });
            o = nd.parent;
        }
        std::reverse(path.begin(), path.end());
        found[i] = true;
    }
    return found;
}

bool FindRootPath(const Object* target, std::vector<PathStep>& out)
{
    std::vector<std::vector<PathStep>> paths;
    const bool ok = FindRootPaths({ target }, paths)[0];
    out = std::move(paths[0]);
    return ok;
}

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
    s.birth.store(++g.birthSeq, std::memory_order_relaxed);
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

bool Forget(const Object* obj)
{
    if (!obj) return false;
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    const uint32_t n = g.count.load();
    for (uint32_t i = 0; i < n; ++i) {
        Slot* s = SlotAt(i);
        if (!s || s->obj.load() != obj) continue;
        Unregister(const_cast<Object*>(obj), i);
        return true;
    }
    return false;
}

size_t ForgetBornAfter(uint64_t afterBirth, const std::function<bool(const Object*)>& stale)
{
    if (!stale) return 0;
    GcState& g = G();
    std::lock_guard<std::recursive_mutex> lock(g.mutex);
    size_t forgotten = 0;
    const uint32_t n = g.count.load();
    for (uint32_t i = 0; i < n; ++i) {
        Slot* s = SlotAt(i);
        Object* obj = s ? s->obj.load() : nullptr;
        if (!obj || s->birth.load(std::memory_order_relaxed) <= afterBirth || !stale(obj)) continue;
        Unregister(obj, i);
        ++forgotten;
    }
    return forgotten;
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

Object* NewTestObject() { return NewObject<GcTestNode>(); }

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

    // 5) Forget: 목록에서만 빼고 소멸하지 않는다 (핫 리로드 롤백용). 뺀 뒤 슬롯이 다른 객체에 다시 쓰여도 옛 객체 소멸이 건드리지 않는다
    {
        auto* kept = new GcTestNode(); // 외부 소유 (GC 가 지우지 않음)
        const uint32_t keptIndex = kept->GcIndex();
        ObjectPtr<GcTestNode> wKept = kept;
        const size_t liveBefore = GetStats().liveObjects;
        const bool forgot = detail::Forget(kept);
        check(forgot && !wKept && GetStats().liveObjects + 1 == liveBefore, "Forget: 목록에서 빠지고 약한 참조 nullptr");
        check(!detail::Forget(kept), "Forget: 두 번째는 찾지 못함");
        auto* reuse = NewObject<GcTestNode>(); // 빈 슬롯 목록은 나중에 넣은 것부터 쓴다 → 같은 번호
        ObjectPtr<GcTestNode> wReuse = reuse;
        check(reuse->GcIndex() == keptIndex, "Forget 한 슬롯이 새 오브젝트에 다시 쓰임");
        const size_t beforeDelete = GetStats().liveObjects;
        delete kept; // 소멸자의 Unregister 는 슬롯 주인이 달라 아무것도 하지 않아야 한다
        check(wReuse.Get() == reuse && GetStats().liveObjects == beforeDelete, "옛 객체 소멸이 같은 슬롯의 새 오브젝트를 건드리지 않음");
        Collect(true);
        check(!wReuse, "새 오브젝트는 평소대로 GC 가 정리");
    }
    // 6) ForgetBornAfter: 표시 뒤에 생긴 것 중 조건에 맞는 것만 한 번에 뺀다 (주기 도중에도)
    {
        auto* older = new GcTestNode();
        const uint64_t mark = BirthMark();
        auto* staleA = new GcTestNode();
        auto* fresh = new GcTestNode();
        ObjectPtr<GcTestNode> wOlder = older, wStaleA = staleA, wFresh = fresh;
        Config ic = saved;
        ic.enabled = true;
        ic.budgetMs = 0.05f;
        SetConfig(ic);
        Collect(false); // 주기 도중 (외부 소유 = 루트로 회색에 들어감)
        const size_t n = detail::ForgetBornAfter(mark, [&](const Object* o) { return o == staleA || o == older; });
        uint32_t guard = 0;
        while (IsCollecting() && guard++ < 100000) Tick(0.0f);
        SetConfig(saved);
        check(n == 1 && !wStaleA && wOlder && wFresh, "ForgetBornAfter: 표시 뒤 생긴 조건 맞는 것만 (1개)");
        check(!IsCollecting(), "주기 도중 ForgetBornAfter 뒤 주기가 끝남");
        delete staleA;
        delete fresh;
        delete older;
    }

    SetConfig(saved);
    const Stats s = GetStats();
    report += "오브젝트 " + std::to_string(s.liveObjects) + "개, GC 소유 " + std::to_string(s.gcObjects) + "개, 캐시 애셋 " +
              std::to_string(s.cachedObjects) + "개\n";
    return ok;
}

} // namespace GC
} // namespace ce
