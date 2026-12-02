param(
    [Parameter(Mandatory = $true)][string]$GameJson,
    [Parameter(Mandatory = $true)][string]$Manifest,
    [string]$ContentDir = "",
    [ValidateSet("Debug", "Development", "Shipping")][string]$Level = "Development" # Shipping: build_ios.sh 기본 구성을 Shipping 으로 (콘솔·시험용 크래시 제외)
)
# CustomEngine iOS 패키징 준비. iOS 빌드는 Apple 정책상 macOS + Xcode 에서만 가능하므로,
# Windows 에서는 번들에 들어갈 Resources(콘텐츠·Metal 셰이더·game.json)와 macOS 용 빌드 스크립트를 만든다.
#   결과: Packaged/iOS/<게임>/Resources, build_ios.sh, README.md
#   macOS 에서: 저장소를 그대로 받은 뒤 Packaged/iOS/<게임>/build_ios.sh <개발팀 ID>
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
if (-not $ContentDir) { $ContentDir = "$root\Samples\BotShowcase\Content" }
$game = Get-Content $GameJson -Raw -Encoding utf8 | ConvertFrom-Json
$name = ($game.gameName -replace '[^A-Za-z0-9_]', '')
if (-not $name) { $name = "Game" }
Write-Host "[패키지] iOS 준비: $($game.gameName) ($($game.identifier))"

$msl = Get-ChildItem "$root\build\shaders\*.msl" -ErrorAction SilentlyContinue
if (-not $msl) { Write-Host "[패키지] 오류: MSL 셰이더가 없습니다. 에디터를 한 번 빌드해 build/shaders/*.msl 을 만드세요 (SPIRV-Cross)"; exit 1 }

$out = "$root\Packaged\iOS\$name"
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
$res = "$out\Resources"
New-Item -ItemType Directory -Force "$res\shaders" | Out-Null
robocopy "$ContentDir" "$res\content" /E /XD "$ContentDir\source" /NFL /NDL /NJH /NJS | Out-Null
Copy-Item $msl.FullName "$res\shaders\"
New-Item -ItemType Directory -Force "$res\fonts" | Out-Null
Copy-Item "$root\resources\fonts\*" "$res\fonts\"   # UI 기본 글꼴 (OFL)
Copy-Item $GameJson "$res\game.json"
Copy-Item $Manifest "$res\content\manifest.json"
Copy-Item "$root\THIRD_PARTY_LICENSES.md" "$res\THIRD_PARTY_LICENSES.md"
# 몸 추적: 콘텐츠·프로젝트 C++ 가 BodyTracker 를 쓰면 모델을 넣고, macOS 빌드가 ONNX Runtime(정적 xcframework)·고지문·카메라 사용 설명을 넣는다
. "$PSScriptRoot\..\body_tracking.ps1"
$bodyTracking = Test-BodyTrackingUsage $ContentDir
if ($bodyTracking) {
    New-Item -ItemType Directory -Force "$res\models" | Out-Null
    Copy-Item "$root\resources\models\*.onnx" "$res\models\"   # MoveNet (Apache-2.0)
    Copy-Item "$root\resources\models\LICENSE-MoveNet-Apache-2.0.txt" "$res\"   # 라이선스 고지 (Apache-2.0 전문)
    # ONNX Runtime 고지문은 macOS 의 CMake 가 받은 같은 버전에서 번들에 넣는다 (game/CMakeLists.txt)
    Write-Host "[패키지] 몸 추적 사용 — 카메라 권한·ONNX Runtime·MoveNet 포함 (macOS 에 CMake 3.28 이상 필요)"
}
$bodyFlag = if ($bodyTracking) { "ON" } else { "OFF" }
$iosTarget = if ($bodyTracking) { "15.1" } else { "15.0" } # ONNX Runtime xcframework 최소 iOS 15.1
$defaultConfig = if ($Level -eq "Shipping") { "Shipping" } elseif ($Level -eq "Debug") { "Debug" } else { "Release" }
$script = @"
#!/bin/bash
# CustomEngine iOS 빌드 (macOS + Xcode 15 이상). 사용법: ./build_ios.sh <Apple 개발팀 ID> [Debug|Release|Shipping]
#   - 저장소 루트의 CMake 로 Xcode 프로젝트를 만들고 기기용 .app 을 빌드한다
#   - 셰이더는 Windows 에서 미리 만든 Metal(MSL) 을 Resources/shaders 로 넣는다 (macOS 에 DXC 불필요)
#   - Shipping 구성은 콘솔·시험용 크래시를 뺀다 (CE_SHIPPING)
set -e
TEAM_ID="`$1"
CONFIG="`${2:-$defaultConfig}"
HERE="`$(cd "`$(dirname "`$0")"; pwd)"
ROOT="`$(cd "`$HERE/../../.."; pwd)"
if [ -z "`$TEAM_ID" ]; then echo "사용법: ./build_ios.sh <개발팀 ID>"; exit 1; fi
cmake -S "`$ROOT" -B "`$HERE/xcode" -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=$iosTarget \
  -DCE_IOS_RESOURCES="`$HERE/Resources" -DCE_BODY_TRACKING=$bodyFlag \
  -DCE_IOS_BUNDLE_ID="$($game.identifier)" -DCE_IOS_GAME_NAME="$($game.gameName)" \
  -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM="`$TEAM_ID" \
  -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE=Automatic
cmake --build "`$HERE/xcode" --config "`$CONFIG" --target ce_game -- -sdk iphoneos -allowProvisioningUpdates
echo "완료: `$HERE/xcode/game/`$CONFIG-iphoneos/ce_game.app  (Xcode 에서 열기: open `$HERE/xcode/CustomEngine.xcodeproj)"
"@
[IO.File]::WriteAllText("$out\build_ios.sh", ($script -replace "`r`n", "`n"), [Text.UTF8Encoding]::new($false))

@"
# $($game.gameName) — iOS 빌드

Windows 에서 준비한 Resources 와 macOS 용 빌드 스크립트입니다.

1. macOS 에 Xcode 15+ 와 CMake 3.24+ 설치 (``brew install cmake``)
2. 이 저장소(P4 //Engines/CustomEngine)를 그대로 받는다 — 상대 경로로 루트 CMake 를 사용
3. ``chmod +x build_ios.sh && ./build_ios.sh <Apple 개발팀 ID>``
4. 기기 실행·배포는 Xcode 에서 (``xcode/CustomEngine.xcodeproj``)

- 셰이더: SPIR-V → MSL(SPIRV-Cross, --msl-decoration-binding) — SDL_GPU Metal 백엔드 규칙
- 입력: 왼쪽 화면 끌기 이동, 오른쪽 끌기 시점, 오른쪽 탭 점프
- 번들 ID: $($game.identifier) / 버전: $($game.version)
"@ | Set-Content "$out\README.md" -Encoding utf8

Write-Host "[패키지] 완료: $out (macOS 에서 build_ios.sh 실행)"
exit 0
