param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/port_raw.mp4", [int]$Seconds = 100, [string]$Config = "Release",
      [string]$UnityProj = "C:/Temp/CEPortTest/UnitySynth", [string]$UeExport = "C:/Temp/CEPortTest/UEExport", [string]$RealUnity = "C:/Unity/OneBeat")
# 다른 엔진 애셋 포팅 시연 (바탕화면 녹화, ffmpeg gdigrab). 먼저 시험 데이터를 만든다:
#   tools/porting/unity/make_synthetic_project.ps1 / UE: tools/porting/unreal/make_test_level.py (docs/PORTING.md)
#   1) Unity 시험 프로젝트: 미리 보기 → 가져오기 → 씬 열기 → 플레이
#   2) Unreal 내보내기 폴더: 가져오기 → 레벨 열기 → 플레이
#   3) 실제 Unity 프로젝트(uGUI): 가져오기 → 로비 씬 플레이
# 끝나면 같은 이름 .txt 에 "초|자막" → tools/2d/caption_video.ps1 로 자막. 만든 Content/Ported 는 끝에 지운다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$root = "C:/CustomEngine"
$bin = "$root/build/bin/$Config"
$mcp = Join-Path (Split-Path $PSScriptRoot) "mcp/mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class PtIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  public static void KDown(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 0, UIntPtr.Zero); }
  public static void KUp(byte vk) { keybd_event(vk, (byte)MapVirtualKey(vk, 0), 2, UIntPtr.Zero); }
}
"@
[PtIn]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
function Focus() {
    $ed = Get-Process ce_editor | Select-Object -First 1
    [PtIn]::KDown(0x12); [PtIn]::KUp(0x12)
    [PtIn]::SetForegroundWindow($ed.MainWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 300
}
function Click([string]$name) {
    $r = J editor_ui_rect @{ name = $name }
    if (-not $r) { Write-Host "  (클릭할 항목 없음: $name)"; return $false }
    [PtIn]::SetCursorPos([int]$r.center[0], [int]$r.center[1]) | Out-Null; Start-Sleep -Milliseconds 500
    [PtIn]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [PtIn]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 300
    return $true
}
function WaitEditor() { for ($i = 0; $i -lt 60; $i++) { try { $r = & $mcp undo_history '{}' -Port $Port | Out-String; if ($r -and -not $r.StartsWith("오류")) { return } } catch {}; Start-Sleep 1 } }
# 가져오기 결과가 나올 때까지 (열기 버튼이 생김)
function WaitResult([string]$btn, [int]$sec = 90) { for ($i = 0; $i -lt $sec * 2; $i++) { if (J editor_ui_rect @{ name = $btn }) { return $true }; Start-Sleep -Milliseconds 500 }; return $false }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

Get-Process ce_editor, ce_game -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item -Recurse -Force "$root/Samples/BotShowcase/Content/Ported" -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$ed = Start-Process "$bin/ce_editor.exe" -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject" -WorkingDirectory $root -PassThru
WaitEditor
M crash_mark_seen @{} | Out-Null
Start-Sleep -Milliseconds 500
$ed.Refresh()
[PtIn]::ShowWindow($ed.MainWindowHandle, 9) | Out-Null
[PtIn]::SetWindowPos($ed.MainWindowHandle, [IntPtr]::Zero, 0, 0, 1920, 1080, 0x0040) | Out-Null
Start-Sleep -Milliseconds 800
Focus
Click "crash_ok" | Out-Null # 지난 실행 크래시 알림이 화면을 가리지 않게
M scene_new @{ force = $true } | Out-Null
Start-Sleep -Milliseconds 800
Focus
$ff = Start-Process ffmpeg -ArgumentList "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`"" -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 800
$sw.Restart()

# ── 1) Unity 시험 프로젝트 ──
Mark "파일 > 다른 엔진에서 가져오기 > Unity 프로젝트 (Assets 폴더를 직접 읽는다)"
M port_window @{ source = "unity"; path = $UnityProj } | Out-Null
Start-Sleep 3
Focus
Mark "미리 보기: 파일을 만들지 않고 옮길 애셋 수와 옮기지 못하는 것(경고)을 보여 준다"
Check (Click "port_dry") "미리 보기 버튼"
Start-Sleep 4
Mark "가져오기: 텍스처·스프라이트 시트·FBX·머티리얼(Standard)·프리팹·씬 → Content/Ported"
Check (Click "port_run") "가져오기 버튼"
Check (WaitResult "port_open_1") "Unity 가져오기 결과"
Start-Sleep 3
Mark "씬 열기: 좌표(왼손→오른손)·중첩 모델 프리팹·머티리얼 리맵·스프라이트 슬라이스까지 그대로"
Check (Click "port_open_1") "씬 열기 버튼"
M port_window @{ close = $true } | Out-Null
M viewport_set_camera @{ position = @(-3, 4, 9); lookAt = @(0, 0.5, 0) } | Out-Null
Start-Sleep 5
Mark "플레이: Unity Main Camera 시점 (금색 상자 왼쪽, 빨간 구 오른쪽 — Unity 배치와 같다)"
Focus
M play_start @{ mode = "viewport" } | Out-Null
Start-Sleep 5
M play_stop @{} | Out-Null
Start-Sleep 1

# ── 2) Unreal ──
Mark "Unreal: UE 에디터에서 ce_export.py 로 내보낸 폴더 (FBX·TGA·WAV + 머티리얼 매개변수·레벨 JSON)"
M port_window @{ source = "unreal"; path = $UeExport } | Out-Null
Start-Sleep 3
Focus
Check (Click "port_run") "Unreal 가져오기 버튼"
Check (WaitResult "port_open_0") "Unreal 가져오기 결과"
Mark "가져오기: 메시 경계 상자로 축 변환(Z 위·cm → Y 위·m)을 스스로 검사한다"
Start-Sleep 4
Check (Click "port_open_0") "레벨 열기 버튼"
M port_window @{ close = $true } | Out-Null
M viewport_set_camera @{ position = @(0, 4, 9); lookAt = @(0, 0.72, 0) } | Out-Null
Start-Sleep 4
Mark "UE 레벨: 액터 배치·부착 계층·머티리얼 인스턴스 색·빛·카메라"
Start-Sleep 3
Focus
M play_start @{ mode = "viewport" } | Out-Null
Mark "플레이: UE CameraActor 시점"
Start-Sleep 5
M play_stop @{} | Out-Null
Start-Sleep 1

# ── 3) 실제 Unity 프로젝트 (uGUI) ──
if (Test-Path $RealUnity) {
    Mark "실제 Unity 프로젝트(URP·uGUI): 씬 4개·프리팹 6개를 한 번에"
    M port_window @{ source = "unity"; path = $RealUnity } | Out-Null
    Start-Sleep 2
    Focus
    Check (Click "port_run") "실제 프로젝트 가져오기 버튼"
    Check (WaitResult "port_open_8" 120) "실제 프로젝트 가져오기 결과"
    Mark "옮기지 못한 것(게임 스크립트·셰이더 그래프 등)은 종류별 개수로 알려 준다"
    Start-Sleep 5
    Check (Click "port_open_8") "로비 씬 열기"
    M port_window @{ close = $true } | Out-Null
    Start-Sleep 2
    Focus
    M play_start @{ mode = "viewport" } | Out-Null
    Mark "uGUI → 엔진 UI: Canvas·RectTransform·Image·TextMeshPro(한글)·Button"
    Start-Sleep 6
    M play_stop @{} | Out-Null
}
Mark "끝 — 자세한 내용은 docs/PORTING.md"
$ff.WaitForExit(($Seconds + 15) * 1000) | Out-Null
$txt = [IO.Path]::ChangeExtension($Raw, ".txt")
[IO.File]::WriteAllLines($txt, $marks, [Text.UTF8Encoding]::new($false))
Get-Process ce_editor -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
Remove-Item -Recurse -Force "$root/Samples/BotShowcase/Content/Ported" -ErrorAction SilentlyContinue
if ($fail -eq 0) { "결과: 모두 통과 ($Raw)" } else { "결과: 실패 $fail" }
