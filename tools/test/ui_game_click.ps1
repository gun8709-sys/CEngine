param([string]$Exe = "C:\CustomEngine\build\bin\Release\ce_editor.exe")
# 독립 실행 게임에서 실제 마우스로 UI 버튼 클릭 검증. ui_test.ps1 과 같은 방식으로 메뉴(커서 표시 캔버스)를 만들고
# Standalone 으로 실행 → 버튼 위로 커서 이동·클릭 → game.log 에서 UI 이벤트 확인. 씬은 저장하지 않는다.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$m = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function J($tool, $json) { (& $m $tool $json | Out-String) | ConvertFrom-Json }
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class W32 {
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
"@
$p = Start-Process $Exe -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject" -PassThru
Start-Sleep 6
$btn = J object_create '{"kind":"ui_button","name":"UITest_Menu"}'
J component_set_properties "{`"id`":`"$($btn.id)`",`"component`":`"UIButton`",`"properties`":{`"eventName`":`"menu_start`"}}" | Out-Null
$canvas = (J scene_list_objects '{"filter":"Canvas"}')
$cid = ($canvas | Select-Object -First 1).id; if (-not $cid) { $cid = $canvas.objects[0].id }
J component_set_properties "{`"id`":`"$cid`",`"component`":`"UICanvas`",`"properties`":{`"showCursor`":true}}" | Out-Null
J play_start '{"mode":"standalone"}' | Out-Null
Start-Sleep 5
$g = Get-Process ce_game | Sort-Object StartTime | Select-Object -Last 1
$h = $g.MainWindowHandle
[W32]::SetForegroundWindow($h) | Out-Null
Start-Sleep 1
$r = New-Object W32+RECT; [W32]::GetClientRect($h, [ref]$r) | Out-Null
$lay = J ui_layout "{`"width`":$($r.R),`"height`":$($r.B)}"
$n = $lay.nodes | Where-Object { $_.name -eq "UITest_Menu" } | Select-Object -First 1
$pt = New-Object W32+POINT; $pt.X = [int](($n.rect[0] + $n.rect[2]) / 2); $pt.Y = [int](($n.rect[1] + $n.rect[3]) / 2)
[W32]::ClientToScreen($h, [ref]$pt) | Out-Null
"게임 창 클라이언트 $($r.R)x$($r.B), 버튼 화면 좌표 ($($pt.X), $($pt.Y))"
[W32]::SetCursorPos($pt.X, $pt.Y) | Out-Null; Start-Sleep -Milliseconds 400
[W32]::mouse_event(0x2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 150
[W32]::mouse_event(0x4, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 600
J play_stop '{}' | Out-Null
Start-Sleep 1
Stop-Process $p.Id
$log = Get-Content "C:\CustomEngine\Samples\BotShowcase\Saved\Logs\game.log" -Encoding utf8 -ErrorAction SilentlyContinue
"game.log UI 줄:"; $log | Select-String "UI 이벤트|글꼴|오류|실패"
