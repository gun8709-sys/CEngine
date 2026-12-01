param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/2D_demo_raw.mp4")
# 2D 기능 시연 녹화: 에디터 2D 보기에서 오브젝트 선택 → 플레이(PIE)에서 달리기·점프·발판 오르기 → 정지.
# 구간 시각을 $Out 옆 .txt 로 남겨 자막을 붙일 때 쓴다.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class K2 {
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  public static void Down(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void Up(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)) }
function M([string]$tool, [string]$json = "{}") { & $mcp $tool $json -Port $Port | Out-Null }
function Hold([byte]$vk, [int]$ms) { [K2]::Down($vk); Start-Sleep -Milliseconds $ms; [K2]::Up($vk) }
$D = 0x44; $A = 0x41; $SP = 0x20

$ed = Get-Process ce_editor | Select-Object -First 1
[K2]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
M record_start ('{"target":"editor","fps":30,"path":"' + $Out + '"}')
$sw.Restart()
Mark "2D 보기: XY 평면을 직교 투영으로 편집"
Start-Sleep -Milliseconds 1500
M object_select '{"id":"Player2D"}'; Mark "주인공: 스프라이트 시트 8칸 + 애니메이터 + 플랫포머 이동"
Start-Sleep -Milliseconds 2200
M object_select '{"id":"Platform_A"}'; Mark "발판: 타일 반복 스프라이트 + 상자 충돌체"
Start-Sleep -Milliseconds 2200
M object_select '{"id":"Coin_0"}'; Mark "동전: 4칸 회전 애니메이션 (에디터에서도 미리보기)"
Start-Sleep -Milliseconds 2200
M object_select '{"id":"Camera2D"}'; Mark "카메라: 직교 + 주인공 따라가기"
Start-Sleep -Milliseconds 1800
M play_start '{"mode":"viewport"}'; Mark "플레이 시작 (PIE)"
Start-Sleep -Milliseconds 1500
Mark "D: 오른쪽 달리기"
[K2]::Down($D); Start-Sleep -Milliseconds 350
Mark "Space: 점프 → 발판 A 위로"
[K2]::Down($SP); Start-Sleep -Milliseconds 430; [K2]::Up($SP); [K2]::Up($D)
Start-Sleep -Milliseconds 900
Mark "발판 A → 발판 B 로 점프"
[K2]::Down($D); Start-Sleep -Milliseconds 350
[K2]::Down($SP); Start-Sleep -Milliseconds 500; [K2]::Up($SP)
Start-Sleep -Milliseconds 150; [K2]::Up($D)
Start-Sleep -Milliseconds 1200
Mark "A: 왼쪽으로 돌아가며 내려오기 (방향에 따라 좌우 뒤집기)"
Hold $A 1800
Start-Sleep -Milliseconds 300
Mark "짧게 누르면 낮은 점프, 길게 누르면 높은 점프"
Hold $SP 90; Start-Sleep -Milliseconds 900
Hold $SP 500; Start-Sleep -Milliseconds 1100
M play_stop; Mark "정지 → 편집 상태로 복귀"
Start-Sleep -Milliseconds 1500
M record_stop
Mark "끝"
[IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
"녹화: $Out"
$marks
