param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/undo_raw.mp4", [switch]$NoRecord)
# 실행 취소 강화 시연 + 자동 시험 (Demo2D 씬을 열고 시작, 끝나면 변경을 버리고 다시 연다):
#   에디터: 편집마다 이름 붙은 기록 → 편집 메뉴 이름 표시 → Ctrl+Z/Ctrl+Y → 기록 항목 클릭으로 점프
#           → 같은 값 편집은 기록 안 남음 → 애셋(스프라이트 슬라이스) 되돌리기
#   플레이: 플레이 중에는 기록이 잠기고, 정지하면 이어서 되돌릴 수 있다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class UnIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
[UnIn]::SetProcessDPIAware() | Out-Null
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function M([string]$tool, $obj = @{}) { $j = if ($obj -is [string]) { $obj } else { $obj | ConvertTo-Json -Depth 8 -Compress }; & $mcp $tool $j -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
function Hist() { J undo_history }
function Pos([string]$id) { $o = J object_get @{ id = $id }; if ($o) { $o.position } else { $null } }
function Exists([string]$id) { $null -ne (J object_get @{ id = $id }) }
function Click([string]$name) {
    $r = J editor_ui_rect @{ name = $name }
    if (-not $r) { "  (클릭할 항목 없음: $name)"; return }
    $x = [int]$r.center[0]; $y = [int]$r.center[1]
    [UnIn]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 350
    [UnIn]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [UnIn]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 300
}
function Chord([byte]$vk) { [UnIn]::KDown(0x11); [UnIn]::KDown($vk); Start-Sleep -Milliseconds 60; [UnIn]::KUp($vk); [UnIn]::KUp(0x11); Start-Sleep -Milliseconds 250 }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

$scene = "C:/CustomEngine/Samples/BotShowcase/Content/scenes/Demo2D.scene"
$ed = Get-Process ce_editor | Select-Object -First 1
[UnIn]::KDown(0x12); [UnIn]::KUp(0x12)
[UnIn]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 300
M scene_open @{ path = $scene; force = $true } | Out-Null
M viewport_set_camera @{ position = @(0, 2, 20); orthoHalfHeight = 7 } | Out-Null # 이전 작업의 카메라와 상관없이 같은 화면
M panel_focus @{ name = "Undo History" } | Out-Null
M sprite_editor_open @{ asset = "Items" } | Out-Null
M object_select @{ id = "" } | Out-Null
Start-Sleep -Milliseconds 400
M panel_focus @{ name = "Undo History" } | Out-Null
$itemsOrig = (J texture_slice @{ asset = "Items" }).slices.Count
$crate0 = Pos "Crate_0"
Start-Sleep -Milliseconds 400
if (-not $NoRecord) { M record_start @{ target = "editor"; fps = 30; path = $Out } | Out-Null }
$sw.Restart()

Mark "편집할 때마다 오른쪽 '실행 취소 기록' 패널에 이름 붙은 항목이 쌓인다"
Start-Sleep -Milliseconds 1500
M object_select @{ id = "Crate_0" } | Out-Null
for ($k = 1; $k -le 10; $k++) { M object_set_properties @{ id = "Crate_0"; properties = @{ position = @(($crate0[0] - 0.3 * $k), ($crate0[1] + 0.35 * $k), 0) } } | Out-Null; Start-Sleep -Milliseconds 40 }
Start-Sleep -Milliseconds 600
M component_set_properties @{ id = "Platform_A"; component = "SpriteRenderer"; properties = @{ color = @(0.9, 0.3, 0.3, 1) } } | Out-Null
Start-Sleep -Milliseconds 800
M object_delete @{ id = "Ball" } | Out-Null
Start-Sleep -Milliseconds 800
$new = J object_create @{ kind = "crate2d"; position = @(3, 5, 0) }
Start-Sleep -Milliseconds 800
M object_set_properties @{ id = "Platform_B"; properties = @{ name = "발판_B" } } | Out-Null
Start-Sleep -Milliseconds 1200
$h = Hist
Check ($h.applied -eq 14) "편집 14개 기록 (지금 $($h.applied))"

Mark "편집 메뉴: 무엇을 되돌리는지 이름이 보인다"
Click "menu_edit"
Start-Sleep -Milliseconds 2200
[UnIn]::KDown(0x1B); [UnIn]::KUp(0x1B)
Start-Sleep -Milliseconds 400

Mark "Ctrl+Z 세 번: 이름 변경 → 새 상자 → 공 삭제 순으로 되돌린다"
Chord 0x5A; Start-Sleep -Milliseconds 700
Chord 0x5A; Start-Sleep -Milliseconds 700
Chord 0x5A; Start-Sleep -Milliseconds 900
$h = Hist
Check ($h.applied -eq 11 -and (Exists "Ball") -and (Exists "Platform_B")) "Ctrl+Z 3번 → 공·이름 복구 (적용 $($h.applied))"
Mark "Ctrl+Y: 다시 실행 (공이 다시 지워진다)"
Chord 0x59; Start-Sleep -Milliseconds 1200
Check (-not (Exists "Ball")) "Ctrl+Y → 공 삭제 다시 실행"

Mark "기록 항목 클릭: '(처음 상태)' → 모든 편집을 한 번에 되돌린다"
Click "undo_row_0"
Start-Sleep -Milliseconds 1800
$h = Hist
$p = Pos "Crate_0"
Check ($null -ne $p -and $h.applied -eq 0 -and [math]::Abs($p[0] - $crate0[0]) -lt 0.01 -and (Exists "Ball")) "처음 상태로 점프"
Mark "중간 항목 클릭: 상자를 다 옮긴 지점까지 한 번에 다시 실행"
Click "undo_row_10"
Start-Sleep -Milliseconds 1800
$h = Hist
Check ($h.applied -eq 10) "10번째 항목으로 점프 (적용 $($h.applied))"

Mark "같은 값으로 바꾼 편집은 기록에 남지 않는다 (다시 실행 목록도 그대로)"
$p = Pos "Crate_0"
if ($null -eq $p) { Check $false "Crate_0 없음"; $p = @(0, 0, 0) }
M object_set_properties @{ id = "Crate_0"; properties = @{ position = @($p[0], $p[1], $p[2]) } } | Out-Null
Start-Sleep -Milliseconds 1800
$h = Hist
Check ($h.applied -eq 10 -and $h.canRedo) "변화 없는 편집 무시"

M object_select @{ id = "" } | Out-Null # 스프라이트 편집기가 선택(상자) 텍스처를 따라가지 않게
M sprite_editor_open @{ asset = "Items" } | Out-Null
M panel_focus @{ name = "Undo History" } | Out-Null
Start-Sleep -Milliseconds 300
Mark "애셋 편집도 같은 기록에: 스프라이트 슬라이스를 하나로 바꾸기 (아래 스프라이트 편집기)"
M texture_slice @{ asset = "Items"; mode = "single" } | Out-Null
Start-Sleep -Milliseconds 2000
Check ((J texture_slice @{ asset = "Items" }).slices.Count -eq 1) "슬라이스 1개로"
Mark "Ctrl+Z → 슬라이스 8개 복구 (파일에도 바로 저장)"
Chord 0x5A
Start-Sleep -Milliseconds 2000
Check ((J texture_slice @{ asset = "Items" }).slices.Count -eq $itemsOrig) "슬라이스 복구 ($itemsOrig 개)"

M play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null
Mark "플레이 중에는 기록이 잠긴다 (플레이 월드 변경은 정지하면 사라지므로)"
Start-Sleep -Milliseconds 2500
Chord 0x5A
$h = Hist
Check ($h.applied -eq 10 -and -not $h.canUndo) "플레이 중 실행 취소 막힘"
Start-Sleep -Milliseconds 1000
M play_stop | Out-Null
Mark "정지하면 편집 기록이 그대로 남아 이어서 되돌릴 수 있다"
Start-Sleep -Milliseconds 1200
Chord 0x5A; Start-Sleep -Milliseconds 500
Chord 0x5A; Start-Sleep -Milliseconds 1500
Check ((Hist).applied -eq 8) "정지 후 실행 취소 (적용 $((Hist).applied))"
if (-not $NoRecord) { M record_stop | Out-Null }
Mark "끝"
if (-not $NoRecord) { [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false)) }
M scene_open @{ path = $scene; force = $true } | Out-Null # 시연 편집은 버린다
Check ((J texture_slice @{ asset = "Items" }).slices.Count -eq $itemsOrig) "끝: Items 텍스처 원래대로"
if ($fail -eq 0) { "결과: 모두 통과"; exit 0 } else { "결과: 실패 $fail 건"; exit 1 }
