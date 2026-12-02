param([int]$Port = 8765)
# GC 조사 도구 자동 시험 — 에디터가 켜져 있어야 한다. 새 씬을 만들고 끝나면 다시 새 씬으로 둔다 (저장 안 한 변경은 버려짐).
#   · gc_objects 집계 · gc_why 참조 경로 (오브젝트 자신 / 컴포넌트 속성으로 잡힌 애셋 / asset: 접두어 / componentIndex)
#   · 애셋 캐시 메모리 예산 → GC 앞당김 (계속 돌지 않는지)
#   · PIE 누수 검사 (깨끗한 플레이·씬을 다시 연 직후 플레이 → 0개, 시험용 누수 → 경로와 함께 보고, 놓아주면 0개,
#     플레이 중·기록 없이 run 거절, checkOnStop 끄기)
#   · 콘솔 gc.list · gc.why · gc.leaks (누수가 있어도 명령 실패로 치지 않음)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function Call([string]$tool, $argsObj = @{}) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $out = & $mcp $tool $json -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
function TryCall([string]$tool, $argsObj = @{}) { return (& $mcp $tool ($argsObj | ConvertTo-Json -Depth 10 -Compress) -Port $Port | Out-String) }
$script:fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function Wait-Until([scriptblock]$cond, [int]$ms = 8000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 200 }
    return $false
}
function Play-And([scriptblock]$during) {
    Call play_start | Out-Null
    if (-not (Wait-Until { (Call editor_get_state | ConvertFrom-Json).playingInEditor })) { throw "PIE 가 시작되지 않음" }
    Start-Sleep -Milliseconds 300
    & $during
    Call play_stop | Out-Null
    if (-not (Wait-Until { -not (Call editor_get_state | ConvertFrom-Json).playingInEditor })) { throw "PIE 가 멈추지 않음" }
}

$saved = (Call gc_stats | ConvertFrom-Json).config
try {
    Call scene_new @{ force = $true } | Out-Null
    $assets = Call asset_list | ConvertFrom-Json
    $src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
    if (-not ($assets | Where-Object { $_.name -eq "Tiles" -and $_.type -eq "texture" })) {
        Call asset_import @{ paths = @("$src/Tiles.png") } | Out-Null
        $assets = Call asset_list | ConvertFrom-Json
    }
    $tiles = ($assets | Where-Object { $_.name -eq "Tiles" -and $_.type -eq "texture" } | Select-Object -First 1).guid
    Call object_create @{ kind = "sprite"; name = "GcSprite"; position = @(0, 0, 0) } | Out-Null
    Call component_set_properties @{ id = "GcSprite"; component = "SpriteRenderer"; properties = @{ texture = $tiles } } | Out-Null
    # 텍스처가 캐시에 올라올 때까지 (그려야 불러온다)
    $cached = Wait-Until { (TryCall gc_why @{ id = "asset:$tiles" }) -like "*reachable*" }
    Check $cached "스프라이트 텍스처가 캐시에 올라옴"

    "[1] 상태·집계"
    $s = Call gc_stats | ConvertFrom-Json
    Check ($s.config.cacheBudgetMB -gt 0) "애셋 캐시 예산 켜짐 ($($s.config.cacheBudgetMB)MB, 기본 512 — CE_GC 로 바꿀 수 있음)"
    $o = Call gc_objects @{ filter = "GameObject" } | ConvertFrom-Json
    $go = $o.types | Where-Object { $_.type -eq "GameObject" }
    $sceneCount = (Call scene_list_objects | ConvertFrom-Json).Count
    Check ($go -and $go.count -ge $sceneCount) "GameObject 집계 $($go.count) ≥ 씬 오브젝트 $sceneCount"
    Check ($o.total -gt $go.count) "전체 오브젝트 $($o.total) 개"
    $tex = (Call gc_objects @{ filter = "TextureAsset" } | ConvertFrom-Json).types | Where-Object { $_.type -eq "TextureAsset" }
    Check ($tex -and $tex.cache -ge 1 -and $tex.bytes -gt 0) "캐시에 든 텍스처와 추정 크기 ($($tex.cache)개, $($tex.bytes) 바이트)"

    "[2] 왜 살아 있나"
    $w = Call gc_why @{ id = "GcSprite" } | ConvertFrom-Json
    Check ($w.reachable -and $w.path.Count -eq 1 -and $w.path[0].via -like "C++ 소유*") "오브젝트 자신은 C++ 소유 루트 ($($w.text))"
    $w = Call gc_why @{ id = $tiles } | ConvertFrom-Json
    Check ($w.reachable -and $w.text -like "*SpriteRenderer*속성 texture*") "텍스처는 스프라이트 컴포넌트의 texture 속성으로 ($($w.text))"
    $w = Call gc_why @{ id = "GcSprite"; component = "SpriteRenderer" } | ConvertFrom-Json
    Check ($w.target -like "SpriteRenderer*GcSprite*") "컴포넌트 타입 지정 ($($w.target))"
    $w = Call gc_why @{ id = "GcSprite"; componentIndex = 0 } | ConvertFrom-Json
    Check ($w.target -like "*GcSprite*") "componentIndex 지정 ($($w.target))"
    # 오브젝트와 애셋 이름이 겹치면 오브젝트가 먼저, asset: 접두어로 애셋
    Call object_create @{ kind = "empty"; name = "Tiles" } | Out-Null
    $w = Call gc_why @{ id = "Tiles" } | ConvertFrom-Json
    Check ($w.target -like "GameObject*Tiles*") "이름이 겹치면 오브젝트 ($($w.target))"
    $w = Call gc_why @{ id = "asset:Tiles" } | ConvertFrom-Json
    Check ($w.target -like "TextureAsset*Tiles*") "asset: 접두어 → 애셋 ($($w.target))"
    Call object_delete @{ id = "Tiles" } | Out-Null
    Check ((TryCall gc_why @{ id = "없는것_xyz" }) -like "*찾지 못했*") "없는 대상 → 오류"
    Check ((TryCall gc_why @{ id = "GcSprite"; componentIndex = 99 }) -like "*범위 밖*") "componentIndex 범위 밖 → 오류"

    "[3] 애셋 캐시 메모리 예산"
    Call gc_config @{ intervalSeconds = 3600 } | Out-Null # 정기 주기가 끼어들지 않게
    Call gc_collect | Out-Null
    $before = (Call gc_stats | ConvertFrom-Json).pressureCycles
    Call gc_config @{ cacheBudgetMB = 0.001 } | Out-Null
    $ok = Wait-Until { (Call gc_stats | ConvertFrom-Json).pressureCycles -gt $before }
    Check $ok "예산을 넘으면 GC 를 앞당김"
    Wait-Until { (Call gc_stats | ConvertFrom-Json).phase -eq "idle" } 4000 | Out-Null
    $s = Call gc_stats | ConvertFrom-Json
    Check ($s.lastTrigger -eq "메모리") "지난 주기 까닭 = 메모리 ($($s.lastTrigger))"
    Check ($s.cacheBytes -gt 0) "캐시 크기 측정 $($s.cacheBytes) 바이트"
    $mid = $s.pressureCycles
    Start-Sleep -Seconds 4
    $after = (Call gc_stats | ConvertFrom-Json).pressureCycles
    Check (($after - $mid) -eq 0) "닿는 애셋 때문에 예산을 계속 넘어도 매초 다시 돌지 않음 (4초 동안 +$($after - $mid))"
    Call gc_config @{ cacheBudgetMB = $saved.cacheBudgetMB; intervalSeconds = $saved.intervalSeconds } | Out-Null

    "[4] PIE 누수 검사"
    $l0 = Call gc_leaks | ConvertFrom-Json
    if (-not $l0.ran) { Check ((TryCall gc_leaks @{ run = $true }) -like "*멈춘 적이 없*") "PIE 기록 없이 run → 거절" }
    Play-And {}
    $l = Call gc_leaks | ConvertFrom-Json
    Check ($l.ran -and $l.count -eq 0) "깨끗한 플레이 → 누수 0개 (지금 $($l.count): $($l.leaks -join ' / '))"
    # 씬을 저장하고 다시 연 직후 바로 플레이 (플레이 월드 복제가 처음 쓰는 CDO 를 만들어도 누수로 치지 않음)
    $tmp = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Saved\ce_gc_test.scene")) -replace "\\", "/"
    Call scene_save @{ path = $tmp } | Out-Null
    Call scene_open @{ path = $tmp; force = $true } | Out-Null
    Play-And {}
    $l = Call gc_leaks | ConvertFrom-Json
    Check ($l.count -eq 0) "씬을 다시 연 직후 플레이 → 누수 0개 (지금 $($l.count): $($l.leaks -join ' / '))"
    $mark1 = $l.pieBirthMark
    Play-And {
        Call gc_leaks @{ makeTestLeak = $true } | Out-Null
        Check ((TryCall gc_leaks @{ run = $true }) -like "*플레이 중*") "플레이 중 run → 거절"
    }
    $l = Call gc_leaks | ConvertFrom-Json
    Check ($l.pieBirthMark -gt $mark1) "새 PIE 의 검사 결과 (시작 순번 $mark1 → $($l.pieBirthMark))"
    Check ($l.count -eq 1) "시험용 누수 1개 보고 (지금 $($l.count))"
    Check ($l.leaks[0] -like "*GcTestNode*AddToRoot*") "경로에 AddToRoot 표시 ($($l.leaks[0]))"
    $log = Call log_get @{ category = "GC" } 2>$null
    Check ($log -like "*PIE 누수 의심*") "로그에 경고"
    $c = Call console_exec @{ command = "gc.leaks" } | ConvertFrom-Json
    Check ($c.ok -and $c.output -like "*누수 의심 1개*GcTestNode*") "콘솔 gc.leaks — 누수가 있어도 명령은 성공"
    Call gc_leaks @{ clearTestLeaks = $true } | Out-Null
    $l = Call gc_leaks @{ run = $true } | ConvertFrom-Json
    Check ($l.count -eq 0) "놓아준 뒤 다시 검사 → 0개"
    # 자동 검사 끄기: 멈춰도 결과가 바뀌지 않는다
    Call gc_leaks @{ checkOnStop = $false } | Out-Null
    Play-And { Call gc_leaks @{ makeTestLeak = $true } | Out-Null }
    $l = Call gc_leaks | ConvertFrom-Json
    Check ($l.count -eq 0 -and $l.checkOnStop -eq $false) "checkOnStop=false → 자동 검사 안 함"
    $l = Call gc_leaks @{ run = $true; checkOnStop = $true } | ConvertFrom-Json
    Check ($l.count -eq 1) "끈 동안의 플레이도 run 으로 검사 → 1개"
    Call gc_leaks @{ clearTestLeaks = $true } | Out-Null
    Check ((TryCall gc_leaks @{ checkOnStop = "네" }) -like "*true/false*") "checkOnStop 형식 오류 → 한국어 오류"

    "[5] 콘솔"
    $c = (Call console_exec @{ command = "gc.list Texture" } | ConvertFrom-Json).output
    Check ($c -like "*TextureAsset*합계*") "gc.list"
    $c = (Call console_exec @{ command = "gc.why $tiles" } | ConvertFrom-Json).output
    Check ($c -like "*속성 texture*") "gc.why"
    $c = (Call console_exec @{ command = "gc.stats" } | ConvertFrom-Json).output
    Check ($c -like "*애셋 캐시*예산*") "gc.stats 에 캐시 크기"

    "[6] 기존 자체 시험"
    $t = Call gc_selftest | ConvertFrom-Json
    Check $t.ok "gc_selftest"
}
finally {
    # 실패해도 설정·시험용 누수를 되돌린다
    & $mcp gc_config (@{ cacheBudgetMB = $saved.cacheBudgetMB; intervalSeconds = $saved.intervalSeconds } | ConvertTo-Json -Compress) -Port $Port | Out-Null
    & $mcp gc_leaks '{"clearTestLeaks":true,"checkOnStop":true}' -Port $Port | Out-Null
    & $mcp scene_new '{"force":true}' -Port $Port | Out-Null
}
if ($script:fail -eq 0) { "GC 조사 도구 시험: 모두 통과" } else { "GC 조사 도구 시험: 실패 $($script:fail)건"; exit 1 }
