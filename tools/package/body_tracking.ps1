
# 몸 추적 패키징 공용 함수 (Android·iOS 스크립트가 dot-source 로 쓴다). 규칙은 editor/src/Packager.cpp 의 UsesBodyTracking 과 같다.
# docs/BODY_TRACKING.md

# 콘텐츠가 BodyTracker 를 쓰는가: 씬 파일의 "type": "BodyTracker" (최상위 source/ 원본 폴더 제외)
# 또는 프로젝트 C++ (<프로젝트>/Source) 에서 BodyTracker 를 쓰는 경우
function Test-BodyTrackingUsage([string]$ContentDir) {
    $top = (Resolve-Path $ContentDir).Path.TrimEnd('\')
    $scenes = Get-ChildItem $top -Recurse -File -Filter *.scene -ErrorAction SilentlyContinue |
        Where-Object { -not $_.FullName.StartsWith("$top\source\", [StringComparison]::OrdinalIgnoreCase) }
    if ($scenes | Select-String -Pattern '"type"\s*:\s*"BodyTracker"' -List | Select-Object -First 1) { return $true }
    $src = Join-Path (Split-Path $top -Parent) "Source"
    if (Test-Path $src) {
        $code = Get-ChildItem $src -Recurse -File -Include *.h, *.hpp, *.cpp -ErrorAction SilentlyContinue
        if ($code | Select-String -SimpleMatch 'BodyTracker' -List | Select-Object -First 1) { return $true }
    }
    return $false
}

# Windows 빌드가 받아 둔 ONNX Runtime 폴더 (루트 CMakeLists.txt 의 CE_ORT_VERSION 과 같은 버전만). 없으면 $null
function Get-OrtDir([string]$Root) {
    $m = Select-String -Path "$Root\CMakeLists.txt" -Pattern 'set\(CE_ORT_VERSION\s+([0-9.]+)\)' | Select-Object -First 1
    if (-not $m) { return $null }
    $dir = "$Root\build\_deps\onnxruntime-$($m.Matches[0].Groups[1].Value)"
    if (Test-Path "$dir\.extracted") { return (Get-Item $dir) }
    return $null
}
