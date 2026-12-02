param([int]$Port = 8765, [string]$Out = "$PSScriptRoot/../../build/videos/fps_platform")
# 1인칭 컨트롤러의 움직이는 발판 시연 영상.
# 에디터 MCP 로 장면을 만들고 PIE 에서 가상 입력으로 플레이어를 움직인다.
# 영상은 record_start/record_stop(target=viewport) 으로 부드럽게 녹화하고, 위치는 시각을 붙여 따로 표본한다.
# 자막·수치는 표본 시각에 맞춰 ASS 자막으로 만들어 ffmpeg 한 번에 입힌다.
# 각 구간은 결과를 수치로 검증하고, 하나라도 어긋나면 예외를 던져 영상을 만들지 않는다.
# 화면이 잠겨 있어도 된다 (데스크톱 캡처 안 씀). 새 씬을 만든다 (저장 안 한 변경은 버려짐, 씬은 저장하지 않는다).
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$ErrorActionPreference = "Stop"
$ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
if (-not $ffmpeg) { $ffmpeg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName }
if (-not $ffmpeg) { throw "ffmpeg 을 찾지 못했습니다" }

# ── MCP 직접 호출 (표본마다 부르므로 powershell 을 새로 띄우지 않는다). JSON-RPC id 는 호출마다 증가 ──
$url = "http://127.0.0.1:$Port/mcp"
$script:rpcId = 0
function Post($obj) {
    $body = [Text.Encoding]::UTF8.GetBytes(($obj | ConvertTo-Json -Depth 20 -Compress))
    $r = Invoke-WebRequest -Uri $url -Method Post -Body $body -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 90
    if ($r.Content -is [byte[]]) { return [Text.Encoding]::UTF8.GetString($r.Content) }
    return [Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray())
}
Post @{ jsonrpc = "2.0"; id = ($script:rpcId++); method = "initialize"; params = @{ protocolVersion = "2025-06-18"; capabilities = @{}; clientInfo = @{ name = "record_fps_platform_demo"; version = "2" } } } | Out-Null
Post @{ jsonrpc = "2.0"; method = "notifications/initialized" } | Out-Null
function Call([string]$tool, $a = @{}) {
    $res = Post @{ jsonrpc = "2.0"; id = (++$script:rpcId); method = "tools/call"; params = @{ name = $tool; arguments = $a } } | ConvertFrom-Json
    if ($res.error) { throw "$tool 실패: $($res.error.message)" }
    if ($res.result.isError) { throw "$tool 실패: $(($res.result.content | Where-Object type -eq 'text').text)" }
    $t = ($res.result.content | Where-Object type -eq "text" | Select-Object -First 1).text
    if ($t -and ($t.TrimStart().StartsWith("{") -or $t.TrimStart().StartsWith("["))) { return $t | ConvertFrom-Json }
    return $t
}
function Wait-Until([scriptblock]$cond, [int]$ms = 8000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 100 }
    return $false
}

# ── 장면 만들기 ──
function Make([string]$kind, [string]$name, $pos, $scale, $color) {
    Call object_create @{ kind = $kind; name = $name; position = $pos } | Out-Null
    $p = @{ position = $pos }
    if ($scale) { $p.scale = $scale }
    Call object_set_properties @{ id = $name; properties = $p } | Out-Null
    if ($color) { Call component_set_properties @{ id = $name; component = "MeshRenderer"; properties = @{ color = $color } } | Out-Null }
}
function Osc([string]$name, $amp, [double]$freq) {
    Call component_add @{ id = $name; type = "Oscillator"; properties = @{ amplitude = $amp; frequency = $freq } } | Out-Null
}
$platW = 3.0; $platH = 0.5          # 발판 가로(x, z)·두께
$half = $platW / 2
$vX = -3.0; $vTopBase = 1.5; $vAmp = 1.0; $vFreq = 0.25   # 올라가는 발판: 윗면이 0.5 ~ 2.5 m 를 오간다
$hX = 2.0;  $hTop = 1.0;     $hAmp = 1.5; $hFreq = 0.2    # 옆으로 가는 발판: 중심 x 가 0.5 ~ 3.5 m 를 오간다
$rX = 7.8;  $rTop = 1.0;     $rDeg = 45.0                 # 제자리 회전 발판: 중심 x 7.8, 초당 45도

Call scene_new @{ force = $true } | Out-Null
# 새 씬에 기본으로 들어 있는 조명·카메라는 지운다 (카메라 이름이 겹쳐 플레이어 카메라를 못 찾는다)
foreach ($o in (Call scene_list_objects | ForEach-Object { $_ })) { Call object_delete @{ id = $o.id } | Out-Null }
Make "light" "Sun" @(0, 8, 0) $null $null
Call object_set_properties @{ id = "Sun"; properties = @{ rotation = @(-50, -30, 0) } } | Out-Null
Make "plane" "Floor" @(0, 0, 0) @(40, 1, 40) @(0.42, 0.45, 0.42, 1)
Call component_set_properties @{ id = "Floor"; component = "BoxCollider"; properties = @{ center = @(0, -0.5, 0) } } | Out-Null
Make "cube" "VPlatform" @($vX, ($vTopBase - $platH / 2), 0) @($platW, $platH, $platW) @(0.30, 0.65, 0.95, 1)
Osc "VPlatform" @(0, $vAmp, 0) $vFreq
Make "cube" "HPlatform" @($hX, ($hTop - $platH / 2), 0) @($platW, $platH, $platW) @(0.95, 0.60, 0.25, 1)
Osc "HPlatform" @($hAmp, 0, 0) $hFreq
Make "cube" "RPlatform" @($rX, ($rTop - $platH / 2), 0) @($platW, $platH, $platW) @(0.55, 0.85, 0.45, 1)
Call component_add @{ id = "RPlatform"; type = "Rotator"; properties = @{ degreesPerSecond = @(0, $rDeg, 0) } } | Out-Null
# 점프 구간용 기준 표지: 이륙 지점의 x 에 세워 두는 노란 기둥 (속도 상속이 없었다면 플레이어가 떨어질 자리). 처음엔 멀리 숨겨 둔다
Make "cube" "GhostPole" @(0, -50, 0) @(0.06, 4.0, 0.06) @(1.0, 0.9, 0.1, 1)
Call component_remove @{ id = "GhostPole"; component = "BoxCollider" } | Out-Null
# 플레이어: 첫 시작은 올라가는 발판 위 (살짝 위에서 떨어져 선다)
Call object_create @{ kind = "player"; name = "Player"; position = @($vX, ($vTopBase + 0.3), 0) } | Out-Null
Call object_set_properties @{ id = "Player"; properties = @{ position = @($vX, ($vTopBase + 0.3), 0) } } | Out-Null
# 1인칭 카메라는 끄고(primary=false), 몸을 보이게 할 큐브 자식(충돌체 없음)을 단다
Call component_set_properties @{ id = "Main Camera"; component = "CameraComponent"; properties = @{ primary = $false } } | Out-Null
Call object_create @{ kind = "cube"; name = "PlayerBody"; parent = "Player"; position = @(0, 0.9, 0) } | Out-Null
Call component_remove @{ id = "PlayerBody"; component = "BoxCollider" } | Out-Null
Call object_set_properties @{ id = "PlayerBody"; properties = @{ position = @(0, 0.9, 0); scale = @(0.6, 1.8, 0.6) } } | Out-Null
Call component_set_properties @{ id = "PlayerBody"; component = "MeshRenderer"; properties = @{ color = @(0.95, 0.25, 0.25, 1) } } | Out-Null
# 관전 카메라: 플레이어와 발판이 함께 보이는 고정 시점
Call object_create @{ kind = "camera"; name = "Spectator"; position = @(2.6, 3.0, 11.5) } | Out-Null
Call object_set_properties @{ id = "Spectator"; properties = @{ position = @(2.6, 3.0, 11.5); rotation = @(-9, 0, 0) } } | Out-Null

# ── 준비: 출력·임시 폴더 ──
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$proj = (Call project_get).projectDir
$tmpRel = "Saved/fps_platform_cap"
$tmpAbs = Join-Path $proj $tmpRel
Remove-Item -Recurse -Force $tmpAbs -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $tmpAbs | Out-Null
$rawRel = "$tmpRel/raw.mp4"
$rawAbs = Join-Path $proj $rawRel

# ── 표본 모으기: 시각(초)은 스톱워치 기준, 나중에 영상 시각으로 환산한다 ──
$script:list = New-Object System.Collections.ArrayList
$script:sw = [Diagnostics.Stopwatch]::StartNew()
$script:seg = ""
function Vec($o, [string]$k) { $a = $o.$k; return @([double]$a[0], [double]$a[1], [double]$a[2]) }
# 발 밑 발판 판정: 윗면 높이 ±0.08 m 이내이고 XZ 가 발판 안이면 그 발판 위에 서 있는 것
function StandingOn($pl, $v, $h, $r) {
    $c = @(@{ n = "V"; p = $v; top = $v[1] + $platH / 2 }, @{ n = "H"; p = $h; top = $h[1] + $platH / 2 }, @{ n = "R"; p = $r; top = $r[1] + $platH / 2 })
    foreach ($e in $c) {
        if ([Math]::Abs($pl[1] - $e.top) -lt 0.08 -and [Math]::Abs($pl[0] - $e.p[0]) -lt $half -and [Math]::Abs($pl[2] - $e.p[2]) -lt $half) { return $e }
    }
    return $null
}
function Sample {
    $t0 = $script:sw.Elapsed.TotalSeconds
    $pl = Vec (Call object_get @{ id = "Player" }) "position"
    $vo = Call object_get @{ id = "VPlatform" }; $v = Vec $vo "position"
    $ho = Call object_get @{ id = "HPlatform" }; $h = Vec $ho "position"
    $ro = Call object_get @{ id = "RPlatform" }; $r = Vec $ro "position"
    $t1 = $script:sw.Elapsed.TotalSeconds
    $on = StandingOn $pl $v $h $r
    $s = [pscustomobject]@{ t = ($t0 + $t1) / 2; seg = $script:seg; pl = $pl; v = $v; h = $h; r = $r; rotY = [double]($ro.rotation[1])
                            on = if ($on) { $on.n } else { "" }; gap = if ($on) { $pl[1] - $on.top } else { [double]::NaN }; vx = 0.0; hv = 0.0; extra = "" }
    $n = $script:list.Count
    if ($n -gt 0) {
        $p = $script:list[$n - 1]; $dt = $s.t - $p.t
        if ($dt -gt 0.001) { $s.vx = ($pl[0] - $p.pl[0]) / $dt; $s.hv = ($h[0] - $p.h[0]) / $dt }
    }
    [void]$script:list.Add($s)
    return $s
}
# 조건이 참이 될 때까지(또는 최대 maxSec) 표본한다. until 이 없으면 sec 초 동안. 시간 초과는 오류로 친다 (until 이 있을 때)
function Run([string]$seg, [double]$sec, [scriptblock]$until = $null, [double]$maxSec = 15) {
    $script:seg = $seg
    $t0 = $script:sw.Elapsed.TotalSeconds
    while ($true) {
        $s = Sample
        $el = $script:sw.Elapsed.TotalSeconds - $t0
        if ($until) {
            if (& $until $s) { return $s }
            if ($el -gt $maxSec) { throw "구간 '$seg' 에서 $maxSec 초 안에 조건을 만족하지 못했습니다" }
        } elseif ($el -ge $sec) { return $s }
    }
}
function Check([bool]$ok, [string]$msg) { if (-not $ok) { throw "검증 실패: $msg" }; Write-Host "  통과: $msg" }

$result = @{}
$videoOk = $false
$recSec = 0.0; $swStop = 0.0
try {
    Call play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null
    if (-not (Wait-Until { (Call editor_get_state).playingInEditor })) { throw "플레이가 시작되지 않았습니다" }
    Start-Sleep -Milliseconds 600
    Call input_release_all | Out-Null
    Call record_start @{ target = "viewport"; path = $rawRel; fps = 30 } | Out-Null
    $script:sw.Restart()

    # 1) 올라가는 발판 위에 서 있기 (한 주기 4초 이상) — 발이 발판 윗면에 붙어 함께 오르내린다
    $s = Run "올라가는 발판: 위에 서서 함께 이동" 7.0
    $seg1 = @($script:list | Where-Object { $_.seg -like "올라가는*" -and $_.t -gt 1.0 })
    $maxGap = ($seg1 | ForEach-Object { [Math]::Abs($_.gap) } | Measure-Object -Maximum).Maximum
    $vrange = ($seg1 | ForEach-Object { $_.v[1] } | Measure-Object -Minimum -Maximum)
    Check (@($seg1 | Where-Object { $_.on -ne "V" }).Count -eq 0) "1구간 내내 올라가는 발판 위 (발-윗면 최대 차이 $([Math]::Round($maxGap, 3)) m)"
    Check (($vrange.Maximum - $vrange.Minimum) -gt 1.0) "발판이 $([Math]::Round($vrange.Maximum - $vrange.Minimum, 2)) m 오르내림 (플레이어가 함께 이동)"
    $result.seg1 = "최대 발-윗면 차이 $([Math]::Round($maxGap, 3)) m, 발판 이동폭 $([Math]::Round($vrange.Maximum - $vrange.Minimum, 2)) m"
    # 발판 오른쪽 끝으로 걸어 가기 (오르내리는 중에도 옆으로 밀리지 않고 걷는 방향만 움직인다)
    Call input_key @{ key = "D"; action = "down" } | Out-Null
    Run "올라가는 발판: 위에 서서 함께 이동" 0 { param($s) $s.pl[0] -gt -2.4 } 3 | Out-Null
    Call input_key @{ key = "D"; action = "up" } | Out-Null
    Run "올라가는 발판: 위에 서서 함께 이동" 1.2 | Out-Null

    # 2) 옆으로 움직이는 발판이 가까워지고 올라가는 발판이 충분히 높아지면 건너 간다
    Run "옆 발판이 가까워지면 건너 간다" 0 { param($s) ($s.h[0] - $half -lt -0.6) -and ($s.v[1] + $platH / 2 -gt 1.0) } 16 | Out-Null
    Call input_key @{ key = "D"; action = "down" } | Out-Null
    Run "옆 발판이 가까워지면 건너 간다" 0 { param($s) $s.on -eq "H" -and $s.pl[0] -gt ($s.h[0] - 0.9) } 5 | Out-Null
    Call input_key @{ key = "D"; action = "up" } | Out-Null
    Run "옆으로 움직이는 발판: 따라 이동" 1.0 | Out-Null
    # 건넌 결과 검증: 옆 발판 윗면에 서 있고(차이 0.05 m 미만) XZ 가 발판 안
    $s = $script:list[$script:list.Count - 1]
    Check ($s.on -eq "H" -and [Math]::Abs($s.pl[1] - ($s.h[1] + $platH / 2)) -lt 0.05) ("건넌 뒤 옆 발판 윗면 위 (발-윗면 차이 {0:0.000} m, 발 Y {1:0.00}, 윗면 Y {2:0.00})" -f ($s.pl[1] - $s.h[1] - $platH / 2), $s.pl[1], ($s.h[1] + $platH / 2))
    Check ([Math]::Abs($s.pl[0] - $s.h[0]) -lt $half -and [Math]::Abs($s.pl[2] - $s.h[2]) -lt $half) ("건넌 뒤 XZ 가 발판 안 (dx {0:0.00}, dz {1:0.00})" -f ($s.pl[0] - $s.h[0]), ($s.pl[2] - $s.h[2]))
    $result.seg2 = "건넌 뒤 발-윗면 차이 $([Math]::Round($s.pl[1] - $s.h[1] - $platH / 2, 3)) m"

    # 3) 옆으로 움직이는 발판 위에 서 있기 (한 주기 5초) — 발판을 따라 옆으로 이동
    Run "옆으로 움직이는 발판: 따라 이동" 7.5 | Out-Null
    $seg3 = @($script:list | Where-Object { $_.seg -like "옆으로*" })
    $hr = $seg3 | ForEach-Object { $_.h[0] } | Measure-Object -Minimum -Maximum
    $off = ($seg3 | Where-Object { $_.t -gt $script:list[0].t } | ForEach-Object { [Math]::Abs($_.pl[0] - $_.h[0]) } | Measure-Object -Maximum).Maximum
    $bad3 = @($seg3 | Where-Object { $_.on -ne "H" }); $bad3 | Select-Object -First 5 | ForEach-Object { Write-Host ("  벗어난 표본 t={0:0.00} 발 {1:0.000},{2:0.000},{3:0.000} 발판 {4:0.000},{5:0.000}" -f $_.t, $_.pl[0], $_.pl[1], $_.pl[2], $_.h[0], $_.h[1]) }
    Check ($bad3.Count -eq 0) "3구간 내내 옆 발판 위 (발판 이동폭 $([Math]::Round($hr.Maximum - $hr.Minimum, 2)) m)"
    Check (($hr.Maximum - $hr.Minimum) -gt 1.5) "플레이어가 발판과 함께 $([Math]::Round($hr.Maximum - $hr.Minimum, 2)) m 이상 옆으로 이동"
    $result.seg3 = "발판 이동폭 $([Math]::Round($hr.Maximum - $hr.Minimum, 2)) m, 발판 중심과 최대 어긋남 $([Math]::Round($off, 2)) m"

    # 4) 발판이 오른쪽으로 빠르게 지날 때 제자리 점프 — 발판의 수평 속도를 이어받아 앞으로 날아간다
    Run "점프 타이밍을 기다리는 중 (발판이 오른쪽으로 빠르게 지날 때)" 0 { param($s) $s.on -eq "H" -and $s.hv -gt 1.5 } 10 | Out-Null
    $pre = $script:list[$script:list.Count - 1]
    $platSpeed = $pre.hv
    $takeX = $pre.pl[0]
    # 노란 기둥을 이륙 지점 x 에 세운다 (속도 상속이 없었다면 플레이어는 이 기둥 옆으로 떨어진다)
    Call object_set_properties @{ id = "GhostPole"; properties = @{ position = @($takeX, 2.0, 0.4) } } | Out-Null
    Call input_key @{ key = "Space"; action = "tap"; holdMs = 80 } | Out-Null
    $jumpT = $script:sw.Elapsed.TotalSeconds
    $script:seg = "발판에서 점프: 발판 속도를 이어받음"
    $air = New-Object System.Collections.ArrayList
    $landed = $false
    while ($script:sw.Elapsed.TotalSeconds - $jumpT -lt 4.0) {
        $s = Sample
        $isAir = $s.on -eq ""
        if ($isAir -and $s.pl[1] -gt $hTop + 0.1) { [void]$air.Add($s) }
        if ($air.Count -gt 0 -and -not $isAir) { $landed = $true }
        # 공중 표본에는 실시간 수평 속도를 붙인다 (이륙 직전 표본과의 차이로 계산됨)
        if ($isAir) { $s.extra = "air" }
        if ($landed -and ($script:sw.Elapsed.TotalSeconds - $jumpT) -gt 2.5) { break }
    }
    Check ($air.Count -ge 4) "공중 표본 $($air.Count) 개 확보"
    # 이륙 직후 상승 구간(처음 ~0.5 s)에서 수평 속도 평균
    $airA = @($air | Select-Object -First ([Math]::Min(6, $air.Count)))
    $airVx = ($airA | ForEach-Object { $_.vx } | Measure-Object -Average).Average
    $ratio = $airVx / $platSpeed
    Check ($ratio -ge 0.7 -and $ratio -le 1.3) ("공중 수평 속도 {0:0.00} m/s / 이륙 시 발판 속도 {1:0.00} m/s = {2:0.00} 배 (허용 0.7~1.3)" -f $airVx, $platSpeed, $ratio)
    $lastAir = $air[$air.Count - 1]
    $result.seg4 = ("공중 수평 {0:0.00} m/s, 발판 {1:0.00} m/s, 비 {2:0.00}, 이륙 X {3:0.00} -> 마지막 공중 표본 X {4:0.00} (무상속이면 이륙 X 그대로)" -f $airVx, $platSpeed, $ratio, $takeX, $lastAir.pl[0])
    # 4구간 표시값: 공중 표본마다 공중 수평 속도·발판 속도를 자막에 쓰도록 전역에 보관
    $script:jump = @{ airVx = $airVx; platSpeed = $platSpeed; takeX = $takeX; t0 = $air[0].t; t1 = $lastAir.t }
    # 착지가 끝날 때까지 조금 더 찍는다
    Run "발판에서 점프: 발판 속도를 이어받음" 1.0 | Out-Null

    # 5) 제자리 회전 발판 — 가운데에 서 있으면 끌려가지 않는다
    $script:seg = "제자리 회전 발판: 끌려가지 않음"
    Call object_set_properties @{ id = "GhostPole"; properties = @{ position = @(0, -50, 0) } } | Out-Null
    Call object_set_properties @{ id = "Player"; properties = @{ position = @($rX, ($rTop + 0.3), 0) } } | Out-Null
    $s = Run "제자리 회전 발판: 끌려가지 않음" 0.8
    $r0 = $script:list.Count
    Run "제자리 회전 발판: 끌려가지 않음" 6.0 | Out-Null
    $seg5 = @($script:list | Select-Object -Skip $r0)
    $maxD = ($seg5 | ForEach-Object { [Math]::Sqrt(($_.pl[0] - $rX) * ($_.pl[0] - $rX) + $_.pl[2] * $_.pl[2]) } | Measure-Object -Maximum).Maximum
    $rotSpan = ($seg5 | ForEach-Object { $_.rotY } | Measure-Object -Minimum -Maximum)
    Check (@($seg5 | Where-Object { $_.on -ne "R" }).Count -eq 0) "5구간 내내 회전 발판 위"
    Check ($maxD -lt 0.3) ("회전 발판 중심에서 최대 {0:0.000} m 벗어남 (허용 0.3)" -f $maxD)
    Check (($rotSpan.Maximum - $rotSpan.Minimum) -gt 20) ("발판이 실제로 회전함 (Y 각 변화 {0:0.0} 도)" -f ($rotSpan.Maximum - $rotSpan.Minimum))
    $result.seg5 = ("중심에서 최대 {0:0.000} m, 발판 회전 {1:0.0} 도" -f $maxD, ($rotSpan.Maximum - $rotSpan.Minimum))

    $swStop = $script:sw.Elapsed.TotalSeconds
    $st = Call record_stop
    $recSec = [double]$st.seconds
    Write-Host ("녹화: {0} 초, {1} 프레임, 누락 {2}" -f $st.seconds, $st.frames, $st.dropped)
    Check ([int]$st.frames -gt 100) "녹화 프레임 수 $($st.frames)"
    $videoOk = $true
}
finally {
    try { Call input_release_all | Out-Null } catch {}
    try { Call record_stop | Out-Null } catch {}
    try { Call play_stop | Out-Null } catch {}
    try { Wait-Until { -not (Call editor_get_state).playingInEditor } | Out-Null } catch {}
    try { Call scene_new @{ force = $true } | Out-Null } catch {}
    if (-not $videoOk) { Remove-Item -Recurse -Force $tmpAbs -ErrorAction SilentlyContinue }
}
if (-not $videoOk) { throw "시연 중 오류 — 영상을 만들지 않았습니다" }

try {
    # 표본 기록 (시각, 구간, 플레이어/발판 위치 등) — 수치 확인용
    $list | ForEach-Object { [pscustomobject]@{ t = [Math]::Round($_.t, 3); seg = $_.seg; on = $_.on; px = [Math]::Round($_.pl[0], 3); py = [Math]::Round($_.pl[1], 3); pz = [Math]::Round($_.pl[2], 3); vy = [Math]::Round($_.v[1], 3); hx = [Math]::Round($_.h[0], 3); hv = [Math]::Round($_.hv, 2); pvx = [Math]::Round($_.vx, 2); gap = [Math]::Round($_.gap, 3) } } | Export-Csv (Join-Path $Out "samples.csv") -NoTypeInformation -Encoding UTF8

    # 영상 시각 = 스톱워치 시각 - (정지 시각 - 녹화 길이). 녹화는 정지 시점에 끝나므로 끝을 기준으로 맞춘다
    $shift = $swStop - $recSec
    # ── ASS 자막 (표본 시각마다 수치가 바뀌고 구간마다 큰 자막이 바뀐다) ──
    $ass = New-Object System.Text.StringBuilder
    [void]$ass.AppendLine("[Script Info]"); [void]$ass.AppendLine("ScriptType: v4.00+"); [void]$ass.AppendLine("PlayResX: 1280"); [void]$ass.AppendLine("PlayResY: 720"); [void]$ass.AppendLine("WrapStyle: 2"); [void]$ass.AppendLine("")
    [void]$ass.AppendLine("[V4+ Styles]")
    [void]$ass.AppendLine("Format: Name,Fontname,Fontsize,PrimaryColour,SecondaryColour,OutlineColour,BackColour,Bold,Italic,Underline,StrikeOut,ScaleX,ScaleY,Spacing,Angle,BorderStyle,Outline,Shadow,Alignment,MarginL,MarginR,MarginV,Encoding")
    [void]$ass.AppendLine("Style: Cap,Malgun Gothic,40,&H00FFFFFF,&H00FFFFFF,&H99000000,&H99000000,-1,0,0,0,100,100,0,0,3,10,0,8,20,20,14,1")
    [void]$ass.AppendLine("Style: L1,Malgun Gothic,24,&H0060D0FF,&H0060D0FF,&H99000000,&H99000000,-1,0,0,0,100,100,0,0,3,6,0,1,20,20,44,1")
    [void]$ass.AppendLine("Style: L2,Malgun Gothic,24,&H00FFE89F,&H00FFE89F,&H99000000,&H99000000,-1,0,0,0,100,100,0,0,3,6,0,1,20,20,10,1")
    [void]$ass.AppendLine("Style: Note,Malgun Gothic,26,&H0010E8FF,&H0010E8FF,&H99000000,&H99000000,-1,0,0,0,100,100,0,0,3,8,0,8,20,20,90,1")
    [void]$ass.AppendLine("")
    [void]$ass.AppendLine("[Events]")
    [void]$ass.AppendLine("Format: Layer,Start,End,Style,Name,MarginL,MarginR,MarginV,Effect,Text")
    function AssT([double]$sec) { if ($sec -lt 0) { $sec = 0 }; $h = [int][Math]::Floor($sec / 3600); $m = [int][Math]::Floor(($sec % 3600) / 60); $s = $sec % 60; return ("{0}:{1:00}:{2:00.00}" -f $h, $m, $s) }
    function Ev([double]$a, [double]$b, [string]$style, [string]$text) { if ($b -gt $a) { [void]$ass.AppendLine("Dialogue: 0,$(AssT $a),$(AssT $b),$style,,0,0,0,,$text") } }
    $L = $list
    # 구간별 큰 자막: 같은 구간의 연속 표본을 묶는다
    $i = 0
    while ($i -lt $L.Count) {
        $j = $i; while ($j + 1 -lt $L.Count -and $L[$j + 1].seg -eq $L[$i].seg) { $j++ }
        $a = if ($i -eq 0) { 0 } else { ($L[$i - 1].t + $L[$i].t) / 2 - $shift }
        $b = if ($j + 1 -lt $L.Count) { ($L[$j].t + $L[$j + 1].t) / 2 - $shift } else { $recSec + 1 }
        Ev $a $b "Cap" $L[$i].seg
        $i = $j + 1
    }
    # 표본마다 수치 두 줄
    for ($i = 0; $i -lt $L.Count; $i++) {
        $s = $L[$i]
        $a = if ($i -eq 0) { 0 } else { ($L[$i - 1].t + $s.t) / 2 - $shift }
        $b = if ($i + 1 -lt $L.Count) { ($s.t + $L[$i + 1].t) / 2 - $shift } else { $recSec + 1 }
        # 발 밑 발판 대비 차이 (발판 위가 아니면 숨김)
        $l1 = ""; $l2 = ""
        $fmt = [Globalization.CultureInfo]::InvariantCulture
        if ($s.on -eq "V") {
            $l1 = ("발 높이 Y {0:0.00} m  |  올라가는 발판 윗면 Y {1:0.00} m  |  차이 {2:+0.000;-0.000;0.000} m" -f $s.pl[1], ($s.v[1] + $platH / 2), $s.gap)
            $l2 = ("플레이어 X {0:0.00} m  |  발판 중심 X {1:0.00} m" -f $s.pl[0], $s.v[0])
        } elseif ($s.on -eq "H") {
            $l1 = ("발 높이 Y {0:0.00} m  |  옆 발판 윗면 Y {1:0.00} m  |  차이 {2:+0.000;-0.000;0.000} m" -f $s.pl[1], ($s.h[1] + $platH / 2), $s.gap)
            $l2 = ("플레이어 X {0:0.00} m  |  옆 발판 중심 X {1:0.00} m  |  발판 속도 {2:0.0} m/s" -f $s.pl[0], $s.h[0], $s.hv)
        } elseif ($s.on -eq "R") {
            $l1 = ("발 높이 Y {0:0.00} m  |  회전 발판 윗면 Y {1:0.00} m  |  차이 {2:+0.000;-0.000;0.000} m" -f $s.pl[1], ($s.r[1] + $platH / 2), $s.gap)
            $l2 = ("발판 중심에서 거리 {0:0.000} m  |  발판 회전 {1:0}도" -f [Math]::Sqrt(($s.pl[0] - $s.r[0]) * ($s.pl[0] - $s.r[0]) + $s.pl[2] * $s.pl[2]), $s.rotY)
        } else {
            $l1 = ("발 높이 Y {0:0.00} m  |  공중 (발판 위가 아님)" -f $s.pl[1])
            $l2 = ("플레이어 X {0:0.00} m  |  옆 발판 중심 X {1:0.00} m" -f $s.pl[0], $s.h[0])
            if ($s.extra -eq "air" -and $script:jump) {
                $l2 = ("공중 수평 속도 {0:0.0} m/s / 발판 {1:0.0} m/s  |  플레이어 X {2:0.00} m" -f $s.vx, $script:jump.platSpeed, $s.pl[0])
            }
        }
        Ev $a $b "L1" $l1
        Ev $a $b "L2" $l2
    }
    # 점프 설명: 이륙부터 착지 뒤까지 안내문
    if ($script:jump) {
        $jt0 = ($list | Where-Object { $_.seg -like "발판에서 점프*" } | Select-Object -First 1).t - $shift
        $jt1 = ($list | Where-Object { $_.seg -like "발판에서 점프*" } | Select-Object -Last 1).t - $shift
        Ev $jt0 $jt1 "Note" ("노란 기둥 = 이륙 지점 (속도를 이어받지 않으면 여기로 떨어짐)\N평균 공중 수평 속도 {0:0.0} m/s / 발판 {1:0.0} m/s  ({2:0.00}배)" -f $script:jump.airVx, $script:jump.platSpeed, ($script:jump.airVx / $script:jump.platSpeed))
    }
    [IO.File]::WriteAllText((Join-Path $tmpAbs "overlay.ass"), $ass.ToString(), [Text.UTF8Encoding]::new($false))

    # ── 녹화 영상에 자막을 한 번에 입힌다 (1280x720, H.264 yuv420p) ──
    $mp4 = Join-Path $Out "fps_platform_demo.mp4"
    Push-Location $tmpAbs
    try {
        & $ffmpeg -y -loglevel error -i raw.mp4 -vf "scale=1280:720,subtitles=overlay.ass:fontsdir='C\:/Windows/Fonts',fps=30,format=yuv420p" -c:v libx264 -crf 20 -preset medium -movflags +faststart $mp4
        if ($LASTEXITCODE -ne 0) { throw "ffmpeg 실패" }
    } finally { Pop-Location }
    Copy-Item (Join-Path $tmpAbs "overlay.ass") (Join-Path $Out "overlay.ass") -Force
    $ErrorActionPreference = "Continue"; $dur = & $ffmpeg -i $mp4 2>&1 | Select-String "Duration" | Select-Object -First 1; $ErrorActionPreference = "Stop"
    "영상: $mp4  ($dur)"
    $result.GetEnumerator() | Sort-Object Name | ForEach-Object { "{0}: {1}" -f $_.Name, $_.Value }
}
finally {
    # 프로젝트 Saved 폴더의 임시 캡처 정리
    Remove-Item -Recurse -Force $tmpAbs -ErrorAction SilentlyContinue
}
