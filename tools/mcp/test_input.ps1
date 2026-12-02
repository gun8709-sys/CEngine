param([int]$Port = 8765)
# 개발용 입력 재현 시험 (docs/INPUT_SIM.md) — 에디터(ce_editor)가 켜져 있어야 한다.
#   게임(PIE): 키보드·마우스·게임패드·터치 가상 입력으로 FirstPersonController 를 움직이고, 에디터 UI: 콘솔 입력 칸 클릭·한글 입력·Enter·Ctrl+Z
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:") -or $out.TrimStart().StartsWith("잘못된 인자")) { throw "$tool 실패: $out" }
    return $out | ConvertFrom-Json
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function Player { M object_get @{ id = "Player" } }
function Dist($a, $b) { [math]::Sqrt([math]::Pow($a.position[0] - $b.position[0], 2) + [math]::Pow($a.position[2] - $b.position[2], 2)) }
function Yaw($o) { $o.rotation[1] }
function Wait([int]$ms) { Start-Sleep -Milliseconds $ms }

M scene_new @{ demo = $true; force = $true } | Out-Null
M play_start | Out-Null
Wait 800 # 바닥에 내려앉기
try {
    "1) 키보드"
    $p0 = Player
    M input_key @{ key = "W"; action = "tap"; holdMs = 600 } | Out-Null
    Wait 900
    $p1 = Player
    Check ((Dist $p0 $p1) -gt 1.0) ("W 600ms → 이동 {0:N2}m" -f (Dist $p0 $p1))
    $y0 = $p1.position[1]
    M input_key @{ key = "Space" } | Out-Null
    Wait 200
    $p2 = Player
    Check ($p2.position[1] - $y0 -gt 0.2) ("Space → 점프 높이 +{0:N2}" -f ($p2.position[1] - $y0))
    Wait 1200

    "2) 마우스"
    $r0 = Yaw (Player)
    M input_mouse @{ action = "move"; dx = 200 } | Out-Null
    Wait 200
    $r1 = Yaw (Player)
    Check ([math]::Abs($r1 - $r0) -gt 10) ("마우스 dx 200 → 시점 회전 {0:N1}도" -f ($r1 - $r0))
    M input_mouse @{ action = "click"; button = "left" } | Out-Null
    $s = M input_state
    Check ($s.mouseButtonsDown -contains "left") "마우스 왼쪽 버튼 눌림 상태 보임"

    "3) 게임패드"
    $p0 = Player
    M input_pad @{ action = "stick"; stick = "left"; x = 0; y = -1; holdMs = 600 } | Out-Null
    Wait 200
    $s = M input_state
    Check ($s.padConnected -and $s.moveY -gt 0.9) ("왼쪽 스틱 위 → moveY {0:N2}" -f $s.moveY)
    Wait 700
    $p1 = Player
    Check ((Dist $p0 $p1) -gt 1.0) ("왼쪽 스틱 600ms → 이동 {0:N2}m" -f (Dist $p0 $p1))
    $r0 = Yaw $p1
    M input_pad @{ action = "stick"; stick = "right"; x = 1; y = 0; holdMs = 400 } | Out-Null
    Wait 600
    $r1 = Yaw (Player)
    Check ([math]::Abs($r1 - $r0) -gt 20) ("오른쪽 스틱 400ms → 시점 회전 {0:N1}도" -f ($r1 - $r0))
    $y0 = (Player).position[1]
    M input_pad @{ action = "button"; button = "south" } | Out-Null
    Wait 200
    Check ((Player).position[1] - $y0 -gt 0.2) "패드 South(A) → 점프"
    Wait 1200

    "4) 터치"
    $p0 = Player
    M input_touch @{ action = "hold"; id = 1; x = 0.25; y = 0.7; toX = 0.25; toY = 0.55; durationMs = 150; holdMs = 600 } | Out-Null
    Wait 300
    $s = M input_state
    Check ($s.touches.Count -eq 1 -and $s.moveY -gt 0.9) ("왼쪽 절반 끌기 → 가상 스틱 moveY {0:N2}, 손가락 {1}개" -f $s.moveY, $s.touches.Count)
    Wait 700
    $p1 = Player
    Check ((Dist $p0 $p1) -gt 1.0) ("터치 스틱 → 이동 {0:N2}m" -f (Dist $p0 $p1))
    $r0 = Yaw $p1
    M input_touch @{ action = "swipe"; id = 2; x = 0.6; y = 0.5; toX = 0.8; toY = 0.5; durationMs = 200 } | Out-Null
    Wait 500
    $r1 = Yaw (Player)
    Check ([math]::Abs($r1 - $r0) -gt 10) ("오른쪽 절반 끌기 → 시점 회전 {0:N1}도" -f ($r1 - $r0))
    $s = M input_state
    Check ($s.touches.Count -eq 0) "손가락 모두 뗌"

    "5) 시간표 (input_sequence)"
    $p0 = Player
    M input_sequence @{ steps = @(
        @{ atMs = 0; tool = "input_key"; args = @{ key = "D"; action = "down" } },
        @{ atMs = 500; tool = "input_key"; args = @{ key = "D"; action = "up" } },
        @{ atMs = 600; tool = "input_key"; args = @{ key = "Space" } }
    ) } | Out-Null
    Wait 300
    Check ((M input_state).keysDown -contains "D") "예약된 D 누름"
    Wait 700
    $s = M input_state
    Check (-not ($s.keysDown -contains "D") -and $s.pendingGame -eq 0) "예약 끝 (D 뗌, 남은 예약 0)"
    Check ((Dist $p0 (Player)) -gt 0.5) "D 500ms → 옆으로 이동"
} finally {
    M input_release_all | Out-Null
    M play_stop | Out-Null
}

"6) 에디터 UI"
$s = M input_release_all
M panel_focus @{ name = "Output Log" } | Out-Null # 다른 시험(test_undo)이 아래 탭을 Ensemble 로 바꿔 두면 콘솔 칸이 가려진다
Wait 300
$r = M editor_ui_rect @{ name = "console_input" }
$cx = $r.center[0]; $cy = $r.center[1]
M editor_input @{ action = "click"; x = $cx; y = $cy } | Out-Null
Wait 300
M editor_input @{ action = "text"; text = "echo 입력시험_한글" } | Out-Null
Wait 200
M editor_input @{ action = "key"; key = "Return" } | Out-Null
Wait 400
$log = M log_get @{ count = 30; filter = "입력시험_한글" }
Check (@($log).Count -ge 1) "콘솔 칸 클릭 → 한글 입력 → Enter → echo 출력"
M scene_new @{ force = $true } | Out-Null
$n0 = (M scene_list_objects).Count
M object_create @{ kind = "cube"; name = "InputTest_Cube" } | Out-Null
Wait 100
Check ((M scene_list_objects).Count -eq $n0 + 1) "큐브 생성됨"
$st0 = M editor_get_state
Check ($st0.PSObject.Properties.Name -contains 'uiTextInput' -and $st0.uiTextInput -eq $true) "Enter 뒤에도 콘솔 칸이 입력 중"
# 콘솔 칸 밖 = 뷰포트 왼쪽 위 빈 곳 (텍스트 입력 포커스 해제). 고정 픽셀 오프셋은 창 크기에 따라 로그 검색 칸을 눌러 버린다
$vr = (M viewport_world_to_screen @{ points = @(, @(0, 0, 0)) }).rect
M editor_input @{ action = "click"; x = ($vr[0] + 40); y = ($vr[1] + 60) } | Out-Null
Wait 300
$st1 = M editor_get_state
Check ($st1.uiTextInput -eq $false) "바깥 클릭 → 텍스트 입력 해제 (포커스 창: $($st1.uiFocusedWindow))"
M editor_input @{ action = "key"; key = "Z"; mods = "ctrl" } | Out-Null
Wait 400
$n1 = (M scene_list_objects).Count
Check ($n1 -eq $n0) "Ctrl+Z → 큐브 생성 취소 (오브젝트 $n0 → $n1)"
M scene_new @{ force = $true } | Out-Null

if ($fail) { "실패 $fail 개"; exit 1 } else { "입력 재현 시험 모두 통과" }
