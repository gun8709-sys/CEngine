param([int]$Port = 8765, [string]$Out = "$PSScriptRoot/../../build/videos/gc_tools")
# GC 조사 도구 시연 영상 — 에디터 MCP·콘솔로 실제 명령을 실행하고, 그 출력을 한국어 자막 화면으로 만들어 mp4 로 잇는다.
# (GC 는 화면에 보이는 것이 없어 결과 글자를 그대로 보여 준다. 데스크톱 캡처가 필요 없다.) 새 씬을 만든다.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function Call([string]$tool, $argsObj = @{}) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $o = & $mcp $tool $json -Port $Port | Out-String
    if ($o.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $o" }
    return $o
}
function Con([string]$cmd) { return ((Call console_exec @{ command = $cmd } | ConvertFrom-Json).output).TrimEnd() }
function Wait-Until([scriptblock]$cond, [int]$ms = 8000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 200 }
    return $false
}
function Play-And([scriptblock]$during) {
    Call play_start | Out-Null
    Wait-Until { (Call editor_get_state | ConvertFrom-Json).playingInEditor } | Out-Null
    Start-Sleep -Milliseconds 300
    & $during
    Call play_stop | Out-Null
    Wait-Until { -not (Call editor_get_state | ConvertFrom-Json).playingInEditor } | Out-Null
}
$ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
if (-not $ffmpeg) { $ffmpeg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName }
if (-not $ffmpeg) { throw "ffmpeg 을 찾지 못했습니다" }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$slides = Join-Path $Out "slides"
Remove-Item -Recurse -Force $slides -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $slides | Out-Null

# ── 장면 준비: 스프라이트 하나 (텍스처를 속성으로 잡는다) ──
Call scene_new @{ force = $true } | Out-Null
$assets = Call asset_list | ConvertFrom-Json
$tiles = ($assets | Where-Object { $_.name -eq "Tiles" -and $_.type -eq "texture" } | Select-Object -First 1).guid
if (-not $tiles) { throw "Tiles 텍스처가 없습니다 (tools/2d/make_demo_sprites.ps1 → asset_import)" }
Call object_create @{ kind = "sprite"; name = "Hero"; position = @(0, 0, 0) } | Out-Null
Call component_set_properties @{ id = "Hero"; component = "SpriteRenderer"; properties = @{ texture = $tiles } } | Out-Null
Wait-Until { (& $mcp gc_why (@{ id = "asset:$tiles" } | ConvertTo-Json -Compress) -Port $Port | Out-String) -like "*reachable*" } | Out-Null

$list = @()
function Slide([string]$title, [string]$cmd, [string]$body, [double]$sec) {
    $script:list += [pscustomobject]@{ title = $title; cmd = $cmd; body = $body; sec = $sec }
}
Slide "GC 조사 도구 — 무엇이 메모리에 남아 있고, 왜 남아 있나" "" "1) gc.list   타입별 개수 · 소유 · 추정 크기`n2) gc.why    루트에서 대상까지 참조 경로`n3) 애셋 캐시 메모리 예산 → GC 앞당김`n4) PIE 를 멈추면 누수 자동 검사" 4
Slide "타입별 집계 (UE obj list 대응)" "gc.list" (Con "gc.list") 6
Slide "왜 살아 있나 — 텍스처는 스프라이트 컴포넌트의 texture 속성이 잡고 있다" "gc.why Tiles 의 GUID" (Con "gc.why $tiles") 6
# 메모리 예산
Call gc_config @{ intervalSeconds = 3600 } | Out-Null
$before = (Call gc_stats | ConvertFrom-Json).pressureCycles
Call gc_config @{ cacheBudgetMB = 0.001 } | Out-Null
Wait-Until { (Call gc_stats | ConvertFrom-Json).pressureCycles -gt $before } | Out-Null
Wait-Until { (Call gc_stats | ConvertFrom-Json).phase -eq "idle" } 4000 | Out-Null
$log = (Call log_get @{ category = "GC" } | ConvertFrom-Json) | Select-Object -Last 3
Slide "애셋 캐시가 예산을 넘으면 60초 주기를 기다리지 않고 GC 를 앞당긴다" "gc.config cacheBudgetMB=0.001 (시연용 아주 작은 예산) → 로그" (($log -join "`n") + "`n`n" + (Con "gc.stats")) 7
Call gc_config @{ cacheBudgetMB = 512; intervalSeconds = 60 } | Out-Null
# PIE 누수 검사
Play-And {}
Slide "PIE 를 멈추면 누수 자동 검사 — 정상 플레이는 0개" "▶ 플레이 → ■ 정지 → gc.leaks" (Con "gc.leaks") 4
Play-And { Call gc_leaks @{ makeTestLeak = $true } | Out-Null }
Slide "플레이 중 루트에 붙여 놓고 놓아주지 않은 오브젝트 → 경고와 루트 경로" "▶ 플레이 (시험용 누수) → ■ 정지 → gc.leaks" (Con "gc.leaks") 6
Call gc_leaks @{ clearTestLeaks = $true } | Out-Null
Slide "놓아준 뒤 다시 검사 → 0개" "gc.leaks run" (Con "gc.leaks true") 4
Call scene_new @{ force = $true } | Out-Null

# ── 화면 만들기 (1600x900, 맑은 고딕) ──
$font = "C\:/Windows/Fonts/malgunbd.ttf"
$fontR = "C\:/Windows/Fonts/malgun.ttf"
$concat = @()
$i = 0
foreach ($s in $list) {
    $base = Join-Path $slides ("s{0:D2}" -f $i)
    [IO.File]::WriteAllText("$base.title.txt", $s.title, [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText("$base.cmd.txt", $(if ($s.cmd) { "> " + $s.cmd } else { " " }), [Text.UTF8Encoding]::new($false))
    # 긴 줄은 자른다 (화면 폭)
    $body = ($s.body -split "`n" | Select-Object -First 16 | ForEach-Object { if ($_.Length -gt 92) { $_.Substring(0, 92) + "…" } else { $_ } }) -join "`n"
    [IO.File]::WriteAllText("$base.body.txt", $body, [Text.UTF8Encoding]::new($false))
    $esc = { param($p) ($p -replace '\\', '/') -replace ':', '\:' }
    $vf = "drawbox=x=0:y=0:w=iw:h=110:color=0x1e3a5f:t=fill," +
          "drawtext=textfile='$(& $esc "$base.title.txt")':fontfile='$font':expansion=none:fontsize=36:fontcolor=white:x=40:y=36," +
          "drawtext=textfile='$(& $esc "$base.cmd.txt")':fontfile='$font':expansion=none:fontsize=28:fontcolor=0xffd060:x=40:y=140," +
          "drawtext=textfile='$(& $esc "$base.body.txt")':fontfile='$fontR':expansion=none:fontsize=24:fontcolor=0xe8e8e8:line_spacing=10:x=40:y=200"
    & $ffmpeg -y -loglevel error -f lavfi -i "color=c=0x16181d:s=1600x900" -frames:v 1 -vf $vf "$base.png"
    $concat += "file '$(("$base.png") -replace '\\', '/')'"
    $concat += "duration $($s.sec)"
    $i++
}
$concat += "file '$((Join-Path $slides ("s{0:D2}.png" -f ($i - 1))) -replace '\\', '/')'"
[IO.File]::WriteAllLines((Join-Path $slides "list.txt"), $concat, [Text.UTF8Encoding]::new($false))
$mp4 = Join-Path $Out "gc_tools_demo.mp4"
& $ffmpeg -y -loglevel error -f concat -safe 0 -i (Join-Path $slides "list.txt") -vf "fps=30,format=yuv420p" -c:v libx264 -crf 20 $mp4
"영상: $mp4 (화면 $($list.Count)장)"
