param(
    [Parameter(Mandatory = $true)][string]$GameJson,
    [Parameter(Mandatory = $true)][string]$Manifest,
    [string]$ContentDir = "",
    [ValidateSet("Debug", "Release")][string]$Config = "Debug",
    [ValidateSet("Debug", "Development", "Shipping")][string]$Level = "Development" # Shipping: 콘솔·시험용 크래시를 뺀다 (CE_SHIPPING_BUILD)
)
# CustomEngine Android 패키징 (APK). 에디터: 파일 > 프로젝트 패키징 > Android 또는 MCP project_package android 가 호출.
#
# 필요한 것 (이 스크립트는 설치·라이선스 동의를 대신 하지 않는다):
#   - JDK 17 이상            : JAVA_HOME 또는 PATH 의 java
#   - Android SDK            : ANDROID_HOME (또는 ANDROID_SDK_ROOT, %LOCALAPPDATA%\Android\Sdk)
#                              platforms;android-35, build-tools 설치 (sdkmanager 로 Google 라이선스 동의 필요)
#   - Android NDK            : <SDK>\ndk\<버전> (SDL 템플릿 기준 28.x)
#   Android Studio 를 설치하면 위 세 가지가 함께 들어온다.
#
# 하는 일: SDL3 android-project 템플릿 복사 → 앱 ID·이름·버전·NDK 버전 반영 → 네이티브 빌드를 CustomEngine CMake 로 연결
#          (game → libmain.so, SDL3 → libSDL3.so) → assets 에 content·shaders(SPIR-V)·game.json → gradlew assemble → APK 복사
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
if (-not $ContentDir) { $ContentDir = "$root\Samples\BotShowcase\Content" }
$game = Get-Content $GameJson -Raw -Encoding utf8 | ConvertFrom-Json
$name = ($game.gameName -replace '[^A-Za-z0-9_]', '')
if (-not $name) { $name = "Game" }
Write-Host "[패키지] Android: $($game.gameName) ($($game.identifier)) $Config"

# ── 툴체인 확인 ──
$sdk = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, "$env:LOCALAPPDATA\Android\Sdk") | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
$java = if ($env:JAVA_HOME -and (Test-Path "$env:JAVA_HOME\bin\java.exe")) { "$env:JAVA_HOME\bin\java.exe" } else { (Get-Command java -ErrorAction SilentlyContinue).Source }
$ndkDir = if ($sdk) { Get-ChildItem "$sdk\ndk" -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1 } else { $null }
$missing = @()
if (-not $java) { $missing += "JDK 17+ (JAVA_HOME)" }
if (-not $sdk) { $missing += "Android SDK (ANDROID_HOME)" }
if (-not $ndkDir) { $missing += "Android NDK (<SDK>\ndk\<버전>)" }
if ($missing.Count -gt 0) {
    Write-Host "[패키지] 오류: Android 빌드 도구가 없습니다 — $($missing -join ', ')"
    Write-Host "[패키지] Android Studio 설치(SDK Manager 에서 Android 15 SDK + NDK) 후 다시 실행하세요. 라이선스 동의는 설치 과정에서 직접 해야 합니다."
    exit 2
}
Write-Host "[패키지] SDK: $sdk / NDK: $($ndkDir.Name) / Java: $java"

# ── 프로젝트 준비 ──
$out = "$root\Packaged\Android\$name"
$proj = "$out\project"
if (Test-Path $proj) { Remove-Item -Recurse -Force $proj }
New-Item -ItemType Directory -Force $out | Out-Null
Copy-Item -Recurse "$root\build\_deps\sdl3-src\android-project" $proj
# Java 측 SDL 소스(SDLActivity 등)는 템플릿이 심볼릭 링크로 가리키므로 실제 파일로 복사
$javaSrc = "$root\build\_deps\sdl3-src\android-project\app\src\main\java"
if (-not (Test-Path "$proj\app\src\main\java\org\libsdl\app\SDLActivity.java")) {
    New-Item -ItemType Directory -Force "$proj\app\src\main\java\org\libsdl\app" | Out-Null
    Copy-Item "$root\build\_deps\sdl3-src\android-project\app\src\main\java\org\libsdl\app\*" "$proj\app\src\main\java\org\libsdl\app\" -ErrorAction SilentlyContinue
}

$gradle = Get-Content "$proj\app\build.gradle" -Raw
$gradle = $gradle -replace 'ndkVersion = "[^"]*"', "ndkVersion = `"$($ndkDir.Name)`""
$gradle = $gradle -replace 'versionName "[^"]*"', "versionName `"$($game.version)`""
$gradle = $gradle -replace '(defaultConfig \{)', "`$1`n        applicationId `"$($game.identifier)`""
# 몸 추적: 콘텐츠·프로젝트 C++ 가 BodyTracker 를 쓰면 카메라 권한·추론 런타임(libonnxruntime.so)·모델을 넣는다.
# 안 쓰면 엔진을 몸 추적 없이 빌드한다 (ONNX Runtime 을 받지도 넣지도 않음, 카메라 권한 없음) — docs/BODY_TRACKING.md
. "$PSScriptRoot\..\body_tracking.ps1"
$bodyTracking = Test-BodyTrackingUsage $ContentDir
# 쓰면 Windows 빌드가 받아 둔 ONNX Runtime 폴더를 넘긴다 (gradle 의 CMake 가 180MB 를 다시 받지 않게, 같은 버전 고지문·.so)
$ortDir = Get-OrtDir $root
if ($bodyTracking -and -not $ortDir) { Write-Host "[패키지] 오류: ONNX Runtime 이 없습니다 — Windows 에서 엔진을 한 번 구성·빌드(CE_BODY_TRACKING=ON)하세요"; exit 1 }
$bodyArg = if (-not $bodyTracking) { ', "-DCE_BODY_TRACKING=OFF"' } else { ', "-DCE_ORT_DIR=' + ($ortDir.FullName -replace '\\', '/') + '"' }
if ($bodyTracking) {
    Write-Host "[패키지] 몸 추적 사용 — 카메라 권한·ONNX Runtime·MoveNet 포함"
    # ONNX Runtime aar 은 API 24 이상
    $gradle = $gradle -replace 'minSdkVersion\s+\d+', 'minSdkVersion 24'
}
# 네이티브 빌드 ABI (템플릿 abiFilters) — .so 도 이 ABI 만 넣는다 (다른 ABI 폴더가 생기면 그 ABI 기기에서 libmain.so 가 없어 시작 실패)
$abis = @([regex]::Matches(($gradle -split "`n" | Where-Object { $_ -notmatch '^\s*//' }) -join "`n", "abiFilters\s+([^\r\n]+)") |
    ForEach-Object { [regex]::Matches($_.Groups[1].Value, "'([^']+)'") | ForEach-Object { $_.Groups[1].Value } } | Select-Object -Unique)
if ($abis.Count -eq 0) { $abis = @("arm64-v8a") }
$shippingArg = if ($Level -eq "Shipping") { ', "-DCE_SHIPPING_BUILD=ON"' } else { "" } # 출시판 (cmake/BuildLevels.cmake)
$gradle = $gradle -replace '"-DANDROID_STL=c\+\+_static"', ('"-DANDROID_STL=c++_static", "-DCMAKE_BUILD_TYPE=Release"' + $shippingArg + $bodyArg)
Set-Content "$proj\app\build.gradle" $gradle -Encoding utf8

# 네이티브: CustomEngine 루트 CMake 를 그대로 쓴다 (game → libmain.so)
$rootCMake = $root -replace '\\', '/'
@"
cmake_minimum_required(VERSION 3.24)
project(CustomEngineAndroid)
add_subdirectory("$rootCMake" customengine)
"@ | Set-Content "$proj\app\jni\CMakeLists.txt" -Encoding utf8

# 앱 이름, 카메라 권한 (몸 추적을 쓸 때만)
@"
<resources>
    <string name="app_name">$($game.gameName)</string>
</resources>
"@ | Set-Content "$proj\app\src\main\res\values\strings.xml" -Encoding utf8
$manifestXml = Get-Content "$proj\app\src\main\AndroidManifest.xml" -Raw
if ($bodyTracking) {
    # 템플릿의 카메라 줄은 주석 안에 있다 — 주석 밖(<application 앞)에 직접 넣는다. 카메라 없는 기기에도 설치되게 required=false.
    # 권한 요청은 SDL 카메라가 실행 중에 한다
    $camXml = "    <uses-permission android:name=`"android.permission.CAMERA`" />`n" +
              "    <uses-feature android:name=`"android.hardware.camera`" android:required=`"false`" />`n" +
              "    <uses-feature android:name=`"android.hardware.camera.front`" android:required=`"false`" />`n`n    "
    $at = $manifestXml.IndexOf("<application")
    if ($at -lt 0) { Write-Host "[패키지] 오류: AndroidManifest.xml 에 <application 이 없습니다"; exit 1 }
    $manifestXml = $manifestXml.Insert($at, $camXml)
    $noComments = [regex]::Replace($manifestXml, '<!--.*?-->', '', 'Singleline')
    if ($noComments -notmatch 'android\.permission\.CAMERA') { Write-Host "[패키지] 오류: 카메라 권한을 넣지 못했습니다"; exit 1 }
} else {
    $manifestXml = $manifestXml -replace '\s*<uses-permission android:name="android.permission.CAMERA" />', '' -replace '\s*<uses-feature android:name="android.hardware.camera" />', ''
}
Set-Content "$proj\app\src\main\AndroidManifest.xml" $manifestXml -Encoding utf8

# ── 애셋: content(원본 source 제외) + SPIR-V 셰이더 + game.json + 매니페스트 ──
$assets = "$proj\app\src\main\assets"
New-Item -ItemType Directory -Force "$assets\shaders" | Out-Null
robocopy "$ContentDir" "$assets\content" /E /XD "$ContentDir\source" /NFL /NDL /NJH /NJS | Out-Null
Copy-Item "$root\build\shaders\*.spv" "$assets\shaders\"
New-Item -ItemType Directory -Force "$assets\fonts" | Out-Null
Copy-Item "$root\resources\fonts\*" "$assets\fonts\"   # UI 기본 글꼴 (OFL)
Copy-Item $GameJson "$assets\game.json"
Copy-Item $Manifest "$assets\content\manifest.json"
Copy-Item "$root\THIRD_PARTY_LICENSES.md" "$assets\THIRD_PARTY_LICENSES.md"
if ($bodyTracking) {
    New-Item -ItemType Directory -Force "$assets\models" | Out-Null
    Copy-Item "$root\resources\models\*.onnx" "$assets\models\"   # MoveNet (Apache-2.0)
    Copy-Item "$root\resources\models\LICENSE-MoveNet-Apache-2.0.txt" "$assets\"   # 라이선스 고지 (Apache-2.0 전문)
    Copy-Item "$($ortDir.FullName)\ThirdPartyNotices.txt" "$assets\ONNXRUNTIME_ThirdPartyNotices.txt"   # ONNX Runtime 하위 구성요소 고지
    # ONNX Runtime aar (같은 버전 NuGet 패키지 안) → jniLibs/<ABI>/libonnxruntime.so (네이티브 빌드 ABI 만)
    $aar = "$($ortDir.FullName)\runtimes\android\native\onnxruntime.aar"
    if (-not (Test-Path $aar)) { Write-Host "[패키지] 오류: ONNX Runtime aar 가 없습니다 ($aar)"; exit 1 }
    $tmpZip = Join-Path $env:TEMP "ce_onnxruntime_aar.zip"
    Copy-Item $aar $tmpZip -Force
    $tmpDir = Join-Path $env:TEMP "ce_onnxruntime_aar"
    if (Test-Path $tmpDir) { Remove-Item -Recurse -Force $tmpDir }
    Expand-Archive $tmpZip $tmpDir
    foreach ($abi in $abis) {
        $so = "$tmpDir\jni\$abi\libonnxruntime.so"
        if (-not (Test-Path $so)) { Write-Host "[패키지] 오류: ONNX Runtime 에 $abi 라이브러리가 없습니다"; exit 1 }
        New-Item -ItemType Directory -Force "$proj\app\src\main\jniLibs\$abi" | Out-Null
        Copy-Item $so "$proj\app\src\main\jniLibs\$abi\"
    }
    Remove-Item -Recurse -Force $tmpDir, $tmpZip
}

"sdk.dir=$($sdk -replace '\\','\\')" | Set-Content "$proj\local.properties" -Encoding ascii

# ── 빌드 ──
if ($env:JAVA_HOME -eq $null -and $java) { $env:JAVA_HOME = Split-Path (Split-Path $java) }
Push-Location $proj
try {
    $task = if ($Config -eq "Release") { "assembleRelease" } else { "assembleDebug" }
    & .\gradlew.bat $task -PBUILD_WITH_CMAKE=1 --no-daemon
    if ($LASTEXITCODE -ne 0) { Write-Host "[패키지] 오류: gradle 빌드 실패 ($LASTEXITCODE)"; exit 1 }
} finally { Pop-Location }
$apk = Get-ChildItem "$proj\app\build\outputs\apk" -Recurse -Filter *.apk | Select-Object -First 1
if (-not $apk) { Write-Host "[패키지] 오류: APK 를 찾지 못했습니다"; exit 1 }
Copy-Item $apk.FullName "$out\$name-$Config.apk"
Write-Host "[패키지] 완료: $out\$name-$Config.apk  (설치: adb install -r `"$out\$name-$Config.apk`")"
exit 0
