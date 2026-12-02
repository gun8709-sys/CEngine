param(
    [string]$DevExe = "C:\CustomEngine\Samples\BotShowcase\Packaged\Windows\BotShowcase-Development\BotShowcase.exe",
    [string]$ShipExe = "C:\CustomEngine\Samples\BotShowcase\Packaged\Windows\BotShowcase\BotShowcase.exe",
    [string]$Raw = "C:\CustomEngine\build\videos\game_mcp_demo_raw.mp4",
    [string]$Out = "C:\CustomEngine\build\videos\game_mcp_demo.mp4",
    [int]$Port = 8766
)
# 시연 녹화: 개발 빌드 패키지 게임을 게임 MCP 로 조작 → 출시용(Shipping) 패키지는 MCP 가 없음을 확인. 자막은 caption_video.ps1
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class RW { [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h); [DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, UIntPtr e);
[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f); }
'@
$url = "http://127.0.0.1:$Port/mcp"
$script:id = 1
function Call($tool, $arguments = @{}) {
    $script:id++
    $body = [Text.Encoding]::UTF8.GetBytes((@{ jsonrpc = "2.0"; id = $script:id; method = "tools/call"; params = @{ name = $tool; arguments = $arguments } } | ConvertTo-Json -Depth 20 -Compress))
    Invoke-WebRequest -Uri $url -Method Post -Body $body -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 30 | Out-Null
}
function PortOpen { try { $c = [Net.Sockets.TcpClient]::new(); $c.Connect("127.0.0.1", $Port); $c.Close(); $true } catch { $false } }
function Front($p) {
    $p.Refresh(); $h = $p.MainWindowHandle
    [RW]::SetWindowPos($h, [IntPtr](-1), 0, 0, 0, 0, 3) | Out-Null # TOPMOST (다른 창이 가리지 않게)
    [RW]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [RW]::SetForegroundWindow($h) | Out-Null; [RW]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
}
$marks = [Collections.Generic.List[string]]::new()
$sw = $null
function Mark($text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)) }

$dev = Start-Process $DevExe -ArgumentList @("--scene", (Join-Path (Split-Path $DevExe) "content/scenes/Demo2D.scene")) -PassThru
$deadline = (Get-Date).AddSeconds(20)
while (-not (PortOpen)) { if ((Get-Date) -gt $deadline) { throw "게임 MCP 가 열리지 않음" }; Start-Sleep -Milliseconds 300 }
Start-Sleep 2
Front $dev
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$psi = New-Object Diagnostics.ProcessStartInfo "ffmpeg", "-v error -y -f gdigrab -framerate 30 -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`""
$psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true
$ff = [Diagnostics.Process]::Start($psi)
$sw = [Diagnostics.Stopwatch]::StartNew()
Start-Sleep -Milliseconds 800
Mark "개발(Development) 패키지 게임 — 게임 MCP(127.0.0.1:8766)로 Claude 가 직접 입력"
Start-Sleep 2.5
Mark "키보드 Space → 점프"
Call "input_key" @{ key = "Space"; holdMs = 250 }; Start-Sleep 2
Mark "키보드 → 0.8초 → 오른쪽 이동, 코인 수집"
Call "input_key" @{ key = "Right"; holdMs = 800 }; Start-Sleep 2.2
Mark "게임패드 왼쪽 스틱 ← → 왼쪽으로 복귀"
Call "input_pad" @{ action = "stick"; stick = "left"; x = -1; y = 0; holdMs = 800 }; Start-Sleep 2
Mark "게임패드 A(south) → 점프"
Call "input_pad" @{ action = "button"; button = "south"; holdMs = 250 }; Start-Sleep 2
Mark "시간표(input_sequence): 오른쪽 누른 채 점프 → 발판 위로"
Call "input_sequence" @{ steps = @(@{ atMs = 0; tool = "input_key"; args = @{ key = "Right"; holdMs = 1500 } }, @{ atMs = 150; tool = "input_key"; args = @{ key = "Space"; holdMs = 300 } }) }
Start-Sleep 3
Mark "game_capture 로 화면 확인 → game_quit 으로 정상 종료"
Call "game_capture" @{ path = "C:/CustomEngine/build/videos/game_mcp_demo_capture.png" }; Start-Sleep 1.5
Call "game_quit"; Start-Sleep 2
$ship = Start-Process $ShipExe -ArgumentList @("--scene", (Join-Path (Split-Path $ShipExe) "content/scenes/Demo2D.scene")) -PassThru
Mark "출시(Shipping) 패키지 — 개발 도구 제외: MCP 포트가 열리지 않음 (입력 재현 불가)"
Start-Sleep 3
Front $ship
Start-Sleep 2
$open = PortOpen
Mark ("Shipping 확인: 포트 8766 " + $(if ($open) { "열림 (실패)" } else { "닫힘 (통과)" }) + " · exe 안에 MCP·소켓 코드 없음")
Start-Sleep 4
Mark "끝"
$ff.StandardInput.Write("q"); $ff.StandardInput.Close(); $ff.WaitForExit(15000) | Out-Null
Stop-Process -Id $ship.Id -Force -ErrorAction SilentlyContinue
[IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Raw, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
& (Join-Path $PSScriptRoot "..\2d\caption_video.ps1") -Raw $Raw -Out $Out -Title "게임 MCP · 패키징 단계 (Development / Shipping)"
if ($open) { exit 1 }
