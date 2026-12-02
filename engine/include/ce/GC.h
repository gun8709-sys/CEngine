#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ce {

class Object;
struct TypeInfo;

// ─────────────────────────────────────────────────────────────────────────────
// 가비지 컬렉션 (UE 의 도달 가능성 분석 + 증분 정리 대응). 자세한 설명은 docs/GC.md
//
// 모든 Object 는 생성자에서 전역 오브젝트 목록에 등록되고 소멸자에서 빠진다. 소유 방식은 셋 중 하나다.
//   External : 다른 C++ 소유자(unique_ptr·멤버·전역)가 수명을 정한다 — 월드의 GameObject·Component, 설정, CDO 등.
//              GC 는 지우지 않고, 살아 있는 동안 "루트" 로서 그것이 가리키는 오브젝트를 살린다.
//   Gc       : GC::NewObject 로 만든 오브젝트. 루트에서 닿지 않으면(또는 MarkPendingKill) GC 가 delete 한다.
//   Cache    : AssetManager 캐시에 든 애셋. 닿지 않고 캐시 밖에서 잡은 곳도 없으면 캐시에서 내린다(다음 Load 때 다시 읽음).
//
// 참조 따라가기(마크): 리플렉션 Asset 속성(AssetRef GUID → 캐시된 애셋) + Object::AddReferencedObjects 재정의.
// 다른 GC 오브젝트를 가리키는 멤버는 ObjectPtr<T> 로 들고 AddReferencedObjects 에서 c.Add(ptr) 로 알린다 (UE TObjectPtr + UPROPERTY).
// ─────────────────────────────────────────────────────────────────────────────

enum class GcOwnership : uint8_t { External = 0, Gc = 1, Cache = 2 };

// 마크 단계에서 오브젝트가 가리키는 대상을 알리는 수집기 (UE FReferenceCollector 대응)
class GcCollector
{
public:
    // visitor 가 있으면 표시하지 않고 대상을 visitor 로 넘긴다 (참조 경로 조사·누수 검사용)
    using Visitor = std::function<void(const Object*)>;
    GcCollector() = default;
    explicit GcCollector(const Visitor* visitor) : m_visitor(visitor) {}
    void Add(const Object* obj);
    void AddAsset(const std::string& guid); // 캐시에 올라와 있는 애셋만 (로드하지 않는다)
    template <class P>
        requires(!std::is_pointer_v<P>)
    void Add(const P& ptr) { Add(static_cast<const Object*>(ptr.Get())); } // ObjectPtr<T>

private:
    const Visitor* m_visitor = nullptr;
};

namespace GC {

struct Config
{
    bool  enabled = true;
    float intervalSeconds = 60.0f; // 한 주기가 끝나고 다음 주기를 시작하기까지 (기본 1분)
    float budgetMs = 1.0f;         // 증분 GC 가 한 프레임에 쓰는 최대 시간 (히칭 방지)
    // 애셋 캐시 메모리 예산 (MB, 0 = 끔). 캐시에 든 애셋 추정 크기가 넘으면 주기를 기다리지 않고 GC 를 시작해 닿지 않는 애셋을 내린다
    float cacheBudgetMB = 512.0f;
};

enum class Phase : uint8_t { Idle, Roots, Mark, Sweep };

struct Stats
{
    Phase    phase = Phase::Idle;
    uint64_t cycles = 0;          // 끝난 주기 수
    size_t   liveObjects = 0;     // 등록된 오브젝트 수
    size_t   gcObjects = 0;       // 그중 GC 소유
    size_t   cachedObjects = 0;   // 그중 캐시 소유(애셋)
    size_t   rootObjects = 0;     // AddToRoot 된 수
    size_t   lastMarked = 0;      // 지난 주기에 도달한 수
    size_t   lastFreed = 0;       // 지난 주기에 delete 한 GC 오브젝트 수
    size_t   lastEvicted = 0;     // 지난 주기에 캐시에서 내린 애셋 수
    uint32_t lastSteps = 0;       // 지난 주기를 몇 프레임(단계)에 나눠 했는가
    double   lastTotalMs = 0.0;   // 지난 주기에 쓴 시간 합
    double   lastMaxStepMs = 0.0; // 지난 주기 한 단계 최대 시간 (히칭 지표)
    float    secondsUntilNext = 0.0f;
    size_t   cacheBytes = 0;          // 캐시에 든 애셋 추정 크기 (마지막으로 잰 값)
    uint64_t pressureCycles = 0;      // 메모리 예산 초과로 앞당겨 시작한 주기 수
    const char* lastTrigger = "";     // 지난 주기를 시작한 까닭: "주기" · "메모리" · "수동"
};

void          SetConfig(const Config& c);
const Config& GetConfig();
// 문자열 설정 "interval=60,budget=1,enabled=1" (환경 변수 CE_GC·MCP). 모르는 항목이 있으면 false
bool          ApplyConfigString(const char* spec);

// 매 프레임 한 번 (앱 루프). 주기가 되면 증분 주기를 시작하고, 진행 중이면 예산만큼 진행한다
void Tick(float dt);
// 즉시 실행. full = true 면 지금 한 번에 끝까지(진행 중인 주기도 마무리), false 면 증분 주기를 지금 시작
void Collect(bool full);
bool IsCollecting();
// 시험: 시험용 GC 오브젝트로 도달 가능성·약한 참조·증분(쓰기 장벽·검정 할당)·pending-kill 을 확인 (전체 GC 를 몇 번 돈다)
bool SelfTest(std::string& report);
Stats GetStats();

// GC 소유 오브젝트 생성 (UE NewObject). 반환 포인터는 루트에서 닿아 있는 동안만 유효하다 — 프레임을 넘겨 들 때는 ObjectPtr
template <class T, class... A> T* NewObject(A&&... args);
Object* NewObjectOfType(const TypeInfo& type); // 리플렉션 타입으로 (factory 필요)

// ─── 엔진 내부 연결 (AssetManager·에디터가 등록) ──────────────────────────
// 마크 시작 때 불려 추가 루트를 알린다 (예: 캐시 밖에서 shared_ptr 로 잡힌 애셋, 에디터의 저장 안 한 애셋)
using RootProvider = std::function<void(GcCollector&)>;
int  AddRootProvider(RootProvider fn); // 반환 id 로 제거
void RemoveRootProvider(int id);
// GUID → 캐시된 애셋 (로드 안 함). AssetManager 가 등록
void SetAssetResolver(Object* (*resolver)(const std::string& guid));
// Cache 소유 오브젝트를 캐시에서 내린다. 캐시 쪽에서 다시 확인(아직 캐시 항목이 이 객체인지, 밖에서 안 잡혔는지) 후 내린다
void SetCacheEvictor(bool (*evictor)(Object* obj));

// 캐시에 든 애셋의 추정 크기 합 (바이트). AssetManager 가 등록. 메모리 예산 확인에 쓴다
void SetCacheBytesProvider(size_t (*provider)());

// 지금 주기 마크 중이면 obj 를 살림 표시 (쓰기 장벽 / 애셋 접근 표시). 마크 중이 아니면 아무것도 안 한다
void MarkAlive(const Object* obj);

// ─── 조사 도구 (메인 스레드·디버그용 — docs/GC.md "조사 도구") ─────────────
// 지금까지 만든 오브젝트 수 (생성 순번). 이 값을 기억해 두면 그 뒤에 만든 오브젝트를 가려낼 수 있다 (PIE 누수 검사)
uint64_t BirthMark();
struct ObjectInfo
{
    Object*     obj = nullptr;
    GcOwnership ownership = GcOwnership::External;
    bool        rooted = false;
    bool        pendingKill = false;
    uint64_t    birth = 0; // 생성 순번 (1부터)
};
// 등록된 오브젝트를 모두 돈다. 목록 잠금을 잡은 채 부르므로 fn 안에서 오브젝트를 만들거나 지우지 않는다
void ForEachObject(const std::function<void(const ObjectInfo&)>& fn);
// 루트에서 target 까지 닿는 가장 짧은 참조 경로 (UE obj refs 대응). 닿으면 true, out[0] 이 루트·마지막이 target.
// via = 앞 항목에서 이 항목으로 온 까닭 (루트 종류 · 속성 이름 · AddReferencedObjects)
struct PathStep
{
    const Object* obj = nullptr;
    std::string   via;
};
bool FindRootPath(const Object* target, std::vector<PathStep>& out);
// 여러 대상을 너비 우선 탐색 한 번으로 (누수 검사). 반환 [i] = targets[i] 가 닿는가, out[i] = 그 경로
std::vector<bool> FindRootPaths(const std::vector<const Object*>& targets, std::vector<std::vector<PathStep>>& out);
// 사람이 읽는 이름: "타입 '이름'" (GameObject·컴포넌트·애셋은 이름, 나머지는 타입과 번호)
std::string Describe(const Object& obj);
// 오브젝트가 들고 있는 큰 데이터의 CPU 쪽 추정 크기 (픽셀·정점·PCM 등, 바이트 — GPU 메모리 제외). 모르는 타입은 0
size_t EstimateBytes(const Object& obj);
// 타입별 집계 (UE obj list 대응). 개수가 많은 순
struct TypeCount
{
    const TypeInfo* type = nullptr;
    size_t count = 0, gc = 0, cache = 0, external = 0, rooted = 0, pendingKill = 0;
    size_t bytes = 0;
};
std::vector<TypeCount> Census();
// 누수 검사: 생성 순번이 (afterBirth, upToBirth] 인 오브젝트 중 아직 살아 있는 GC 소유 오브젝트와 GameObject·컴포넌트.
// 새 전체 GC 를 한 번 끝까지 돈 뒤 본다 (진행 중이던 증분 주기의 살림 표시에 속지 않게). CDO 와 ignore 가 참인 것은 뺀다.
// PIE 를 멈춘 뒤 부르면 플레이 중 만들어 놓고 놓아주지 않은 것이 나온다. GC 소유 앞 maxPaths 개는 루트 경로를 붙인다
// (GameObject·컴포넌트는 C++ 소유라 경로가 늘 자기 자신 — 대신 이름에 주인이 나온다)
struct Leak
{
    const Object*         obj = nullptr;
    std::string           name;
    std::vector<PathStep> path; // 비어 있으면 경로를 찾지 않음(maxPaths 초과)
};
std::vector<Leak> FindLeaksSince(uint64_t afterBirth, uint64_t upToBirth, const std::function<bool(const Object*)>& ignore = {}, size_t maxPaths = 8);
// 경로를 한 줄로: "루트 A [C++ 소유] → B (속성 texture) → C"
std::string FormatPath(const std::vector<PathStep>& path);
// 시험용 GC 오브젝트 하나 (다른 것을 가리키지 않는 노드). 누수 검사 시험(MCP gc_leaks makeTestLeak)용
Object* NewTestObject();

// ─── 내부: Object·ObjectPtr 이 쓴다 ─────────────────────────────────────
namespace detail {
uint32_t Register(Object* obj);
void     Unregister(Object* obj, uint32_t index);
// obj 를 역참조하지 않고 포인터 값으로 찾아 목록에서만 뺀다 (소멸하지 않음). 핫 리로드 롤백 전용 — 내려간 DLL 의 CDO 처럼
// vtable 이 사라진 객체용. 뺀 뒤에는 그 객체의 어떤 Object API(MarkPendingKill·AddToRoot·ObjectPtr 생성 등)도 부르면 안 된다
// (슬롯이 다른 객체에 다시 쓰일 수 있음). 소멸자의 Unregister 는 포인터가 달라 아무것도 하지 않으므로 지워도 된다
bool     Forget(const Object* obj);
// afterBirth 보다 나중에 생긴 오브젝트 중 stale(obj) 이 true 인 것을 한 번에 Forget 한다 (GC 잠금 안에서 한 번 훑음).
// stale 은 가상 함수를 부르면 안 된다 (메모리·vptr 값 확인만). 핫 리로드 롤백 전용. 뺀 개수를 돌려준다
size_t   ForgetBornAfter(uint64_t afterBirth, const std::function<bool(const Object*)>& stale);
void     SetOwnership(uint32_t index, GcOwnership o);
void     SetRooted(uint32_t index, bool rooted);
bool     IsRooted(uint32_t index);
void     SetPendingKill(uint32_t index);
bool     IsPendingKill(uint32_t index);
uint32_t Serial(uint32_t index);
// (index, serial) 이 아직 같은 살아 있는 객체면 그 포인터. 정리(스윕) 중 이번 주기 쓰레기로 판정된 것은 nullptr
Object*  Resolve(uint32_t index, uint32_t serial);
void     AdoptNew(Object* obj); // NewObject 결과를 GC 소유로
} // namespace detail

} // namespace GC

// GC 오브젝트를 가리키는 핸들 (UE TObjectPtr/TWeakObjectPtr 겸용).
//   - 대상이 해제되면(어떤 이유로든) Get() 이 nullptr — 해제된 메모리를 가리키지 않는다.
//   - 소유자가 AddReferencedObjects 에서 c.Add(ptr) 하면 강한 참조(대상을 살림), 안 하면 약한 참조.
//   - 대입할 때 쓰기 장벽을 건다: 증분 마크 도중 이미 검사한 오브젝트에 새 참조를 넣어도 대상이 지워지지 않게
template <class T>
class ObjectPtr
{
public:
    ObjectPtr() = default;
    ObjectPtr(std::nullptr_t) {} // NOLINT(google-explicit-constructor)
    ObjectPtr(T* obj) { Set(obj); } // NOLINT(google-explicit-constructor)
    // 복사도 새 참조를 만드는 것이라 장벽을 건다 (마크 중 지역 변수에서 검사 끝난 오브젝트로 옮겨 담는 경우)
    ObjectPtr(const ObjectPtr& o) : m_index(o.m_index), m_serial(o.m_serial) { Barrier(); }
    ObjectPtr& operator=(const ObjectPtr& o)
    {
        m_index = o.m_index;
        m_serial = o.m_serial;
        Barrier();
        return *this;
    }
    ObjectPtr& operator=(T* obj)
    {
        Set(obj);
        return *this;
    }
    ObjectPtr& operator=(std::nullptr_t)
    {
        m_index = kNone;
        m_serial = 0;
        return *this;
    }

    T* Get() const
    {
        if (m_index == kNone) return nullptr;
        return static_cast<T*>(GC::detail::Resolve(m_index, m_serial));
    }
    T*   operator->() const { return Get(); }
    T&   operator*() const { return *Get(); }
    explicit operator bool() const { return Get() != nullptr; }
    bool operator==(const ObjectPtr& o) const { return m_index == o.m_index && m_serial == o.m_serial; }
    bool operator!=(const ObjectPtr& o) const { return !(*this == o); }
    bool IsNull() const { return m_index == kNone; }

private:
    void Set(T* obj);
    void Barrier() const
    {
        if (m_index != kNone && GC::IsCollecting()) GC::MarkAlive(Get());
    }
    static constexpr uint32_t kNone = 0xFFFFFFFFu;
    uint32_t m_index = kNone;
    uint32_t m_serial = 0;
};

} // namespace ce

// ObjectPtr::Set·NewObject 는 Object 정의가 필요하다
#include "ce/Object.h"

namespace ce {

template <class T>
void ObjectPtr<T>::Set(T* obj)
{
    if (!obj) {
        m_index = kNone;
        m_serial = 0;
        return;
    }
    const Object* o = obj;
    m_index = o->GcIndex();
    m_serial = GC::detail::Serial(m_index);
    GC::MarkAlive(o); // 쓰기 장벽 (Dijkstra 식: 새로 가리키는 대상을 회색으로)
}

template <class T, class... A>
T* GC::NewObject(A&&... args)
{
    T* obj = new T(std::forward<A>(args)...);
    GC::detail::AdoptNew(obj);
    return obj;
}

} // namespace ce
