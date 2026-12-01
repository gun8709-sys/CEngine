param([int]$Port = 8765, [string]$Component = "")
# 핫 리로드 자동 시험 (C++ 프로젝트 에디터 <이름>Editor.exe 가 켜져 있어야 한다, docs/HOT_RELOAD.md):
#   모듈 로드 · PIE 중 새 속성 추가 컴파일 → 컴포넌트 교체·속성 유지 · 컴파일 오류 시 이전 코드 유지 · 원래 소스로 되돌림
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out | ConvertFrom-Json
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function WaitCompile([int]$after) {
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep -Milliseconds 500
        $s = M hot_reload_status
        if ($s.finishedCompiles -gt $after) { return $s }
    }
    throw "컴파일이 끝나지 않았습니다"
}

$s = M hot_reload_status
if (-not $s.available) { throw "핫 리로드를 쓸 수 없는 에디터입니다 (C++ 프로젝트 에디터로 실행)" }
Check ($s.moduleTypes.Count -gt 0) "모듈 클래스 $($s.moduleTypes.Count)개 로드"
if (-not $Component) { $Component = $s.moduleTypes[0] }
$proj = M project_get
$cpp = Get-ChildItem (Join-Path $proj.projectDir "Source") -Recurse -Filter "$Component.cpp" | Select-Object -First 1
$h = Get-ChildItem (Join-Path $proj.projectDir "Source") -Recurse -Filter "$Component.h" | Select-Object -First 1
if (-not $cpp -or -not $h) { throw "$Component .h/.cpp 를 찾지 못했습니다" }
$cppText = [IO.File]::ReadAllText($cpp.FullName); $hText = [IO.File]::ReadAllText($h.FullName)

# 시험 오브젝트 + 컴포넌트, 값 하나 바꿔 두기
M scene_new @{ force = $true } | Out-Null
M object_create @{ kind = "cube"; name = "HotReload_Cube" } | Out-Null
M component_add @{ id = "HotReload_Cube"; type = $Component } | Out-Null
M play_start | Out-Null
Start-Sleep -Milliseconds 500
try {
    # 1) 새 속성 + 새 가상 함수 (vtable 모양이 바뀜: 첫 가상 함수 앞에 슬롯 추가) — 교체된 객체·CDO 가 새 DLL vtable 을 쓰는지
    $utf8 = [Text.UTF8Encoding]::new($false)
    $h2 = $hText -replace "(CE_CLASS\($Component, [^\)]*\)\r?\npublic:)", "`$1`r`n    float hotReloadProbe = 7.5f; // 시험용`r`n    float hotReloadVirtual = 0.0f; // 시험용`r`n    virtual float HotReloadProbeValue() const { return 42.0f; } // 시험용"
    $cpp2 = $cppText -replace "(CE_IMPLEMENT_CLASS\($Component, [^\)]*\)\r?\n\{)", "`$1`r`n    type.Property(&$($Component)::hotReloadProbe, `"hotReloadProbe`", `"시험`");`r`n    type.Property(&$($Component)::hotReloadVirtual, `"hotReloadVirtual`", `"시험`");"
    $hasTick = $cpp2 -match "void $Component::Tick\(float \w+\)\r?\n\{"
    if ($hasTick) { $cpp2 = $cpp2 -replace "(void $Component::Tick\(float \w+\)\r?\n\{)", "`$1`r`n    hotReloadVirtual = HotReloadProbeValue();" }
    [IO.File]::WriteAllText($h.FullName, $h2, $utf8); [IO.File]::WriteAllText($cpp.FullName, $cpp2, $utf8)
    $n = (M hot_reload_status).finishedCompiles
    M hot_reload | Out-Null
    $s = WaitCompile $n
    Check ($s.lastOk) "속성 추가 컴파일 성공 ($([math]::Round($s.lastBuildSeconds, 1))초)"
    Check ($s.lastReplacedComponents -ge 1) "PIE 컴포넌트 교체 $($s.lastReplacedComponents)개"
    $o = M object_get @{ id = "HotReload_Cube" }
    $c = $o.components | Where-Object { $_.type -eq $Component }
    Check ($c.hotReloadProbe -eq 7.5) "새 속성 hotReloadProbe = $($c.hotReloadProbe)"
    $v = $s.vtables
    Check ($v.instances -ge 1 -and $v.stale -eq 0) "교체된 컴포넌트 vtable 이 새 DLL ($($v.instances)개, 낡음 $($v.stale))"
    Check ($v.cdos -ge 1 -and $v.staleCdos -eq 0) "CDO vtable 이 새 DLL ($($v.cdos)개, 낡음 $($v.staleCdos))"
    if ($hasTick) {
        Start-Sleep -Milliseconds 300
        $o = M object_get @{ id = "HotReload_Cube" }
        $c = $o.components | Where-Object { $_.type -eq $Component }
        Check ($c.hotReloadVirtual -eq 42) "새 가상 함수 호출 (PIE Tick → HotReloadProbeValue = $($c.hotReloadVirtual))"
    }

    # 2) 컴파일 오류 → 이전 코드 유지
    [IO.File]::WriteAllText($cpp.FullName, $cpp2 + "`r`nstatic int hotReloadBroken = UNDECLARED_SYMBOL;`r`n", $utf8)
    $n = $s.finishedCompiles
    M hot_reload | Out-Null
    $s = WaitCompile $n
    Check (-not $s.lastOk -and $s.message -like "*UNDECLARED_SYMBOL*") "컴파일 오류 보고 (첫 오류 줄 포함)"
    $o = M object_get @{ id = "HotReload_Cube" }
    Check (($o.components | Where-Object { $_.type -eq $Component }) -ne $null) "실패 후에도 컴포넌트 유지"
} finally {
    # 3) 원래 소스로
    [IO.File]::WriteAllText($h.FullName, $hText, [Text.UTF8Encoding]::new($false)); [IO.File]::WriteAllText($cpp.FullName, $cppText, [Text.UTF8Encoding]::new($false))
    $n = (M hot_reload_status).finishedCompiles
    M hot_reload | Out-Null
    $s = WaitCompile $n
    Check ($s.lastOk) "원래 소스로 되돌려 컴파일"
    $v = M hot_reload_verify
    Check ($v.stale -eq 0 -and $v.staleCdos -eq 0) "되돌린 뒤 vtable 점검 (컴포넌트 $($v.instances)개 · CDO $($v.cdos)개 모두 새 DLL)"
    M play_stop | Out-Null
    M scene_new @{ force = $true } | Out-Null
}
if ($fail) { "실패 $fail 개"; exit 1 } else { "핫 리로드 시험 모두 통과" }
