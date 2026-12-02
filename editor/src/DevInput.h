#pragma once
#include <nlohmann/json.hpp>

struct SDL_Window;

// 개발용 입력 재현 도구 (docs/INPUT_SIM.md) — MCP input_* · editor_input 이 쓴다.
//   게임 입력 : ce::InputSim (가상 키보드·마우스·터치·게임패드) → PIE 게임이 ce::Input 으로 그대로 읽는다
//   에디터 UI : Dear ImGui 입력 큐에 마우스(데스크톱 픽셀)·키·글자를 넣는다 (실제 커서·키보드를 건드리지 않음)
// 모든 동작은 atMs·holdMs 로 시간을 줄 수 있고, 메인 스레드에서 프레임 단위로 실행된다. 잘못된 인자는 std::runtime_error
namespace ce::editor::DevInput {

using nlohmann::json;

// --- 게임 (PIE) — 구현은 ce_devtools dev::InputTools (개발 빌드 게임 exe 도 같은 도구) ---
json Key(const json& a);   // {key, action: tap|down|up, holdMs, atMs}
json Mouse(const json& a); // {action: move|down|up|click|wheel|pointer|pointer_off, button, dx, dy, x, y, wheel, holdMs, atMs}
json Touch(const json& a); // {id, action: down|move|up|tap|swipe, x, y, toX, toY, durationMs, atMs}  (x·y 는 0..1)
json Pad(const json& a);   // {action: connect|disconnect|button|axis|stick, button, mode, holdMs, axis, value, stick, x, y, atMs}
json Sequence(const json& a); // {steps: [{atMs, tool: input_key|input_mouse|input_touch|input_pad|editor_input, args}]}
void SetMainWindow(SDL_Window* w);  // editor_input 키 이벤트를 보낼 창
json State();              // ce::Input 이 지금 보는 값 + 가상 장치 상태 + 남은 예약
json ReleaseAll();

// --- 에디터 UI ---
json Editor(const json& a, SDL_Window* mainWindow); // {action: move|down|up|click|doubleclick|drag|wheel|key|text|release, x, y, toX, toY, button, key, mods, text, wheel, holdMs, atMs}

// 매 에디터 프레임: ImGui_ImplSDL3_NewFrame 뒤 ImGui::NewFrame 전에 (에디터 예약 실행 + 포인터 덮어쓰기)
void BeforeImGuiNewFrame();

} // namespace ce::editor::DevInput
