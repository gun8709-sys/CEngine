param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/physics_events_raw.mp4", [switch]$NoRecord)
# 물리 보강 + 이벤트 시연 + 자동 시험 (PhysicsEvents2D 씬이 열려 있어야 한다)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class PeIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function M([string]$tool, $obj = @{}) { $j = if ($obj -is [string]) { $obj } else { $obj | ConvertTo-Json -Depth 8 -Compress }; & $mcp $tool $j -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
function Obj([string]$id) { J object_get @{ id = $id } }
function Pos([string]$id) { $o = Obj $id; if ($o) { $o.position } else { $null } }
function Events() { ((J events_recent).events | ForEach-Object { $_.name }) }
function Status() { ((Obj "Status").components | Where-Object { $_.type -eq "UIText" }).text }
function HoldUntil([byte]$vk, [scriptblock]$cond, [int]$maxMs = 15000) {
    [PeIn]::KDown($vk)
    $t0 = [Diagnostics.Stopwatch]::StartNew()
    while ($t0.ElapsedMilliseconds -lt $maxMs) { if (& $cond) { break }; Start-Sleep -Milliseconds 15 }
    [PeIn]::KUp($vk)
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function Show([string]$id, [string]$text, [int]$ms = 2300) { M object_select @{ id = $id; focus = $true } | Out-Null; Mark $text; Start-Sleep -Milliseconds $ms }

$ed = Get-Process ce_editor | Select-Object -First 1
[PeIn]::KDown(0x12); [PeIn]::KUp(0x12)
[PeIn]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
Start-Sleep -Milliseconds 300
M object_select @{ id = "Plate"; focus = $true } | Out-Null
Start-Sleep -Milliseconds 400
if (-not $NoRecord) { M record_start @{ target = "editor"; fps = 30; path = $Out } | Out-Null }
$sw.Restart()
Show "Crate_Push" "상자: 2D 강체 + 상자 충돌체 — 플레이어가 미는 속도 2.5m/s (무거울수록 천천히)"
Show "Plate" "발판: 트리거 이벤트(2D) — 'Crate_Push' 가 들어오면 'plate' 이벤트를 보낸다"
Show "Door" "문: 이벤트 받기 2개 — 'plate' 가 오면 0.3초 뒤 끄기 · 안내 글자 바꾸기" 2600
M object_create @{ kind = "empty"; name = "NewHinge"; position = @(2, 6.5, 0) } | Out-Null
M component_add @{ id = "NewHinge"; type = "HingeJoint2D" } | Out-Null
$nh = Obj "NewHinge"
Check ((($nh.components | ForEach-Object { $_.type }) -join ",") -eq "HingeJoint2D,Rigidbody2D,BoxCollider2D") "빈 오브젝트 + 경첩 조인트 → 강체·충돌체 자동 ($((($nh.components | ForEach-Object { $_.type }) -join ',')))"
Show "NewHinge" "빈 오브젝트에 경첩 조인트 하나만 → 2D 강체·충돌체가 자동으로 붙는다 (필수 컴포넌트)" 2600
M object_delete @{ id = "NewHinge" } | Out-Null
Show "Windmill" "풍차: 경첩 조인트 + 모터 120도/초 (월드 고정점)"
Show "Crate_Spring" "용수철 상자: 거리 조인트(용수철) + 타이머 이벤트 'bounce' 3초마다 위로 충격"
Show "Wheel_L" "수레 바퀴: 바퀴 조인트(서스펜션) — 'cart_go' 이벤트가 오면 모터 켜기" 2500
Show "GhostBall" "충돌 레이어: 유령 공(Ghost)은 땅(Ground)하고만 부딪혀 상자 더미를 통과" 2500
M object_select @{ id = "" } | Out-Null

$crate0 = Pos "Crate_Push"; $wheel0 = Pos "Wheel_L"; $ghost0 = Pos "GhostBall"
M play_start @{ mode = "viewport" } | Out-Null
Mark "플레이: 상자를 밀어 발판에 올린다"
Start-Sleep -Milliseconds 1200
HoldUntil 0x44 { (Pos "Crate_Push")[0] -ge -2.9 }
$c = Pos "Crate_Push"
Check ($c[0] -gt $crate0[0] + 4) "상자가 밀림 (x $($crate0[0]) → $("{0:N2}" -f $c[0]))"
Start-Sleep -Milliseconds 700
Mark "발판 → 'plate' 이벤트 → 문 열림 · 안내 글자"
$door = Obj "Door"
Check ((Events) -contains "plate") "'plate' 이벤트 발생"
Check (-not $door.active) "문 꺼짐 (지나갈 수 있음)"
Check ((Status) -like "문이 열렸다*") "안내 글자 바뀜"
$g = Pos "GhostBall"; $g2 = Pos "Crate_G2"
Check ([math]::Abs($g[1] - 0.45) -lt 0.1 -and [math]::Abs($g2[1] - 2.5) -lt 0.1) "유령 공은 상자를 통과해 땅 위(y≈0.45), 맨 위 상자는 그대로 (공 y=$("{0:N2}" -f $g[1]))"
Start-Sleep -Milliseconds 800
Mark "상자를 뛰어넘어 풍차·진자·용수철 상자를 지나 레버로"
[PeIn]::KDown(0x44); [PeIn]::KDown(0x20); Start-Sleep -Milliseconds 380; [PeIn]::KUp(0x20)
HoldUntil 0x44 { (Pos "Player2D")[0] -ge 15.9 } 9000
$s1 = (Pos "Crate_Spring")[1]; Start-Sleep -Milliseconds 350; $s2 = (Pos "Crate_Spring")[1]
Check ([math]::Abs($s1 - $s2) -gt 0.01) "용수철 상자가 움직임 (y $("{0:N2}" -f $s1) → $("{0:N2}" -f $s2))"
Check ((Events) -contains "bounce") "타이머 이벤트 'bounce'"
Mark "레버 → 'cart_go' → 바퀴 모터로 수레 출발"
Start-Sleep -Milliseconds 2600
$w = Pos "Wheel_L"
Check ((Events) -contains "cart_go") "'cart_go' 이벤트 발생"
Check ($w[0] -gt $wheel0[0] + 2) "수레가 오른쪽으로 감 (바퀴 x $($wheel0[0]) → $("{0:N2}" -f $w[0]))"

Mark "유령 공은 상자 더미를 통과해 땅에 (레이어)"
HoldUntil 0x44 { (Pos "Player2D")[0] -ge 21 } 3000
Start-Sleep -Milliseconds 1800
M play_stop | Out-Null
Mark "정지 → 편집 상태로 복귀"
Start-Sleep -Milliseconds 1500
if (-not $NoRecord) { M record_stop | Out-Null }
Mark "끝"
if (-not $NoRecord) { [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false)) }
if ($fail -eq 0) { "결과: 모두 통과" } else { "결과: 실패 $fail 건" }
