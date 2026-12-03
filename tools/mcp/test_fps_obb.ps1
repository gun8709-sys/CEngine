param([int]$Port = 8765, [int]$Fps = 0) # Fps: 프레임률 상한 (t.maxfps, 0 = 제한 없음). 시험 시작에 걸고 끝에 0 으로 되돌린다
# FirstPersonController 회전 상자(OBB) 충돌 시험 (에디터 ce_editor 가 켜져 있어야 한다).
#  1) 20도 기운 상자 = 경사로: 서 있으면 미끄러지지 않음, W 로 오르면 경사만큼 올라가고 붙어 있음(튀지 않음)
#  1c) maxSlopeDeg 를 10 으로 낮추면 20도 경사로는 걸을 수 없어 미끄러짐
#  1d) 20도 경사로를 W 로 내려감: 경사면에 붙어 내려감 (튀지 않음)
#  1e) 바닥에 낮은 단(10cm)을 두고 박힌 경사로: 바닥에서 걸어 들어가 경사로를 오름 (진입 모서리·단 처리)
#  1f) 20도 경사로 위에서 점프: 0.5m 넘게 뜸
#  2) 60도 기운 상자: 설 수 없어 아래로 미끄러짐
#  3) Y 로 45도 돌린 벽: 걸어 들어가면 뚫지 않고 벽을 따라 미끄러짐 / 대각선 면 바로 옆(AABB 였다면 막혔을 곳)에 설 수 있음
#  4) 길쭉한 발판(4x0.5x1)이 Y 로 초당 90도 회전: 위에 선 플레이어가 원을 그리며 끌려가고 시선(회전 y)도 같이 돎
#  4b) 회전 발판에서 점프: 접선 속도(ω·r)를 이어받음
#  5) X 로 30도 기운 상자를 천장으로: 기운 아랫면이 머리를 정확히 막음 (AABB 였다면 훨씬 일찍 막힘)
#  6) 회전 없는 상자 바닥에 서 있기 (예전 동작 유지)
#  7) 바닥 위 회전 막대(4x1x0.5, 초당 Y 90도)가 서 있는 플레이어를 쓸고 지나감: 막대 속으로 안 들어감, 막대 위로 안 올려짐
#  7b) 같은 막대 + 정적 벽: 벽과 막대 사이에 낀 플레이어는 벽 속·막대 위로 튀지 않음 (막대가 몸을 통과)
#  8) 벽 둘을 Y ±45도로 돌려 만든 V 모서리 꼭짓점으로 걸어 들어감: 떨림 없음, 뚫지 않음
#  9) Z 10도 기운 발판이 수평으로 왕복: 위의 플레이어가 계속 붙어 있음
# 10) 시소(4x0.3x2, Z 로 초당 15도 회전): 위의 플레이어가 계속 표면 위에 있음 (뚫고 떨어지지 않음)
# 11) stepHeight(기본 0.3m): 0.2m 단은 걸어서·달려서 오르고, 0.45m 단은 막힘
# 주의: 현재 씬을 저장하지 않고 새 씬으로 바꾼다. PIE 를 시작·정지한다.
# 방법: 여러 오브젝트는 object_get ids 한 번(같은 프레임)으로 읽는다. PIE 를 반복해서 멈추지 않고 실시간으로 계속 읽는다.
# 좌표 규칙: 플레이어 회전 y = 0 이면 W 는 -z, 회전 y = -90 이면 W 는 +x, 회전 y = 90 이면 W 는 -x, 회전 y = 180 이면 W 는 +z (시점 yaw = -회전 y).
#           Z 로 +θ 돌린 상자는 +x 쪽이 올라가고, X 로 +θ 돌린 상자의 로컬 z 축은 (0,-sinθ,cosθ), Y 로 +θ 돌리면 로컬 x 축은 (cosθ,0,-sinθ), 로컬 z 축은 (sinθ,0,cosθ)
# 플레이어 몸은 한 변 0.6m 의 정사각 단면 상자(반지름 0.3)로 취급한다 (45도 벽에는 0.3·√2 만큼 파고든다).
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$url = "http://127.0.0.1:$Port/mcp"
function Post($obj) {
    $body = [Text.Encoding]::UTF8.GetBytes(($obj | ConvertTo-Json -Depth 20 -Compress))
    $r = Invoke-WebRequest -Uri $url -Method Post -Body $body -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 90
    if ($r.Content -is [byte[]]) { return [Text.Encoding]::UTF8.GetString($r.Content) }
    return [Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray())
}
Post @{ jsonrpc = "2.0"; id = 1; method = "initialize"; params = @{ protocolVersion = "2025-06-18"; capabilities = @{}; clientInfo = @{ name = "test_fps_obb.ps1"; version = "2" } } } | Out-Null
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
function Wait([int]$ms) { Start-Sleep -Milliseconds $ms }
$script:fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
$sw = [Diagnostics.Stopwatch]::StartNew()
function MM($vals) { @($vals) | Measure-Object -Minimum -Maximum }
function F([double]$v) { $v.ToString("0.000", [Globalization.CultureInfo]::InvariantCulture) }
$kDeg = 180.0 / [Math]::PI
$kS2 = [Math]::Sqrt(2.0)

function PlayStart {
    $r = M play_start @{ mode = "viewport"; captureMouse = $false }
    if (-not $r.playingInEditor) { throw "PIE 가 시작되지 않음 (mode=$($r.mode))" }
}
function PlayStop { try { M input_release_all | Out-Null } catch {}; try { M play_stop | Out-Null } catch {} }

# 이름 목록의 오브젝트를 MCP 호출 한 번(object_get ids)으로 읽는다 -> 같은 프레임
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
    while ($sw.ElapsedMilliseconds - $t0 -lt $ms) { [void]$list.Add((Snap $names)); Wait 40 }
    , $list.ToArray()
}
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
# 두 점의 수평(xz) 거리
function Dxz($p, $q) { [Math]::Sqrt([Math]::Pow($p[0] - $q[0], 2) + [Math]::Pow($p[2] - $q[2], 2)) }

# 새 씬: 바닥(윗면 y=0, 40x40)
function NewScene {
    M scene_new @{ force = $true } | Out-Null
    X "obj.spawn empty Floor; obj.set Floor position 0 -0.5 0; comp.add Floor BoxCollider; comp.set Floor BoxCollider size 40 1 40"
}
# 오브젝트 위치 = 상자 중심, 회전 = 도
function AddBox([string]$name, [double]$x, [double]$y, [double]$z, [double]$sx, [double]$sy, [double]$sz, [double]$rx, [double]$ry, [double]$rz) {
    X "obj.spawn empty $name; obj.set $name position $x $y $z; obj.set $name rotation $rx $ry $rz; comp.add $name BoxCollider; comp.set $name BoxCollider size $sx $sy $sz"
}
function AddRotator([string]$name, [double]$dx, [double]$dy, [double]$dz) {
    X "comp.add $name Rotator; comp.set $name Rotator degreesPerSecond $dx $dy $dz"
}
# 회전 y 로 시선 방향을 정한다 (-90 = +x, 90 = -x, 180 = +z)
function AddPlayer([double]$px, [double]$py, [double]$pz, [double]$ry) {
    X "obj.spawn empty Player; obj.set Player position $px $py $pz; obj.set Player rotation 0 $ry 0; comp.add Player FirstPersonController"
}
# 한 시험을 실행. 예외가 나도 스크립트가 죽지 않고 실패 한 줄로 센다
function Run([string]$title, [scriptblock]$body) {
    $title
    try { & $body } catch { "  실패: 시험 중 예외 - $($_.Exception.Message)"; $script:fail++ } finally { PlayStop }
}

# 20도 경사로 (크기 8 x 0.5 x 4, 중심 (0,2,0), Z 20도): 윗면 y(x) = 2 + 0.25/cos20 + tan20 * x
$t20 = [Math]::Tan(20.0 / $kDeg)
# 경사로 중심 높이 yc 인 20도 경사로의 윗면 높이
function RampSurf([double]$yc, [double]$x) { $yc + 0.25 / [Math]::Cos(20.0 / $kDeg) + $t20 * $x }
function RampY([double]$x) { RampSurf 2.0 $x }
function AddRamp { AddBox "Ramp" 0 2 0 8 0.5 4 0 0 20 }
# 플레이어 몸은 반지름 0.3 인 정사각 단면이라 경사면 위에서 몸 중심 바닥이 0.3·tan20 = 0.109 만큼 떠 있다 (가장 낮은 모서리가 면에 닿음).
$kOffExp = 0.3 * $t20
$kOffLo = 0.09; $kOffHi = 0.13

# 막대(중심 c, 회전 y thDeg 도, 길이 4 x 폭 0.5) 안에 점 p 의 수평 위치가 들어 있는가
function InBar($c, $p, [double]$thDeg) {
    $th = $thDeg / $kDeg; $dx = $p[0] - $c[0]; $dz = $p[2] - $c[2]
    $lx = $dx * [Math]::Cos($th) - $dz * [Math]::Sin($th)
    $lz = $dx * [Math]::Sin($th) + $dz * [Math]::Cos($th)
    return ([Math]::Abs($lx) -lt 2.0 -and [Math]::Abs($lz) -lt 0.25)
}
# 높이 h 인 단(x 1 ~ 21)을 향해 W(달리기면 Shift 도) 로 걸어 들어간 샘플들
function StepTest([double]$h, [bool]$run) {
    NewScene
    AddBox "Step" 11 ($h / 2) 0 20 $h 6 0 0 0
    AddPlayer -1 0 0 -90
    PlayStart
    $null = Collect @("Player") 300
    if ($run) { M input_key @{ key = "Left Shift"; action = "down" } | Out-Null }
    M input_key @{ key = "W"; action = "down" } | Out-Null
    $s = Collect @("Player") 1800
    M input_key @{ key = "W"; action = "up" } | Out-Null
    if ($run) { M input_key @{ key = "Left Shift"; action = "up" } | Out-Null }
    $s
}

$null = M console_exec @{ command = "t.maxfps $Fps" }
"프레임률 상한: $(if ($Fps -gt 0) { "$Fps fps" } else { "제한 없음" })"
try {
    Run "1) 20도 경사로: 서 있으면 미끄러지지 않고, W 로 오르면 경사만큼 올라가며 붙어 있음 (튀지 않음)" {
        NewScene; AddRamp
        AddPlayer 0 ((RampY 0) + 0.05) 0 -90
        PlayStart
        $s = Collect @("Player") 3200
        $t0 = $s[0].t
        $st = @($s | Where-Object { $_.t -gt $t0 + 1000 })
        Check ($st.Count -ge 15) ("샘플 수 충분 ({0}개 >= 15)" -f $st.Count)
        $p0 = P $st[0] "Player"
        $drift = (MM ($st | ForEach-Object { Dxz (P $_ "Player") $p0 })).Maximum
        $dyy = (MM ($st | ForEach-Object { [Math]::Abs((P $_ "Player")[1] - $p0[1]) })).Maximum
        Check ($drift -lt 0.05) ("서 있기: 2초 동안 수평으로 미끄러지지 않음 (최대 이동 {0}m < 0.05)" -f (F $drift))
        Check ($dyy -lt 0.05) ("서 있기: 높이도 그대로 (최대 변화 {0}m < 0.05)" -f (F $dyy))
        $off0 = $p0[1] - (RampY $p0[0])
        Check ($off0 -gt $kOffLo -and $off0 -lt $kOffHi) ("서 있기: 경사면 위 {0}m (기대 0.3·tan20 = {1}, 범위 {2} ~ {3})" -f (F $off0), (F $kOffExp), $kOffLo, $kOffHi)
    }
    Run "1b) 20도 경사로: W 로 위로 걸어 오름 (경사 따라 y 증가, 계속 붙어 있음)" {
        NewScene; AddRamp
        AddPlayer -3.0 ((RampY -3.0) + 0.05) 0 -90
        PlayStart
        $null = Collect @("Player") 800 # 자리 잡기
        M input_key @{ key = "W"; action = "down" } | Out-Null
        $s = Collect @("Player") 1500
        M input_key @{ key = "W"; action = "up" } | Out-Null
        $s = @($s | Where-Object { (P $_ "Player")[0] -lt 3.2 }) # 경사로 끝(x 약 3.67)에서 떨어지기 전까지만 본다
        Check ($s.Count -ge 8) ("샘플 수 충분 ({0}개 >= 8, 30fps 에서도 만족)" -f $s.Count)
        $a = P $s[0] "Player"; $b = P $s[$s.Count - 1] "Player"
        $dx = $b[0] - $a[0]; $dy = $b[1] - $a[1]
        Check ($dx -gt 2.2) ("위(+x)로 걸어 올라감 (Δx {0}m > 2.2)" -f (F $dx))
        if ($dx -gt 0.5) {
            $slope = $dy / $dx
            Check ($slope -gt 0.28 -and $slope -lt 0.45) ("올라간 기울기 Δy/Δx = {0} (경사 tan20 = 0.364, 범위 0.28 ~ 0.45)" -f (F $slope))
        } else { Check $false "올라간 기울기를 잴 만큼 못 움직임" }
        $offs = $s | ForEach-Object { $p = P $_ "Player"; $p[1] - (RampY $p[0]) }
        $om = MM $offs
        Check ($om.Maximum -lt $kOffHi -and $om.Minimum -gt $kOffLo) ("경사면에서 뜨거나 파묻히지 않음 (면 기준 y {0} ~ {1}, 기대 {2}, 범위 {3} ~ {4})" -f (F $om.Minimum), (F $om.Maximum), (F $kOffExp), $kOffLo, $kOffHi)
        Check (($om.Maximum - $om.Minimum) -lt 0.03) ("튀지 않음: 면 기준 높이 변동 {0}m < 0.03" -f (F ($om.Maximum - $om.Minimum)))
    }
    Run "1c) maxSlopeDeg = 10: 20도 경사로는 걸을 수 없어 미끄러짐" {
        NewScene; AddRamp
        AddPlayer 0 ((RampY 0) + 0.05) 0 -90
        X "comp.set Player FirstPersonController maxSlopeDeg 10"
        PlayStart
        $s = Collect @("Player") 2000
        $a = P $s[0] "Player"; $b = P $s[$s.Count - 1] "Player"
        $dx = $b[0] - $a[0]
        Check ($dx -lt -0.3) ("아래(-x)로 미끄러짐 (Δx {0}m < -0.3)" -f (F $dx))
    }
    Run "1d) 20도 경사로를 W 로 내려감 (-x 방향): 경사면에 붙어 내려가며 튀지 않음" {
        NewScene; AddRamp
        AddPlayer 3.0 ((RampY 3.0) + 0.05) 0 90
        PlayStart
        $null = Collect @("Player") 800 # 자리 잡기
        M input_key @{ key = "W"; action = "down" } | Out-Null
        $s = Collect @("Player") 1500
        M input_key @{ key = "W"; action = "up" } | Out-Null
        Check ($s.Count -ge 8) ("샘플 수 충분 ({0}개 >= 8)" -f $s.Count)
        $a = P $s[0] "Player"; $b = P $s[$s.Count - 1] "Player"
        $dx = $b[0] - $a[0]; $dy = $b[1] - $a[1]
        Check ($dx -lt -2.0) ("아래(-x)로 걸어 내려감 (Δx {0}m < -2.0)" -f (F $dx))
        if ($dx -lt -0.5) {
            $slope = $dy / $dx
            Check ($slope -gt 0.28 -and $slope -lt 0.45) ("내려간 기울기 Δy/Δx = {0} (경사 tan20 = 0.364, 범위 0.28 ~ 0.45)" -f (F $slope))
        } else { Check $false "내려간 기울기를 잴 만큼 못 움직임" }
        $om = MM ($s | ForEach-Object { $p = P $_ "Player"; $p[1] - (RampY $p[0]) })
        Check (($om.Maximum - $om.Minimum) -lt 0.03) ("튀지 않음: 면 기준 높이 변동 {0}m < 0.03 (면 기준 y {1} ~ {2})" -f (F ($om.Maximum - $om.Minimum)), (F $om.Minimum), (F $om.Maximum))
    }
    Run "1e) 바닥에 박힌 경사로(낮은 쪽 끝이 바닥 위 10cm 단): 바닥에서 걸어 들어가 경사로를 오름" {
        # 경사로 중심 y = 1.233 이면 낮은 쪽 윗모서리(x=-3.845)가 바닥 위 0.1m, 아랫부분은 바닥에 묻힌다. 면 y(x) = 1.499 + 0.364 x
        NewScene; AddBox "Ramp" 0 1.233 0 8 0.5 4 0 0 20
        AddPlayer -5.0 0 0 -90
        PlayStart
        $null = Collect @("Player") 300
        M input_key @{ key = "W"; action = "down" } | Out-Null
        $s = Collect @("Player") 1600
        M input_key @{ key = "W"; action = "up" } | Out-Null
        Check ($s.Count -ge 8) ("샘플 수 충분 ({0}개 >= 8)" -f $s.Count)
        $ym = MM ($s | ForEach-Object { (P $_ "Player")[1] })
        $e = P $s[$s.Count - 1] "Player"
        Check ($ym.Minimum -gt -0.02) ("바닥 속으로 빠지지 않음 (최저 y {0} > -0.02)" -f (F $ym.Minimum))
        Check ($ym.Maximum -gt 0.5) ("경사로를 올라감 (최고 y {0} > 0.5)" -f (F $ym.Maximum))
        Check ($e[0] -gt -2.5) ("단 앞에서 막히지 않고 지나감 (끝 x {0} > -2.5)" -f (F $e[0]))
        $off = $e[1] - (RampSurf 1.233 $e[0])
        Check ($off -gt 0.06 -and $off -lt 0.16) ("끝에서 경사면 위에 붙어 있음 (면 위 {0}m, 기대 {1}, 범위 0.06 ~ 0.16)" -f (F $off), (F $kOffExp))
    }
    Run "1f) 20도 경사로 위에서 점프: 시작 높이보다 0.5m 넘게 뜸" {
        NewScene; AddRamp
        AddPlayer 0 ((RampY 0) + 0.05) 0 -90
        PlayStart
        $w = Collect @("Player") 800 # 자리 잡기
        $y0 = (P $w[$w.Count - 1] "Player")[1]
        M input_key @{ key = "Space"; action = "tap"; holdMs = 60 } | Out-Null
        $s = Collect @("Player") 1400
        $yMax = (MM ($s | ForEach-Object { (P $_ "Player")[1] })).Maximum
        Check ($s.Count -ge 8) ("샘플 수 충분 ({0}개 >= 8)" -f $s.Count)
        Check (($yMax - $y0) -gt 0.5) ("경사 위에서 점프 (시작 y {0} -> 최고 y {1}, 상승 {2}m > 0.5)" -f (F $y0), (F $yMax), (F ($yMax - $y0)))
    }
    Run "2) 60도 경사 상자: 설 수 없어 아래로 미끄러짐" {
        NewScene
        AddBox "Steep" 0 4 0 4 0.5 4 0 0 60
        AddPlayer 0 4.55 0 -90 # 윗면 y(0) = 4 + 0.25/cos60 = 4.5
        PlayStart
        $s = Collect @("Player") 2000
        $a = P $s[0] "Player"; $b = P $s[$s.Count - 1] "Player"
        $dx = $b[0] - $a[0]
        Check ($dx -lt -0.3) ("아래(-x)로 미끄러짐 (Δx {0}m < -0.3)" -f (F $dx))
    }
    Run "3) 45도 벽(20x3x0.5): 걸어 들어가면 뚫지 않고 벽을 따라 미끄러짐" {
        NewScene
        AddBox "Wall" 0 1.5 0 20 3 0.5 0 45 0 # 법선 (1,0,1)/√2, 접선 (1,0,-1)/√2
        AddPlayer -2.8 0 0 -90
        PlayStart
        $null = Collect @("Player") 400
        M input_key @{ key = "W"; action = "down" } | Out-Null
        $s = Collect @("Player") 2200
        M input_key @{ key = "W"; action = "up" } | Out-Null
        $d = @($s | ForEach-Object { $p = P $_ "Player"; ($p[0] + $p[2]) / $kS2 })    # 벽 면까지 부호 있는 거리 (음수 = 시작한 쪽)
        $sg = @($s | ForEach-Object { $p = P $_ "Player"; ($p[0] - $p[2]) / $kS2 })   # 벽을 따른 위치
        $dm = MM $d; $sm = MM $sg
        Check ($s.Count -ge 20) ("샘플 수 충분 ({0}개 >= 20)" -f $s.Count)
        # 몸은 한 변 0.6m 정사각 단면이라 45도 벽에는 모서리가 0.3·√2 = 0.424 만큼 파고든다 -> 벽 중심면까지 최소 0.25 + 0.424 = 0.674
        Check ($dm.Maximum -le -0.66) ("벽 부피를 뚫지 않음 (벽 중심면까지 최소 거리 {0}m >= 0.66, 기대 0.25 + 0.3·√2 = 0.674)" -f (F (-$dm.Maximum)))
        Check ($dm.Maximum -gt -0.95) ("실제로 벽에 닿음 (가장 가까웠던 거리 {0}m < 0.95)" -f (F (-$dm.Maximum)))
        $slide = $sg[$sg.Count - 1] - $sg[0]
        Check ($slide -gt 2.0) ("벽을 따라 미끄러짐 (접선 이동 {0}m > 2.0, 멈추거나 뚫고 가지 않음)" -f (F $slide))
        $ym = (MM ($s | ForEach-Object { (P $_ "Player")[1] })).Maximum
        Check ($ym -lt 0.1) ("벽 위로 튀어 오르지 않음 (최대 y {0}m < 0.1)" -f (F $ym))
    }
    Run "3b) 45도 벽 대각선 면 바로 옆 (AABB 였다면 벽 박스 안): 서 있을 수 있음" {
        NewScene
        AddBox "Wall" 0 1.5 0 20 3 0.5 0 45 0
        AddPlayer -3.358 0 2.298 -90 # 벽 면까지 0.75m (필요 최소 약 0.55 ~ 0.67), 벽을 따라 s = -4
        PlayStart
        $s = Collect @("Player") 1800
        $st = @($s | Where-Object { $_.t -gt $s[0].t + 400 })
        $p0 = P $st[0] "Player"
        $drift = (MM ($st | ForEach-Object { Dxz (P $_ "Player") $p0 })).Maximum
        $ym = MM ($st | ForEach-Object { (P $_ "Player")[1] })
        $dist = (MM ($st | ForEach-Object { $p = P $_ "Player"; ($p[0] + $p[2]) / $kS2 })).Maximum
        Check ($drift -lt 0.03) ("밀려나지 않고 제자리 (최대 이동 {0}m < 0.03)" -f (F $drift))
        Check ($ym.Minimum -gt -0.02 -and $ym.Maximum -lt 0.05) ("바닥에 그대로 (y {0} ~ {1}, 벽 박스 위로 올려지지 않음)" -f (F $ym.Minimum), (F $ym.Maximum))
        Check ($dist -lt -0.55 -and $dist -gt -0.95) ("벽 면 옆 약 0.75m 그대로 (거리 {0}m)" -f (F (-$dist)))
    }
    Run "4) 회전 발판(4x0.5x1, 초당 Y 90도) 위 1.5m 지점에 선 플레이어가 원을 그리며 끌려가고 시선도 같이 돎" {
        NewScene
        AddBox "PlatR" 0 0.75 0 4 0.5 1 0 0 0 # 윗면 y = 1
        AddRotator "PlatR" 0 90 0
        AddPlayer 1.5 1.0 0 0
        PlayStart
        $s = Collect @("PlatR", "Player") 3000
        $s = @($s | Select-Object -Skip 3)
        Check ($s.Count -ge 20) ("샘플 수 충분 ({0}개 >= 20)" -f $s.Count)
        $dist = $s | ForEach-Object { Dxz (P $_ "Player") (P $_ "PlatR") }
        $dm = MM $dist
        Check ($dm.Minimum -gt 1.47 -and $dm.Maximum -lt 1.53) ("중심에서 거리 1.5 ± 0.03 유지 ({0} ~ {1})" -f (F $dm.Minimum), (F $dm.Maximum))
        $ym = MM ($s | ForEach-Object { (P $_ "Player")[1] })
        Check ($ym.Minimum -gt 0.9 -and $ym.Maximum -lt 1.15) ("발판 위에 계속 섬 (y {0} ~ {1})" -f (F $ym.Minimum), (F $ym.Maximum))
        $platRot = UnwrapTotal ($s | ForEach-Object { $_.o["PlatR"].rotation[1] })
        $ang = UnwrapTotal ($s | ForEach-Object { $c = P $_ "PlatR"; $p = P $_ "Player"; [Math]::Atan2(-($p[2] - $c[2]), $p[0] - $c[0]) * $kDeg })
        # 월드 행렬에서 되돌린 오일러 각은 |y| > 90 이면 (180, 180-y, 180) 꼴로 나온다 -> 실제 y 회전으로 바꿔 읽는다
        $yaw = UnwrapTotal ($s | ForEach-Object { $r = $_.o["Player"].rotation; if ([Math]::Abs($r[0]) -gt 90 -and [Math]::Abs($r[2]) -gt 90) { 180 - $r[1] } else { $r[1] } })
        Check ($platRot -gt 150) ("발판이 실제로 회전함 (누적 {0}도 > 150)" -f (F $platRot))
        Check ([Math]::Abs($ang - $platRot) -lt 25) ("플레이어가 발판과 같은 각도만큼 돔 (플레이어 {0}도 / 발판 {1}도, 차이 < 25)" -f (F $ang), (F $platRot))
        Check ([Math]::Abs($yaw - $platRot) -lt 25) ("플레이어 시선(회전 y)도 같이 돎 (시선 {0}도 / 발판 {1}도, 차이 < 25)" -f (F $yaw), (F $platRot))
    }
    Run "4b) 회전 발판에서 점프: 공중 수평 속도가 접선 속도 ω·r (90도/s x 1.5m = 2.36m/s) 의 0.6 ~ 1.4 배" {
        NewScene
        AddBox "PlatR" 0 0.75 0 4 0.5 1 0 0 0
        AddRotator "PlatR" 0 90 0
        AddPlayer 1.5 1.0 0 0
        PlayStart
        $null = Collect @("Player") 400 # 자리 잡기
        M input_key @{ key = "Space"; action = "tap"; holdMs = 60 } | Out-Null
        $s = Collect @("Player") 1300
        $air = @($s | Where-Object { (P $_ "Player")[1] -gt 1.15 })
        Check ($air.Count -ge 3) ("공중 샘플 ({0}개 >= 3)" -f $air.Count)
        if ($air.Count -ge 3) {
            $dtS = ($air[$air.Count - 1].t - $air[0].t) / 1000.0
            Check ($dtS -gt 0.15) ("공중 구간 길이 {0}s > 0.15" -f (F $dtS))
            if ($dtS -gt 0.15) {
                $v = (Dxz (P $air[$air.Count - 1] "Player") (P $air[0] "Player")) / $dtS
                $vExp = 90.0 / $kDeg * 1.5
                Check ($v -gt 0.6 * $vExp -and $v -lt 1.4 * $vExp) ("공중 수평 속도 {0}m/s (기대 ω·r = {1}, 범위 x0.6 ~ x1.4)" -f (F $v), (F $vExp))
            }
        }
    }
    Run "5) X 30도 기운 상자(6x0.5x6, 중심 y=3)를 천장으로: 기운 아랫면이 머리 높이(1.8m)에서 정확히 막음" {
        # 아랫면 y(z) = 3 - 0.25/cos30 - tan30 * z = 2.711 - 0.577 z. 앞쪽 가장자리(z+0.3)에서 1.8 이 되는 z = 1.579 - 0.3 = 1.28 에서 멈춘다.
        NewScene
        AddBox "Ceil" 0 3 0 6 0.5 6 30 0 0
        AddPlayer 0 0 -3.8 180 # AABB 였다면 z=-3.0 에서 막힘
        PlayStart
        $null = Collect @("Player") 300
        M input_key @{ key = "W"; action = "down" } | Out-Null
        $s = Collect @("Player") 2600
        M input_key @{ key = "W"; action = "up" } | Out-Null
        $zm = MM ($s | ForEach-Object { (P $_ "Player")[2] })
        $ym = MM ($s | ForEach-Object { (P $_ "Player")[1] })
        $zEnd = (P $s[$s.Count - 1] "Player")[2]
        Check ($zm.Maximum -gt 1.15) ("기운 천장 아래 깊숙이 들어감 (최대 z {0} > 1.15, AABB 면 -3.0 에서 막힘)" -f (F $zm.Maximum))
        Check ($zm.Maximum -lt 1.40) ("기운 아랫면을 뚫지 않음 (최대 z {0} < 1.40, 기대 약 1.28)" -f (F $zm.Maximum))
        Check ([Math]::Abs($zEnd - $zm.Maximum) -lt 0.05) ("끝까지 멈춰 서 있음 (끝 z {0}, 최대 z {1})" -f (F $zEnd), (F $zm.Maximum))
        Check ($ym.Maximum -lt 0.05) ("상자 위로 올려지거나 튀지 않음 (최대 y {0} < 0.05)" -f (F $ym.Maximum))
        Check ($ym.Minimum -gt -0.02) ("바닥 속으로 눌리지 않음 (최저 y {0} > -0.02)" -f (F $ym.Minimum))
    }
    Run "6) 회전 없는 상자 바닥 (윗면 y=1) 위에 서 있기 (예전 동작 유지)" {
        NewScene
        AddBox "Slab" 6 0.5 0 4 1 4 0 0 0
        AddPlayer 6 1.0 0 0
        PlayStart
        $s = Collect @("Player") 2000
        $st = @($s | Where-Object { $_.t -gt $s[0].t + 500 })
        $p0 = P $st[0] "Player"
        $drift = (MM ($st | ForEach-Object { Dxz (P $_ "Player") $p0 })).Maximum
        $ym = MM ($st | ForEach-Object { (P $_ "Player")[1] })
        Check ($drift -lt 0.02) ("미끄러지지 않음 (최대 이동 {0}m < 0.02)" -f (F $drift))
        Check ($ym.Minimum -gt 0.99 -and $ym.Maximum -lt 1.02) ("윗면(y=1) 위에 섬 (y {0} ~ {1})" -f (F $ym.Minimum), (F $ym.Maximum))
    }
    Run "7) 바닥 위 회전 막대(4x1x0.5, 초당 Y 90도)가 (0,0,1.5) 에 서 있는 플레이어를 쓸고 지나감: 막대 속으로 안 들어가고 막대 위로 안 올려짐" {
        NewScene
        AddBox "Bar" 0 0.5 0 4 1 0.5 0 0 0
        AddRotator "Bar" 0 90 0
        AddPlayer 0 0 1.5 0
        PlayStart
        $s = Collect @("Bar", "Player") 4500
        Check ($s.Count -ge 20) ("샘플 수 충분 ({0}개 >= 20)" -f $s.Count)
        $platRot = UnwrapTotal ($s | ForEach-Object { $_.o["Bar"].rotation[1] })
        Check ($platRot -gt 200) ("막대가 실제로 회전함 (누적 {0}도 > 200)" -f (F $platRot))
        $inside = @($s | Where-Object { InBar (P $_ "Bar") (P $_ "Player") ($_.o["Bar"].rotation[1]) })
        Check ($inside.Count -eq 0) ("몸 중심이 막대 OBB 안에 들어간 샘플 {0}개 (0 이어야 함)" -f $inside.Count)
        $ym = MM ($s | ForEach-Object { (P $_ "Player")[1] })
        Check ($ym.Minimum -gt -0.02 -and $ym.Maximum -lt 0.02) ("막대 위로 올려지지 않고 바닥에 있음 (y {0} ~ {1}, 범위 ±0.02)" -f (F $ym.Minimum), (F $ym.Maximum))
        $p0 = P $s[0] "Player"
        $moved = (MM ($s | ForEach-Object { Dxz (P $_ "Player") $p0 })).Maximum
        Check ($moved -gt 0.3) ("막대에 실제로 밀려남 (최대 이동 {0}m > 0.3)" -f (F $moved))
    }
    Run "7b) 회전 막대 + 정적 벽(앞면 x=0.95): 막대 진행 방향(+x)으로 벽과 막대 사이에 낀 플레이어는 벽 속·막대 위로 튀지 않음" {
        # 막대 끝이 (0,1.5) 부근을 +x 방향 2.4m/s 로 쓸고 지나가므로 x=0.55 에 선 플레이어는 벽(x 0.95)과 막대 사이에 끼인다.
        NewScene
        AddBox "Bar" 0 0.5 0 4 1 0.5 0 0 0
        AddRotator "Bar" 0 90 0
        AddBox "Wall" 1.2 1.5 1.5 0.5 3 4 0 0 0
        AddPlayer 0.55 0 1.5 0
        PlayStart
        $s = Collect @("Bar", "Player") 4500
        Check ($s.Count -ge 20) ("샘플 수 충분 ({0}개 >= 20)" -f $s.Count)
        $platRot = UnwrapTotal ($s | ForEach-Object { $_.o["Bar"].rotation[1] })
        Check ($platRot -gt 200) ("막대가 실제로 회전함 (누적 {0}도 > 200)" -f (F $platRot))
        $xm = (MM ($s | ForEach-Object { (P $_ "Player")[0] })).Maximum
        Check ($xm -lt 0.68) ("벽 속으로 밀려 들어가지 않음 (최대 x {0} < 0.68, 벽 면 0.95 - 반지름 0.3 = 0.65)" -f (F $xm))
        $ym = MM ($s | ForEach-Object { (P $_ "Player")[1] })
        Check ($ym.Minimum -gt -0.02 -and $ym.Maximum -lt 0.02) ("막대·벽 위로 순간 이동하지 않음 (y {0} ~ {1}, 범위 ±0.02)" -f (F $ym.Minimum), (F $ym.Maximum))
        $p0 = P $s[0] "Player"
        $far = (MM ($s | ForEach-Object { Dxz (P $_ "Player") $p0 })).Maximum
        Check ($far -lt 1.0) ("엉뚱한 곳으로 튕겨 나가지 않음 (시작점에서 최대 {0}m < 1.0)" -f (F $far))
    }
    Run "8) 벽 둘을 Y ±45도로 돌린 V 모서리(꼭짓점 (3,0), -x 쪽이 열림): 꼭짓점으로 걸어 들어가면 떨림 없이 멈추고 뚫지 않음" {
        NewScene
        AddBox "WallA" 0.879 1.5 2.121 6 3 0.5 0 45 0
        AddBox "WallB" 0.879 1.5 -2.121 6 3 0.5 0 -45 0
        AddPlayer -1 0 0 -90
        PlayStart
        $null = Collect @("Player") 300
        M input_key @{ key = "W"; action = "down" } | Out-Null
        $a = Collect @("Player") 1800 # 꼭짓점까지 걸어감
        $b = Collect @("Player") 1000 # 계속 W 를 누른 채 꼭짓점에 밀어붙임
        M input_key @{ key = "W"; action = "up" } | Out-Null
        $null = Collect @("Player") 300
        $c = Collect @("Player") 1000 # 멈춘 뒤
        $all = @($a) + @($b) + @($c)
        Check ($b.Count -ge 8 -and $c.Count -ge 8) ("샘플 수 충분 (밀어붙이는 동안 {0}개, 멈춘 뒤 {1}개 >= 8)" -f $b.Count, $c.Count)
        $dA = @($all | ForEach-Object { $p = P $_ "Player"; (($p[0] - 3) + $p[2]) / $kS2 })   # 벽 A 중심면까지 부호 있는 거리 (음수 = 열린 쪽)
        $dB = @($all | ForEach-Object { $p = P $_ "Player"; (($p[0] - 3) - $p[2]) / $kS2 })   # 벽 B
        $xm = (MM ($all | ForEach-Object { (P $_ "Player")[0] })).Maximum
        Check ($xm -gt 1.8) ("꼭짓점 가까이 감 (최대 x {0} > 1.8, 기대 약 2.05)" -f (F $xm))
        Check ((MM $dA).Maximum -le -0.65 -and (MM $dB).Maximum -le -0.65) ("두 벽 모두 뚫지 않음 (중심면까지 최소 {0} / {1}m >= 0.65, 기대 0.674)" -f (F (-(MM $dA).Maximum)), (F (-(MM $dB).Maximum)))
        foreach ($grp in @(@("밀어붙이는 동안", $b), @("멈춘 뒤", $c))) {
            $xs = MM ($grp[1] | ForEach-Object { (P $_ "Player")[0] }); $zs = MM ($grp[1] | ForEach-Object { (P $_ "Player")[2] })
            $spread = [Math]::Max($xs.Maximum - $xs.Minimum, $zs.Maximum - $zs.Minimum)
            Check ($spread -lt 0.02) ("떨림 없음: {0} 1초간 위치 폭 {1}m < 0.02" -f $grp[0], (F $spread))
        }
        $ym = MM ($all | ForEach-Object { (P $_ "Player")[1] })
        Check ($ym.Minimum -gt -0.02 -and $ym.Maximum -lt 0.02) ("벽 위로 올려지지 않음 (y {0} ~ {1})" -f (F $ym.Minimum), (F $ym.Maximum))
    }
    Run "9) Z 10도 기운 발판(4x0.3x4)이 수평으로 왕복(진폭 3, 0.25Hz): 위의 플레이어가 계속 붙어 있음" {
        NewScene
        AddBox "TiltP" 0 1 0 4 0.3 4 0 0 10
        X "comp.add TiltP Oscillator; comp.set TiltP Oscillator amplitude 3 0 0; comp.set TiltP Oscillator frequency 0.25"
        AddPlayer 0.3 ((1 + 0.15 / [Math]::Cos(10.0 / $kDeg) + [Math]::Tan(10.0 / $kDeg) * 0.3) + 0.05) 0 0
        PlayStart
        $s = Collect @("TiltP", "Player") 6000
        $s = @($s | Select-Object -Skip 3)
        Check ($s.Count -ge 25) ("샘플 수 충분 ({0}개 >= 25)" -f $s.Count)
        $rng = MM ($s | ForEach-Object { (P $_ "TiltP")[0] })
        Check (($rng.Maximum - $rng.Minimum) -gt 2.5) ("발판이 실제로 움직임 (x {0} ~ {1})" -f (F $rng.Minimum), (F $rng.Maximum))
        $t10 = [Math]::Tan(10.0 / $kDeg)
        # 몸 중심 바닥 = 면 + 0.3·tan10 = 0.053
        $off = MM ($s | ForEach-Object { $c = P $_ "TiltP"; $p = P $_ "Player"; $p[1] - ($c[1] + 0.15 / [Math]::Cos(10.0 / $kDeg) + $t10 * ($p[0] - $c[0])) })
        Check ($off.Minimum -gt -0.02 -and $off.Maximum -lt 0.12) ("경사면 위에 계속 섬 (면 위 {0} ~ {1}m, 기대 0.053, 범위 -0.02 ~ 0.12)" -f (F $off.Minimum), (F $off.Maximum))
        $dxr = MM ($s | ForEach-Object { (P $_ "Player")[0] - (P $_ "TiltP")[0] })
        Check (($dxr.Maximum - $dxr.Minimum) -lt 0.1) ("발판 대비 x 위치 유지 ({0} ~ {1}, 폭 < 0.1)" -f (F $dxr.Minimum), (F $dxr.Maximum))
    }
    Run "10) 시소(4x0.3x2, Z 로 초당 15도 회전, 2.4초 = 36도): 위(x=0.5)의 플레이어가 계속 표면 위에 있음 (뚫고 떨어지지 않음)" {
        NewScene
        AddBox "Seesaw" 0 1 0 4 0.3 2 0 0 0
        AddRotator "Seesaw" 0 0 15
        AddPlayer 0.5 1.2 0 0
        PlayStart
        $s = Collect @("Seesaw", "Player") 2400
        Check ($s.Count -ge 15) ("샘플 수 충분 ({0}개 >= 15)" -f $s.Count)
        $angs = @($s | ForEach-Object { [double]$_.o["Seesaw"].rotation[2] })
        $am = MM $angs
        Check ($am.Maximum -gt 25) ("시소가 실제로 기욺 (최대 {0}도 > 25)" -f (F $am.Maximum))
        # 면 y(x) = 1 + 0.15/cosθ + tanθ·x, 몸 중심 바닥은 면 위 0.3·tanθ
        $errs = $s | ForEach-Object { $th = [double]$_.o["Seesaw"].rotation[2] / $kDeg; $p = P $_ "Player"; $c = P $_ "Seesaw"; ($p[1] - ($c[1] + 0.15 / [Math]::Cos($th) + [Math]::Tan($th) * ($p[0] - $c[0]))) - 0.3 * [Math]::Tan($th) }
        $em = MM $errs
        Check ($em.Minimum -gt -0.06 -and $em.Maximum -lt 0.08) ("표면 위에 계속 붙어 있음 (기대 높이와 어긋남 {0} ~ {1}m, 범위 -0.06 ~ 0.08)" -f (F $em.Minimum), (F $em.Maximum))
        $ym = (MM ($s | ForEach-Object { (P $_ "Player")[1] })).Minimum
        Check ($ym -gt 0.9) ("시소 아래로 떨어지지 않음 (최저 y {0} > 0.9)" -f (F $ym))
    }
    foreach ($case in @(@(0.2, $false, "걸어서"), @(0.2, $true, "달려서"), @(0.45, $false, "걸어서"), @(0.45, $true, "달려서"))) {
        $h = [double]$case[0]; $run = [bool]$case[1]; $how = $case[2]
        if ($h -lt 0.3) {
            Run ("11) stepHeight 0.3 보다 낮은 {0}m 단을 {1} 오름 (맞닿는 면 x=1)" -f (F $h), $how) {
                $s = @(StepTest $h $run)
                Check ($s.Count -ge 8) ("샘플 수 충분 ({0}개 >= 8)" -f $s.Count)
                $e = P $s[$s.Count - 1] "Player"
                $ym = MM ($s | ForEach-Object { (P $_ "Player")[1] })
                Check ($e[0] -gt 2.0) ("단 위로 올라서 계속 감 (끝 x {0} > 2.0)" -f (F $e[0]))
                Check ([Math]::Abs($e[1] - $h) -lt 0.04) ("단 윗면 높이에 섬 (끝 y {0}, 기대 {1})" -f (F $e[1]), (F $h))
                Check ($ym.Maximum -lt $h + 0.08) ("단을 오를 때 크게 튀지 않음 (최대 y {0} < {1})" -f (F $ym.Maximum), (F ($h + 0.08)))
            }
        } else {
            Run ("11) stepHeight 0.3 보다 높은 {0}m 단은 {1} 가도 막힘 (맞닿는 면 x=1)" -f (F $h), $how) {
                $s = @(StepTest $h $run)
                Check ($s.Count -ge 8) ("샘플 수 충분 ({0}개 >= 8)" -f $s.Count)
                $xm = (MM ($s | ForEach-Object { (P $_ "Player")[0] })).Maximum
                $ym = (MM ($s | ForEach-Object { (P $_ "Player")[1] })).Maximum
                Check ($xm -lt 0.75) ("단 앞에서 막힘 (최대 x {0} < 0.75, 면 1.0 - 반지름 0.3 = 0.7)" -f (F $xm))
                Check ($xm -gt 0.4) ("실제로 단 앞까지 감 (최대 x {0} > 0.4)" -f (F $xm))
                Check ($ym -lt 0.05) ("단 위로 올라서지 않음 (최대 y {0} < 0.05)" -f (F $ym))
            }
        }
    }
} finally {
    PlayStop
    try { M scene_new @{ force = $true } | Out-Null } catch {}
    try { M console_exec @{ command = "t.maxfps 0" } | Out-Null } catch {}
}
if ($script:fail) { "회전 충돌 시험 실패 $($script:fail) 건"; exit 1 } else { "회전 충돌 시험 모두 통과" }
