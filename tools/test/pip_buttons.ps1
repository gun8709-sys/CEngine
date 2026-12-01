param([string]$mode = "pip", [string]$extra = "")
# PIP 창 버튼(최소화·닫기) 시험: 오버 캡처 → 최소화 클릭 → 복원 → 닫기 클릭
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class W {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern IntPtr FindWindow(string c, string t);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
}
"@
[W]::SetProcessDPIAware() | Out-Null
$exe = "C:\CustomEngine\build\game\Debug\ce_game.exe"
$out = "C:\CustomEngine\build"
$args2 = @("--project", "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject", "--$mode") + ($extra -split ' ' | Where-Object { $_ })
$p = Start-Process $exe -ArgumentList $args2 -PassThru
Start-Sleep -Milliseconds 1500
$h = [IntPtr]::Zero; for ($i=0; $i -lt 30 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 200; $p.Refresh(); $h = $p.MainWindowHandle }
$r = New-Object W+RECT
[W]::GetWindowRect($h, [ref]$r) | Out-Null
"rect $($r.L),$($r.T)-$($r.R),$($r.B)"
$s = [Math]::Round(($r.R - $r.L) / 320.0, 2)
function Shot($name) {
  $pad = 20; $w = $r.R - $r.L + 2*$pad; $hh = $r.B - $r.T + 2*$pad
  $bmp = New-Object Drawing.Bitmap $w, $hh
  $g = [Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($r.L - $pad, $r.T - $pad, 0, 0, $bmp.Size); $g.Dispose()
  $bmp.Save("$out\$name.png"); $bmp.Dispose()
}
function Click($x, $y) { [W]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 400; [W]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [W]::mouse_event(4,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 500 }
$m = [int](10*$s); $bs = [int](28*$s); $gap = [int](4*$s)
$left = $extra -match "left"
if ($left) { $closeX = $r.L + $m + $bs/2; $minX = $closeX + $bs + $gap } else { $closeX = $r.R - $m - $bs/2; $minX = $closeX - $bs - $gap }
$by = $r.T + $m + $bs/2

[W]::SetCursorPos(5, 5) | Out-Null; Start-Sleep -Milliseconds 500; Shot "pipbtn_0_out"
[W]::SetCursorPos(($r.L+$r.R)/2, $r.B - 30) | Out-Null; Start-Sleep -Milliseconds 600; Shot "pipbtn_1_hover"
[W]::SetCursorPos($minX, $by) | Out-Null; Start-Sleep -Milliseconds 400; Shot "pipbtn_2_minhot"
[W]::SetCursorPos($closeX, $by) | Out-Null; Start-Sleep -Milliseconds 400; Shot "pipbtn_3_closehot"

Click $minX $by
"after min: iconic=$([W]::IsIconic($h)) visible=$([W]::IsWindowVisible($h)) alive=$(-not $p.HasExited)"
if ($mode -eq "pip") { [W]::ShowWindow($h, 9) | Out-Null } else { [W]::ShowWindow($h, 5) | Out-Null }
Start-Sleep -Milliseconds 800
[W]::GetWindowRect($h, [ref]$r) | Out-Null
"after restore: iconic=$([W]::IsIconic($h)) visible=$([W]::IsWindowVisible($h)) rect $($r.L),$($r.T)-$($r.R),$($r.B)"
Click $closeX $by
Start-Sleep -Milliseconds 800
"after close: exited=$($p.HasExited) pipVisible=$([W]::IsWindowVisible($h))"
if (-not $p.HasExited -and $mode -ne "tray") { Stop-Process $p.Id }
$p.Id
