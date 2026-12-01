# 트레이 모드에서 PIP 버튼 시험: 제스처로 열기 → 최소화(숨김) → 제스처로 다시 열기 → 닫기 (트레이는 남아야 함)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class T {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
}
"@
[T]::SetProcessDPIAware() | Out-Null
Get-Process ce_game -EA SilentlyContinue | Stop-Process -Force
$p = Start-Process C:\CustomEngine\build\game\Debug\ce_game.exe -ArgumentList "--project C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject --tray" -PassThru
Start-Sleep 2
function Click($x,$y){ [T]::SetCursorPos($x,$y)|Out-Null; Start-Sleep -Milliseconds 500; [T]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [T]::mouse_event(4,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 700 }
& C:\CustomEngine\tools\test\tray_gesture.ps1 1000 600 1200 700 | Out-Null
$p.Refresh(); $h = $p.MainWindowHandle
$r = New-Object T+RECT; [T]::GetWindowRect($h,[ref]$r)|Out-Null
"열기: visible=$([T]::IsWindowVisible($h)) rect $($r.L),$($r.T)-$($r.R),$($r.B)"
$s = ($r.R-$r.L)/320.0; $by = $r.T + [int](24*$s); $closeX = $r.R - [int](24*$s); $minX = $closeX - [int](32*$s)
Click $minX $by
"최소화 후: visible=$([T]::IsWindowVisible($h)) 트레이프로세스=$(-not $p.HasExited)"
& C:\CustomEngine\tools\test\tray_gesture.ps1 1500 500 1600 500 | Out-Null
[T]::GetWindowRect($h,[ref]$r)|Out-Null
"다시 열기: visible=$([T]::IsWindowVisible($h)) rect $($r.L),$($r.T)-$($r.R),$($r.B)"
$by = $r.T + [int](24*$s); $closeX = $r.R - [int](24*$s)
Click $closeX $by
"닫기 후: PIP창존재=$([T]::IsWindow($h)) 트레이프로세스=$(-not $p.HasExited)"
"pid $($p.Id)"
