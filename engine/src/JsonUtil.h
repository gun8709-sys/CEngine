#pragma once
// 엔진 내부 전용: nlohmann::json 과 리플렉션 속성 읽기/쓰기 (공개 헤더에 json 을 노출하지 않기 위해 분리)
#include <nlohmann/json.hpp>
#include <string>

#include "ce/Object.h"

namespace ce::detail {

using nlohmann::json;

json Vec3ToJson(const Vec3& v);
json ColorToJson(const Color& c);
void JsonToFloats(const json& j, float* out, int n);

// 리플렉션 속성 전부 → JSON 객체 / JSON → 속성 (없는 키는 기본값 유지)
void WriteProperties(const Object& obj, json& out);
void ReadProperties(Object& obj, const json& in);

// 쓰기 전에 호출: 읽기 전용이면 등록된 훅(에디터의 소스 컨트롤 = p4 edit)으로 쓰기 가능하게
void EnsureWritable(const std::string& path);
void SetCheckoutHook(bool (*hook)(const std::string& path));

bool WriteTextFile(const std::string& path, const std::string& text);
bool ReadTextFile(const std::string& path, std::string& out);

} // namespace ce::detail
