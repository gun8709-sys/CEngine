# 핫 리로드 · 라이브 코딩

C++ 프로젝트(`Source/<이름>/` 이 있는 프로젝트)에서 에디터를 닫지 않고 코드를 고쳐 바로 적용한다 (UE Live Coding 대응).

## 사용법

| 동작 | 방법 |
|---|---|
| 컴파일 + 적용 | 뷰포트 툴바 **컴파일** 버튼, `Ctrl+Alt+F11`, 파일 > 프로젝트 > C++ 모듈 컴파일, MCP `hot_reload` |
| 라이브 코딩 | 툴바 컴파일 옆 ▼ > 라이브 코딩, 또는 MCP `live_coding {"enabled":true}` — `Source/` 파일 저장을 감지해 자동 컴파일·적용 (켜져 있으면 버튼에 ● 표시) |
| 상태 | 버튼 색 (노랑 = 소스 바뀜/컴파일 중, 빨강 = 실패), 툴팁, Output Log `HotReload` 카테고리, MCP `hot_reload_status` |

- PIE 중에도 적용된다. 프로젝트 컴포넌트는 **리플렉션 속성 값을 유지한 채** 새 클래스 객체로 바뀌고 `EndPlay`(이전) → `BeginPlay`(새) 를 받는다.
  리플렉션에 등록하지 않은 멤버(예: `m_time`)는 기본값에서 다시 시작한다.
- 새 클래스(새 .h/.cpp)를 더하면 CMake 구성부터 다시 돌려 컴포넌트 추가 메뉴에 바로 나타난다. 파일 > 새 C++ 컴포넌트도 만든 뒤 바로 컴파일한다.
- 클래스를 지우면 목록에서 빠지고, 이미 붙은 컴포넌트는 이전 코드로 남는다 (경고 로그). 씬을 저장하면 그 컴포넌트는 다음 로드 때 빠진다.
- 컴파일이 실패하면 이전 코드로 계속 동작한다. 첫 오류 줄이 툴팁·`message` 에 나온다.
- 엔진 코드(`engine/`, `editor/`)를 바꾼 경우는 핫 리로드 대상이 아니다 — 파일 > 프로젝트 > C++ 모듈 다시 빌드하고 에디터 다시 열기.

## 구조

```
<프로젝트>/Binaries/<구성>/
  <이름>Editor.exe     엔진 + 에디터 (엔진·SDL 심볼을 내보낸다, .def)
  <이름>Module.dll     프로젝트 모듈 (에디터 exe 의 가져오기 라이브러리에 링크)
  <이름>.exe           게임 (모듈을 정적으로 포함 — 패키지는 실행 파일 하나)
  HotReload/<pid>-<n>/<이름>Module.dll·.pdb   에디터가 실제로 불러 쓰는 복사본
```

- **한 벌의 엔진**: 모듈 DLL 은 엔진을 링크하지 않고 에디터 exe 가 내보낸 심볼을 가져다 쓴다. 타입 목록·GC·월드·SDL 상태를 에디터와 공유한다.
  - `editor/CMakeLists.txt`: 링크 전에 `cmake -E __create_def` 로 `ce_engine`·`SDL3-static` 오브젝트의 기호를 모아 `.def` 를 만들고
    (`cmake/CEFilterDef.cmake` 가 pch 가짜 기호를 뺀다) `ENABLE_EXPORTS` 로 가져오기 라이브러리를 `Intermediate/Build/HotReload/lib/<구성>/` 에 둔다.
  - `cmake/CEProject.cmake`: `<이름>Module` SHARED — `$<COMPILE_ONLY:ce_engine>` 로 include·정의만 받고, 에디터 가져오기 라이브러리에 링크한다.
    에디터 exe 에 빌드 의존을 걸지 않아 실행 중에도 빌드된다. `/PDBALTPATH:%_PDB%` 로 복사본 옆의 PDB 를 디버거가 찾는다.
- **빌드**: `ProjectTools::BuildModule` — `cmake --build --target <이름>Module -- /p:BuildProjectReferences=false` (엔진 라이브러리 최신 검사 생략, 수정한 .cpp 만 컴파일 + 링크, 보통 1~2초).
  - 이 방식은 ZERO_CHECK 가 돌지 않아 GLOB 변경이 자동으로 반영되지 않는다.
    그래서 빌드 트리의 `<이름>Module.vcxproj` 에 든 소스 목록과 `Source/` 를 비교해, 다르면 CMake 구성부터 한다. 직전 컴파일이 실패했을 때도 구성부터 한다.
  - 처음 빌드(`BuildProject`)는 에디터 → 모듈 순서다.
  - 에디터를 시작할 때 소스가 모듈 DLL 보다 새로우면 툴바에 "소스 바뀜"으로 표시한다 (예: VS 에서 에디터만 빌드하고 실행한 경우).
  - 빌드 중에는 "솔루션 생성"·"다시 빌드하고 다시 열기" 를 막는다. 새 C++ 컴포넌트는 다음 컴파일 때 구성된다 (같은 빌드 폴더에서 CMake 가 겹치지 않게).
  - 빌드 중에 에디터를 닫으면 자식 cmake·MSBuild 를 Job 객체로 한꺼번에 끝낸다 (`ProjectTools::CancelAllProcesses`).
- **교체** (`editor/src/HotReload.cpp`, 메인 스레드 · 게임 Tick 밖):
  1. 빌드 결과를 `HotReload/<pid>-<n>/` 로 복사해 `LoadLibraryExW`(`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`)로 연다. 원본은 잠기지 않아 다음 빌드가 덮어쓸 수 있다.
  2. `TypeRegistry::BeginModuleLoad/EndModuleLoad` — DLL 정적 초기화(`CE_PROJECT_AUTOREGISTER`)가 등록하는 같은 이름 타입이 이전 것을 대체한다.
     - DLL 이미지 안에 있는 TypeInfo 만 모듈 타입으로 본다.
     - 로드에 실패하면 등록을 되돌린다. 이미 내려간 DLL 의 TypeInfo 는 역참조하지 않는다 (`VirtualQuery` 로 MEM_FREE 인 것만 되돌림).
  3. `World::ReplaceComponentTypes` — 에디터 월드·PIE 월드에서 이전 모듈 타입 컴포넌트를 같은 자리의 새 객체로 바꾼다.
     - `Serialization::CopyProperties` 는 델타 복사다. 이전 기본값과 같은 값은 코드에서 바꾼 새 기본값을 따른다.
     - PIE 중이면 이전 것은 (꺼져 있어도) `EndPlay`, 새 것은 켜져 있으면 `BeginPlay` 를 받는다.
     - 세 단계로 한다: 모두 `EndPlay` → 모두 바꿔 끼움 → 모두 `BeginPlay`. 새 컴포넌트가 `BeginPlay` 에서 `GetComponent` 로 아직 안 바뀐 이전 객체를 잡았다가 매달리지 않게.
  4. 이전 DLL 은 내리지 않는다 — 남은 객체·CDO·함수 포인터가 계속 유효하다. 복사본 폴더는 다음 실행 때 지운다
- **vtable · CDO** (UE `FVTableHelper` 와의 차이):
  - UE 는 기존 객체를 그대로 두고 vtable 포인터만 새 모듈 것으로 고쳐 쓰므로(vtable 헬퍼 생성자로 새 vtable 주소를 얻음) 레이아웃이 같아야 한다.
  - 여기서는 기존 객체를 새 DLL 의 factory 로 **다시 만들어** 바꿔 끼운다. 새 객체는 생성자가 새 vtable 을 넣으므로 가상 함수 추가·순서 변경·멤버 추가가 모두 안전하다.
  - CDO 는 `TypeInfo` 마다 따로 지연 생성된다. 새 DLL 의 TypeInfo 는 주소가 다르므로 첫 `DefaultObject()` 때 새 factory 로 만들어진다. 이전 CDO 는 이전 DLL 과 함께 그대로 남아 이전 타입 객체의 델타 비교에만 쓰인다.
  - 로드에 실패해 내려간 DLL 의 CDO 항목은 표에서 지운다 (다음 DLL 이 같은 주소에 올라와 TypeInfo 주소가 겹쳐도 낡은 CDO 를 돌려주지 않게). GC 목록에서도 포인터 값으로 찾아 뺀다 (`GC::detail::Forget`, 객체는 역참조·소멸하지 않음) — 남아 있으면 다음 GC 주기의 마크·`gc_objects` 집계가 사라진 vtable 의 가상 함수를 불러 죽는다.
  - 같은 이유로, 로드 시작 뒤 생긴 오브젝트 중 메모리나 vptr 이 풀린 영역을 가리키는 것(실패한 DLL 정적 초기화가 만든 CDO 하위 객체 등)도 한 번에 GC 목록에서 뺀다 (`GC::detail::ForgetBornAfter`, 로그 `HotReload` 경고).
  - 적용 직후 `CheckVTables` 가 지금 모듈 클래스의 CDO·월드 컴포넌트의 vtable 포인터가 새 DLL 이미지 안에 있는지 확인하고, 아니면 오류 로그를 남긴다 (`hot_reload_status.vtables`, `hot_reload_verify`, 콘솔 `hotreload.verify`).
  - 남는 한계: 다른 객체가 교체 전 컴포넌트를 날 포인터로 들고 있으면 매달린다 (UE 의 참조 치환 없음). 컴포넌트 간 참조는 `BeginPlay` 에서 다시 찾는다.
- **이미 배치된 컴포넌트의 실행 상태** (UE `UPROPERTY(Transient)` 대응):
  - 다시 만든 객체에는 리플렉션 속성만 옮겨지고, 등록하지 않은 멤버(`m_time` 같은 실행 상태)는 생성자 값으로 돌아간다. PIE 중이면 `BeginPlay` 가 다시 불린다.
  - 그래서 `BeginPlay` 에서 "지금 위치" 를 기준으로 잡는 코드는 리로드마다 기준이 밀린다 (예: 흔들림 중심이 1.0 → 0.78 → 0.76 → 0.75).
  - 해결: 실행 상태를 `type.Transient(&T::m_baseY, "m_baseY")` 로 등록한다. 저장·Details·MCP 에는 나오지 않고, 교체 때 재시작 `BeginPlay` **뒤에** 이전 값이 이름·종류가 같은 새 멤버로 복사된다. 등록 블록(`CE_IMPLEMENT_CLASS`)은 클래스 정적 멤버(`FillTypeInfo`)라 private 멤버도 등록할 수 있다.
  - 핸들·구독 ID·포인터처럼 `BeginPlay` 가 새로 만드는 값은 Transient 로 등록하지 않는다 (덮어쓰면 이미 해제된 이전 핸들이 된다).
  - 새 C++ 컴포넌트 템플릿은 `m_time`·`m_baseY` 를 Transient 로 등록해 둔다.
- 실행 취소 기록은 직렬화 문자열이라 교체 영향을 받지 않는다.
- 게임 실행 파일(Standalone/PIP/트레이 플레이)은 핫 리로드로 바뀌지 않는다 — 다음 전체 빌드 때 갱신.

## 제약

- Windows · MSVC (Visual Studio 생성기) 에디터에서만. 다른 플랫폼은 모듈을 정적으로 링크한다.
- CMake 3.27 이상 (`$<COMPILE_ONLY:>`). 그보다 낮으면 모듈 DLL 없이 구성한다 (경고). 생성되는 프로젝트 CMakeLists 는 3.27 을 요구한다.
- 모듈이 엔진 전역 데이터 변수를 직접 참조하면 링크되지 않는다 (함수만 가져온다). 엔진 API 는 함수·정적 지역 변수 방식이라 해당 없음.
- `GameObject` 파생 클래스·애셋 클래스는 교체하지 않는다 (컴포넌트만). 해당 객체는 이전 코드로 남는다.
- 모듈의 전역·정적 변수는 새 DLL 에서 초기값으로 시작한다.

## MCP

- `hot_reload` — 컴파일 시작 (바로 돌아옴)
- `hot_reload_status` — `state`·`finishedCompiles`(완료 확인용)·`lastOk`·`message`·`lastBuildSeconds`·`lastReplacedTypes`·`lastReplacedComponents`·`moduleTypes`·`vtables`
- `hot_reload_verify` — 모듈 클래스 CDO·컴포넌트 vtable 점검 (`stale`·`staleCdos` 가 0 이면 정상)
- `live_coding {"enabled":bool}`
- 시험 스크립트: `tools/project/test_hot_reload.ps1`
