# PIP 창 가장자리 크기 조절 자동 시험: 마우스 끌기를 흉내 내고 창 사각형을 출력한다
param([int]$ProcId)
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class PT {
 [StructLayout(LayoutKind.Sequential)] public struct R { public int l,t,r,b; }
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
 [DllImport("user32.dll")] public static extern void mouse_event(int f, int x, int y, int d, int e);
 [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
'@
$null = [PT]::SetProcessDPIAware()
$h = (Get-Process -Id $ProcId).MainWindowHandle
$script:r = New-Object PT+R
function Get-R { $null = [PT]::GetWindowRect($h, [ref]$script:r); $script:r }
function Show-R($tag) { $q = Get-R; "{0,-28} L={1} T={2} R={3} B={4} 크기={5}x{6}" -f $tag, $q.l, $q.t, $q.r, $q.b, ($q.r-$q.l), ($q.b-$q.t) }
function Invoke-Drag($x0, $y0, $x1, $y1) {
  $null = [PT]::SetCursorPos($x0, $y0); Start-Sleep -m 500
  [PT]::mouse_event(2,0,0,0,0); Start-Sleep -m 150
  for ($i = 1; $i -le 20; $i++) { $null = [PT]::SetCursorPos([int]($x0+($x1-$x0)*$i/20), [int]($y0+($y1-$y0)*$i/20)); Start-Sleep -m 30 }
  Start-Sleep -m 150; [PT]::mouse_event(4,0,0,0,0); Start-Sleep -m 400
}
Show-R "시작"
$q = Get-R; $cy = [int](($q.t+$q.b)/2); Invoke-Drag ($q.l+3) $cy ($q.l-150) $cy; Show-R "왼쪽 변 -150"
$q = Get-R; Invoke-Drag ($q.l+2) ($q.t+2) ($q.l+100) ($q.t+60); Show-R "왼쪽위 모서리 +100,+60"
$q = Get-R; $cx = [int](($q.l+$q.r)/2); $cy = [int](($q.t+$q.b)/2); Invoke-Drag $cx $cy ($cx-200) ($cy-100); Show-R "가운데 끌기(이동) -200,-100"
$q = Get-R; Invoke-Drag ($q.r-3) ($q.b-3) ($q.r+150) ($q.b+80); Show-R "오른쪽아래 모서리 +150,+80"
$q = Get-R; $cx = [int](($q.l+$q.r)/2); Invoke-Drag $cx ($q.t+3) $cx ($q.t+3000); Show-R "위 변 끝까지 아래로(최소)"
$q = Get-R; $cx = [int](($q.l+$q.r)/2); Invoke-Drag $cx ($q.b-3) $cx ($q.b+300); Show-R "아래 변 +300"
$q = Get-R; Invoke-Drag ($q.l+2) ($q.t+2) -5000 -5000; Show-R "왼쪽위 모서리 화면 끝까지"
$q = Get-R; Invoke-Drag ($q.r-3) ($q.b-3) ($q.r-600) ($q.b-400); Show-R "오른쪽아래 모서리 -600,-400"
