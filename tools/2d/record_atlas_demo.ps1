param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/atlas_raw.mp4", [switch]$NoRecord)
# 아틀라스 자르기 · 9-슬라이스 시연 + 자동 시험 (Atlas2D 씬이 열려 있어야 한다)
#   에디터: 스프라이트 편집기로 Items 아틀라스 자동 자르기 → 이름 붙이기 (씬 스프라이트가 이름으로 따라옴)
#           Panel 텍스처 9-슬라이스 테두리 → 크기를 바꿔도 테두리 유지 (옆은 그냥 늘이기)
#   플레이: 아틀라스 아이템 수집 → 9-슬라이스 UI 패널 점수
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class AtIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function M([string]$tool, $obj = @{}) { $j = if ($obj -is [string]) { $obj } else { $obj | ConvertTo-Json -Depth 8 -Compress }; & $mcp $tool $j -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
function Pos([string]$id) { $o = J object_get @{ id = $id }; if ($o) { $o.position } else { $null } }
function Score() { ((J object_get @{ id = "Score" }).components | Where-Object { $_.type -eq "UIText" }).text }
function SetSize([string]$id, [double]$w, [double]$h) { M component_set_properties @{ id = $id; component = "SpriteRenderer"; properties = @{ size = @($w, $h) } } | Out-Null }
function RunTo([double]$tx, [int]$dir) {
    $vk = if ($dir -gt 0) { 0x44 } else { 0x41 }
    [AtIn]::KDown($vk)
    for ($k = 0; $k -lt 200; $k++) { $p = Pos "Player2D"; if (($dir -gt 0 -and $p[0] -ge $tx) -or ($dir -lt 0 -and $p[0] -le $tx)) { break }; Start-Sleep -Milliseconds 15 }
}
function JumpHold([int]$dir, [int]$ms) { $vk = if ($dir -gt 0) { 0x44 } else { 0x41 }; [AtIn]::KDown(0x20); Start-Sleep -Milliseconds 380; [AtIn]::KUp(0x20); Start-Sleep -Milliseconds $ms; [AtIn]::KUp($vk) }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function Slices([string]$asset) { (J texture_slice @{ asset = $asset }).slices }

$ed = Get-Process ce_editor | Select-Object -First 1
[AtIn]::KDown(0x12); [AtIn]::KUp(0x12)
[AtIn]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 300
M object_select @{ id = "" } | Out-Null
M viewport_set_camera @{ position = @(4, 3, 20); orthoHalfHeight = 6 } | Out-Null # 이전 작업의 카메라 위치와 상관없이 같은 화면
& (Join-Path $PSScriptRoot "slice_demo_textures.ps1") -Port $Port -Clear | Out-Null
M sprite_editor_open @{ asset = "Items" } | Out-Null
Start-Sleep -Milliseconds 500
if (-not $NoRecord) { M record_start @{ target = "editor"; fps = 30; path = $Out } | Out-Null }
$sw.Restart()
Mark "슬라이스가 없으면 아틀라스 텍스처 전체가 그려진다 (아이템·표지판)"
Start-Sleep -Milliseconds 2600
Mark "스프라이트 편집기: 자동 자르기 → 투명으로 떨어진 그림마다 슬라이스"
M texture_slice @{ asset = "Items"; mode = "auto" } | Out-Null
Start-Sleep -Milliseconds 2200
$s = Slices "Items"
Check ($s.Count -eq 8) "자동 자르기 8개 ($($s.Count))"
Mark "이름 붙이기 (gem·key·heart…) → 씬의 스프라이트가 이름으로 따라온다"
$names = @("gem", "key", "heart", "star", "potion", "shield", "sword", "ring")
for ($i = 0; $i -lt $names.Count; $i++) {
    $pivot = if ($names[$i] -in @("key", "ring")) { @(0.5, 0.0) } else { @(0.5, 0.5) }
    M texture_slice @{ asset = "Items"; mode = "edit"; index = $i; newName = $names[$i]; pivot = $pivot } | Out-Null
    Start-Sleep -Milliseconds 250
}
Start-Sleep -Milliseconds 1200
$s = Slices "Items"
Check ((($s | ForEach-Object { $_.name }) -join ",") -eq ($names -join ",")) "슬라이스 이름"
M sprite_editor_open @{ asset = "Panel" } | Out-Null
M texture_slice @{ asset = "Panel"; mode = "single" } | Out-Null
Mark "Panel 텍스처: 전체 하나로 — 아직 테두리 없음 (두 표지판 모두 그냥 늘어남)"
Start-Sleep -Milliseconds 2400
M texture_slice @{ asset = "Panel"; mode = "edit"; index = 0; border = @(6, 6, 6, 6) } | Out-Null
Mark "9-슬라이스 테두리 6px (초록 선) → 왼쪽 표지판(9-슬라이스)은 틀이 선명해진다"
Start-Sleep -Milliseconds 2600
$p = (Slices "Panel")[0]
Check (($p.border -join ",") -eq "6,6,6,6") "Panel 테두리 6px"
M object_select @{ id = "Sign_Sliced" } | Out-Null
Mark "크기를 바꿔도 9-슬라이스는 테두리 두께 유지, 오른쪽(그냥 늘이기)은 틀이 늘어난다"
for ($k = 0; $k -le 16; $k++) { $w = 4 - 2.2 * [math]::Sin($k / 16 * [math]::PI); $h = 2.4 + 0.9 * [math]::Sin($k / 16 * [math]::PI); SetSize "Sign_Sliced" $w $h; SetSize "Sign_Simple" $w $h; Start-Sleep -Milliseconds 90 }
Start-Sleep -Milliseconds 500
M object_select @{ id = "Item_key" } | Out-Null
Mark "Details: '스프라이트(슬라이스)' 목록에서 이름으로 고른다 (key → star → key)"
Start-Sleep -Milliseconds 1200
M component_set_properties @{ id = "Item_key"; component = "SpriteRenderer"; properties = @{ sprite = "star" } } | Out-Null
Start-Sleep -Milliseconds 1200
M component_set_properties @{ id = "Item_key"; component = "SpriteRenderer"; properties = @{ sprite = "key" } } | Out-Null
Start-Sleep -Milliseconds 1000
M object_select @{ id = "HudPanel" } | Out-Null
Mark "화면 UI 도 같은 패널을 9-슬라이스로 (UIImage.sliced)"
Start-Sleep -Milliseconds 2200
M object_select @{ id = "" } | Out-Null

M play_start @{ mode = "viewport" } | Out-Null
Mark "플레이: 아틀라스 아이템 수집 → 9-슬라이스 패널 점수"
Start-Sleep -Milliseconds 1300
RunTo 7.2 1
JumpHold 1 300
Start-Sleep -Milliseconds 900
"  점수: " + (Score) + "  주인공: " + ((Pos "Player2D") -join ",")
Check ((Score) -eq "아이템 6") "아이템 6개 수집 (점수 '$(Score)')"
Mark "발판 위 방패까지 → 계속 오른쪽"
RunTo 17 1
[AtIn]::KUp(0x44)
Start-Sleep -Milliseconds 700
Check ((Score) -eq "아이템 8") "아이템 8개 모두 수집 (점수 '$(Score)')"
Start-Sleep -Milliseconds 700
M play_stop | Out-Null
Mark "정지 → 편집 상태로 복귀"
Start-Sleep -Milliseconds 1500
if (-not $NoRecord) { M record_stop | Out-Null }
Mark "끝"
if (-not $NoRecord) { [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false)) }
SetSize "Sign_Sliced" 4 2.4; SetSize "Sign_Simple" 4 2.4
if ($fail -eq 0) { "결과: 모두 통과" } else { "결과: 실패 $fail 건" }
