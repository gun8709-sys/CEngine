param([int]$Port = 8765, [string]$OutDir = "$env:TEMP\ce2d_phys")
# 2D 물리 PIE 자동 시험 (Demo2D 씬이 열려 있어야 한다):
#   1) 시작 후 공·상자가 중력으로 내려앉는지  2) 오른쪽으로 달려 동전 트리거 3개 수집 → 점수 글자 "코인 3"
#   3) 왼쪽으로 달려 상자 피라미드를 미는지 (키네마틱 몸체가 동적 상자를 밀어냄)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
New-Item -ItemType Directory -Force $OutDir | Out-Null
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class KeysPhys {
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void Down(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void Up(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
function Get([string]$id) {
    $out = & $mcp object_get (@{ id = $id } | ConvertTo-Json -Compress) -Port $Port | Out-String
    try { return $out | ConvertFrom-Json } catch { return $null } # 지워진 오브젝트는 오류 문구가 온다
}
function P([string]$id) { $o = Get $id; if (-not $o) { return "(없음)" }; "x={0:N2} y={1:N2} 회전={2:N1}" -f $o.position[0], $o.position[1], $o.rotation[2] }
function Score() { ((Get "Score").components | Where-Object { $_.type -eq "UIText" }).text }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

$ed = Get-Process ce_editor | Select-Object -First 1
[KeysPhys]::Down(0x12); [KeysPhys]::Up(0x12)   # Alt 를 한 번 눌러야 다른 프로세스 창을 앞으로 가져올 수 있다
[KeysPhys]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 200
$ball0 = Get "Ball"; $crate0 = Get "Crate_1"
& $mcp play_start '{"mode":"viewport"}' -Port $Port | Out-Null
Start-Sleep -Milliseconds 2000
"1) 내려앉음"
"  공: " + (P "Ball") + "   상자_2(위): " + (P "Crate_2") + "   상자_3(발판 B): " + (P "Crate_3")
$c2 = Get "Crate_2"; $c3 = Get "Crate_3"
Check ([math]::Abs($c2.position[1] - 1.5) -lt 0.05) "피라미드 위 상자 y≈1.5 유지"
Check ([math]::Abs($c3.position[1] - 4.5) -lt 0.05) "발판 B 상자 y≈4.5"
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\phys_0_settle.png" | Out-Null

"2) 동전 수집 (오른쪽으로 달리기)"
[KeysPhys]::Down(0x44); Start-Sleep -Milliseconds 900; [KeysPhys]::Up(0x44); Start-Sleep -Milliseconds 300
"  플레이어: " + (P "Player2D") + "   점수: " + (Score) + "   공: " + (P "Ball")
$ball = Get "Ball"
Check ([math]::Abs($ball.position[1] - 2.4) -lt 0.05) "공이 튕긴 뒤 발판 A 위(y≈2.4)에 멈춤"
Check ((Score) -eq "코인 3") "점수 글자 '코인 3'"
Check ($null -eq (Get "Coin_3") -and $null -eq (Get "Coin_5")) "닿은 동전 삭제"
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\phys_1_coins.png" | Out-Null

"3) 상자 밀기 (왼쪽으로 달리기)"
[KeysPhys]::Down(0x41); Start-Sleep -Milliseconds 1700
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\phys_2_push.png" | Out-Null
[KeysPhys]::Up(0x41); Start-Sleep -Milliseconds 800
"  플레이어: " + (P "Player2D")
"  상자_0: " + (P "Crate_0") + "   상자_1: " + (P "Crate_1") + "   상자_2: " + (P "Crate_2")
$c1 = Get "Crate_1"
Check ($c1.position[0] -lt $crate0.position[0] - 0.5) "상자_1 이 왼쪽으로 밀림 (처음 x=$($crate0.position[0]))"
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\phys_3_after.png" | Out-Null
$log = & $mcp log_get '{"count":40}' -Port $Port | Out-String
& $mcp play_stop '{}' -Port $Port | Out-Null
Start-Sleep -Milliseconds 300
$b = Get "Ball"
Check ([math]::Abs($b.position[1] - $ball0.position[1]) -lt 0.001) "정지 후 에디터 월드 공 위치 원래대로"
($log | ConvertFrom-Json) | Where-Object { $_ -match "수집|오류|ERROR|WARNING" } | ForEach-Object { "  로그: $_" }
"캡처: $OutDir"
if ($fail -eq 0) { "결과: 모두 통과" } else { "결과: 실패 $fail 건" }
