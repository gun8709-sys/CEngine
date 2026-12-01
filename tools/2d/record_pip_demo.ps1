param([string]$OutDir = "C:/CustomEngine/build/videos", [string]$Exe = "C:/CustomEngine/build/bin/Debug/ce_game.exe")
# PIP 모드 2D 플레이 시연: 바탕화면 녹화(ffmpeg gdigrab) 중 ce_game --pip 로 Demo2D 를 띄우고 키로 조작 → Esc 로 닫기.
# 구간 시각을 pip_demo_raw.txt 로 남긴다 (자막용)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class KP {
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  public static void Down(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void Up(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
$raw = "$OutDir/pip_demo_raw.mp4"
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::new()
function Mark([string]$t) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $t)) }
$D = 0x44; $A = 0x41; $SP = 0x20

# 에디터는 잠시 최소화 (바탕화면 위 PIP 가 보이게)
$ed = Get-Process ce_editor -ErrorAction SilentlyContinue | Select-Object -First 1
if ($ed) { [KP]::ShowWindow($ed.MainWindowHandle, 6) | Out-Null }
Start-Sleep -Milliseconds 600

$ff = Start-Process ffmpeg -ArgumentList "-v error -y -f gdigrab -framerate 30 -t 24 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$raw`"" -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 800
$sw.Start()
Mark "ce_game --pip : 2D 씬을 PIP 로 실행 (배경 투명 → 바탕화면 위에 게임만)"
$game = Start-Process $Exe -ArgumentList '--project', 'C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject', '--pip', '--pip-size', '880x520', '--scene', 'C:/CustomEngine/Samples/BotShowcase/Content/scenes/Demo2D.scene' -PassThru
for ($i = 0; $i -lt 40 -and $game.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 100; $game.Refresh() }
Start-Sleep -Milliseconds 1500
[KP]::SetForegroundWindow($game.MainWindowHandle) | Out-Null
$r = New-Object KP+RECT; [KP]::GetWindowRect($game.MainWindowHandle, [ref]$r) | Out-Null
[IO.File]::WriteAllText("$OutDir/pip_demo_rect.txt", "$($r.L) $($r.T) $($r.R) $($r.B)")
Start-Sleep -Milliseconds 400
Mark "PIP 창에 포커스 → 키보드로 조작 (D 오른쪽, Space 점프)"
[KP]::Down($D); Start-Sleep -Milliseconds 350
[KP]::Down($SP); Start-Sleep -Milliseconds 430; [KP]::Up($SP); [KP]::Up($D)
Start-Sleep -Milliseconds 900
Mark "발판 A → 발판 B 로 점프"
[KP]::Down($D); Start-Sleep -Milliseconds 350
[KP]::Down($SP); Start-Sleep -Milliseconds 500; [KP]::Up($SP)
Start-Sleep -Milliseconds 150; [KP]::Up($D)
Start-Sleep -Milliseconds 1200
Mark "A: 왼쪽으로 내려오기 · 카메라가 따라간다"
[KP]::Down($A); Start-Sleep -Milliseconds 1800; [KP]::Up($A)
Start-Sleep -Milliseconds 400
Mark "작은 점프 · 큰 점프"
[KP]::Down($SP); Start-Sleep -Milliseconds 90; [KP]::Up($SP); Start-Sleep -Milliseconds 900
[KP]::Down($SP); Start-Sleep -Milliseconds 500; [KP]::Up($SP); Start-Sleep -Milliseconds 1300
Mark "Esc: PIP 닫기"
[KP]::Down(0x1B); Start-Sleep -Milliseconds 80; [KP]::Up(0x1B)
$closed = $game.WaitForExit(5000)
Start-Sleep -Milliseconds 1200
Mark "끝"
$ff.WaitForExit(30000) | Out-Null
if ($ed) { [KP]::ShowWindow($ed.MainWindowHandle, 9) | Out-Null }
[IO.File]::WriteAllLines("$OutDir/pip_demo_raw.txt", $marks, [Text.UTF8Encoding]::new($false))
"PIP 종료: $closed (exit $($game.ExitCode))"
$marks
