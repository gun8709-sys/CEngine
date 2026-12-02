#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

namespace ce {

// 게임 입력 (UE 의 PlayerInput 을 아주 단순화). 앱이 SDL 이벤트를 넘겨 주고, 게임 컴포넌트가 읽는다.
// 에디터 PIE 에서는 Viewport 가 마우스를 잡았을 때만 Enabled 가 되어 에디터 조작과 섞이지 않는다.
// 개발용 가상 입력(ce/InputSim.h, MCP input_*)은 Enabled 와 상관없이 더해진다.
namespace Input {

void SetEnabled(bool enabled);
bool IsEnabled();

void ProcessEvent(const SDL_Event& e); // 키·마우스 버튼 눌림 순간·마우스 이동량·휠·터치·게임패드 수집
void EndFrame();                       // 프레임 끝: 눌림 순간·이동량 초기화 (+ InputSim 예약 처리)

// --- 키보드 ---
bool  KeyDown(SDL_Scancode key);    // 누르고 있는 중
bool  KeyPressed(SDL_Scancode key); // 이번 프레임에 눌림

// --- 마우스 --- button = SDL_BUTTON_LEFT(1)·MIDDLE(2)·RIGHT(3)·X1(4)·X2(5)
bool  MouseButtonDown(int button);
bool  MouseButtonPressed(int button);
float MouseDeltaX();                // 이번 프레임 상대 이동량 (px)
float MouseDeltaY();
float MouseWheel();                 // 이번 프레임 휠 (위 +)

// --- 게임패드 (처음 연결된 것 하나 + 가상 패드) ---
bool  PadConnected();
bool  PadButtonDown(SDL_GamepadButton b);
bool  PadButtonPressed(SDL_GamepadButton b);
float PadAxis(SDL_GamepadAxis a);   // 스틱 -1..1 (아래·오른쪽 +, 데드존 적용), 트리거 0..1

// --- 터치 --- 좌표는 창 기준 0..1
struct Touch
{
    SDL_FingerID id;
    float        x, y;
};
const std::vector<Touch>& Touches();

// 이동 축: 터치 가상 스틱(화면 왼쪽 절반 끌기) + 게임패드 왼쪽 스틱. 오른쪽 절반 끌기 = 시점, 오른쪽 탭 = 점프(Space)
float MoveX(); // -1..1 (오른쪽 +)
float MoveY(); // -1..1 (앞 +)
// 시점 축: 게임패드 오른쪽 스틱 (-1..1, 오른쪽·아래 +). 마우스 이동량과 달리 초당 속도로 쓴다
float LookX();
float LookY();
// 점프 같은 기본 "확인" 입력: Space 키 또는 패드 South(A/✕)
bool  JumpPressed();
bool  JumpDown();

} // namespace Input
} // namespace ce
