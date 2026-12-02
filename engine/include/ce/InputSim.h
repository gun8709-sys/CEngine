#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// 개발용 가상 입력 장치 (docs/INPUT_SIM.md). MCP input_* 도구·자동 시험이 키보드·마우스·터치·게임패드 입력을 재현한다.
// 실제 장치 입력과 OR/합으로 섞여 ce::Input 이 그대로 읽는다 (게임 코드는 차이를 모른다). Input::Enabled 와 상관없이 동작한다.
// 메인 스레드에서만 부른다
namespace ce::InputSim {

// --- 키보드 ---
void Key(SDL_Scancode key, bool down);

// --- 마우스 (게임) ---
void MouseButton(int button, bool down); // SDL_BUTTON_LEFT ...
void MouseMove(float dx, float dy);      // 상대 이동량 (시점 회전)
void MouseWheel(float dy);
// 게임 UI 포인터 위치 덮어쓰기 (렌더 타깃 픽셀). active=false 면 실제 커서로
void SetPointer(bool active, float x = 0, float y = 0);
bool GetPointer(float& x, float& y, bool& leftDown); // 덮어쓰는 중이면 true

// --- 터치 (창 기준 0..1) --- phase: SDL_EVENT_FINGER_DOWN / MOTION / UP
void Touch(SDL_FingerID id, SDL_EventType phase, float x, float y);

// --- 게임패드 (가상 패드) ---
void PadConnect(bool connected);
void PadButton(SDL_GamepadButton b, bool down); // 연결 안 됐으면 자동 연결
void PadAxis(SDL_GamepadAxis a, float value);   // 스틱 -1..1, 트리거 0..1

// 모든 가상 키·버튼·축을 뗀다 (터치는 손가락을 뗌, 가상 패드 연결·포인터 덮어쓰기는 해제)
void ReleaseAll();

// --- 시간 예약 --- atMs 뒤(그리고 minFrames 프레임 뒤)에 fn 실행. 프레임 = Input::EndFrame 횟수 (게임 Tick 이 한 번 읽은 뒤)
void Schedule(uint32_t atMs, std::function<void()> fn, int minFrames = 0);
size_t PendingCount();
void CancelAll();

// 이름 → 코드 ("W", "Space", "Left Shift" — SDL 이름, 대소문자 무시). 모르면 SDL_SCANCODE_UNKNOWN / -1 / INVALID
SDL_Scancode      ScancodeFromName(const std::string& name);
int               MouseButtonFromName(const std::string& name); // left·right·middle·x1·x2
SDL_GamepadButton PadButtonFromName(const std::string& name);   // south·east·west·north·back·guide·start·leftstick·rightstick·leftshoulder·rightshoulder·dpup·dpdown·dpleft·dpright (a·b·x·y 도)
SDL_GamepadAxis   PadAxisFromName(const std::string& name);     // leftx·lefty·rightx·righty·lefttrigger·righttrigger

// --- 상태 (MCP input_state) ---
struct State
{
    std::vector<SDL_Scancode> keys;       // 가상으로 누른 키
    uint32_t mouseButtons = 0;            // 가상 마우스 버튼 비트 (1 << (button-1))
    bool     pointerActive = false;
    float    pointerX = 0, pointerY = 0;
    bool     padConnected = false;
    uint32_t padButtons = 0;              // 1 << SDL_GamepadButton
    float    padAxes[SDL_GAMEPAD_AXIS_COUNT] = {};
    std::vector<SDL_FingerID> touches;
    uint64_t frame = 0;                   // Input::EndFrame 횟수
};
State GetState();

// 내부 (Input.cpp): EndFrame 이 부른다
namespace detail {
void Update();
}

} // namespace ce::InputSim
