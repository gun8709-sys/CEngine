# 개발용 콘솔 명령

에디터 **Output Log 패널 맨 아래 입력 줄**에서 명령을 친다 (UE 콘솔 대응). `` ` `` 키로 바로 열린다 (PIE 중 마우스를 잡고 있어도 놓고 연다).

## 입력 가이드

입력하는 동안 입력 줄 위에 가이드가 뜬다.

- **명령 이름 입력 중**: 이름 일부가 맞는 명령·변수 목록 (앞부분 일치가 먼저). 각 줄에 사용법과 설명이 보이고, 변수는 현재 값도 보인다.
- **인자 입력 중**: 사용법 줄에서 지금 입력하는 인자가 노란색으로 표시된다. 그 아래에 인자 설명(형식·선택 여부·변수 현재 값)과
  값 후보가 나온다. 값 후보는 enum 값, on/off, 씬 오브젝트, 씬 파일, 컴포넌트 타입, 그 오브젝트의 컴포넌트, 그 컴포넌트의 속성과 현재 값, MCP 도구 등이다.
- **틀린 입력**은 바로 빨간 글로 알려 준다: 알 수 없는 명령, 잘못된 값(정수가 아님·enum 밖), 인자 초과.

| 키 | 동작 |
|---|---|
| `Tab` | 고른 후보(없으면 첫 후보)로 현재 단어 완성 + 공백 |
| `↑` `↓` | 후보 고르기 (입력이 비었거나 기록을 보는 중이면 이전 명령 기록) |
| `Enter` | 후보를 골랐으면 완성만, 아니면 실행 |
| `Esc` | 후보 고르기 취소 |

- `;` 로 여러 명령을 한 줄에: `obj.spawn cube Box; obj.set Box position 0 2 0`
- 공백이 들어간 값은 `"..."` 로 감싼다. 마지막 인자가 `...` 이면 나머지 전부를 받는다.
- 결과는 Output Log 의 `Console` 카테고리에 남는다 (`> 입력` 줄 + 출력, 오류는 빨간색).

## 명령 추가

에디터·**프로젝트 C++ 모듈**의 `.cpp` 에 몇 줄만 적으면 된다. 사용법 문자열 하나로 인자 검사·자동 완성·가이드가 함께 만들어진다.

> 엔진(`ce_engine`, 정적 라이브러리) 안에서는 매크로만 있는 `.cpp` 를 링커가 버린다 (다른 곳에서 참조하지 않으면 등록 코드가 빠진다).
> 엔진 명령은 `engine/src/Console.cpp` 의 기본 명령처럼 `Console::Register` 로 등록하거나, 이미 링크되는 파일에 둔다.

```cpp
#include "ce/Console.h"

CE_CONSOLE_COMMAND("spawn.wave", "<count:int> [kind:enum(slime|bat|boss)] [tag:string...]", "적 웨이브 생성")
{
    const int n = args.Int("count");
    const std::string kind = args.Str("kind", "slime");
    out.Print("%s %d마리 생성", kind.c_str(), n);   // out.Error(...) 는 실패로 표시
}

CE_CONSOLE_VAR(float, g_enemySpeed, "enemy.speed", 1.0f, "적 이동 속도 배율");  // "enemy.speed" → 현재 값, "enemy.speed 2" → 변경
```

| 사용법 표기 | 뜻 |
|---|---|
| `<이름:형식>` / `[이름:형식]` | 필수 / 선택 인자 |
| `...` (예: `[text:string...]`) | 마지막 인자가 공백을 포함한 나머지 전부 |
| `int` `float` `bool` `string` | 기본 형식 (bool 은 on/off · 1/0 · true/false · 켬/끔) |
| `enum(a\|b\|c)` | 정해진 값 중 하나 (대소문자 무시, 후보로 표시) |
| 그 밖의 이름 | 후보 형식: `command` · `logcat` (엔진), `object` · `scene` · `component` · `objcomponent` · `compprop` · `mcptool` · `mcpargs` · `bone`(앞 인자 오브젝트의 뼈 이름) (에디터) |

- 함수로 등록: `Console::Register(이름, 사용법, 설명, [](const Args&, Output&){...})`, `Console::RegisterVar(이름, &변수, 설명, onChange)`
- 새 후보 형식: `Console::RegisterCandidates("item", [](const std::string& prefix, const std::vector<std::string>& previous) { return {{"값", "설명"}}; }, "아이템 ID")`
  — `previous` 는 같은 명령의 앞 인자들이다 (예: 오브젝트를 고른 뒤 그 오브젝트의 컴포넌트를 후보로 줄 때).
- 같은 이름으로 다시 등록하면 새 것으로 바뀐다. 그래서 핫 리로드한 모듈이 다시 등록해도 안전하다 (docs/HOT_RELOAD.md).
- 새 C++ 프로젝트 템플릿(`<이름>Spinner.cpp`)에 변수·명령 예시가 들어 있다.
- 등록은 메인 스레드에서 한다 (정적 초기화 포함). 콘솔 코드는 `engine/src/Console.cpp`, 에디터 명령은 `editor/src/EditorConsole.cpp` 에 있다.

## 기본 명령

| 명령 | 설명 |
|---|---|
| `help [filter]` | 목록 (이름·설명 일부로 거르기). `help <명령>` 은 그 명령의 사용법·enum 값·현재 값 |
| `history` · `echo <글>` | 기록 · 출력 |
| `log.level <category\|*> <verbose\|debug\|info\|warn\|error>` | 로그 카테고리 출력 수준 |
| `gc.collect [full]` · `gc.stats` · `gc.config [interval] [budget] [cacheBudgetMB]` · `gc.list [filter]` | GC (gc.list = 타입별 개수·크기, 게임에서도) |
| `gc.why <id> [component]` · `gc.leaks [run]` | GC 참조 경로 · PIE 누수 검사 (에디터) |
| `play [pie\|standalone\|pip\|tray]` · `stop` · `pause [bool]` · `step` | 플레이 |
| `scene.open <씬>` · `scene.save` · `scene.new` | 씬 (`scene.open` 후보 = Content/ 의 .scene) |
| `obj.list [filter]` · `obj.select <obj\|none>` · `obj.focus` · `obj.get` · `obj.delete` | 오브젝트 |
| `obj.spawn <kind> [name]` · `obj.set <obj> <name\|active\|position\|rotation\|scale> <값>` | 생성·트랜스폼 (`position 1 2 3`) |
| `comp.add <obj> <type>` · `comp.remove <obj> <comp>` · `comp.set <obj> <comp> <prop> <값>` | 컴포넌트 (속성 후보에 현재 값) |
| `types [filter]` | 컴포넌트 추가 메뉴의 타입 |
| `collider2d.fit <obj> [tolerance] [maxPoints]` · `collider2d.set <obj> <점...>` · `collider2d.info <obj>` | 2D 다각형 충돌체: 스프라이트 외곽에 맞추기 · 점 바꾸기(플레이 중이면 모양 즉시 재생성) · 상태. 모두 실행 취소 가능 |
| `show.collision [bool]` | PIE 게임 화면에도 충돌체(2D·3D, 메시 충돌체 포함) 외곽선 표시 (UE `show collision` 대응). 1인칭 카메라가 든 자기 캡슐은 뺀다 |
| `settings.collisionWidth [px]` | 충돌체 선 굵기(1~16 화면 픽셀, 100% 배율 기준) 보기·바꾸기. 엔진 설정(파일 > 엔진 설정...)에 저장. 뷰포트에서 선을 클릭하면 그 오브젝트를 고른다 |
| `view.2d [bool]` | 에디터 뷰포트 2D 보기 켜기/끄기 (생략 = 전환) |
| `model.bonescale <obj> <뼈\|clear> [x] [y] [z]` | 개발 도구: 뼈에 축별 크기를 곱한다 (저장·실행 취소 없음, 자식도 따라감, 메시를 바꾸면 해제). 비균등 스케일 스키닝 법선 확인용 — 컬링 경계·뼈 보조선은 반영 안 함 |
| `t.maxfps [fps]` | 프레임률 상한 보기·바꾸기 (0 = 제한 없음, 기본 0). 에디터·게임 메인 루프가 프레임 맨 앞에서 정밀하게 잔다. 프레임률 의존성 시험용 (tools/mcp/test_fps_*.ps1 -Fps) |
| `undo` · `redo` | 실행 취소 |
| `hotreload` · `livecoding <bool>` | C++ 모듈 핫 리로드 |
| `mcp <도구> [JSON]` | **모든 MCP 도구**를 직접 호출. 도구를 고른 뒤 `Tab` 을 누르면 스키마로 만든 JSON 틀이 들어간다 |

## MCP

- `console_exec {"command": "..."}` → `ok`, `output`
- `console_guide {"text": "...", "show": bool, "select": n}` → 가이드 (후보·사용법·인자 설명·오류·첫 후보 적용 결과). `show` 면 에디터 입력 줄에도 띄운다
- 시험: `tools/mcp/test_console.ps1`
