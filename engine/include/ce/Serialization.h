#pragma once
#include <string>
#include <vector>

namespace ce {

class World;
class GameObject;

// 씬 직렬화 (.scene = UTF-8 JSON). 리플렉션에 등록된 속성을 그대로 읽고 쓴다.
// PIE 월드 복제, 실행 취소 스냅샷, 복제(Ctrl+D)·복사/붙여넣기도 같은 경로를 쓴다.
namespace Serialization {

std::string WorldToString(const World& world, bool pretty = true);
// world 를 비우고 문자열 내용으로 채운다
bool WorldFromString(World& world, const std::string& text, std::string* error = nullptr);

bool SaveWorld(const World& world, const std::string& path);
bool LoadWorld(World& world, const std::string& path, std::string* error = nullptr);

// 오브젝트(하위 포함) 묶음 ↔ 문자열. newIds = true 면 붙여 넣을 때 새 ID 를 발급(복제)
std::string ObjectsToString(const std::vector<const GameObject*>& objects);
std::vector<GameObject*> ObjectsFromString(World& world, const std::string& text, GameObject* parent, bool newIds);

} // namespace Serialization
} // namespace ce
