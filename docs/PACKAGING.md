# 패키징 (4단계)

에디터 **파일 > 프로젝트 패키징** 또는 MCP `project_package {platform, level}` / `project_package_status`.
설정은 **파일 > 프로젝트 설정** (`<프로젝트>/<이름>.ceproject` — 게임 이름·회사·버전·번들 ID·시작 씬·창·VSync·Steam App ID·패키징 단계).

## 패키징 단계 (UE Build Configuration 대응) — 자세히는 [DEV_TOOLS.md](DEV_TOOLS.md)
| 단계 | 빌드 구성 | 최적화 | 개발 도구 (게임 MCP·입력 재현) | 출력 폴더 |
|---|---|---|---|---|
| 디버그 (Debug) | Debug | 없음 | 포함 | `<게임 이름>-Debug/` (디버그 C 런타임이 있는 개발 PC 전용) |
| 개발 (Development, 기본) | Release | 있음 | 포함 | `<게임 이름>-Development/` |
| 출시 (Shipping) | Shipping | 있음 | **제외** (코드·링크 모두) | `<게임 이름>/` |

메뉴 **프로젝트 패키징** 맨 위에서 단계를 고르면 프로젝트 설정 `packageLevel` 에 저장된다. MCP 는 `level` 로 한 번만 바꿔 줄 수도 있다.
최종 출시용은 반드시 **Shipping** 으로 만든다.

## Windows — 완료
`<프로젝트>/Packaged/Windows/<게임 이름>[-Debug|-Development]/` (C++ 프로젝트는 프로젝트 솔루션의 `<이름>.exe` 를 그 단계 구성으로 빌드해 넣는다)
```
<게임 이름>.exe          단계별 빌드 (ce_game, Debug / Release / Shipping 구성)
shaders/                 DXIL + SPIR-V (+ MSL)
content/                 애셋·씬 (프로젝트 Content/, Content/source 의 원본 FBX·이미지는 제외) + manifest.json
                         (콘텐츠 보호를 켜면 content.cepak 하나로 묶인다 — docs/PACKAGE_PROTECTION.md. Shipping 은 항상)
game.json                프로젝트 설정 (실행 시 패키지 모드 판단)
THIRD_PARTY_LICENSES.md
```
실행 파일 옆 `game.json` 이 있으면 패키지 모드: 콘텐츠는 옆 `content/`, 시작 씬은 `startScene`.

**묶음 파일 배치 (패치 차분)**: 보호 패키지는 기준 배치 `<프로젝트>/PakLayout/<게임>-<플랫폼>-<단계>.json` 을 이어 써서, 바뀌지 않은 파일은 지난 출시와 같은 위치에 둔다. 없으면 첫 패키징 때 만들어지고, 이후에는 출시 빌드에서 MCP `project_package {"recordLayout": true}` 로 기록할 때만 바뀐다. 저장소에 함께 넣는다. 자세한 내용은 [PACKAGE_PROTECTION.md](PACKAGE_PROTECTION.md#배치-패치-차분-최소).

## Android — 스크립트 준비 완료, 툴체인 설치 필요
`tools/package/android/build_android.ps1` (에디터가 호출)
- 필요: JDK 17+, Android SDK(Android 15 / API 35), NDK 28.x — **Android Studio 설치 시 함께 설치**(Google 라이선스 동의는 설치 과정에서 직접)
- 하는 일: SDL3 android-project 템플릿 → 앱 ID·이름·버전·NDK 반영, 카메라 권한 제거 → 네이티브 빌드를 이 저장소 CMake 에 연결
  (game → `libmain.so`, SDL3 → `libSDL3.so`, Vulkan + SPIR-V) → assets 에 content·shaders·game.json → `gradlew assembleDebug|Release`
- 결과: `Packaged/Android/<게임>/<게임>-Debug.apk` → `adb install -r ...`
- 런타임: APK assets 를 상대 경로로 읽음(SDL), 애셋 목록은 manifest.json, 터치 입력(왼쪽 끌기 이동·오른쪽 끌기 시점·오른쪽 탭 점프)

## iOS — Resources·빌드 스크립트 준비 완료, macOS 필요
`tools/package/ios/prepare_ios.ps1` → `Packaged/iOS/<게임>/`
- `Resources/` : content, Metal 셰이더(MSL), game.json, manifest
- `build_ios.sh <개발팀 ID>` : macOS 에서 이 저장소의 CMake 로 Xcode 프로젝트 생성(`-DCMAKE_SYSTEM_NAME=iOS`) → `.app` 빌드
- MSL 은 Windows 빌드 중 SPIRV-Cross(Apache-2.0, 빌드 도구)로 생성: `--msl --msl-ios --msl-decoration-binding`
  (SDL_GPU Metal 바인딩 규칙: 슬롯 번호를 SPIR-V 바인딩 그대로, 진입점 main0)
- 기기 테스트는 아직 못 함 — 첫 macOS 빌드에서 확인 필요

## 앞으로
- 패키징 시 참조된 애셋만 넣기(의존성 수집), 텍스처 압축(BC7 / ASTC), 앱 아이콘·버전 리소스
