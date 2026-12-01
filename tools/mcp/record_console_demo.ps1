param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/console_raw.mkv", [int]$Seconds = 240, [string]$Config = "Debug")
# 개발용 콘솔 시연 (바탕화면 녹화, 실제 키 입력). docs/CONSOLE.md
#   준비: SpinDemo C++ 프로젝트($Config 빌드, Main 씬에 SpinCube, Spinner.cpp 에 콘솔 변수 예시)
#   ` 열기 → 이름 후보 → Tab 완성·인자 가이드 → 실행 → 앞 인자 기반 후보(컴포넌트·속성) → 오류 즉시 표시 → 모듈 변수(PIE 중) → mcp 틀
# 끝나면 같은 이름 .txt 에 "초|자막" → tools/2d/caption_video.ps1 로 자막
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$projDir = ("$env:USERPROFILE/CustomEngine Projects/SpinDemo") -replace '\\', '/'
$proj = "$projDir/SpinDemo.ceproject"
$exe = "$projDir/Binaries/$Config/SpinDemoEditor.exe"
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class CsIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  [DllImport("user32.dll")] public static extern short VkKeyScanW(char c);
  [StructLayout(LayoutKind.Sequential)] public struct KEYBDINPUT { public ushort wVk; public ushort wScan; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
  [StructLayout(LayoutKind.Explicit, Size = 40)] public struct INPUT { [FieldOffset(0)] public uint type; [FieldOffset(8)] public KEYBDINPUT ki; }
  [DllImport("user32.dll")] public static extern uint SendInput(uint n, INPUT[] inputs, int size);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
  public static void Char(char c) {
    INPUT[] a = new INPUT[2];
    a[0].type = 1; a[0].ki.wScan = c; a[0].ki.dwFlags = 4;
    a[1].type = 1; a[1].ki.wScan = c; a[1].ki.dwFlags = 4 | 2;
    SendInput(2, a, Marshal.SizeOf(typeof(INPUT)));
  }
}
"@
[CsIn]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); Write-Host "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function WaitMcp([int]$sec = 60) { for ($i = 0; $i -lt $sec * 2; $i++) { $r = J project_get; if ($r) { return $r }; Start-Sleep -Milliseconds 500 }; return $null }
function Key([byte]$vk) { [CsIn]::KDown($vk); [CsIn]::KUp($vk); Start-Sleep -Milliseconds 220 }
function TypeKeys([string]$s, [int]$delay = 90) {
    foreach ($c in $s.ToCharArray()) {
        $k = [CsIn]::VkKeyScanW($c); $vk = [byte]($k -band 0xFF); $shift = (($k -shr 8) -band 1) -ne 0
        if ($shift) { [CsIn]::KDown(0x10) }
        [CsIn]::KDown($vk); [CsIn]::KUp($vk)
        if ($shift) { [CsIn]::KUp(0x10) }
        Start-Sleep -Milliseconds $delay
    }
}
function Tab() { Key 0x09 }
function Enter() { Key 0x0D }
function Down() { Key 0x28 }
function ClearInput() { [CsIn]::KDown(0x11); Key 0x41; [CsIn]::KUp(0x11); Key 0x08 }
function Front() { $e = Get-Process SpinDemoEditor -ErrorAction SilentlyContinue | Select-Object -First 1; if ($e) { [CsIn]::KDown(0x12); [CsIn]::KUp(0x12); [CsIn]::SetForegroundWindow($e.MainWindowHandle) | Out-Null } }

Get-Process ce_editor, ce_game, SpinDemoEditor, SpinDemo -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Process $exe -ArgumentList "`"$proj`""
if (-not (WaitMcp)) { throw "에디터 MCP 응답 없음" }
Start-Sleep 2
$e = Get-Process SpinDemoEditor | Select-Object -First 1
[CsIn]::ShowWindow($e.MainWindowHandle, 9) | Out-Null
[CsIn]::SetWindowPos($e.MainWindowHandle, [IntPtr]::Zero, 0, 0, 1920, 1040, 0x0040) | Out-Null
M log_set_level @{ spec = "MCP=warn" } | Out-Null
M panel_focus @{ name = "Details" } | Out-Null
Front
[CsIn]::SetCursorPos(900, 400) | Out-Null
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$psi = New-Object Diagnostics.ProcessStartInfo "ffmpeg", "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`""
$psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.CreateNoWindow = $true
$ff = [Diagnostics.Process]::Start($psi)
Start-Sleep -Milliseconds 800
$sw.Restart()
try {
    Mark "개발용 콘솔: Output Log 맨 아래 입력 줄. 백틱(``) 키로 바로 연다"
    Start-Sleep 2
    Key 0xC0 # `
    Start-Sleep 1
    Mark "명령 이름 일부만 쳐도 후보 목록 — 사용법(인자 형식)과 설명이 함께 나온다"
    TypeKeys "obj"
    Start-Sleep 3
    TypeKeys ".sp"
    Start-Sleep 1.5
    Mark "Tab 으로 완성 → 인자 가이드: 지금 입력할 인자가 노란색, enum 값이 후보로"
    Tab
    Start-Sleep 3
    TypeKeys "cu"
    Start-Sleep 1.2
    Tab
    TypeKeys "DemoBox"
    Start-Sleep 1.5
    Mark "Enter 로 실행 → 큐브 생성, 결과는 Output Log 의 Console 줄"
    Enter
    Start-Sleep 2.5
    Mark "obj.set: 오브젝트 이름도 씬에서 후보로, 속성은 enum 후보"
    TypeKeys "obj.set De"
    Start-Sleep 1.5
    Tab
    TypeKeys "po"
    Start-Sleep 1.5
    Tab
    TypeKeys "0 2.5 0"
    Start-Sleep 1.2
    Enter
    Start-Sleep 2
    Mark "comp.set: 앞에 쓴 오브젝트의 컴포넌트 → 그 컴포넌트의 속성과 현재 값이 후보로"
    TypeKeys "comp.set DemoBox "
    Start-Sleep 2.5
    TypeKeys "Me"
    Tab
    Start-Sleep 3
    TypeKeys "col"
    Start-Sleep 1.2
    Tab
    TypeKeys "1 0.25 0.2 1"
    Start-Sleep 1.2
    Enter
    Start-Sleep 2.5
    Mark "잘못된 값은 실행 전에 바로 빨간 글로 알려 준다"
    TypeKeys "gc.config abc "
    Start-Sleep 3.5
    ClearInput
    TypeKeys "log.level Physics loud "
    Start-Sleep 3.5
    ClearInput
    Mark "프로젝트 C++ 모듈의 CE_CONSOLE_VAR 변수 — 이름 옆에 현재 값"
    TypeKeys "spin"
    Start-Sleep 3.5
    ClearInput
    TypeKeys "play pie"
    Enter
    Start-Sleep 2.5
    Key 0xC0 # PIE 중에도 ` 로 마우스를 놓고 콘솔로
    Start-Sleep 0.8
    Mark "PIE 중 백틱(``) → 콘솔. SpinDemoSpinner.speedScale 5 → 회전 5배 (게임 진행 중 바로 반영)"
    TypeKeys "SpinDemoSpinner.speedScale 5"
    Start-Sleep 1.5
    Enter
    Start-Sleep 4.5
    Mark "mcp: 모든 MCP 도구를 콘솔에서 — 도구 설명이 후보로, Tab 이면 스키마로 만든 JSON 틀"
    TypeKeys "mcp gc_"
    Start-Sleep 2.5
    ClearInput
    TypeKeys "mcp object_create "
    Start-Sleep 2
    Tab
    Start-Sleep 3
    ClearInput
    TypeKeys "stop; help obj"
    Start-Sleep 1
    Enter
    Mark "';' 로 여러 명령 · help 로 목록. 명령 추가는 .cpp 에 CE_CONSOLE_COMMAND(이름, 사용법, 설명) 몇 줄"
    Start-Sleep 5
    Mark "끝"
} finally {
    $ff.StandardInput.Write("q"); $ff.StandardInput.Flush(); $ff.WaitForExit(15000) | Out-Null
    M console_exec @{ command = "stop; scene.new" } | Out-Null
    [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Raw, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
}
"시연 녹화 완료: $Raw"
