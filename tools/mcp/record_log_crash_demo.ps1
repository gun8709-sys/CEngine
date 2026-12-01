param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/log_crash_raw.mp4", [int]$Seconds = 52)
# 기능별 로그 · 크래시 보고 시연 (바탕화면 녹화, ffmpeg gdigrab). Debug 빌드 기준.
#   1) 크래시 보고서가 남은 상태로 에디터 시작 → 알림 창 → 보고서 열기(메모장) → 확인
#   2) Physics·Scene 로그 수준을 debug 로 올리고 Demo2D 플레이 → Output Log 에 카테고리와 함께 표시
#   3) 게임 크래시 → 알림 창 → 보고서 폴더 열기 (report.txt · minidump.dmp · log.txt)
# 끝나면 같은 이름 .txt 에 "초|자막" 을 남긴다 → tools/2d/caption_video.ps1 로 자막을 입힌다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$root = "C:/CustomEngine"
$bin = "$root/build/bin/Debug"
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class LcIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
[LcIn]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
function Focus() {
    $ed = Get-Process ce_editor | Select-Object -First 1
    [LcIn]::KDown(0x12); [LcIn]::KUp(0x12)
    [LcIn]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 300
}
function Click([string]$name) {
    $r = J editor_ui_rect @{ name = $name }
    if (-not $r) { Write-Host "  (클릭할 항목 없음: $name)"; return $false }
    [LcIn]::SetCursorPos([int]$r.center[0], [int]$r.center[1]) | Out-Null; Start-Sleep -Milliseconds 400
    [LcIn]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [LcIn]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 300
    return $true
}
function WaitEditor() { for ($i = 0; $i -lt 60; $i++) { try { $r = & $mcp undo_history '{}' -Port $Port | Out-String; if ($r -and -not $r.StartsWith("오류")) { return } } catch {}; Start-Sleep 1 } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

# 준비: 깨끗한 크래시 폴더에 보고서 2개 (게임 C++ 예외, 트레이 접근 위반) — 대화 상자 없이
Get-Process ce_editor, ce_game -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item -Recurse -Force "C:/CustomEngine/Samples/BotShowcase/Saved/Crashes" -ErrorAction SilentlyContinue
$env:CE_NO_CRASH_DIALOG = "1"
foreach ($a in @("--crash-test throw", "--tray --crash-test access")) {
    $p = Start-Process "$bin/ce_game.exe" -ArgumentList "--project C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject $a" -PassThru; $p.WaitForExit(30000) | Out-Null; Start-Sleep -Milliseconds 1100
}
Remove-Item Env:CE_NO_CRASH_DIALOG
Check (@(Get-ChildItem "C:/CustomEngine/Samples/BotShowcase/Saved/Crashes" -Directory).Count -eq 2) "시연용 크래시 보고서 2개"

New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$t0 = Get-Date
$ed = Start-Process "$bin/ce_editor.exe" -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject" -WorkingDirectory $root -PassThru
WaitEditor
Start-Sleep -Milliseconds 500
$ed.Refresh()
[LcIn]::ShowWindow($ed.MainWindowHandle, 9) | Out-Null # 최대화 해제 후 1920x1080 에 고정 → 그 영역만 녹화
[LcIn]::SetWindowPos($ed.MainWindowHandle, [IntPtr]::Zero, 0, 0, 1920, 1080, 0x0040) | Out-Null
Start-Sleep -Milliseconds 800
Focus
$ff = Start-Process ffmpeg -ArgumentList "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`"" -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 800
$sw.Restart()
Mark "에디터 시작: 지난 실행(게임·트레이)의 크래시 보고서를 알려 준다"
Start-Sleep 4

Mark "보고서 열기: 원인 위치(함수·파일:줄) · 콜스택 · 앱 상태 · 최근 동작 · 최근 로그"
Check (Click "crash_open_0") "보고서 열기 버튼"
Start-Sleep 7
Get-Process Notepad -ErrorAction SilentlyContinue | Where-Object { $_.StartTime -gt $t0 } | Stop-Process -Force
Focus
Mark "확인하면 다음 시작부터는 알리지 않는다"
Check (Click "crash_ok") "확인함 버튼"
Start-Sleep 1.5
Check (@((J crash_list @{ count = 5 }).reports | Where-Object { $_.new }).Count -eq 0) "확인 후 새 보고서 0개"

M scene_open @{ path = "$root/Samples/BotShowcase/Content/scenes/Demo2D.scene"; force = $true } | Out-Null
M viewport_set_camera @{ position = @(0, 2, 20); orthoHalfHeight = 7 } | Out-Null
M panel_focus @{ name = "Output Log" } | Out-Null
M log_set_level @{ spec = "Physics=debug,Scene=debug,Asset=debug" } | Out-Null
Mark "로그는 기능(카테고리)별: Physics·Scene·Asset 출력 수준만 debug 로 올림"
Start-Sleep 3
Focus
M play_start @{ mode = "viewport" } | Out-Null
Mark "플레이: Output Log 에 카테고리(Physics·Scene·Event·MCP …)와 함께 표시"
Start-Sleep 1
[LcIn]::KDown(0x27); Start-Sleep -Milliseconds 2200; [LcIn]::KUp(0x27)
Start-Sleep 2
$phys = J log_get @{ category = "Physics"; level = "debug"; count = 5 }
Check (@($phys).Count -gt 0) "Physics 카테고리 debug 로그 ($(@($phys).Count)줄)"
M play_stop @{} | Out-Null
Start-Sleep 1

Mark "게임이 크래시하면: 보고서를 저장하고 알림 창 → '예' 로 보고서 폴더 열기"
$g = Start-Process "$bin/ce_game.exe" -ArgumentList "--project C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject --crash-test access" -PassThru; $null = $g.Handle # 종료 코드를 읽으려면 핸들을 먼저 잡아 둔다
Start-Sleep 3.5
$box = [LcIn]::FindWindow("#32770", "game 크래시"); Check ($box -ne [IntPtr]::Zero) "크래시 알림 창"
[LcIn]::PostMessage($box, 0x0111, [IntPtr]6, [IntPtr]::Zero) | Out-Null # WM_COMMAND IDYES = 예
Start-Sleep 1.5
Mark "크래시 폴더: report.txt · minidump.dmp(Visual Studio 로 디버깅) · log.txt"
Start-Sleep 6
$g.WaitForExit(10000) | Out-Null
Check ($g.HasExited -and $g.ExitCode -ne 0) "게임 크래시 종료 (코드 $($g.ExitCode))"
(New-Object -ComObject Shell.Application).Windows() | Where-Object { $_.LocationURL -like "*Crashes*" } | ForEach-Object { $_.Quit() }
Start-Sleep 1
Focus
Mark "끝 — 자세한 내용은 docs/LOGGING.md"
$ff.WaitForExit(($Seconds + 10) * 1000) | Out-Null
$txt = [IO.Path]::ChangeExtension($Raw, ".txt")
[IO.File]::WriteAllLines($txt, $marks, [Text.UTF8Encoding]::new($false))
M log_set_level @{ spec = "*=info" } | Out-Null
"녹화: $Raw / 자막: $txt"
if ($fail -eq 0) { "결과: 모두 통과" } else { "결과: 실패 $fail 건" }
