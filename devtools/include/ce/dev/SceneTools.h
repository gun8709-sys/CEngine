#pragma once
#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>

// 개발용 씬 조회 도우미 (에디터 MCP · 게임 MCP 가 같은 JSON 모양으로 오브젝트를 돌려준다)
namespace ce {
class GameObject;
class World;
} // namespace ce

namespace ce::dev {

std::string IdStr(uint64_t id); // 16자리 16진수
// 문자열 전체가 16진수면 ID 로 먼저 찾고, 없으면 이름으로. 못 찾으면 nullptr
GameObject* FindObjectByIdOrName(const World& world, const std::string& idOrName);
nlohmann::json ObjectSummary(const GameObject& o); // id·이름·활성·부모·컴포넌트 타입·자식 수
nlohmann::json ObjectFull(const GameObject& o);    // 트랜스폼·모든 컴포넌트 속성(리플렉션)·자식·부모

} // namespace ce::dev
