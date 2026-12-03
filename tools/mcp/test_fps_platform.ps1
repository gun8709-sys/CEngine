param([int]$Port = 8765, [int]$Fps = 0) # Fps: 프레임률 상한 (t.maxfps, 0 = 제한 없음). 시험 시작에 걸고 끝에 0 으로 되돌린다
# FirstPersonController 이동 발판 시험 (에디터 ce_editor 가 켜져 있어야 한다).
#  1) 수직 발판 위에 서 있기 (발판 먼저/플레이어 먼저 생성 두 순서)
#  2) 수평 발판 따라 이동 (두 순서)
#  3) 수평 발판에서 점프 -> 속도 이어받음 (비율 0.7~1.3) + 착지하면 이어받은 속도 끝
#  4) 정적 바닥·상자·벽 (예전 동작 유지)
#  5) 아래에서 올라오는 발판 (회귀 확인 전용: 예전 엔진 코드도 통과한다)
#  6) 수평으로 움직이는 블록이 서 있는 플레이어를 옆으로 밂 (위로 순간 이동 금지) (두 순서)
#  7) 천장 블록이 눌러 내림 (벽·바닥과 사이에 끼면 밀지 않음, 위로 순간 이동 금지)
#  8) 움직이는 블록과 정적 벽 사이에 낌 (벽 속·벽 위로 튀지 않음)
#  9) 제자리 회전 발판 (플레이어가 발판과 함께 돎)
# 10) 플레이어가 움직이는 발판의 자식 (이중 이동 없음)
# 11) 움직이는 발판 가장자리로 걸어 나가면 속도 이어받음
# 12) 벽에 막히면 이어받은 속도가 끝남
# 주의: 현재 씬을 저장하지 않고 새 씬으로 바꾼다. PIE 를 시작·정지한다.
# 방법: 발판과 플레이어를 서로 다른 시각에 읽으면 한 프레임 어긋남이 생기므로, object_get ids 로 한 번에(같은 프레임) 읽는다.
#       Tick 순서 = 생성(계층) 순서이므로, 발판이 먼저 Tick 하면 어긋남이 0 이어야 하고 플레이어가 먼저면 한 Tick 만큼(속도 x dt) 뒤처진다.
# 속도: mcp_call.ps1 을 매번 띄우지 않고 이 스크립트 안에서 HTTP 세션 하나로 호출한다
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$url = "http://127.0.0.1:$Port/mcp"
function Post($obj) {
    $body = [Text.Encoding]::UTF8.GetBytes(($obj | ConvertTo-Json -Depth 20 -Compress))
    $r = Invoke-WebRequest -Uri $url -Method Post -Body $body -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 90
    if ($r.Content -is [byte[]]) { return [Text.Encoding]::UTF8.GetString($r.Content) }
    return [Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray())
}
Post @{ jsonrpc = "2.0"; id = 1; method = "initialize"; params = @{ protocolVersion = "2025-06-18"; capabilities = @{}; clientInfo = @{ name = "test_fps_platform.ps1"; version = "2" } } } | Out-Null
Post @{ jsonrpc = "2.0"; method = "notifications/initialized" } | Out-Null
$script:rpcId = 10
function M([string]$tool, $a = @{}) {
    $script:rpcId++
    $res = Post @{ jsonrpc = "2.0"; id = $script:rpcId; method = "tools/call"; params = @{ name = $tool; arguments = $a } } | ConvertFrom-Json
    if ($res.error) { throw "$tool 실패: $($res.error.message)" }
    $txt = ($res.result.content | Where-Object { $_.type -eq "text" } | ForEach-Object { $_.text }) -join "`n"
    if ($res.result.isError) { throw "$tool 실패(isError): $txt" }
    if ($txt.TrimStart().StartsWith("오류:") -or $txt.TrimStart().StartsWith("잘못된 인자")) { throw "$tool 실패: $txt" }
    return $txt | ConvertFrom-Json
}
# 콘솔 명령. 실패(ok=false)면 예외
function X([string]$cmd) {
    $r = M console_exec @{ command = $cmd }
    if (-not $r.ok) { throw "console_exec 실패: $cmd -> $($r.output)" }
}
function Pos([string]$name) { (M object_get @{ id = $name }).position }
function Wait([int]$ms) { Start-Sleep -Milliseconds $ms }
$script:fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
$sw = [Diagnostics.Stopwatch]::StartNew()
function MM($vals) { @($vals) | Measure-Object -Minimum -Maximum }
function F([double]$v) { $v.ToString("0.000", [Globalization.CultureInfo]::InvariantCulture) }
$kDeg = 180.0 / [Math]::PI
# 각도(도) 열의 누적 변화량 (360 도 경계를 넘어도 이어서 센다)
function UnwrapTotal($vals) {
    $v = @($vals); $tot = 0.0
    for ($i = 1; $i -lt $v.Count; $i++) {
        $d = [double]$v[$i] - [double]$v[$i - 1]
        while ($d -gt 180.0) { $d -= 360.0 }
        while ($d -lt -180.0) { $d += 360.0 }
        $tot += $d
    }
    $tot
}

function PlayStart {
    $r = M play_start @{ mode = "viewport"; captureMouse = $false }
    if (-not $r.playingInEditor) { throw "PIE 가 시작되지 않음 (mode=$($r.mode))" }
}
function PlayStop { try { M input_release_all | Out-Null } catch {}; try { M play_stop | Out-Null } catch {} }

# 이름 목록의 오브젝트를 MCP 호출 한 번(object_get ids)으로 읽는다 -> 같은 프레임의 위치 (일시정지 불필요)
function Snap([string[]]$names) {
    $arr = @((M object_get @{ ids = $names }) | ForEach-Object { $_ }) # PS 5.1 ConvertFrom-Json 은 JSON 배열을 한 덩어리로 내보내므로 펼친다
    $h = @{}
    for ($i = 0; $i -lt $names.Count; $i++) { $h[$names[$i]] = $arr[$i] }
    [pscustomobject]@{ t = $sw.ElapsedMilliseconds; o = $h }
}
function P($snap, [string]$n) { $snap.o[$n].position }
# 정해진 시간(실시간) 동안 계속 Snap
function Collect([string[]]$names, [int]$ms) {
    $list = New-Object System.Collections.ArrayList
    $t0 = $sw.ElapsedMilliseconds
    while ($sw.ElapsedMilliseconds - $t0 -lt $ms) { [void]$list.Add((Snap $names)); Wait 60 } # 사이사이 시뮬레이션이 충분히 돌게 쉰다
    , $list.ToArray()
}

# 새 씬: 바닥(윗면 y=0, 40x40). 플레이어·발판은 시험마다 따로, 원하는 순서로 만든다
function NewScene {
    M scene_new @{ force = $true } | Out-Null
    X "obj.spawn empty Floor; obj.set Floor position 0 -0.5 0; comp.add Floor BoxCollider; comp.set Floor BoxCollider size 40 1 40"
}
function AddPlayer([double]$px, [double]$py, [double]$pz) {
    X "obj.spawn empty Player; obj.set Player position $px $py $pz; comp.add Player FirstPersonController"
}
function Osc([string]$name, [string]$amp, [double]$freq) {
    X "comp.add $name Oscillator; comp.set $name Oscillator amplitude $amp; comp.set $name Oscillator frequency $freq"
}
# 오브젝트 위치 = 발판 윗면, 두께 0.5
function AddPlatform([string]$name, [double]$x, [double]$y, [double]$z, [double]$sx, [double]$sz, [string]$amp, [double]$freq) {
    X "obj.spawn empty $name; obj.set $name position $x $y $z; comp.add $name BoxCollider; comp.set $name BoxCollider size $sx 0.5 $sz; comp.set $name BoxCollider center 0 -0.25 0"
    if ($amp) { Osc $name $amp $freq }
}
# 오브젝트 위치 = 상자 중심
function AddBox([string]$name, [double]$x, [double]$y, [double]$z, [double]$sx, [double]$sy, [double]$sz, [string]$amp, [double]$freq) {
    X "obj.spawn empty $name; obj.set $name position $x $y $z; comp.add $name BoxCollider; comp.set $name BoxCollider size $sx $sy $sz"
    if ($amp) { Osc $name $amp $freq }
}
function OrderName([bool]$platFirst) { if ($platFirst) { "발판 먼저 생성" } else { "플레이어 먼저 생성" } }

$null = M console_exec @{ command = "t.maxfps $Fps" }
"프레임률 상한: $(if ($Fps -gt 0) { "$Fps fps" } else { "제한 없음" })"
try {
    foreach ($platFirst in @($true, $false)) {
        $ord = OrderName $platFirst
        $tolY = if ($platFirst) { 0.02 } else { 0.12 }   # 발판이 먼저 Tick 하면 어긋남 0, 아니면 한 Tick(<= 2.4m/s x dt)
        $tolX = if ($platFirst) { 0.03 } else { 0.4 } # 플레이어가 먼저 Tick 하면 한 프레임(v·dt) 늦다. 프레임이 튀면(33ms) 4.7m/s 에서 ±0.16m

        "1) 수직 발판 (진폭 y 1.5, 0.25Hz) [$ord]: 위에 선 채 따라 오르내림, 옆으로 밀리지 않음"
        NewScene
        if ($platFirst) { AddPlatform "PlatV" 0 2 0 4 4 "0 1.5 0" 0.25; AddPlayer 0.5 2.0 0.3 } else { AddPlayer 0.5 2.0 0.3; AddPlatform "PlatV" 0 2 0 4 4 "0 1.5 0" 0.25 }
        PlayStart
        try { $s = Collect @("PlatV", "Player") 9000 } finally { PlayStop }
        $s = @($s | Select-Object -Skip 3)
        $rng = MM ($s | ForEach-Object { (P $_ "PlatV")[1] })
        $maxDy = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[1] - (P $_ "PlatV")[1]) })).Maximum
        $drift = (MM ($s | ForEach-Object { [Math]::Max([Math]::Abs((P $_ "Player")[0] - 0.5), [Math]::Abs((P $_ "Player")[2] - 0.3)) })).Maximum
        Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
        Check (($rng.Maximum - $rng.Minimum) -gt 1.5) ("발판이 실제로 움직임 (y {0} ~ {1})" -f (F $rng.Minimum), (F $rng.Maximum))
        Check ($maxDy -lt $tolY) ("플레이어 y 가 발판 윗면을 따라감 (최대 어긋남 {0}m < {1})" -f (F $maxDy), $tolY)
        Check ($drift -lt 0.02) ("옆으로 밀리지 않음 (XZ 최대 이동 {0}m)" -f (F $drift))

        "2) 수평 발판 (진폭 x 3, 0.25Hz) [$ord]: 발판 위 상대 위치가 유지됨"
        NewScene
        if ($platFirst) { AddPlatform "PlatH" 0 1 0 4 4 "3 0 0" 0.25; AddPlayer 0.8 1.0 0.5 } else { AddPlayer 0.8 1.0 0.5; AddPlatform "PlatH" 0 1 0 4 4 "3 0 0" 0.25 }
        PlayStart
        try { $s = Collect @("PlatH", "Player") 9000 } finally { PlayStop }
        $s = @($s | Select-Object -Skip 3)
        $rng = MM ($s | ForEach-Object { (P $_ "PlatH")[0] })
        $dxr = MM ($s | ForEach-Object { (P $_ "Player")[0] - (P $_ "PlatH")[0] })
        $dzr = MM ($s | ForEach-Object { (P $_ "Player")[2] - (P $_ "PlatH")[2] })
        $dyMax = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[1] - 1.0) })).Maximum
        Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
        Check (($rng.Maximum - $rng.Minimum) -gt 2.5) ("발판이 실제로 움직임 (x {0} ~ {1})" -f (F $rng.Minimum), (F $rng.Maximum))
        Check (($dxr.Maximum - $dxr.Minimum) -lt $tolX) ("발판 대비 x 상대 위치 유지 ({0} ~ {1}, 기대 0.8, 허용 폭 {2})" -f (F $dxr.Minimum), (F $dxr.Maximum), $tolX)
        Check (($dzr.Maximum - $dzr.Minimum) -lt 0.02) ("발판 대비 z 상대 위치 유지 ({0} ~ {1}, 기대 0.5)" -f (F $dzr.Minimum), (F $dzr.Maximum))
        Check ($dyMax -lt 0.02) ("발판 위에 계속 섬 (y 최대 어긋남 {0}m)" -f (F $dyMax))
    }

    "3) 수평 발판(1x1, 6m 진폭, 0.1Hz)에서 점프: 공중에서 발판 속도를 이어받고, 착지하면 멈춤"
    NewScene
    AddPlatform "PlatJ" 0 1 0 1 1 "6 0 0" 0.1
    AddPlayer 0.0 1.0 0.0
    PlayStart
    try {
        Wait 300
        M input_key @{ key = "Space"; action = "tap"; holdMs = 60 } | Out-Null
        $air = @(); $landed = $null; $deadline = $sw.ElapsedMilliseconds + 4000; $off = $false
        while ($sw.ElapsedMilliseconds -lt $deadline) {
            $sn = Snap @("PlatJ", "Player")
            $y = (P $sn "Player")[1]
            if ($y -gt 1.4 -and -not $off) {
                if ($air.Count -eq 0) { $airT0 = $sw.ElapsedMilliseconds }
                $air += $sn
                # 표본 수만이 아니라 시간도 채운다 (fps 가 높으면 MCP 응답이 빨라 6개가 0.1초 안에 모여 발판이 거의 안 움직인다)
                if ($air.Count -ge 6 -and ($sw.ElapsedMilliseconds - $airT0) -ge 350) { X "obj.set PlatJ active off"; $off = $true } # 발판을 치워 이어받은 속도만으로 날게 한다 (다시 발판에 내려앉지 않게)
            }
            if ($off -and $y -lt 0.05) { $landed = $sn; break }
        }
        Check ($air.Count -ge 6) ("점프해서 공중 샘플을 얻음 ({0}개 >= 6)" -f $air.Count)
        if ($air.Count -ge 3) {
            $a0 = $air[0]; $a1 = $air[$air.Count - 1]
            $dpl = (P $a1 "Player")[0] - (P $a0 "Player")[0]
            $dpf = (P $a1 "PlatJ")[0] - (P $a0 "PlatJ")[0]
            Check ([Math]::Abs($dpf) -gt 0.25) ("발판이 공중 구간에서 충분히 움직임 (Δ{0}m)" -f (F $dpf))
            if ([Math]::Abs($dpf) -gt 0.25) {
                $ratio = $dpl / $dpf
                Check ($ratio -gt 0.7 -and $ratio -lt 1.3) ("공중 수평 속도 / 발판 속도 = {0} (0.7 ~ 1.3)" -f (F $ratio))
            }
            $dz = [Math]::Abs((P $a1 "Player")[2] - (P $a0 "Player")[2])
            Check ($dz -lt 0.05) ("앞뒤(z)로는 움직이지 않음 ({0}m)" -f (F $dz))
        }
        Check ($null -ne $landed) "발판 없이 바닥(y=0)에 착지함"
        if ($null -ne $landed) {
            Wait 150
            $q0 = Snap @("Player"); Wait 500; $q1 = Snap @("Player")
            $mx = [Math]::Abs((P $q1 "Player")[0] - (P $q0 "Player")[0])
            Check ($mx -lt 0.05) ("착지하면 이어받은 속도가 끝나 멈춤 (0.5초 동안 x 변화 {0}m < 0.05)" -f (F $mx))
        }
    } finally { PlayStop }

    "4) 정적 바닥·상자·벽: 예전 동작 유지"
    NewScene
    X "obj.spawn empty Wall; obj.set Wall position 0 1 -3; comp.add Wall BoxCollider; comp.set Wall BoxCollider size 6 2 0.5"
    AddPlatform "Crate" 8 1 0 2 2 $null 0
    AddPlayer 0.0 0.0 0.0
    PlayStart
    try {
        Wait 600
        $p0 = Pos "Player"
        Wait 1200
        $p1 = Pos "Player"
        Check ([Math]::Abs($p1[1]) -lt 0.01 -and [Math]::Abs($p1[0] - $p0[0]) -lt 0.01 -and [Math]::Abs($p1[2] - $p0[2]) -lt 0.01) ("정적 바닥에 가만히 섬 (y {0}, 표류 {1}m)" -f (F $p1[1]), (F ([Math]::Abs($p1[2] - $p0[2]))))
        M input_key @{ key = "W"; action = "down" } | Out-Null
        Wait 1800 # 4.5m/s 로 2.45m 가면 벽(z=-2.75)에 막힘
        $p2 = Pos "Player"
        M input_key @{ key = "W"; action = "up" } | Out-Null
        Check ($p2[2] -lt -2.0 -and $p2[2] -gt -2.5) ("W 로 정적 벽에 막힘 (z {0}, 벽 면 -2.75 - 반지름 0.3 = -2.45)" -f (F $p2[2]))
        Check ([Math]::Abs($p2[0]) -lt 0.02 -and [Math]::Abs($p2[1]) -lt 0.01) ("벽에 막혀도 옆·위로 튀지 않음 (x {0}, y {1})" -f (F $p2[0]), (F $p2[1]))
        X "obj.set Player position 8 1.8 0" # 정적 상자 위: 공중에서 떨어뜨려 윗면(y=1)에 선다
        Wait 1200
        $p3 = Pos "Player"
        Check ([Math]::Abs($p3[1] - 1.0) -lt 0.01 -and [Math]::Abs($p3[0] - 8) -lt 0.01) ("정적 상자 윗면(y=1)에 내려앉아 섬 (y {0}, x {1})" -f (F $p3[1]), (F $p3[0]))
    } finally { PlayStop }

    "5) [회귀 확인 전용 - 예전 엔진 코드도 통과함] 아래에서 올라오는 발판: 바닥에 선 플레이어를 위로 들어 올림"
    NewScene
    # 발판 윗면이 -1.5 ± 2 로 오르내린다. 윗면이 바닥(0)을 넘는 구간(최대 +0.5)에서 플레이어와 겹친다
    AddPlatform "PlatU" 0 -1.5 0 2 2 "0 2 0" 0.25
    AddPlayer 0.3 0.0 0.2
    PlayStart
    try { $s = Collect @("PlatU", "Player") 7000 } finally { PlayStop }
    Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
    $maxY = (MM ($s | ForEach-Object { (P $_ "Player")[1] })).Maximum
    $drift = (MM ($s | ForEach-Object { [Math]::Max([Math]::Abs((P $_ "Player")[0] - 0.3), [Math]::Abs((P $_ "Player")[2] - 0.2)) })).Maximum
    $topMax = (MM ($s | ForEach-Object { (P $_ "PlatU")[1] })).Maximum
    Check ($topMax -gt 0.3) ("발판 윗면이 바닥 위로 올라옴 (최대 {0})" -f (F $topMax))
    Check ($maxY -gt 0.3) ("플레이어가 위로 들어 올려짐 (최대 y {0})" -f (F $maxY))
    $over = @($s | Where-Object { (P $_ "PlatU")[1] -gt 0.1 })
    $lag = (MM ($over | ForEach-Object { [Math]::Abs((P $_ "Player")[1] - (P $_ "PlatU")[1]) })).Maximum
    Check ($over.Count -ge 3 -and $lag -lt 0.1) ("발판이 바닥 위일 때(샘플 {0}개) 플레이어는 발판 윗면 위 (최대 어긋남 {1}m)" -f $over.Count, (F $lag))
    Check ($drift -lt 0.02) ("옆으로 밀리지 않음 (XZ 최대 이동 {0}m)" -f (F $drift))

    foreach ($platFirst in @($true, $false)) {
        $ord = OrderName $platFirst
        $tolPush = if ($platFirst) { 0.03 } else { 0.12 } # 블록이 나중에 Tick 하면 최대 한 Tick 만큼 파고든 채로 읽힘
        "6) 수평 블록(1x2x2, 진폭 4, 0.15Hz)이 서 있는 플레이어를 옆으로 밂 [$ord]"
        NewScene
        if ($platFirst) { AddBox "Pusher" -3 1 0 1 2 2 "4 0 0" 0.15; AddPlayer 0 0 0 } else { AddPlayer 0 0 0; AddBox "Pusher" -3 1 0 1 2 2 "4 0 0" 0.15 }
        PlayStart
        try { $s = Collect @("Pusher", "Player") 7000 } finally { PlayStop }
        Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
        # 블록이 전진하는 구간만 (최대로 나아간 샘플까지). 되돌아갈 때는 플레이어가 그 자리에 남는다
        $iMax = 0; for ($i = 1; $i -lt $s.Count; $i++) { if ((P $s[$i] "Pusher")[0] -gt (P $s[$iMax] "Pusher")[0]) { $iMax = $i } }
        $pushing = @(); for ($i = 0; $i -le $iMax; $i++) { if ((P $s[$i] "Pusher")[0] + 0.5 -gt -0.2) { $pushing += $s[$i] } }
        Check ($pushing.Count -ge 8) ("블록이 플레이어를 미는 구간 샘플 ({0}개 >= 8)" -f $pushing.Count)
        $maxX = (MM ($s | ForEach-Object { (P $_ "Player")[0] })).Maximum
        Check ($maxX -gt 0.6) ("플레이어가 옆(+x)으로 밀려남 (최대 x {0})" -f (F $maxX))
        $err = MM ($pushing | ForEach-Object { (P $_ "Player")[0] - ((P $_ "Pusher")[0] + 0.5 + 0.3) })
        Check ($err.Minimum -gt -$tolPush -and $err.Maximum -lt 0.03) ("미는 동안 플레이어가 블록 앞면에 붙어 감 (어긋남 {0} ~ {1}, 허용 -{2})" -f (F $err.Minimum), (F $err.Maximum), $tolPush)
        $maxY = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[1]) })).Maximum
        $maxZ = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[2]) })).Maximum
        Check ($maxY -lt 0.02) ("블록 위로 순간 이동하지 않음 (최대 |y| {0}m)" -f (F $maxY))
        Check ($maxZ -lt 0.02) ("앞뒤(z)로 밀리지 않음 (최대 |z| {0}m)" -f (F $maxZ))
    }

    foreach ($platFirst in @($true, $false)) {
        $ord = OrderName $platFirst
        "7) 천장 블록(6x1x6, 아랫면 3.0 -> 1.0)이 서 있는 플레이어를 눌러 내림 [$ord]: 바닥과 사이에 끼면 밀지 않음"
        NewScene
        if ($platFirst) { AddBox "Slab" 0 3.5 0 6 1 6 "0 -2 0" 0.25; AddPlayer 0.3 0 0.2 } else { AddPlayer 0.3 0 0.2; AddBox "Slab" 0 3.5 0 6 1 6 "0 -2 0" 0.25 }
        PlayStart
        try { $s = Collect @("Slab", "Player") 7000 } finally { PlayStop }
        Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
        $minBottom = (MM ($s | ForEach-Object { (P $_ "Slab")[1] - 0.5 })).Minimum
        Check ($minBottom -lt 1.6) ("천장 아랫면이 머리 높이(1.8) 아래까지 내려옴 (최저 {0})" -f (F $minBottom))
        $y = MM ($s | ForEach-Object { (P $_ "Player")[1] })
        $d = (MM ($s | ForEach-Object { [Math]::Max([Math]::Abs((P $_ "Player")[0] - 0.3), [Math]::Abs((P $_ "Player")[2] - 0.2)) })).Maximum
        Check ($y.Minimum -gt -0.02 -and $y.Maximum -lt 0.02) ("바닥 속·천장 위로 튀지 않고 바닥에 있음 (y {0} ~ {1})" -f (F $y.Minimum), (F $y.Maximum))
        Check ($d -lt 0.02) ("옆으로 밀리지 않음 (XZ 최대 이동 {0}m)" -f (F $d))
    }

    "8) 움직이는 블록(진폭 4, 0.2Hz)과 정적 벽(앞면 x=0.5) 사이에 낌: 벽 속·벽 위로 튀지 않음"
    NewScene
    AddBox "Wall2" 0.75 1.5 0 0.5 3 6 $null 0
    AddBox "Pusher" -3 1 0 1 2 2 "4 0 0" 0.2
    AddPlayer 0 0 0
    PlayStart
    try { $s = Collect @("Pusher", "Player") 7000 } finally { PlayStop }
    Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
    $wedge = @($s | Where-Object { (P $_ "Pusher")[0] + 0.5 -gt 0.25 })
    Check ($wedge.Count -ge 3) ("블록이 벽 쪽 플레이어를 덮친 샘플 ({0}개 >= 3)" -f $wedge.Count)
    $maxX = (MM ($s | ForEach-Object { (P $_ "Player")[0] })).Maximum
    $maxY = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[1]) })).Maximum
    $maxZ = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[2]) })).Maximum
    Check ($maxX -lt 0.21) ("벽 속으로 들어가지 않음 (최대 x {0} <= 벽 면 0.5 - 반지름 0.3)" -f (F $maxX))
    Check ($maxX -gt 0.1) ("벽까지는 밀려 감 (최대 x {0})" -f (F $maxX))
    Check ($maxY -lt 0.02) ("벽 위·블록 위로 순간 이동하지 않음 (최대 |y| {0}m)" -f (F $maxY))
    Check ($maxZ -lt 0.02) ("옆(z)으로 튀지 않음 (최대 |z| {0}m)" -f (F $maxZ))

    "9) 제자리 회전 발판(4x0.5x1, Rotator 0 90 0): 중심에서 벗어나 선 플레이어가 발판과 함께 돎 (중심까지 거리 유지, 미끄러져 나가지 않음)"
    NewScene
    AddPlatform "PlatR" 0 1 0 4 1 $null 0
    X "comp.add PlatR Rotator; comp.set PlatR Rotator degreesPerSecond 0 90 0"
    AddPlayer 0.2 1.0 0.1
    PlayStart
    try { $s = Collect @("PlatR", "Player") 8000 } finally { PlayStop }
    $s = @($s | Select-Object -Skip 3)
    Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
    $rot = MM ($s | ForEach-Object { $_.o["PlatR"].rotation[1] })
    Check (($rot.Maximum - $rot.Minimum) -gt 30) ("발판이 실제로 회전함 (회전 y {0} ~ {1})" -f (F $rot.Minimum), (F $rot.Maximum))
    $r0 = [Math]::Sqrt(0.2 * 0.2 + 0.1 * 0.1)
    $drift = (MM ($s | ForEach-Object { $p = P $_ "Player"; [Math]::Abs([Math]::Sqrt($p[0] * $p[0] + $p[2] * $p[2]) - $r0) })).Maximum
    $dy = (MM ($s | ForEach-Object { [Math]::Abs((P $_ "Player")[1] - 1.0) })).Maximum
    Check ($drift -lt 0.05) ("중심까지 거리 유지 (처음 {0}m, 최대 어긋남 {1}m < 0.05)" -f (F $r0), (F $drift))
    Check ($dy -lt 0.02) ("발판 위에 계속 섬 (y 최대 어긋남 {0}m)" -f (F $dy))
    # 반지름만 유지해도 통과하는 허점을 막는다: 플레이어의 중심 둘레 각도가 발판의 누적 회전과 같아야 실제로 실려 도는 것이다
    $platRot = UnwrapTotal ($s | ForEach-Object { $_.o["PlatR"].rotation[1] })
    $ang = UnwrapTotal ($s | ForEach-Object { $c = P $_ "PlatR"; $p = P $_ "Player"; [Math]::Atan2(-($p[2] - $c[2]), $p[0] - $c[0]) * $kDeg })
    Check ($platRot -gt 300) ("발판이 실제로 회전함 (누적 {0}도 > 300)" -f (F $platRot))
    Check ([Math]::Abs($ang - $platRot) -lt 25) ("플레이어가 발판과 같은 각도만큼 돎 (플레이어 {0}도 / 발판 {1}도, 차이 < 25)" -f (F $ang), (F $platRot))

    "10) 플레이어가 움직이는 발판의 자식: 발판 속도로 움직임 (이중 이동 없음)"
    NewScene
    AddPlatform "PlatC" 0 1 0 4 4 "3 0 0" 0.25
    AddPlayer 0 0 0
    M object_reparent @{ id = "Player"; parent = "PlatC" } | Out-Null
    X "obj.set Player position 0.3 0 0.2" # 부모 기준 위치
    PlayStart
    try { $s = Collect @("PlatC", "Player") 9000 } finally { PlayStop }
    $s = @($s | Select-Object -Skip 3)
    Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
    $rng = MM ($s | ForEach-Object { (P $_ "PlatC")[0] })
    Check (($rng.Maximum - $rng.Minimum) -gt 2.5) ("발판이 실제로 움직임 (x {0} ~ {1})" -f (F $rng.Minimum), (F $rng.Maximum))
    $lx = MM ($s | ForEach-Object { (P $_ "Player")[0] })
    $lz = MM ($s | ForEach-Object { (P $_ "Player")[2] })
    $ly = MM ($s | ForEach-Object { (P $_ "Player")[1] })
    Check (($lx.Maximum - $lx.Minimum) -lt 0.03) ("부모 기준 x 위치가 그대로 (이중 이동이면 발판 폭만큼 변함) ({0} ~ {1}, 기대 0.3)" -f (F $lx.Minimum), (F $lx.Maximum))
    Check (($lz.Maximum - $lz.Minimum) -lt 0.03) ("부모 기준 z 위치가 그대로 ({0} ~ {1})" -f (F $lz.Minimum), (F $lz.Maximum))
    Check ($ly.Minimum -gt -0.02 -and $ly.Maximum -lt 0.02) ("부모 기준 y 가 발판 윗면 (y {0} ~ {1})" -f (F $ly.Minimum), (F $ly.Maximum))

    "11) 움직이는 발판(2x2, 높이 3, 진폭 -6, 0.1Hz) 가장자리로 걸어 나가면 속도를 이어받음"
    NewScene
    AddPlatform "PlatW" 0 3 0 2 2 "-6 0 0" 0.1
    AddPlayer 0.5 3.0 0.0
    PlayStart
    try {
        M input_key @{ key = "D"; action = "down" } | Out-Null # +x 로 걷는다 (발판은 -x 로 3.8m/s)
        $air = @(); $deadline = $sw.ElapsedMilliseconds + 5000
        while ($sw.ElapsedMilliseconds -lt $deadline) {
            $sn = Snap @("PlatW", "Player")
            $y = (P $sn "Player")[1]
            if ($y -lt 2.9 -and $y -gt 0.3) { $air += $sn }
            if ($y -lt 0.05) { break }
        }
    } finally { PlayStop }
    Check ($air.Count -ge 3) ("발판에서 걸어 나가 낙하하는 샘플 ({0}개 >= 3)" -f $air.Count)
    if ($air.Count -ge 3) {
        $a0 = $air[0]; $a1 = $air[$air.Count - 1]
        $dpl = (P $a1 "Player")[0] - (P $a0 "Player")[0]
        $dpf = (P $a1 "PlatW")[0] - (P $a0 "PlatW")[0]
        Check ([Math]::Abs($dpf) -gt 0.15) ("발판이 낙하 구간에서 충분히 움직임 (Δ{0}m)" -f (F $dpf))
        if ([Math]::Abs($dpf) -gt 0.15) {
            # 이어받으면 플레이어 속도 = 발판 속도 + 걷는 속도 4.5 (비율 ≈ -0.3), 이어받지 못하면 걷는 속도만 (비율 ≈ -1.3)
            $ratio = $dpl / $dpf
            Check ($ratio -gt -0.75 -and $ratio -lt 0.35) ("플레이어 Δx / 발판 Δx = {0} (이어받음 ≈ -0.3, 못 이어받음 ≈ -1.3)" -f (F $ratio))
        }
    }

    "12) 벽에 막히면 이어받은 속도가 끝남: 발판(1x1, 진폭 6, 0.1Hz)에서 벽(앞면 x=4) 쪽으로 점프"
    NewScene
    AddBox "Wall3" 4.25 3 0 0.5 6 6 $null 0
    AddPlatform "PlatK" 0 1 0 1 1 "6 0 0" 0.1
    AddPlayer 0 1.0 0
    PlayStart
    $s = @()
    try {
        $jumped = $false; $deadline = $sw.ElapsedMilliseconds + 8000; $endAt = 0
        while ($sw.ElapsedMilliseconds -lt $deadline) {
            $sn = Snap @("PlatK", "Player")
            $s += $sn
            $x = (P $sn "Player")[0]
            if (-not $jumped -and $x -ge 2.7) { M input_key @{ key = "Space"; action = "tap"; holdMs = 60 } | Out-Null; $jumped = $true; $endAt = $sw.ElapsedMilliseconds + 2500 }
            if ($jumped -and $sw.ElapsedMilliseconds -gt $endAt) { break }
        }
    } finally { PlayStop }
    Check ($jumped) "벽 1m 앞에서 점프함"
    $maxY = (MM ($s | ForEach-Object { (P $_ "Player")[1] })).Maximum
    Check ($maxY -gt 1.3) ("실제로 공중에 뜸 (최대 y {0})" -f (F $maxY))
    $i0 = -1; for ($i = 0; $i -lt $s.Count; $i++) { if ((P $s[$i] "Player")[0] -gt 3.69) { $i0 = $i; break } }
    $after = if ($i0 -ge 0) { @($s[$i0..($s.Count - 1)]) } else { @() } # 처음 벽에 닿은 뒤부터
    Check ($after.Count -ge 6) ("벽에 닿은 뒤 샘플 ({0}개 >= 6)" -f $after.Count)
    if ($after.Count -ge 1) {
        $ax = MM ($after | ForEach-Object { (P $_ "Player")[0] })
        Check ($ax.Minimum -gt 3.68 -and $ax.Maximum -lt 3.705) ("벽 면(4.0) - 반지름 0.3 = 3.7 에서 멈춘 채 안 움직임 (x {0} ~ {1})" -f (F $ax.Minimum), (F $ax.Maximum))
    }
} finally {
    PlayStop
    try { M scene_new @{ force = $true } | Out-Null } catch {}
    try { M console_exec @{ command = "t.maxfps 0" } | Out-Null } catch {}
}
if ($script:fail) { "이동 발판 시험 실패 $($script:fail) 건"; exit 1 } else { "이동 발판 시험 모두 통과" }
