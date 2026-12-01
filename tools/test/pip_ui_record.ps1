param([string]$Exe = "C:\CustomEngine\build\bin\Release\ce_editor.exe")
# PIP 모드에서 (1) 게임 UI 버튼을 실제 마우스로 클릭 → UI 이벤트, 창은 끌리지 않음
#            (2) PIP 에 포커스를 주지 않은 채 전역 단축키 Ctrl+Alt+F9 로 녹화 시작/정지 → MP4 생성
# 에디터에서 버튼을 만들어 PIP 로 실행한다. 씬은 저장하지 않는다.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$m = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function J($tool, $json) { (& $m $tool $json | Out-String) | ConvertFrom-Json }
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class W32PipRec {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, UIntPtr e);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
"@
function HotkeyCtrlAltF9 {
  [W32PipRec]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero); [W32PipRec]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)
  [W32PipRec]::keybd_event(0x78, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 50
  [W32PipRec]::keybd_event(0x78, 0, 2, [UIntPtr]::Zero); [W32PipRec]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero); [W32PipRec]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)
}
$log = "C:\CustomEngine\build\bin\Release\pip.log"
$p = Start-Process $Exe -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject" -PassThru
Start-Sleep 6
$btn = J object_create '{"kind":"ui_button","name":"PipTest_Button"}'
J component_set_properties "{`"id`":`"$($btn.id)`",`"component`":`"UIButton`",`"properties`":{`"eventName`":`"pip_click`"}}" | Out-Null
J play_start '{"mode":"pip"}' | Out-Null
$h = [IntPtr]::Zero
for ($i = 0; $i -lt 40 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 500; $h = [W32PipRec]::FindWindow([NullString]::Value, "CustomEngine PIP") }
Start-Sleep 2
if ($h -eq [IntPtr]::Zero) { "PIP 창을 찾지 못함"; Stop-Process $p.Id; exit 1 }
$r = New-Object W32PipRec+RECT; [W32PipRec]::GetWindowRect($h, [ref]$r) | Out-Null
$w = $r.R - $r.L; $hh = $r.B - $r.T
$ss = if ($w * $hh -le 1600000) { 2 } else { 1 }
$lay = J ui_layout "{`"width`":$($w*$ss),`"height`":$($hh*$ss)}"
$n = $lay.nodes | Where-Object { $_.name -eq "PipTest_Button" } | Select-Object -First 1
$cx = $r.L + [int](($n.rect[0] + $n.rect[2]) / 2 / $ss); $cy = $r.T + [int](($n.rect[1] + $n.rect[3]) / 2 / $ss)
"PIP 창 ($($r.L),$($r.T)) ${w}x${hh}, 버튼 화면 좌표 ($cx, $cy)"

# 포커스는 에디터에 둔 채 전역 단축키로 녹화 시작
$ed = (Get-Process -Id $p.Id).MainWindowHandle
[W32PipRec]::SetForegroundWindow($ed) | Out-Null; Start-Sleep -Milliseconds 500
$fgBefore = [W32PipRec]::GetForegroundWindow()
HotkeyCtrlAltF9; Start-Sleep 1
"녹화 시작 후 포그라운드 창이 그대로인가: $([W32PipRec]::GetForegroundWindow() -eq $fgBefore) (PIP 가 포그라운드인가: $([W32PipRec]::GetForegroundWindow() -eq $h))"

# 버튼 클릭 (마우스 오버 → 누름 → 뗌)
[W32PipRec]::SetCursorPos($cx, $cy) | Out-Null; Start-Sleep -Milliseconds 500
[W32PipRec]::mouse_event(0x2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 150
[W32PipRec]::mouse_event(0x4, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 800
$r2 = New-Object W32PipRec+RECT; [W32PipRec]::GetWindowRect($h, [ref]$r2) | Out-Null
"클릭 후 창 위치 ($($r2.L),$($r2.T)) — 끌리지 않았나: $($r2.L -eq $r.L -and $r2.T -eq $r.T)"
# 다른 창으로 포커스를 옮긴 상태에서 녹화 정지
[W32PipRec]::SetCursorPos($r.L - 200, $r.T - 200) | Out-Null
[W32PipRec]::SetForegroundWindow($ed) | Out-Null; Start-Sleep 2
HotkeyCtrlAltF9; Start-Sleep 2
J play_stop '{}' | Out-Null
Start-Sleep 1
Stop-Process $p.Id
"pip.log:"; Get-Content $log -Encoding utf8 | Select-String "UI 이벤트|녹화|인코더|단축키|오류|실패"
