param([int]$x0, [int]$y0, [int]$x1, [int]$y1, [string]$order = "RL")
Add-Type @"
using System; using System.Runtime.InteropServices; using System.Text;
public static class W {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte sc, uint f, UIntPtr e);
  [DllImport("user32.dll")] public static extern IntPtr FindWindow(string c, string t);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
}
"@
[W]::SetProcessDPIAware() | Out-Null
$LD=2;$LU=4;$RD=8;$RU=16
function Btn($f){ [W]::mouse_event($f,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 40 }
[W]::SetCursorPos($x0,$y0) | Out-Null; Start-Sleep -Milliseconds 50
[W]::keybd_event(0x11,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 40
if ($order -eq "RL") { Btn $RD; Btn $LD } else { Btn $LD; Btn $RD }
for ($i=1; $i -le 10; $i++) { [W]::SetCursorPos($x0 + ($x1-$x0)*$i/10, $y0 + ($y1-$y0)*$i/10) | Out-Null; Start-Sleep -Milliseconds 20 }
Btn $LU; Btn $RU
[W]::keybd_event(0x11,0,2,[UIntPtr]::Zero)
Start-Sleep -Milliseconds 900
$h = (Get-Process ce_game).MainWindowHandle
$r = New-Object W+RECT
if ($h -ne [IntPtr]::Zero -and [W]::GetWindowRect($h, [ref]$r)) { "PIP rect: $($r.L),$($r.T) - $($r.R),$($r.B)" } else { "PIP window none" }
"screen: $([W]::GetSystemMetrics(0))x$([W]::GetSystemMetrics(1))"

