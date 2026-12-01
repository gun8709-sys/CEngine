param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/tilemap_raw.mp4", [switch]$NoRecord)
# 타일맵 시연 + 자동 시험 (Tilemap2D 씬이 열려 있어야 한다):
#   에디터: 타일맵 선택 → 팔레트에서 타일 고르기 → 브러시 끌기 → 사각형 채우기 → Shift 지우기 → Ctrl+Z
#   플레이: 타일맵 땅에 착지 · 물리 상자가 벽돌 발판에 떨어짐 · 동전 수집 · 칠한 발판에 올라서기
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class TmIn {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
  public static void Down() { mouse_event(2, 0, 0, 0, UIntPtr.Zero); }
  public static void Up() { mouse_event(4, 0, 0, 0, UIntPtr.Zero); }
}
"@
[TmIn]::SetProcessDPIAware() | Out-Null
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function M([string]$tool, $obj = @{}) { $j = if ($obj -is [string]) { $obj } else { $obj | ConvertTo-Json -Depth 8 -Compress }; & $mcp $tool $j -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
function Hold([byte]$vk, [int]$ms) { [TmIn]::KDown($vk); Start-Sleep -Milliseconds $ms; [TmIn]::KUp($vk) }
function Screen([double]$x, [double]$y) { (J viewport_world_to_screen @{ points = @(, @($x, $y, 0)) }).points[0] }
function MoveTo($p) { [TmIn]::SetCursorPos([int]$p[0], [int]$p[1]) | Out-Null }
# 월드 (x0,y0) → (x1,y1) 로 왼쪽 끌기 (steps 단계)
function Drag([double]$x0, [double]$y0, [double]$x1, [double]$y1, [int]$steps = 14, [byte]$mod = 0) {
    $a = Screen $x0 $y0; $b = Screen $x1 $y1
    MoveTo $a; Start-Sleep -Milliseconds 250
    if ($mod) { [TmIn]::KDown($mod) }
    [TmIn]::Down()
    for ($k = 1; $k -le $steps; $k++) { MoveTo @(($a[0] + ($b[0] - $a[0]) * $k / $steps), ($a[1] + ($b[1] - $a[1]) * $k / $steps)); Start-Sleep -Milliseconds 45 }
    Start-Sleep -Milliseconds 120; [TmIn]::Up()
    if ($mod) { [TmIn]::KUp($mod) }
    Start-Sleep -Milliseconds 300
}
function Tile($x, $y) { $c = (J tilemap_get @{ id = "Level" }).cells | Where-Object { $_[0] -eq $x -and $_[1] -eq $y }; if ($c) { $c[2] } else { -1 } }
function Pos([string]$id) { $o = J object_get @{ id = $id }; if ($o) { $o.position } else { $null } }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

$ed = Get-Process ce_editor | Select-Object -First 1
[TmIn]::KDown(0x12); [TmIn]::KUp(0x12)
[TmIn]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 300
M object_select @{ id = "" } | Out-Null
M tile_tool @{ tool = "none" } | Out-Null
M viewport_set_camera @{ position = @(4.5, 3, 20); orthoHalfHeight = 6.2 } | Out-Null # 이전 작업의 카메라 위치와 상관없이 같은 화면
Start-Sleep -Milliseconds 300
MoveTo (Screen 0 -6)
if (-not $NoRecord) { M record_start @{ target = "editor"; fps = 30; path = $Out } | Out-Null }
$sw.Restart()
Mark "타일맵 씬: Level(충돌) + Decor(장식) 두 장, 타일셋 16px 8x2"
Start-Sleep -Milliseconds 2200
M object_select @{ id = "Level" } | Out-Null
Mark "타일맵 선택 → 타일 팔레트에 타일셋이 뜬다"
Start-Sleep -Milliseconds 2000
M tile_tool @{ tool = "brush"; tile = 3 } | Out-Null
Mark "팔레트에서 벽돌(3번) 고르기 → 브러시"
Start-Sleep -Milliseconds 1500
Mark "왼쪽 끌기로 칠하기 (지나간 칸이 모두 칠해짐)"
Drag -3.5 1.5 -1.5 1.5
Check ((Tile -4 1) -eq 3 -and (Tile -3 1) -eq 3 -and (Tile -2 1) -eq 3) "브러시로 (-4..-2, 1) 벽돌"
Start-Sleep -Milliseconds 800
M tile_tool @{ tool = "rect"; tile = 5 } | Out-Null
Mark "사각형 도구 + 얼음(5번): 끌어서 채우기"
Start-Sleep -Milliseconds 900
Drag 8.5 4.5 10.5 3.5 10
Check ((Tile 8 4) -eq 5 -and (Tile 10 3) -eq 5 -and (Tile 9 3) -eq 5) "사각형 (8..10, 3..4) 얼음"
Start-Sleep -Milliseconds 800
M tile_tool @{ tool = "brush"; tile = 3 } | Out-Null
Mark "Shift+클릭: 지우기 (금 블록)"
Start-Sleep -Milliseconds 700
Drag 7.5 5.5 7.5 5.5 1 0x10
Check ((Tile 7 5) -eq -1) "Shift 로 (7,5) 지움"
Start-Sleep -Milliseconds 900
Mark "Ctrl+Z: 한 번의 끌기 단위로 실행 취소"
[TmIn]::KDown(0x11); Hold 0x5A 80; [TmIn]::KUp(0x11)
Start-Sleep -Milliseconds 500
Check ((Tile 7 5) -eq 11) "실행 취소로 금 블록 복구"
Start-Sleep -Milliseconds 900
M tile_tool @{ tool = "none" } | Out-Null
M object_select @{ id = "Crate" } | Out-Null
Mark "칸 데이터는 씬에 저장되고, 붙은 칸은 큰 충돌 사각형으로 합쳐진다 (초록 선)"
Start-Sleep -Milliseconds 2400
M object_select @{ id = "" } | Out-Null
MoveTo (Screen 0 -6)

M play_start @{ mode = "viewport" } | Out-Null
Mark "플레이: 타일맵 땅에 착지, 물리 상자는 벽돌 발판 위로"
Start-Sleep -Milliseconds 1800
$p = Pos "Player2D"; $c = Pos "Crate"
Check ([math]::Abs($p[1]) -lt 0.02) "주인공 타일맵 땅(y=0) 착지 (y=$("{0:N2}" -f $p[1]))"
Check ([math]::Abs($c[1] - 2.5) -lt 0.05) "물리 상자가 벽돌 발판 위(y≈2.5) (y=$("{0:N2}" -f $c[1]))"
# 위치를 보며 달리기: 목표 x 를 지나면 멈춘다 (dir 1 = 오른쪽)
function RunTo([double]$tx, [int]$dir) {
    $vk = if ($dir -gt 0) { 0x44 } else { 0x41 }
    [TmIn]::KDown($vk)
    for ($k = 0; $k -lt 120; $k++) { $p = Pos "Player2D"; if (($dir -gt 0 -and $p[0] -ge $tx) -or ($dir -lt 0 -and $p[0] -le $tx)) { break }; Start-Sleep -Milliseconds 15 }
}
function JumpHold([int]$dir, [int]$ms) { $vk = if ($dir -gt 0) { 0x44 } else { 0x41 }; [TmIn]::KDown(0x20); Start-Sleep -Milliseconds 380; [TmIn]::KUp(0x20); Start-Sleep -Milliseconds $ms; [TmIn]::KUp($vk) }
Mark "오른쪽 달리기 → 동전 수집 → 점프해서 벽돌 발판 위로"
RunTo 1.6 1
JumpHold 1 280
Start-Sleep -Milliseconds 700
Check ($null -eq (J object_get @{ id = "Coin_0" })) "동전 수집"
$p = Pos "Player2D"
Check ([math]::Abs($p[1] - 2) -lt 0.05) "벽돌 발판(위 y=2) 착지 (x=$("{0:N2}" -f $p[0]) y=$("{0:N2}" -f $p[1]))"
Start-Sleep -Milliseconds 500
Mark "왼쪽으로 → 에디터에서 칠한 벽돌 발판에 뛰어오르기"
RunTo 0.4 -1
JumpHold -1 350
Start-Sleep -Milliseconds 900
$p = Pos "Player2D"
Check ([math]::Abs($p[1] - 2) -lt 0.05 -and $p[0] -lt -0.7 -and $p[0] -gt -4.4) "칠한 발판(-4..-2, 위 y=2) 착지 (x=$("{0:N2}" -f $p[0]) y=$("{0:N2}" -f $p[1]))"Start-Sleep -Milliseconds 800
M play_stop | Out-Null
Mark "정지 → 편집 상태로 복귀"
Start-Sleep -Milliseconds 1500
if (-not $NoRecord) { M record_stop | Out-Null }
Mark "끝"
if (-not $NoRecord) { [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false)) }
if ($fail -eq 0) { "결과: 모두 통과" } else { "결과: 실패 $fail 건" }
