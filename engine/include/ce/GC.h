#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>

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
    void Add(const Object* obj);
    void AddAsset(const std::string& guid); // 캐시에 올라와 있는 애셋만 (로드하지 않는다)
    template <class P>
        requires(!std::is_pointer_v<P>)
    void Add(const P& ptr) { Add(static_cast<const Object*>(ptr.Get())); } // ObjectPtr<T>
};

namespace GC {

struct Config
{
    bool  enabled = true;
    float intervalSeconds = 60.0f; // 한 주기가 끝나고 다음 주기를 시작하기까지 (기본 1분)
    float budgetMs = 1.0f;         // 증분 GC 가 한 프레임에 쓰는 최대 시간 (히칭 방지)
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

// 지금 주기 마크 중이면 obj 를 살림 표시 (쓰기 장벽 / 애셋 접근 표시). 마크 중이 아니면 아무것도 안 한다
void MarkAlive(const Object* obj);

// ─── 내부: Object·ObjectPtr 이 쓴다 ─────────────────────────────────────
namespace detail {
uint32_t Register(Object* obj);
void     Unregister(Object* obj, uint32_t index);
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
