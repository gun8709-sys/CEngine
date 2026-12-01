#pragma once
#include <string>
#include <vector>

namespace ce {

class World;
class GameObject;
class Object;

// 씬 직렬화 (.scene = UTF-8 JSON). 리플렉션에 등록된 속성을 그대로 읽고 쓴다.
// 델타 저장: 클래스 기본 오브젝트(CDO)와 같은 값은 쓰지 않는다 (읽을 때는 새 객체의 기본값 위에 있는 키만 덮는다).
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

// 델타 직렬화 검증: 월드를 델타로 쓰고 새 월드로 읽어 모든 오브젝트·컴포넌트·월드 설정의 전체 속성이 같은지,
// 다시 쓴 문자열이 같은지 확인한다. report 에 차이와 크기(전체 대비 델타 %)를 적는다 (MCP serialization_verify)
bool VerifyDeltaRoundTrip(const World& world, std::string& report);

// from 의 리플렉션 속성 중 from 클래스 기본값(CDO)과 다른 것만 이름이 같은 to 의 속성에 복사한다 (이름·종류가 맞는 것만).
// 핫 리로드가 쓴다: 바뀌지 않은 값은 새 클래스의 기본값을 따른다
void CopyProperties(const Object& from, Object& to);
// 핫 리로드: from 의 실행 상태(TypeInfo::Transient) 를 이름·종류가 같은 to 의 실행 상태로 그대로 복사 (델타 아님)
void CopyTransientProperties(const Object& from, Object& to);

} // namespace Serialization
} // namespace ce
