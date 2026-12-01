# 로그 · 크래시 보고

문제가 생겼을 때 원인을 빨리 찾기 위한 두 가지 장치.

- **기능별 로그**: 무엇이 일어났는지를 기능(카테고리)별로 남긴다.
- **크래시 보고**: 비정상 종료 순간의 콜스택·상태·최근 로그를 파일로 남긴다.

## 1. 기능별 로그 (`ce/Log.h`)

```cpp
CE_LOGI(Physics, "몸체 %d개 생성", n);    // 수준: V(verbose) D(debug) I(info) W(warn) E(error)
CE_LOGW(Asset, "텍스처를 찾지 못함: %s", guid.c_str());
if (!CE_ENSURE(Render, buffer != nullptr)) return; // 거짓이면 그 자리에서 한 번만 오류 로그(파일:줄·함수), 크래시하지 않음
```

### 카테고리

| 카테고리 | 범위 |
|---|---|
| `Core` | 앱 시작·종료, 설정, 크래시 보고 |
| `Asset` | 애셋 로드·저장·캐시 (Debug 수준에서 로드 시작·끝·소요 ms) |
| `Render` | 렌더러·GPU·셰이더 (SDL GPU 드라이버 로그 포함) |
| `Physics` | 2D 물리 (Debug: 물리 월드 생성·해제) |
| `Audio` / `Ensemble` / `Event` / `Input` / `UI` | 각 기능 |
| `Scene` | 월드·오브젝트·씬 저장/불러오기·타일맵 |
| `Video` / `Steam` / `Platform` | 녹화 / Steam / 창·트레이·PIP |
| `Editor` / `MCP` / `Import` / `Package` | 에디터 기능 |
| `Game` | 게임 실행 파일 고유 로직 |
| `General` | 옛 매크로 `CE_LOG_INFO/WARN/ERROR` (새 코드는 카테고리를 쓴다) |

### 출력 수준 바꾸기

카테고리마다 따로 정한다. 기본은 모두 `info`이고, SDL GPU 드라이버 로그만 `warn`이다.

- 실행 인자: `--log=Physics=verbose,Render=warn` (`*=debug` 는 전체), `--log-verbose`
- 환경 변수: `CE_LOG=Asset=debug`
- 에디터: Output Log 의 **카테고리** 버튼 → 카테고리별 보이기 체크 + 출력 수준 콤보
- MCP: `log_set_level {"spec":"Physics=verbose"}`

### 파일

- 지금 실행: `<프로젝트>/Saved/Logs/<앱>.log` (프로젝트 없이·패키지로 실행하면 실행 파일 옆 `<앱>.log`) (`editor.log`, `game.log`, `pip.log`, `tray.log`)
  - 형식: `[   12.345][W][Physics] 내용`
  - 줄마다 바로 디스크에 쓰고 공유 모드로 열려 있어, 실행 중에도 다른 프로그램으로 읽을 수 있다.
- 이전 실행: `<프로젝트>/Saved/Logs/<앱>-<시각>.log`, 앱마다 10개까지 보관한다.
- 설치 폴더가 읽기 전용이면(패키지 설치) 사용자 폴더(`SDL_GetPrefPath`)에 쓴다.
- 메모리 링 버퍼(최근 2000줄)도 있어 크래시 보고서와 MCP `log_get`이 사용한다.

## 2. 크래시 보고 (`ce/CrashReporter.h`)

에디터·게임(일반/PIP/트레이) 모두 시작할 때 `Crash::Install(앱 이름)`을 호출한다.

### 잡는 것

- 처리 안 된 SEH 예외: 접근 위반, 0 나누기, 스택 넘침 등
- 처리 안 된 C++ 예외: 형식과 `what()` 메시지까지 기록한다.
- `std::terminate`, `abort()`, 순수 가상 호출, 잘못된 CRT 인자

Debug 빌드에서 디버거 없이 실행하면 CRT assert 대화 상자 대신 크래시 처리로 넘어간다.

### 남는 것: `<프로젝트>/Saved/Crashes/<앱>_<시각>_<pid>/`

| 파일 | 내용 |
|---|---|
| `report.txt` | 요약(예외 + 원인 위치 함수·파일:줄), 실행 환경, **심볼 붙은 콜스택**(재귀는 접어서), 앱 상태(씬·모드·PIP 상태 등), 최근 동작 64개, 최근 로그 300줄 |
| `minidump.dmp` | Visual Studio 로 열어 그 순간을 디버깅 ("네이티브만 디버그"). 심볼은 빌드 폴더의 `.pdb` |
| `log.txt` | 그 실행의 로그 파일 전체 |

- 요약의 "원인 위치"는 처리기·CRT·OS 프레임을 건너뛴 첫 프레임이다.
- 크래시가 나면 "보고서 폴더를 열까요?" 창이 뜬다. 자동 시험에서는 환경 변수 `CE_NO_CRASH_DIALOG=1`로 끈다.
- 트레이 모드는 보고서를 쓴 뒤 트레이 아이콘을 지운다(`Crash::AddCrashCallback`).

### 상태 · 흔적 남기기

```cpp
Crash::SetContext("scene", world.name);           // 키별 최신 값 → 보고서 [앱 상태]
Crash::Breadcrumb("Asset", "load " + name);        // 최근 동작 64개 원형 → 보고서 [최근 동작]
```

이미 넣어 둔 곳:
- 씬 불러오기·저장, 애셋 로드, 앙상블 재생
- MCP 도구 호출
- 에디터의 플레이·외부 실행·가져오기·패키징
- 트레이의 PIP 열기·닫기

### 확인하기

- **에디터**
  - 시작할 때 확인 안 한 보고서가 있으면 "크래시 보고서" 창이 뜬다. 보고서·폴더를 열거나 경로를 복사할 수 있다.
  - 도움말 메뉴의 **크래시 보고서...**로 다시 열 수 있고, **로그 폴더 열기**도 있다.
  - 외부 실행(Standalone/PIP/트레이)이 0이 아닌 코드로 끝나면 Output Log 에 경고와 보고서 폴더가 남는다.
- **MCP**: `crash_list`, `crash_get`(dir 생략 시 최신), `crash_mark_seen`
- **게임**: 시작 로그에 "확인 안 한 크래시 보고서 N개"와 가장 최근 요약이 남는다.

### 시험

```powershell
$env:CE_NO_CRASH_DIALOG = '1'
ce_game.exe --crash-test access    # access|divzero|abort|terminate|purecall|stack|invalidparam|throw
```

에디터는 MCP `debug_crash {"kind":"access","confirm":true}`로 시험한다(에디터가 종료된다).

### 심볼(.pdb)

- Release 빌드도 `/Zi /DEBUG`로 `.pdb`를 만든다. 최적화(`/OPT:REF,ICF`)는 그대로다.
- 패키징하면 `.pdb`는 배포 폴더 밖 `Packaged/Windows/<게임>_Symbols/`에 둔다.
- 사용자에게 받은 `minidump.dmp`는 이 폴더를 심볼 경로로 지정해 연다.
- 패키지 실행 파일 옆에는 `.pdb`가 없다. 그래서 그쪽 `report.txt` 콜스택은 `모듈+오프셋`만 나오고, 정확한 위치는 덤프와 심볼로 본다.
