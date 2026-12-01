param([int]$Port = 8765, [string]$OutDir = "$env:TEMP\ce2d")
# 2D 데모 PIE 자동 시험: 플레이 시작 → 오른쪽(D) 누르기 → 점프(Space) → 위치·바닥 상태 샘플 → 캡처 → 정지
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
New-Item -ItemType Directory -Force $OutDir | Out-Null
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Keys2D {
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void Down(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void Up(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
function Pos() {
    $o = (& $mcp object_get '{"id":"Player2D"}' -Port $Port | Out-String) | ConvertFrom-Json
    return "x={0:N2} y={1:N2}" -f $o.position[0], $o.position[1]
}
$ed = Get-Process ce_editor | Select-Object -First 1
[Keys2D]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
& $mcp play_start '{"mode":"viewport"}' -Port $Port | Out-Null
Start-Sleep -Milliseconds 1500
"착지 후: " + (Pos)
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\play_0_land.png" | Out-Null
[Keys2D]::Down(0x44); Start-Sleep -Milliseconds 350                   # D (오른쪽) — 발판 A(x 4~8) 앞에서 점프
"달리는 중: " + (Pos)
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\play_1_run.png" | Out-Null
[Keys2D]::Down(0x20); Start-Sleep -Milliseconds 180; $air = Pos       # Space (점프, 누른 채)
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\play_2_jump.png" | Out-Null
Start-Sleep -Milliseconds 250; [Keys2D]::Up(0x20); [Keys2D]::Up(0x44); Start-Sleep -Milliseconds 1200
"점프 중: " + $air
$after = Pos; "멈춘 뒤: " + $after + "  (발판 A 위 y=2.00 이면 통과)"
& $mcp viewport_capture '{}' -Port $Port -SaveImage "$OutDir\play_3_after.png" | Out-Null
& $mcp play_stop '{}' -Port $Port | Out-Null
"캡처: $OutDir"
