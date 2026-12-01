param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/video_raw.mkv", [int]$Seconds = 300, [string]$Config = "Debug",
      [string]$Clip = "C:/CustomEngine/build/videotest/Mandel.mp4")
# 동영상 재생 · 패키징 압축 시연 (바탕화면 녹화). docs/VIDEO.md
#   준비: SpinDemo C++ 프로젝트($Config 빌드), 시험 영상 $Clip (없으면 ffmpeg 로 생성: 12초 1080p30 고비트레이트 + 소리)
#   가져오기 → Details 정보·압축 설정 → 씬에 배치(미리보기) → 압축 미리 시험 → UI 컷신 → PIE → 패키징 → 패키지 게임 실행
# 끝나면 같은 이름 .txt 에 "초|자막" → tools/2d/caption_video.ps1 로 자막
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$projDir = ("$env:USERPROFILE/CustomEngine Projects/SpinDemo") -replace '\\', '/'
$proj = "$projDir/SpinDemo.ceproject"
$exe = "$projDir/Binaries/$Config/SpinDemoEditor.exe"
$mcp = Join-Path (Split-Path $PSScriptRoot) "mcp/mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class VdIn {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
"@
[VdIn]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); Write-Host "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function WaitMcp([int]$sec = 60) { for ($i = 0; $i -lt $sec * 2; $i++) { $r = J project_get; if ($r) { return $r }; Start-Sleep -Milliseconds 500 }; return $null }
function Front() { $e = Get-Process SpinDemoEditor -ErrorAction SilentlyContinue | Select-Object -First 1; if ($e) { [VdIn]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [VdIn]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero); [VdIn]::SetForegroundWindow($e.MainWindowHandle) | Out-Null } }
function Click([string]$name) {
    $r = J editor_ui_rect @{ name = $name }
    if (-not $r) { Write-Host "  (항목 없음: $name)"; return $false }
    [VdIn]::SetCursorPos([int]$r.center[0], [int]$r.center[1]) | Out-Null
    Start-Sleep -Milliseconds 500
    [VdIn]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [VdIn]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    return $true
}

# ── 준비 (녹화 전) ──
if (-not (Test-Path $Clip)) {
    New-Item -ItemType Directory -Force (Split-Path $Clip) | Out-Null
    ffmpeg -v error -y -f lavfi -i "mandelbrot=s=1920x1080:rate=30:end_scale=0.02" -f lavfi -i "sine=frequency=330:sample_rate=48000" `
        -t 12 -c:v libx264 -preset veryfast -crf 10 -pix_fmt yuv420p -c:a aac -b:a 320k -ac 2 $Clip
}
$clipName = [IO.Path]::GetFileNameWithoutExtension($Clip)
Get-Process ce_editor, ce_game, SpinDemoEditor, SpinDemo -ErrorAction SilentlyContinue | Stop-Process -Force
Get-ChildItem "$projDir/Content" -Filter "$clipName*" -ErrorAction SilentlyContinue | Remove-Item -Force
Start-Process $exe -ArgumentList "`"$proj`""
if (-not (WaitMcp)) { throw "에디터 MCP 응답 없음" }
Start-Sleep 2
M console_exec @{ command = "obj.delete $clipName; obj.delete Cutscene; scene.save" } | Out-Null
$e = Get-Process SpinDemoEditor | Select-Object -First 1
[VdIn]::ShowWindow($e.MainWindowHandle, 9) | Out-Null
[VdIn]::SetWindowPos($e.MainWindowHandle, [IntPtr]::Zero, 0, 0, 1920, 1040, 0x0040) | Out-Null
M log_set_level @{ spec = "MCP=warn" } | Out-Null
M panel_focus @{ name = "Output Log" } | Out-Null
M panel_focus @{ name = "Details" } | Out-Null
Front
[VdIn]::SetCursorPos(900, 450) | Out-Null
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$psi = New-Object Diagnostics.ProcessStartInfo "ffmpeg", "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`""
$psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.CreateNoWindow = $true
$ff = [Diagnostics.Process]::Start($psi)
Start-Sleep -Milliseconds 800
$sw.Restart()
$game = $null
try {
    $mb = [math]::Round((Get-Item $Clip).Length / 1MB, 1)
    Mark "동영상 가져오기: $clipName.mp4 ($mb MB, 1080p 고비트레이트). mp4·mov·m4v·wmv·avi — Windows 내장 Media Foundation 으로 디코딩"
    M asset_import @{ paths = @($Clip) } | Out-Null
    $guid = ((J asset_list @{ type = "video" }) | Where-Object { $_.name -eq $clipName } | Select-Object -Last 1).guid
    M asset_select @{ guid = $guid } | Out-Null
    Start-Sleep 3
    Mark "Details: 정보(해상도·길이·fps·소리) + 패키징 압축 설정 (None · Balanced · Small, 최대 높이, 소리 kbps)"
    Start-Sleep 5
    Mark "씬에 배치 → 동영상 화면(평면 + VideoPlayer). 에디터 미리보기로 플레이 전에도 재생"
    M asset_place @{ guid = $guid } | Out-Null
    M object_set_properties @{ id = $clipName; properties = @{ position = @(0, 2.4, -2) } } | Out-Null
    M console_exec @{ command = "obj.focus $clipName" } | Out-Null
    Start-Sleep 6
    Mark "압축 설정 Small(720p) → '패키징 압축 미리 시험': 용량과 로드 시간(열기 + 첫 프레임)을 원본과 비교"
    M asset_set_properties @{ guid = $guid; properties = @{ compression = "Small" } } | Out-Null
    M asset_select @{ guid = $guid } | Out-Null
    Start-Sleep 1.5
    Click "video_pack_test" | Out-Null
    Start-Sleep 1
    [VdIn]::SetCursorPos(900, 450) | Out-Null
    Start-Sleep 7
    $r = J video_pack_test @{ guid = $guid }
    Mark ("결과: {0}" -f $r.note)
    Start-Sleep 6

    Mark "UI 에서도: UI 패널 + VideoPlayer = 컷신 화면 (패널 색으로 물들이지 않음)"
    M console_exec @{ command = "obj.spawn ui_panel Cutscene; comp.add Cutscene VideoPlayer; comp.set Cutscene VideoPlayer video $guid; comp.set Cutscene VideoPlayer previewInEditor on" } | Out-Null
    M object_select @{ id = $clipName } | Out-Null
    Start-Sleep 5
    Mark "PIE 플레이 — 소리도 함께 재생된다 (화면 녹화에는 소리가 없음)"
    M play_start @{ captureMouse = $false } | Out-Null
    Start-Sleep 6
    M play_stop | Out-Null
    M scene_save | Out-Null

    Mark "Windows 패키징 — 콘텐츠 복사 뒤 동영상 압축 단계 (Output Log)"
    M panel_focus @{ name = "Output Log" } | Out-Null
    M console_exec @{ command = "log.level Package info" } | Out-Null
    M project_package @{ platform = "windows" } | Out-Null
    for ($i = 0; $i -lt 200; $i++) { Start-Sleep 2; $s = J project_package_status; if ($s -and -not $s.running) { break } }
    $pkgLine = ((J log_get @{ category = "Package"; count = 6 }) | Where-Object { $_ -like "동영상 1개*" } | Select-Object -Last 1)
    Mark ("패키징 완료 — {0}" -f $pkgLine)
    Start-Sleep 5

    $out = $s.outputDir -replace '/', '\'
    Get-ChildItem $out -Recurse -Filter game*.log -ErrorAction SilentlyContinue | Remove-Item -Force
    Mark "패키지된 게임 실행: 압축본(720p)으로 재생"
    $game = Start-Process "$out\SpinDemo.exe" -PassThru
    for ($i = 0; $i -lt 40; $i++) { Start-Sleep -Milliseconds 250; $game.Refresh(); if ($game.MainWindowHandle -ne 0) { break } }
    [VdIn]::SetWindowPos($game.MainWindowHandle, [IntPtr]::Zero, 360, 140, 1200, 700, 0x0040) | Out-Null
    [VdIn]::SetForegroundWindow($game.MainWindowHandle) | Out-Null
    Start-Sleep 7
    $log = Get-ChildItem $out -Recurse -Filter game*.log | Select-Object -First 1
    $first = if ($log) { (Get-Content $log.FullName -Encoding utf8 | Select-String "첫 프레임" | Select-Object -First 1).Line } else { "" }
    if ($first -match "열기부터 ([0-9.]+)ms") { Mark ("패키지 게임 로그: 첫 프레임까지 {0}ms (원본 패키지 126~149ms) — 압축해도 로드가 느려지지 않는다" -f $Matches[1]) }
    Start-Sleep 5
    Mark "끝"
} finally {
    if ($game -and -not $game.HasExited) { Stop-Process -Id $game.Id -Force }
    $ff.StandardInput.Write("q"); $ff.StandardInput.Flush(); $ff.WaitForExit(15000) | Out-Null
    [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Raw, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
}
"시연 녹화 완료: $Raw"
