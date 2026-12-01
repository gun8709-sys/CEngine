# 엔진과 프로젝트

UE 처럼 엔진과 게임 프로젝트를 서로 다른 폴더·솔루션으로 나눈다.

```
C:/CustomEngine/                    엔진 (engine·editor·game 소스, tools, shaders)
  build/CustomEngine.slnx           엔진 솔루션
  build/bin/<구성>/ce_editor.exe    엔진 에디터 (콘텐츠 전용 프로젝트·프로젝트 브라우저)
  build/bin/<구성>/ce_game.exe      엔진 게임 런타임
  Samples/BotShowcase/              엔진 샘플 프로젝트 (콘텐츠 전용)

<아무 폴더>/MyGame/                  프로젝트
  MyGame.ceproject                  프로젝트 파일 (UE .uproject) — 설정 + engineAssociation
  Content/                          애셋·씬 (버전 관리 대상)
  Source/MyGame/*.h, *.cpp          C++ 모듈 (있으면 C++ 프로젝트)
  MyGame.slnx                       프로젝트 솔루션 (생성 파일)
  Intermediate/ProjectFiles/        생성된 CMakeLists.txt (엔진을 add_subdirectory)
  Intermediate/Build/               CMake 빌드 트리
  Binaries/<구성>/MyGameEditor.exe  프로젝트 전용 에디터 (엔진, 모듈 DLL 을 불러 쓴다)
  Binaries/<구성>/MyGameModule.dll 프로젝트 C++ 모듈 — 에디터가 실행 중에 다시 빌드·교체 (핫 리로드, docs/HOT_RELOAD.md)
  Binaries/<구성>/MyGame.exe        프로젝트 게임 (모듈을 정적으로 포함)
  Saved/                            Logs/, Crashes/, Config/(에디터 레이아웃), Recordings/, PlayTemp_*.scene
  Packaged/                         패키징 결과
```

새 프로젝트에는 `.p4ignore`·`.gitignore` 가 함께 생긴다 (`Binaries/ Intermediate/ Saved/ Packaged/ *.slnx`).
기본 위치는 `문서/CustomEngine Projects`, 문서 폴더가 OneDrive·Dropbox 동기화 폴더면 `%USERPROFILE%/CustomEngine Projects` (빌드 산출물 수 GB 가 업로드되지 않게).

## .ceproject

```json
{
  "fileVersion": 1,
  "engineAssociation": "C:/CustomEngine",
  "gameName": "MyGame",
  "startScene": "scenes/Main.scene",
  "windowWidth": 1280, "windowHeight": 720, "...": "프로젝트 설정 (파일 > 프로젝트 설정)"
}
```

`engineAssociation` 은 이 프로젝트를 만든 엔진 폴더다. 다른 엔진으로 열면 경고만 남긴다. 비우면 연 엔진을 쓴다 (엔진 안의 샘플).

## 여는 방법

| 방법 | 동작 |
|---|---|
| `ce_editor.exe` (인자 없음) | 프로젝트 브라우저: 최근 프로젝트·새 프로젝트(빈 / C++ / 샘플)·`.ceproject` 찾아보기·파일 연결 |
| `ce_editor.exe <파일>.ceproject` | 콘텐츠 전용이면 바로 열기. C++ 프로젝트면 `Binaries/<구성>/<이름>Editor.exe` 로 넘김 — 없거나 소스·엔진이 더 새것이면 브라우저 화면에서 먼저 빌드 |
| `.ceproject` 더블클릭 | 파일 연결 등록 후 (브라우저 체크박스, 에디터 파일 > 프로젝트 메뉴, `--register-file-association`). 탐색기 우클릭에 "Visual Studio 솔루션 생성"·"프로젝트 빌드" |
| `Binaries/<구성>/<이름>Editor.exe` | 기본 프로젝트가 박혀 있어 인자 없이 그 프로젝트를 연다. VS 에서 F5 도 이것 |

파일 연결은 `HKCU\Software\Classes` 에만 쓴다 (관리자 권한 불필요). 해제: `ce_editor --unregister-file-association`.

## 명령줄

```
ce_editor --new-project <부모 폴더> --name <이름> [--template empty|cpp|sample] [--open]
ce_editor --generate-solution <파일>.ceproject
ce_editor --build-project <파일>.ceproject [--config Debug|Release]
ce_editor --register-file-association | --unregister-file-association
ce_editor --project-browser          프로젝트를 지정해도 브라우저부터
ce_game   --project <파일>.ceproject [--scene ...]
```

## C++ 모듈

- `Source/<이름>/` 의 `.h/.cpp` 는 `<이름>` OBJECT 라이브러리로 묶여 에디터·게임 실행 파일에 그대로 들어간다 (`cmake/CEProject.cmake`).
- 컴포넌트는 엔진과 같은 `CE_CLASS` / `CE_IMPLEMENT_CLASS` 로 만든다. 프로젝트 모듈은 `CE_PROJECT_MODULE` 이 정의돼 정적 초기화 때 타입이 등록되므로 `RegisterEngineTypes` 에 넣을 필요가 없다.
  Details 의 "컴포넌트 추가" 메뉴·씬 저장·실행 취소·MCP 에 바로 나타난다.
- 새 컴포넌트: 에디터 **파일 > 프로젝트 > 새 C++ 컴포넌트...** (또는 MCP `project_add_cpp_component`) → `.h/.cpp` 생성 + 솔루션 재생성 → "빌드하고 다시 열기".
  핫 리로드는 없다. 에디터를 닫고 엔진 에디터가 프로젝트 모듈을 다시 빌드한 뒤 프로젝트 에디터를 다시 띄운다.
- 프로젝트 솔루션은 엔진 소스를 `add_subdirectory` 하므로 엔진 코드도 같이 보이고 디버깅된다. 외부 라이브러리 소스는 엔진 `build/_deps` 를 그대로 쓰고(다시 받지 않음), 빌드 결과물은 프로젝트 `Intermediate/Build` 에 따로 둔다.
  그래서 첫 빌드는 엔진까지 컴파일해 몇 분 걸린다.
- 생성된 `Intermediate/ProjectFiles/CMakeLists.txt` 는 고치지 않는다. `Source/` 에 파일을 더하면 CMake 가 다음 빌드 때 알아서 다시 구성한다(CONFIGURE_DEPENDS). 루트 `<이름>.slnx` 는 "솔루션 생성" 때 다시 만들어진다.

## 에디터 메뉴 (파일 > 프로젝트)

새 프로젝트 / 프로젝트 열기(브라우저), 최근 프로젝트, 프로젝트 폴더 열기, Visual Studio 솔루션 생성·열기, 새 C++ 컴포넌트,
C++ 모듈 다시 빌드하고 에디터 다시 열기, `.ceproject` 파일 연결.

## 경로 규칙 (코드)

- `Project::Locate(argc, argv)` → 패키지 `game.json` > `--project`/`.ceproject` 인자 > 프로젝트 빌드 기본값(`CE_DEFAULT_PROJECT`) 순서. 로그 초기화 전에 부른다.
- `Project::ContentDir()` / `Project::SavedDir()` / `Project::ProjectDir()` / `Project::EngineDir()` (엔진 파일: Steam DLL, 패키징 스크립트, 라이선스).
- `SavedDir()`(Log.h) 는 프로젝트 `Saved/` (프로젝트 없이 실행하면 실행 파일 옆).
- MCP 쓰기 경로 제한은 열린 프로젝트 폴더(+실행 파일 폴더) 안이다.
