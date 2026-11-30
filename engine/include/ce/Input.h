#pragma once
#include <SDL3/SDL.h>

namespace ce {

// 게임 입력 (UE 의 PlayerInput 을 아주 단순화). 앱이 SDL 이벤트를 넘겨 주고, 게임 컴포넌트가 읽는다.
// 에디터 PIE 에서는 Viewport 가 마우스를 잡았을 때만 Enabled 가 되어 에디터 조작과 섞이지 않는다.
namespace Input {

void SetEnabled(bool enabled);
bool IsEnabled();

void ProcessEvent(const SDL_Event& e); // 키 눌림 순간·마우스 이동량 수집
void EndFrame();                       // 프레임 끝: 눌림 순간·이동량 초기화

bool  KeyDown(SDL_Scancode key);    // 누르고 있는 중
bool  KeyPressed(SDL_Scancode key); // 이번 프레임에 눌림
float MouseDeltaX();                // 이번 프레임 상대 이동량 (px)
float MouseDeltaY();

// 모바일 터치: 화면 왼쪽 절반 끌기 = 가상 스틱 이동, 오른쪽 절반 끌기 = 시점, 오른쪽 탭 = 점프(Space)
float MoveX(); // -1..1 (오른쪽 +)
float MoveY(); // -1..1 (앞 +)

} // namespace Input
} // namespace ce
