#pragma once
#include <cstdint>

#include "ce/Reflection.h"

namespace ce {

class GcCollector;

// 모든 리플렉션 객체의 뿌리 (UE 의 UObject 대응).
// 생성 시 GC 전역 목록에 등록된다(ce/GC.h). 기본 소유 방식은 External — 지금처럼 unique_ptr·멤버로 수명을 명시하고,
// GC::NewObject 로 만든 것만 도달 가능성 분석으로 지워진다. 애셋 캐시는 닿지 않는 애셋을 캐시에서 내린다
class Object
{
public:
    Object();
    // 복사·이동으로 만든 객체는 새 GC 항목을 받는다. 대입은 GC 정보(번호·루트·소유)를 바꾸지 않는다
    Object(const Object& other);
    Object& operator=(const Object&) { return *this; }
    virtual ~Object();

    static TypeInfo& StaticType();
    virtual const TypeInfo& GetType() const { return StaticType(); }

    template <class T> bool IsA() const { return GetType().IsA(T::StaticType()); }
    template <class T> T* Cast() { return IsA<T>() ? static_cast<T*>(this) : nullptr; }
    template <class T> const T* Cast() const { return IsA<T>() ? static_cast<const T*>(this) : nullptr; }

    // --- GC ---
    // 리플렉션 Asset 속성 밖에서 다른 오브젝트·애셋을 가리키면 재정의해 c.Add(ObjectPtr) / c.AddAsset(guid) 로 알린다
    // (UE AddReferencedObjects). GC 마크 단계에서 메인 스레드로 불린다
    virtual void AddReferencedObjects(GcCollector& /*c*/) const {}
    void     AddToRoot();       // 닿는 곳이 없어도 살린다 (UE AddToRoot)
    void     RemoveFromRoot();
    bool     IsRooted() const;
    // 다음 정리에서 지울 대상으로 표시 (참조가 남아 있어도). ObjectPtr 은 바로 nullptr 을 돌려준다.
    // External 소유 오브젝트는 표시만 되고 지우는 것은 소유자 몫이다
    void     MarkPendingKill();
    bool     IsPendingKill() const;
    uint32_t GcIndex() const { return m_gcIndex; }

private:
    uint32_t m_gcIndex = 0xFFFFFFFFu;
};

} // namespace ce
