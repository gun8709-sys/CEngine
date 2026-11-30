#pragma once
#include "ce/Reflection.h"

namespace ce {

// 모든 리플렉션 객체의 뿌리 (UE 의 UObject 대응, GC 없이 소유권은 unique_ptr 로 명시)
class Object
{
public:
    virtual ~Object() = default;

    static TypeInfo& StaticType();
    virtual const TypeInfo& GetType() const { return StaticType(); }

    template <class T> bool IsA() const { return GetType().IsA(T::StaticType()); }
    template <class T> T* Cast() { return IsA<T>() ? static_cast<T*>(this) : nullptr; }
    template <class T> const T* Cast() const { return IsA<T>() ? static_cast<const T*>(this) : nullptr; }
};

} // namespace ce
