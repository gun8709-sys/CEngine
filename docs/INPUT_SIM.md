# 개발용 입력 재현 (InputSim · MCP input_*)

키보드·마우스·게임패드·터치 입력과 에디터 UI 조작을 MCP로 재현하는 개발 도구다. 실제 키보드·마우스·커서는 건드리지 않는다.
자동 시험과 AI 에이전트가 게임과 에디터를 사람처럼 조작할 때 쓴다.

## 구조

| 층 | 위치 | 하는 일 |
|---|---|---|
| `ce::Input` | `engine/include/ce/Input.h` | 게임이 읽는 입력. 실제 장치(SDL 이벤트)와 가상 장치를 합쳐서 돌려준다 |
| `ce::InputSim` | `engine/include/ce/InputSim.h` | 가상 키보드·마우스·터치·게임패드와 시간 예약(`Schedule`) |
| `DevInput` | `editor/src/DevInput.*` | MCP 인자(JSON) → InputSim 동작, 에디터 UI(ImGui) 입력 주입 |
| MCP 도구 | `editor/src/McpServer.cpp` | `input_*`, `editor_input` |

- 가상 입력은 `Input::IsEnabled()`(PIE 마우스 잡기)와 상관없이 게임에 들어간다. 실제 장치 입력과는 OR(버튼)·합(이동량)으로 섞인다.
- 게임 코드는 가상 입력과 실제 입력을 구분하지 않는다. `Input::KeyDown`·`MouseButtonDown`·`PadAxis`·`MoveX`·`JumpPressed` 등을 그대로 읽는다.
- 예약은 시간(`atMs`)과 프레임 둘 다로 센다. 탭은 누른 뒤 최소 1 게임 프레임이 지나야 떼므로, `KeyPressed` 같은 눌림 순간을 놓치지 않는다.
- 프레임은 `Input::EndFrame` 횟수다. 에디터는 PIE가 아니어도 매 프레임 이 함수를 부른다.

### 새로 생긴 게임 입력 API (`ce/Input.h`)
- 마우스: `MouseButtonDown/Pressed(button)`, `MouseWheel()`
- 게임패드: `PadConnected()`, `PadButtonDown/Pressed(SDL_GamepadButton)`, `PadAxis(SDL_GamepadAxis)`
  - 첫 번째로 연결된 실제 패드와 가상 패드를 함께 읽는다. 스틱에는 데드존 0.2를 적용한다.
- 터치: `Touches()` (손가락 id, x, y — 창 기준 0..1)
- 이동 축 `MoveX/MoveY`: 터치 가상 스틱 + 패드 왼쪽 스틱
- 시점 축 `LookX/LookY`: 패드 오른쪽 스틱 (초당 속도로 씀)
- 점프 `JumpPressed/JumpDown`: Space 키 또는 패드 South(A/✕)
- `FirstPersonController`와 `PlatformerController2D`가 패드 스틱·버튼을 읽는다.

## MCP 도구

| 도구 | 주요 인자 | 예 |
|---|---|---|
| `input_key` | `key`(SDL 키 이름·`sc:번호`), `action` tap/down/up, `holdMs`, `atMs` | `{"key":"W","holdMs":600}` |
| `input_mouse` | `action` move(dx·dy)/down/up/click/wheel/pointer/pointer_off, `button`, `x`·`y`(게임 렌더 픽셀) | `{"action":"move","dx":200}` |
| `input_touch` | `action` tap/down/move/up/swipe/hold, `id`, `x`·`y`·`toX`·`toY`(0..1), `durationMs`, `holdMs` | `{"action":"swipe","x":0.6,"y":0.5,"toX":0.8,"toY":0.5}` |
| `input_pad` | `action` button(`button`, `mode`)/stick(`stick`, `x`·`y`, `holdMs`)/axis(`axis`, `value`)/connect/disconnect | `{"action":"stick","stick":"left","y":-1,"holdMs":500}` |
| `input_sequence` | `steps:[{atMs, tool, args}]` | 여러 입력을 시간표로 |
| `input_state` | — | 지금 보이는 키·버튼·축·터치, `moveX/Y`, 가상 장치 상태, 남은 예약, 게임 렌더 크기 |
| `input_release_all` | — | 가상 입력을 모두 떼고 예약을 취소 |
| `editor_input` | `action` click/doubleclick/move/down/up/drag/wheel/key/text/release, `x`·`y`(데스크톱 픽셀) | `{"action":"key","key":"Z","mods":"ctrl"}` |

- 게임 UI 포인터는 `input_mouse` pointer로 옮기고, 클릭은 click으로 한다. 이 경우 UISystem이 실제 커서 대신 가상 포인터를 쓴다.
- 패드 버튼 이름: `south` `east` `west` `north`, `a` `b` `x` `y`, `cross` `circle` `square` `triangle`, `lb` `rb` `l3` `r3`, 그리고 SDL 이름(`start` `back` `dpup` `leftshoulder` 등).
- 키 별칭: `shift` `ctrl` `alt` `enter` `esc` `up` `down` `left` `right` `del` `backquote`.

### 에디터 UI 입력 (`editor_input`)
- **좌표:** 데스크톱 픽셀이다. `editor_ui_rect`가 돌려주는 `center`를 그대로 쓰면 된다.
- **마우스:** Dear ImGui 입력 큐에 넣는다.
  - 가상 포인터는 ImGui 백엔드가 넣은 실제 커서 위치보다 뒤에 넣으므로 그 프레임에서는 가상 포인터가 이긴다.
  - 마지막 동작 1초 뒤, 버튼을 모두 뗐으면 실제 커서로 돌려준다.
- **클릭:** 이동 → 다음 프레임 누름 → 2 프레임 뒤 뗌. ImGui가 위치·누름·뗌을 각각 다른 프레임에서 보게 한다.
- **키:** SDL 키 이벤트로 넣으므로(`SDL_PushEvent`) 에디터 단축키(Ctrl+Z 등)도 동작한다.
- **글자:** `AddInputCharactersUTF8`로 넣으므로 한글도 입력된다. IME 조합 과정은 거치지 않는다.

## 시험 · 시연
- `tools/mcp/test_input.ps1`: BotShowcase 에디터에서 18항목
  - 게임: 키보드 이동·점프, 마우스 시점·버튼, 패드 스틱·버튼, 터치 스틱·시점, 시간표
  - 에디터: 콘솔 칸 클릭 → 한글 입력 → Enter, Ctrl+Z
- `tools/mcp/record_input_demo.ps1`: 시연 녹화. 자막은 `tools/2d/caption_video.ps1`로 입힌다.

## 한계
- 개발 빌드(Debug·Development) 게임 exe 도 같은 `input_*` 도구를 게임 MCP(127.0.0.1:8766)로 연다 — [DEV_TOOLS.md](DEV_TOOLS.md). 출시용(Shipping) 빌드에는 없다.
- 가상 키는 `SDL_GetKeyboardState`를 바꾸지 않는다. 게임 코드는 반드시 `ce::Input`으로 읽어야 한다.
- `editor_input` 키 이벤트는 실제 키보드 상태를 바꾸지 않는다. 키를 누르고 있는지를 SDL에 직접 묻는 코드에는 보이지 않는다.
- 실제 게임패드는 첫 번째 것 하나만 읽는다.
