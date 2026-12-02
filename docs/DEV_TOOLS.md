# 개발 도구와 빌드 단계

개발 중에는 Claude·Codex 같은 MCP 클라이언트가 **에디터와 게임 exe 를 직접 조작**한다.
최종 출시용(Shipping)에서는 이 도구를 코드째 뺀다.

## 빌드 단계
| 단계 | CMake 구성 | 개발 도구 | 쓰임 |
|---|---|---|---|
| Debug | `Debug` | 포함 | 디버깅 (최적화 없음) |
| Development | `Release` | 포함 | 개발·QA 용 패키지, 성능 확인 |
| Shipping | `Shipping` | **제외** | 최종 출시 |

- 구성 목록은 `cmake/BuildLevels.cmake` 가 정한다. `Shipping` 은 Release 와 같은 최적화 플래그를 쓰고 `CE_SHIPPING=1` 을 정의한다.
- 게임(`ce_game`)은 `CE_WITH_DEV_TOOLS` 가 `Shipping` 에서 0, 나머지에서 1 이다.
  - Shipping 에서는 `ce_devtools` 를 링크하지 않는다. MCP 서버·소켓(ws2_32)·입력 재현 도구 문자열이 실행 파일에 들어가지 않는다.
  - 확인: Shipping exe 에서 `input_key`·`Mcp-Session-Id`·`WS2_32.dll` 문자열 0건 (Release 는 각 1건).
- Shipping 에서는 콘솔도 뺀다.
  - 명령·변수 등록과 실행(`Console::Register`·`RegisterVar`·`Execute`)이 아무것도 하지 않는다. `CE_SHIPPING` 없이 컴파일된 프로젝트 모듈이 있어도 등록되지 않는다.
  - `CE_CONSOLE_COMMAND`·`CE_CONSOLE_VAR` 매크로는 등록 코드를 만들지 않아 이름·도움말 문자열도 실행 파일에 남지 않는다. 엔진 기본 명령(`help`·`gc.*`·`log.*` 등)도 뺀다.
  - 시험용 크래시(`--crash-test`, `Crash::TriggerTestCrash`)도 뺀다 (항상 false).
  - 확인: Shipping exe 에서 `pak.verify`·`--crash-test`·`gc.collect`·`invalidparam`·"알 수 없는 명령" 문자열 0건 (Release 는 각 1건).
- 에디터(`ce_editor`·프로젝트 에디터·핫 리로드 모듈 DLL)는 Shipping 으로 쓰지 않는다. VS 솔루션의 Shipping 빌드에서 빠진다 (`cmake --build --config Shipping` 은 ALL_BUILD 라 빌드되지만, 시작할 때 경고하고 콘솔이 없다).
- Android(Gradle, 단일 구성)는 `build_android.ps1 -Level Shipping` 이 `-DCE_SHIPPING_BUILD=ON` 을 넘겨 `CE_SHIPPING` 을 정의한다. iOS 는 `prepare_ios.ps1 -Level Shipping` 이 만든 `build_ios.sh` 의 기본 구성이 `Shipping` 이다. 패키저가 단계를 넘긴다.
- 패키징 단계는 [PACKAGING.md](PACKAGING.md) 참고 (메뉴 **파일 > 프로젝트 패키징**, MCP `project_package {level}`).
- 프로젝트 솔루션(`Intermediate/ProjectFiles`)도 같은 세 구성을 쓴다. 옛 빌드 폴더는 패키징 전에 자동으로 다시 구성된다.

## 개발 도구 라이브러리 `ce_devtools` (`devtools/`)
에디터와 개발 빌드 게임이 함께 쓴다.

| 파일 | 내용 |
|---|---|
| `ce/dev/McpServer.h` | MCP 통신 (Streamable HTTP + JSON-RPC 2.0, 127.0.0.1 전용, Origin·Host 검사). 요청 실행은 메인 스레드 `Poll` |
| `ce/dev/InputTools.h` | `input_*` 도구 정의·구현 (ce::InputSim 위). 에디터 PIE 와 게임 exe 가 같은 인자를 받는다 |
| `ce/dev/SceneTools.h` | 오브젝트 찾기·요약·전체 속성 JSON |
| `ce/dev/Capture.h` | GPU 텍스처 → PNG, MCP 이미지 콘텐츠 |

## 게임 MCP (개발 빌드 게임 exe)
- 주소: `http://127.0.0.1:8766/mcp`. 사용 중이면 8767 … 8775 순서로 연다 (일반·PIP·트레이를 함께 띄운 경우).
  - 실행 인자 `--mcp-port N` 으로 고정하고, `--no-mcp` 로 끈다.
  - 에디터 MCP 는 8765 이다. 둘은 동시에 떠 있을 수 있다 (PIE 는 에디터, Standalone·패키지 게임은 게임 MCP).
- Claude Code 등록: 프로젝트 `.mcp.json` 의 `customengine-game` (또는 `claude mcp add --transport http customengine-game http://127.0.0.1:8766/mcp`).
- 창 포커스가 없어도 입력이 들어간다 (`InputSim` 은 `Input::Enabled` 와 상관없음).

| 도구 | 내용 |
|---|---|
| `input_key` · `input_mouse` · `input_touch` · `input_pad` · `input_sequence` · `input_state` · `input_release_all` | 에디터 PIE 와 같은 입력 재현 ([INPUT_SIM.md](INPUT_SIM.md)). `input_state.viewport` = 게임 창 픽셀 크기 |
| `game_state` | 빌드 단계·실행 모드(game·pip·tray)·씬·오브젝트 수·창 크기·포커스·패키지 여부·포트 |
| `game_capture` | 지금 화면을 PNG 이미지로 (오프스크린에 한 번 더 렌더) |
| `scene_list_objects` · `object_get` | 씬 오브젝트 목록 / 트랜스폼·월드 위치·모든 컴포넌트 속성 |
| `console_exec` | 게임 콘솔 명령 실행 |
| `log_get` | 최근 로그 (count·filter·level) |
| `game_quit` | 정상 종료 |

## 시험
- `tools/mcp/test_game_mcp.ps1` — 게임 exe 를 띄워 14항목: 키보드 점프·이동, 패드 스틱·버튼, 시간표, 입력 상태·해제, 캡처, 로그, 콘솔, 종료
  - `-Exe <패키지>\<게임>.exe` : Development 패키지
  - `-Exe <패키지>\<게임>.exe -ExpectNoMcp` : Shipping 패키지에서 MCP 포트가 열리지 않는지
- 에디터 쪽 회귀: `tools/mcp/test_input.ps1`, `test_undo.ps1`, `test_console.ps1`, `test_fps_platform.ps1`(1인칭 이동 발판)

## 한계
- 게임 MCP 는 Windows·Linux·macOS 데스크톱 게임에만 있다. Android·iOS 빌드에는 넣지 않는다.
- PIP·트레이 모드는 입력·로그·콘솔 도구만 쓸 수 있다 (`game_capture`·씬 조회는 일반 게임 모드).
