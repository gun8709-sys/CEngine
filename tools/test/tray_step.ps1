param([string]$step)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class T {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
}
"@
[T]::SetProcessDPIAware() | Out-Null
$p = Get-Process ce_game
$h = $p.MainWindowHandle
$r = New-Object T+RECT; [T]::GetWindowRect($h,[ref]$r)|Out-Null
"h=$h visible=$([T]::IsWindowVisible($h)) rect $($r.L),$($r.T)-$($r.R),$($r.B)"
if ($step -eq "min" -or $step -eq "close") {
  $x = $r.R - 24; if ($step -eq "min") { $x -= 32 }; $y = $r.T + 24
  [T]::SetCursorPos($x,$y)|Out-Null; Start-Sleep -Milliseconds 600
  [T]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 80; [T]::mouse_event(4,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 700
  "clicked $x,$y -> visible=$([T]::IsWindowVisible($h))"
}
