param([string]$out = "C:\CustomEngine\build\shots", [switch]$keep, [switch]$twice, [switch]$button, [switch]$noshot3, [switch]$nosel, [switch]$noshots, [switch]$noreset)
# 에디터 시각 점검: 실행 → 기본 화면 → 뷰포트 클릭 선택 → PIE(Alt+P) → 뷰포트 클릭 후 W 이동 → Esc 정지
# 각 단계 창 캡처를 $out 에 저장. -keep 이면 마지막에 에디터를 닫지 않는다.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class W {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, UIntPtr e);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern IntPtr GetCapture();
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; }
  [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(PT p);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out PT p);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool GetClipCursor(out RECT r);
}
"@
[W]::SetProcessDPIAware() | Out-Null
New-Item -ItemType Directory -Force $out | Out-Null
$exe = "C:\CustomEngine\build\bin\Debug\ce_editor.exe"
$p = Start-Process $exe -ArgumentList $(if ($noreset) { "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject --frames 0" } else { "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject --reset-layout" }) -PassThru
$h = [IntPtr]::Zero; for ($i=0; $i -lt 50 -and $h -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 200; $p.Refresh(); $h = $p.MainWindowHandle }
Start-Sleep -Milliseconds 1500
[W]::SetForegroundWindow($h) | Out-Null
$r = New-Object W+RECT
[W]::GetWindowRect($h, [ref]$r) | Out-Null
function Shot($name) {
  if ($noshots) { return }
  [W]::GetWindowRect($h, [ref]$r) | Out-Null
  $w = $r.R - $r.L; $hh = $r.B - $r.T
  $bmp = New-Object Drawing.Bitmap $w, $hh
  $g = [Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size); $g.Dispose()
  $bmp.Save("$out\$name.png"); $bmp.Dispose()
}
function MoveTo($x, $y) { $sw = [W]::GetSystemMetrics(0); $sh = [W]::GetSystemMetrics(1); [W]::mouse_event(0x8001, [int]($x * 65535 / ($sw - 1)), [int]($y * 65535 / ($sh - 1)), 0, [UIntPtr]::Zero) }
function Click($x, $y) { MoveTo ($x - 6) ($y - 4); Start-Sleep -Milliseconds 120; MoveTo $x $y; Start-Sleep -Milliseconds 250; [W]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [W]::mouse_event(4,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 400 }
function KeyDown($vk) { [W]::keybd_event($vk, 0, 0, [UIntPtr]::Zero) }
function KeyUp($vk) { [W]::keybd_event($vk, 0, 2, [UIntPtr]::Zero) }
function Tap($vk) { KeyDown $vk; Start-Sleep -Milliseconds 60; KeyUp $vk; Start-Sleep -Milliseconds 300 }

# 창 안 비율 좌표 → 화면 좌표 (기본 레이아웃: 가운데 Viewport)
function At($fx, $fy) { return @([int]($r.L + ($r.R - $r.L) * $fx), [int]($r.T + ($r.B - $r.T) * $fy)) }

[W]::SetCursorPos(($r.L + 10), ($r.T + 10)) | Out-Null
Start-Sleep -Milliseconds 500
Shot "01_editor"

# 뷰포트 가운데 근처(데모 씬 Crate 쪽) 클릭 → 선택
if (-not $nosel) { $c = At 0.47 0.46; Click $c[0] $c[1] }
Shot "02_select"

# PIE 시작 (Alt+P, -button 이면 툴바 ▶ 버튼 클릭)
if ($button) { $c = At 0.38 0.099; Click $c[0] $c[1] } else { KeyDown 0x12; Tap 0x50; KeyUp 0x12 }
Start-Sleep -Milliseconds 800
if (-not $noshot3) { Shot "03_pie_start" }

# 뷰포트 클릭 → 마우스 잡기 → W 1.2초
$c = At 0.47 0.5; Click $c[0] $c[1]
if ($twice) { Click ($c[0]+5) $c[1] }
KeyDown 0x57; Start-Sleep -Milliseconds 1200; KeyUp 0x57
Start-Sleep -Milliseconds 300
Shot "04_pie_moved"

# Esc 정지
Tap 0x1B
Start-Sleep -Milliseconds 600
Shot "05_stopped"

if (-not $keep) { Stop-Process $p.Id -ErrorAction SilentlyContinue }
Get-Content "C:\CustomEngine\build\bin\Debug\editor.log" -Encoding utf8 | Select-Object -Last 15
