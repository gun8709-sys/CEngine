param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/2D_physics_raw.mp4")
# 2D 물리 시연 녹화: 물리 오브젝트 선택 → 플레이(PIE)에서 공 낙하·동전 트리거 수집·상자 밀기 → 정지.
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
[K2]::Down(0x12); [K2]::Up(0x12) # Alt: 다른 프로세스 창을 앞으로 가져오기 허용
[K2]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 300
M record_start ('{"target":"editor","fps":30,"path":"' + $Out + '"}')
$sw.Restart()
M object_select '{"id":"Crate_1"}'; Mark "물리 상자: 동적 Rigidbody2D + BoxCollider2D"
Start-Sleep -Milliseconds 2200
M object_select '{"id":"Ball"}'; Mark "물리 공: CircleCollider2D (튕김 0.55)"
Start-Sleep -Milliseconds 2200
M object_select '{"id":"Coin_3"}'; Mark "동전: 원 트리거(노란 선) + Collectible2D"
Start-Sleep -Milliseconds 2200
M object_select '{"id":"Player2D"}'; Mark "주인공: 키네마틱 Rigidbody2D + BoxCollider2D"
Start-Sleep -Milliseconds 2000
M object_select '{"id":""}'
M play_start '{"mode":"viewport"}'; Mark "플레이: 중력으로 공이 떨어져 튕긴다"
Start-Sleep -Milliseconds 2600
Mark "오른쪽: 동전 트리거에 닿으면 수집 → 점수 +1"
Hold $D 950
Start-Sleep -Milliseconds 900
Mark "왼쪽: 키네마틱 몸체가 상자 피라미드를 밀어낸다"
Hold $A 1800
Start-Sleep -Milliseconds 1500
M play_stop; Mark "정지 → 편집 상태로 복귀 (물리 결과는 버림)"
Start-Sleep -Milliseconds 1800
M record_stop
Mark "끝"
[IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
"녹화: $Out"
$marks