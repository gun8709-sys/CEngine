param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/hotreload_raw.mkv", [int]$Seconds = 200, [string]$Config = "Debug")
# 핫 리로드·라이브 코딩 시연 (바탕화면 녹화, ffmpeg gdigrab). docs/HOT_RELOAD.md
#   준비: SpinDemo C++ 프로젝트가 $Config 로 빌드돼 있고 Main 씬에 SpinCube(SpinDemoSpinner)
#   에디터(PIE, 전체 화면) + 왼쪽 메모장(소스). 플레이 중 코드 수정·저장 → 자동 컴파일·적용 → 새 속성 → 컴파일 오류 → 되돌림
# 끝나면 같은 이름 .txt 에 "초|자막" → tools/2d/caption_video.ps1 로 자막
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$projDir = ("$env:USERPROFILE/CustomEngine Projects/SpinDemo") -replace '\\', '/'
$proj = "$projDir/SpinDemo.ceproject"
$exe = "$projDir/Binaries/$Config/SpinDemoEditor.exe"
$cpp = "$projDir/Source/SpinDemo/SpinDemoSpinner.cpp"
$hdr = "$projDir/Source/SpinDemo/SpinDemoSpinner.h"
$mcp = Join-Path (Split-Path $PSScriptRoot) "mcp/mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class HrIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
[HrIn]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); Write-Host "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { Write-Host "  통과: $msg" } else { Write-Host "  실패: $msg"; $script:fail++ } }
function WaitMcp([int]$sec = 60) { for ($i = 0; $i -lt $sec * 2; $i++) { $r = J hot_reload_status; if ($r) { return $r }; Start-Sleep -Milliseconds 500 }; return $null }
function WaitCompile([int]$after) { for ($i = 0; $i -lt 240; $i++) { Start-Sleep -Milliseconds 250; $s = J hot_reload_status; if ($s -and $s.finishedCompiles -gt $after) { return $s } }; return $null }
function FrontEditor() { $e = Get-Process SpinDemoEditor -ErrorAction SilentlyContinue | Select-Object -First 1; if ($e) { [HrIn]::KDown(0x12); [HrIn]::KUp(0x12); [HrIn]::SetForegroundWindow($e.MainWindowHandle) | Out-Null } }
$utf8 = [Text.UTF8Encoding]::new($false)
$cppOrig = [IO.File]::ReadAllText($cpp); $hdrOrig = [IO.File]::ReadAllText($hdr)
function ShowSource() {
    Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    Start-Process notepad $cpp | Out-Null
    $p = $null
    for ($i = 0; $i -lt 40; $i++) { $p = Get-Process notepad -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1; if ($p) { break }; Start-Sleep -Milliseconds 150 }
    if ($p) { [HrIn]::SetWindowPos($p.MainWindowHandle, [IntPtr](-1), 0, 60, 600, 640, 0x0040) | Out-Null; [HrIn]::SetForegroundWindow($p.MainWindowHandle) | Out-Null; Start-Sleep -Milliseconds 300; [HrIn]::KDown(0x11); [HrIn]::KDown(0x23); [HrIn]::KUp(0x23); [HrIn]::KUp(0x11) } # Ctrl+End: Tick 함수가 보이게
    Start-Sleep -Milliseconds 300
    FrontEditor
}
function SaveSource([string]$cppText, [string]$hdrText = $null) {
    if ($hdrText) { [IO.File]::WriteAllText($hdr, $hdrText, $utf8) }
    [IO.File]::WriteAllText($cpp, $cppText, $utf8)
    ShowSource
}

# ── 준비 ──
Get-Process ce_editor, ce_game, SpinDemoEditor, SpinDemo -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Process $exe -ArgumentList "`"$proj`""
if (-not (WaitMcp)) { throw "에디터 MCP 응답 없음" }
Start-Sleep 2
$e = Get-Process SpinDemoEditor | Select-Object -First 1
[HrIn]::ShowWindow($e.MainWindowHandle, 9) | Out-Null
[HrIn]::SetWindowPos($e.MainWindowHandle, [IntPtr]::Zero, 0, 0, 1920, 1040, 0x0040) | Out-Null
M live_coding @{ enabled = $true } | Out-Null
M object_select @{ id = "SpinCube" } | Out-Null
M panel_focus @{ name = "Details" } | Out-Null
M log_set_level @{ spec = "MCP=warn" } | Out-Null # 상태 확인 호출이 Output Log 를 덮지 않게
ShowSource
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$psi = New-Object Diagnostics.ProcessStartInfo "ffmpeg", "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`""
$psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.CreateNoWindow = $true
$ff = [Diagnostics.Process]::Start($psi)
Start-Sleep -Milliseconds 800
$sw.Restart()
try {
    Mark "C++ 프로젝트 에디터 + 프로젝트 소스 SpinDemoSpinner.cpp (왼쪽 메모장). 툴바 '● 컴파일' = 라이브 코딩 켬"
    Start-Sleep 5
    M play_start | Out-Null
    Start-Sleep -Milliseconds 600
    [HrIn]::KDown(0x10); [HrIn]::KDown(0x70); [HrIn]::KUp(0x70); [HrIn]::KUp(0x10) # Shift+F1: 마우스 놓기
    Mark "PIE 플레이 중 — SpinDemoSpinner 컴포넌트가 큐브를 돌리고 위아래로 흔든다"
    Start-Sleep 5

    $s0 = J hot_reload_status
    Mark "플레이를 멈추지 않고 코드 수정·저장: 회전 속도 x6"
    SaveSource ($cppOrig -replace 'degreesPerSecond \* dt;', 'degreesPerSecond * 6.0f * dt; // 라이브 코딩: 6배')
    $s = WaitCompile $s0.finishedCompiles
    Check ($s -and $s.lastOk) "회전 x6 적용"
    Mark ("라이브 코딩이 저장을 감지 → 모듈 DLL 만 컴파일·교체 ({0:N1}초). 게임은 계속 진행, 큐브가 6배 빠르게 회전" -f $s.lastBuildSeconds)
    Start-Sleep 7

    $hdr2 = $hdrOrig -replace '(    float bobSpeed = 2.0f;[^\r\n]*)', "`$1`r`n    float pulse = 0.4f;             // 크기 맥동 (새 속성)"
    $cpp2 = $cppOrig -replace '(    type.Property\(&SpinDemoSpinner::bobSpeed[^\r\n]*)', "`$1`r`n    type.Property(&SpinDemoSpinner::pulse, `"pulse`", `"크기 맥동`").Speed(0.01f);"
    $cpp2 = $cpp2 -replace 'degreesPerSecond \* dt;', "degreesPerSecond * 6.0f * dt;`r`n    const float k = 1.0f + pulse * std::sin(m_time * 8.0f);`r`n    go->scale = { k, k, k };"
    Mark "새 속성 pulse(크기 맥동) 추가 — 헤더·cpp 수정·저장"
    SaveSource $cpp2 $hdr2
    $s = WaitCompile $s.finishedCompiles
    Check ($s -and $s.lastOk) "새 속성 적용"
    Mark ("핫 리로드 #{0}: 새 속성이 Details 패널에 바로 나타나고 큐브가 맥동한다 ({1:N1}초)" -f $s.reloadCount, $s.lastBuildSeconds)
    Start-Sleep 8

    Mark "일부러 컴파일 오류를 넣고 저장"
    SaveSource ($cpp2 -replace 'go->scale = \{ k, k, k \};', 'go->scale = { k, k, k } // 세미콜론 빠짐')
    $s = WaitCompile $s.finishedCompiles
    Check ($s -and -not $s.lastOk) "오류 보고"
    $r = J editor_ui_rect @{ name = "hot_reload_compile" }
    if ($r) { [HrIn]::SetCursorPos([int]$r.center[0], [int]$r.center[1]) | Out-Null }
    Mark "컴파일 실패 → 버튼이 빨간색, 툴팁·Output Log 에 첫 오류 줄. 게임은 이전 코드로 계속 동작"
    Start-Sleep 8
    [HrIn]::SetCursorPos(640, 600) | Out-Null

    Mark "오류를 고쳐 저장 → 다시 자동 적용"
    SaveSource $cpp2
    $s = WaitCompile $s.finishedCompiles
    Check ($s -and $s.lastOk) "복구 적용"
    Start-Sleep 5
    M play_stop | Out-Null
    Mark ("플레이 정지. 이번 세션 핫 리로드 {0}회 — 에디터를 한 번도 다시 열지 않음" -f $s.reloadCount)
    Start-Sleep 4
    Mark "끝"
} finally {
    $ff.StandardInput.Write("q"); $ff.StandardInput.Flush(); $ff.WaitForExit(15000) | Out-Null
    [IO.File]::WriteAllText($hdr, $hdrOrig, $utf8); [IO.File]::WriteAllText($cpp, $cppOrig, $utf8)
    Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
    $n = (J hot_reload_status).finishedCompiles
    M live_coding @{ enabled = $false } | Out-Null
    M hot_reload | Out-Null
    WaitCompile $n | Out-Null
    [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Raw, ".txt"), $marks, $utf8)
}
if ($fail) { "실패 $fail 개" } else { "시연 녹화 완료: $Raw" }
