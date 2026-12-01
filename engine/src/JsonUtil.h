#pragma once
// 엔진 내부 전용: nlohmann::json 과 리플렉션 속성 읽기/쓰기 (공개 헤더에 json 을 노출하지 않기 위해 분리)
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "ce/Object.h"

namespace ce::detail {

using nlohmann::json;

json Vec3ToJson(const Vec3& v);
json ColorToJson(const Color& c);
void JsonToFloats(const json& j, float* out, int n);
// 구조체의 첫 멤버 포인터로 n 개를 쓰면 멤버 밖 접근(정의되지 않은 동작)이므로 멤버별로 대입한다
void JsonToVec(const json& j, Vec2& v);
void JsonToVec(const json& j, Vec3& v);
void JsonToVec(const json& j, Color& c);
void JsonToVec(const json& j, Quat& q);

// ─── 안전한 읽기 (손상·악의적 파일 대비) ─────────────────────────────────────
// nlohmann 의 j.value(key, def) 는 키가 있는데 타입이 다르거나(null 포함) j 가 객체가 아니면 예외를 던지고,
// const operator[] 로 없는 키·짧은 배열에 접근하면 정의되지 않은 동작이다. 파일에서 읽는 값은 아래 함수로만 꺼낸다.

// 객체 j 의 key 값을 T 로. 객체가 아니거나 키가 없거나 타입이 안 맞으면 def
template <class T> T JsonValue(const json& j, const char* key, T def)
{
    if (!j.is_object()) return def;
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    try {
        return it->template get<T>();
    } catch (const json::exception&) {
        return def;
    }
}
inline std::string JsonValue(const json& j, const char* key, const char* def) { return JsonValue<std::string>(j, key, std::string(def)); }

// 객체 j 의 key 값 (없으면 null 값 참조)
inline const json& JsonMember(const json& j, const char* key)
{
    static const json kNull;
    if (!j.is_object()) return kNull;
    const auto it = j.find(key);
    return it != j.end() ? *it : kNull;
}

// 객체 j 의 key 값이 배열이면 그 배열, 아니면 빈 배열 (범위 for 로 바로 돌 수 있다)
inline const json& JsonArray(const json& j, const char* key)
{
    static const json kEmpty = json::array();
    const json& v = JsonMember(j, key);
    return v.is_array() ? v : kEmpty;
}

// 리플렉션 속성 전부 → JSON 객체 / JSON → 속성 (없는 키는 기본값 유지)
void WriteProperties(const Object& obj, json& out);
void ReadProperties(Object& obj, const json& in);
// 델타 쓰기: 클래스 기본 오브젝트(TypeInfo::DefaultObject, CDO)와 값이 같은 속성은 쓰지 않는다.
// 읽는 쪽은 새로 만든 객체(= 기본값) 위에 있는 키만 덮으므로 ReadProperties 그대로 읽힌다.
// 씬 저장·PIE 복제·실행 취소 스냅샷·복사/붙여넣기(Serialization.cpp)에서만 쓴다. 애셋·프로젝트 설정·MCP 는 전체 쓰기
void WritePropertiesDelta(const Object& obj, json& out);
// 두 객체(같은 타입 계열)의 한 속성 값이 같은가
bool PropertyEquals(const PropertyInfo& p, const Object& a, const Object& b);

// 쓰기 전에 호출: 읽기 전용이면 등록된 훅(에디터의 소스 컨트롤 = p4 edit)으로 쓰기 가능하게
void EnsureWritable(const std::string& path);
void SetCheckoutHook(bool (*hook)(const std::string& path));

// 원자적 저장: 같은 폴더의 임시 파일(path + ".tmp")에 조각들을 다 쓴 뒤 원래 파일을 교체한다.
// 쓰기 도중 실패·종료돼도 기존 파일은 그대로 남는다
bool WriteFileAtomic(const std::string& path, const std::vector<std::pair<const void*, size_t>>& chunks);
bool WriteTextFile(const std::string& path, const std::string& text);
bool ReadTextFile(const std::string& path, std::string& out);

} // namespace ce::detail
