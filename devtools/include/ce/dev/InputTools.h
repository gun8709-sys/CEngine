#pragma once
#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <vector>

// 개발용 게임 입력 재현 (docs/INPUT_SIM.md, docs/DEV_TOOLS.md) — ce::InputSim 위의 MCP 도구 구현.
//   에디터 PIE 와 개발 빌드 게임 exe 가 같은 도구(input_key·input_mouse·input_touch·input_pad·input_sequence·
//   input_state·input_release_all)를 같은 인자로 제공한다. 메인 스레드에서 부른다. 잘못된 인자는 std::runtime_error
namespace ce::dev::InputTools {

using nlohmann::json;
using Runner = std::function<json(const json&)>;

json Key(const json& a);   // {key, action: tap|down|up, holdMs, atMs}
json Mouse(const json& a); // {action: move|down|up|click|wheel|pointer|pointer_off, button, dx, dy, x, y, wheel, holdMs, atMs}
json Touch(const json& a); // {id, action: down|move|up|tap|swipe|hold, x, y, toX, toY, durationMs, holdMs, atMs}  (x·y 는 0..1)
json Pad(const json& a);   // {action: connect|disconnect|button|axis|stick, button, mode, holdMs, axis, value, stick, x, y, atMs}
// {steps: [{atMs, tool, args}]}. extra = 게임 도구 밖의 tool 이름(에디터의 editor_input 등)을 실행기로 바꾼다
json Sequence(const json& a, const std::function<Runner(const std::string&)>& extra = {});
json State();      // ce::Input 이 지금 보는 값 + 가상 장치 상태 + 남은 예약
json ReleaseAll(); // 가상 입력 모두 뗌 + 예약 취소
json Pending();    // {pendingGame}

// 공용 MCP 도구 정의 (설명·입력 스키마). 실행은 Run
struct ToolDef
{
    const char* name;
    const char* description;
    const char* schema; // properties JSON
};
const std::vector<ToolDef>& Defs();
const ToolDef* FindDef(const std::string& name);
json Run(const std::string& name, const json& args); // Defs 의 도구 실행 (모르는 이름이면 std::runtime_error)

} // namespace ce::dev::InputTools
