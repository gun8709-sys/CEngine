#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "ce/AssetRef.h"
#include "ce/Math.h"

// ─────────────────────────────────────────────────────────────────────────────
// 리플렉션 (UE 의 UCLASS/UPROPERTY 대응, 코드 생성기 없이 매크로 + 등록 함수로 구현)
//
//   // 헤더
//   class Rotator : public Component
//   {
//       CE_CLASS(Rotator, Component)
//   public:
//       Vec3 degreesPerSecond{ 0, 90, 0 };
//   };
//
//   // .cpp — UE 의 generated.cpp 가 하던 일을 손으로 적는다
//   CE_IMPLEMENT_CLASS(Rotator, "회전")
//   {
//       type.Property(&Rotator::degreesPerSecond, "degreesPerSecond", "초당 회전(도)").Speed(1.0f);
//   }
//
// 등록된 속성은 Details(Inspector) 패널 자동 생성, 씬 직렬화(.scene JSON), PIE 월드 복제에 그대로 쓰인다.
// 정적 라이브러리에서 등록 객체가 링커에 의해 버려지지 않도록, 새 타입은 RegisterEngineTypes() 에도 추가한다.
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

class Object;

enum class PropertyType { Bool, Int, Float, Vec3, Color, String, Enum, Asset, Vec2 };

struct EnumEntry
{
    int         value;
    const char* name;        // 직렬화 키 (영문, 바꾸면 기존 씬 호환 깨짐)
    const char* displayName; // 에디터 표시
};

struct PropertyInfo
{
    const char*  name = "";        // 직렬화 키
    const char*  displayName = ""; // 에디터 표시 이름
    const char*  category = nullptr;
    const char*  tooltip = nullptr;
    PropertyType type = PropertyType::Float;
    float        min = 0.0f, max = 0.0f; // min < max 일 때만 범위 제한
    float        speed = 0.05f;          // 드래그 속도
    std::vector<EnumEntry> enumEntries;
    AssetType    assetType = AssetType::Unknown; // Asset 속성이 받는 애셋 종류
    bool         multiline = false;
    bool         hidden = false; // Details 에 표시하지 않음 (직렬화·MCP 는 그대로)
    int          intWidget = 0;  // Int 속성: 1 = 레이어 이름 고르기, 2 = 레이어 여러 개 고르기(비트)
    const char*  sliceSource = nullptr; // 문자열 속성: 같은 객체의 이 텍스처 속성의 슬라이스 이름 중에서 고른다 (Details 목록)
    std::function<void*(Object*)> access; // 객체 → 멤버 주소

    template <class T> T& Get(Object* o) const { return *static_cast<T*>(access(o)); }
    template <class T> const T& Get(const Object* o) const { return *static_cast<const T*>(access(const_cast<Object*>(o))); }

    // 체이닝 설정 (UPROPERTY 메타데이터 대응)
    PropertyInfo& Range(float lo, float hi) { min = lo; max = hi; return *this; }
    PropertyInfo& Speed(float s) { speed = s; return *this; }
    PropertyInfo& Category(const char* c) { category = c; return *this; }
    PropertyInfo& Tooltip(const char* t) { tooltip = t; return *this; }
    PropertyInfo& Accepts(AssetType t) { assetType = t; return *this; }
    PropertyInfo& Hidden() { hidden = true; return *this; }
    PropertyInfo& SliceOf(const char* textureProperty) { sliceSource = textureProperty; return *this; }
    PropertyInfo& Layer() { intWidget = 1; return *this; }
    PropertyInfo& LayerMask() { intWidget = 2; return *this; }
    PropertyInfo& Multiline() { multiline = true; return *this; } // 문자열을 여러 줄 입력칸으로
};

template <class T> struct PropertyTypeOf;
template <> struct PropertyTypeOf<bool>        { static constexpr PropertyType value = PropertyType::Bool; };
template <> struct PropertyTypeOf<int>         { static constexpr PropertyType value = PropertyType::Int; };
template <> struct PropertyTypeOf<float>       { static constexpr PropertyType value = PropertyType::Float; };
template <> struct PropertyTypeOf<Vec3>        { static constexpr PropertyType value = PropertyType::Vec3; };
template <> struct PropertyTypeOf<Vec2>        { static constexpr PropertyType value = PropertyType::Vec2; };
template <> struct PropertyTypeOf<Color>       { static constexpr PropertyType value = PropertyType::Color; };
template <> struct PropertyTypeOf<std::string> { static constexpr PropertyType value = PropertyType::String; };
template <> struct PropertyTypeOf<AssetRef>    { static constexpr PropertyType value = PropertyType::Asset; };

struct TypeInfo;

// 필수 컴포넌트 (Unity RequireComponent 대응): 이 컴포넌트를 붙이거나 플레이를 시작할 때 type(또는 그 파생)이
// 같은 오브젝트에 없으면 defaultType(없으면 type)을 자동으로 붙이고 init 으로 초기값을 맞춘다
struct ComponentRequirement
{
    const TypeInfo* type = nullptr;
    const TypeInfo* defaultType = nullptr;
    void (*init)(Object* added) = nullptr;
};

struct TypeInfo
{
    const char*            name = "";        // C++ 클래스 이름 = 직렬화 타입 키
    const char*            displayName = ""; // 에디터 표시 ("컴포넌트 추가" 메뉴 등)
    const TypeInfo*        super = nullptr;
    std::function<Object*()> factory;        // 추상 타입이면 비어 있음
    std::vector<PropertyInfo> properties;    // 이 클래스가 선언한 것만 (부모 것은 super 로)
    bool                   hiddenInEditor = false; // "컴포넌트 추가" 목록에서 숨김
    std::vector<ComponentRequirement> requirements; // 이 클래스가 선언한 것만 (부모 것은 super 로)
    void (*onAdded)(Object* added) = nullptr; // 에디터·MCP·AddComponentWithRequirements 로 붙인 직후 (씬 읽기는 제외) — Unity Reset 대응

    // 클래스 기본 오브젝트 (UE CDO 대응): factory 로 한 번 만들어(처음 부를 때) 프로그램 끝까지 둔다.
    // 델타 직렬화가 "기본값과 같은 속성은 쓰지 않는다" 를 판단하는 기준. 추상 타입이면 nullptr. 메인 스레드에서 부른다
    const Object* DefaultObject() const;
    // CDO 가 이미 만들어졌는지 (만들지 않고 확인, 핫 리로드 vtable 점검용)
    bool          HasDefaultObject() const;

    TypeInfo& OnAdded(void (*fn)(Object*))
    {
        onAdded = fn;
        return *this;
    }

    TypeInfo& Require(const TypeInfo& base, const TypeInfo* defaultType = nullptr, void (*init)(Object*) = nullptr)
    {
        requirements.push_back({ &base, defaultType, init });
        return *this;
    }

    bool IsA(const TypeInfo& other) const
    {
        for (const TypeInfo* t = this; t; t = t->super)
            if (t == &other) return true;
        return false;
    }
    // 부모 클래스 속성부터 순서대로
    void ForEachProperty(const std::function<void(const PropertyInfo&)>& fn) const
    {
        if (super) super->ForEachProperty(fn);
        for (const PropertyInfo& p : properties) fn(p);
    }
    const PropertyInfo* FindProperty(const std::string& n) const
    {
        for (const TypeInfo* t = this; t; t = t->super)
            for (const PropertyInfo& p : t->properties)
                if (n == p.name) return &p;
        return nullptr;
    }

    template <class C, class T>
    PropertyInfo& Property(T C::*member, const char* name, const char* displayName)
    {
        PropertyInfo p;
        p.name = name;
        p.displayName = displayName;
        if constexpr (std::is_enum_v<T>) {
            static_assert(sizeof(T) == sizeof(int), "enum 속성은 int 크기여야 합니다");
            p.type = PropertyType::Enum;
        } else {
            p.type = PropertyTypeOf<T>::value;
        }
        p.access = [member](Object* o) -> void* { return &(static_cast<C*>(o)->*member); };
        properties.push_back(std::move(p));
        return properties.back();
    }

    template <class C, class T>
    PropertyInfo& EnumProperty(T C::*member, const char* name, const char* displayName, std::initializer_list<EnumEntry> entries)
    {
        PropertyInfo& p = Property(member, name, displayName);
        p.enumEntries = entries;
        return p;
    }

    // 실행 상태 (UE UPROPERTY(Transient) 대응): 저장·Details·MCP 에 나오지 않고, 핫 리로드로 객체를 다시 만들 때만
    // 이름·종류가 같은 새 객체 멤버로 이어받는다 (재시작 BeginPlay 뒤에 덮어씀). 핸들·포인터처럼 BeginPlay 가 새로 만드는 값은 넣지 않는다
    std::vector<PropertyInfo> transientProperties; // 이 클래스가 선언한 것만
    template <class C, class T>
    PropertyInfo& Transient(T C::*member, const char* name)
    {
        PropertyInfo p = Property(member, name, name);
        properties.pop_back();
        transientProperties.push_back(std::move(p));
        return transientProperties.back();
    }
    void ForEachTransientProperty(const std::function<void(const PropertyInfo&)>& fn) const
    {
        if (super) super->ForEachTransientProperty(fn);
        for (const PropertyInfo& p : transientProperties) fn(p);
    }
};

// 전역 타입 목록 (이름 → TypeInfo)
class TypeRegistry
{
public:
    static void Register(TypeInfo& type);
    static const TypeInfo* Find(const std::string& name);
    static const std::vector<TypeInfo*>& All();

    // ─── 핫 리로드 (프로젝트 C++ 모듈 DLL, docs/HOT_RELOAD.md) ───
    // BeginModuleLoad~EndModuleLoad 사이(모듈 DLL 의 LoadLibrary 정적 초기화)에 등록되는 타입은 같은 이름의 기존 타입을 대체한다.
    // 이전 TypeInfo 는 지우지 않는다 (이전 DLL 을 내리지 않으므로 그 타입의 기존 객체·CDO 가 계속 유효). 메인 스레드에서 부른다
    struct ModuleLoadResult
    {
        std::vector<TypeInfo*> registered;                          // 이번에 등록된 타입 (새 이름 + 대체)
        std::vector<std::pair<const TypeInfo*, TypeInfo*>> replaced; // 이전 → 새 (같은 이름)
    };
    static void BeginModuleLoad();
    // commit = false 면 이 범위의 등록·대체를 되돌린다 (DLL 로드 실패)
    // rollbackFilter: 되돌릴 타입인지 (비우면 전부). 실패한 DLL 의 TypeInfo 는 역참조하지 않는다
    static ModuleLoadResult EndModuleLoad(bool commit = true, const std::function<bool(const TypeInfo*)>& rollbackFilter = {});
    // 목록에서 뺀다 (모듈에서 클래스를 지운 경우). 타입 정보 자체는 그대로 살아 있다
    static bool Unregister(const TypeInfo& type);
};

namespace detail {
template <class C>
TypeInfo MakeTypeInfo(const char* name, const char* displayName, const TypeInfo* super, void (*fill)(TypeInfo&))
{
    TypeInfo t;
    t.name = name;
    t.displayName = displayName;
    t.super = super;
    if constexpr (!std::is_abstract_v<C> && std::is_default_constructible_v<C>)
        t.factory = []() -> Object* { return new C(); };
    fill(t);
    return t;
}
} // namespace detail

// 엔진 기본 타입(오브젝트·컴포넌트) 등록. 앱 시작 시 한 번 호출 (여러 번 불러도 안전)
void RegisterEngineTypes();

} // namespace ce

// 클래스 선언 안에 넣는다 (UE 의 GENERATED_BODY 대응)
#define CE_CLASS(ThisClass, SuperClass)                                                  \
public:                                                                                  \
    using Super = SuperClass;                                                            \
    static ::ce::TypeInfo& StaticType();                                                 \
    static void FillTypeInfo(::ce::TypeInfo& type); /* CE_IMPLEMENT_CLASS 블록 */         \
    const ::ce::TypeInfo& GetType() const override { return ThisClass::StaticType(); }   \
                                                                                         \
private:

// 프로젝트 C++ 모듈(CE_PROJECT_MODULE, cmake/CEProject.cmake)은 RegisterEngineTypes 같은 등록 목록이 없으므로 정적 초기화 때 등록한다
#ifdef CE_PROJECT_MODULE
#define CE_PROJECT_AUTOREGISTER(ThisClass) static const bool ThisClass##_ceAutoRegistered = (ThisClass::StaticType(), true);
#else
#define CE_PROJECT_AUTOREGISTER(ThisClass)
#endif

// .cpp 에서 타입 정보와 속성 목록을 정의한다. 뒤따르는 { } 블록 안에서 `type` 으로 속성을 추가
#define CE_IMPLEMENT_CLASS(ThisClass, DisplayName)                                                              \
    ::ce::TypeInfo& ThisClass::StaticType()                                                                    \
    {                                                                                                          \
        static ::ce::TypeInfo s_type = ::ce::detail::MakeTypeInfo<ThisClass>(#ThisClass, DisplayName,         \
                                                                            &ThisClass::Super::StaticType(),   \
                                                                            &ThisClass::FillTypeInfo);         \
        static const bool s_registered = (::ce::TypeRegistry::Register(s_type), true);                         \
        (void)s_registered;                                                                                    \
        return s_type;                                                                                         \
    }                                                                                                          \
    CE_PROJECT_AUTOREGISTER(ThisClass)                                                                         \
    void ThisClass::FillTypeInfo([[maybe_unused]] ::ce::TypeInfo& type)
