#pragma once
#include <type_traits>

// 비트 플래그 enum class 연산자 (UE ENUM_CLASS_FLAGS 대응).
//   enum class Foo : uint8_t { None = 0, A = 1 << 0, B = 1 << 1 };
//   CE_ENUM_FLAGS(Foo)
//   if (HasFlag(flags, Foo::A)) ...   SetFlag(flags, Foo::B, true);
#define CE_ENUM_FLAGS(E)                                                                                                    \
    constexpr E operator|(E a, E b) { return static_cast<E>(static_cast<std::underlying_type_t<E>>(a) | static_cast<std::underlying_type_t<E>>(b)); } \
    constexpr E operator&(E a, E b) { return static_cast<E>(static_cast<std::underlying_type_t<E>>(a) & static_cast<std::underlying_type_t<E>>(b)); } \
    constexpr E operator^(E a, E b) { return static_cast<E>(static_cast<std::underlying_type_t<E>>(a) ^ static_cast<std::underlying_type_t<E>>(b)); } \
    constexpr E operator~(E a) { return static_cast<E>(~static_cast<std::underlying_type_t<E>>(a)); }                    \
    constexpr E& operator|=(E& a, E b) { return a = a | b; }                                                              \
    constexpr E& operator&=(E& a, E b) { return a = a & b; }                                                              \
    constexpr E& operator^=(E& a, E b) { return a = a ^ b; }

namespace ce {

// flags 에 f 의 비트가 모두 있는지 (f 가 여러 비트면 전부)
template <class E> constexpr bool HasFlag(E flags, E f)
{
    using U = std::underlying_type_t<E>;
    return (static_cast<U>(flags) & static_cast<U>(f)) == static_cast<U>(f);
}
// f 의 비트 중 하나라도 있는지
template <class E> constexpr bool HasAnyFlag(E flags, E f)
{
    using U = std::underlying_type_t<E>;
    return (static_cast<U>(flags) & static_cast<U>(f)) != 0;
}
template <class E> constexpr void SetFlag(E& flags, E f, bool on)
{
    using U = std::underlying_type_t<E>;
    flags = on ? static_cast<E>(static_cast<U>(flags) | static_cast<U>(f)) : static_cast<E>(static_cast<U>(flags) & ~static_cast<U>(f));
}

} // namespace ce
