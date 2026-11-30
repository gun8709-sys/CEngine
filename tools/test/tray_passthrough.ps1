# 트레이 모드 전역 훅이 제스처가 아닌 입력을 다른 프로그램에 그대로 전달하는지 확인 (ce_game --tray 실행 중이어야 함)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class M { [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
 [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte sc, uint f, UIntPtr e); }
"@
[M]::SetProcessDPIAware() | Out-Null
$log = New-Object System.Collections.ArrayList
$f = New-Object Windows.Forms.Form; $f.StartPosition = 'Manual'; $f.Location = '600,300'; $f.Size = '500,400'; $f.TopMost = $true; $f.Text = "input test"
$f.Add_MouseDown({ [void]$log.Add("down $($_.Button) $($_.X),$($_.Y)") }); $f.Add_MouseUp({ [void]$log.Add("up $($_.Button) $($_.X),$($_.Y)") })
$f.Show()
function Pump($ms) { $end = (Get-Date).AddMilliseconds($ms); while ((Get-Date) -lt $end) { [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 10 } }
Pump 400
$p = $f.PointToScreen((New-Object Drawing.Point 100,100))
function Ev($fl) { [M]::mouse_event($fl,0,0,0,[UIntPtr]::Zero); Pump 40 }
function Case($name, [scriptblock]$body) { [M]::SetCursorPos($p.X,$p.Y) | Out-Null; Pump 100; $log.Clear(); [M]::keybd_event(0x11,0,0,[UIntPtr]::Zero); & $body; [M]::keybd_event(0x11,0,2,[UIntPtr]::Zero); Pump 400; "$name => " + ($log -join ' | ') }
Case "Ctrl+L click" { Ev 2; Ev 4 }
Case "Ctrl+R click" { Ev 8; Ev 16 }
Case "Ctrl+L hold 400ms" { Ev 2; Pump 400; Ev 4 }
Case "Ctrl+L drag 60px" { Ev 2; for($i=1;$i -le 6;$i++){ [M]::SetCursorPos($p.X+10*$i,$p.Y) | Out-Null; Pump 15 }; Ev 4 }
Case "Ctrl+L drag (real move events)" { Ev 2; for($i=1;$i -le 6;$i++){ [M]::mouse_event(1,10,0,0,[UIntPtr]::Zero); Pump 15 }; Ev 4 }
Case "L+R no Ctrl" { [M]::keybd_event(0x11,0,2,[UIntPtr]::Zero); Pump 30; Ev 2; Ev 8; Ev 4; Ev 16 }
Case "Ctrl+L+R gesture (expect empty)" { Ev 2; Ev 8; Ev 4; Ev 16 }
$f.Close()

