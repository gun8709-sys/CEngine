param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/input_raw.mkv", [int]$Seconds = 150)
# 개발용 입력 재현 시연 (바탕화면 녹화). docs/INPUT_SIM.md
#   PIE 데모 씬을 MCP 가상 입력(키보드·마우스·게임패드·터치·시간표)만으로 조작 → 에디터 UI(메뉴·콘솔 칸)를 editor_input 으로 클릭·한글 입력
#   실제 마우스·키보드는 쓰지 않는다. 끝나면 같은 이름 .txt 에 "초|자막" → tools/2d/caption_video.ps1
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class InDemo {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
"@
[InDemo]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); Write-Host "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
function Wait([double]$s) { Start-Sleep -Milliseconds ([int]($s * 1000)) }

Get-Process ce_editor, ce_game -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Process "$root/build/bin/Debug/ce_editor.exe" -ArgumentList "--project Samples/BotShowcase/BotShowcase.ceproject" -WorkingDirectory $root
for ($i = 0; $i -lt 120 -and -not (J project_get); $i++) { Start-Sleep -Milliseconds 500 }
Start-Sleep 2
$e = Get-Process ce_editor | Select-Object -First 1
[InDemo]::ShowWindow($e.MainWindowHandle, 9) | Out-Null
[InDemo]::SetWindowPos($e.MainWindowHandle, [IntPtr]::new(-1), 0, 0, 1920, 1040, 0x0040) | Out-Null # 녹화 동안 최상위 (다른 창이 가리지 않게)
[InDemo]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [InDemo]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero) # Alt: 전경 전환 허용
[InDemo]::SetForegroundWindow($e.MainWindowHandle) | Out-Null
[InDemo]::SetCursorPos(1910, 1030) | Out-Null # 실제 커서는 구석에 (가상 입력만 쓴다)
M log_set_level @{ spec = "MCP=warn" } | Out-Null
M scene_new @{ demo = $true; force = $true } | Out-Null
M panel_focus @{ name = "Output Log" } | Out-Null
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
$psi = New-Object Diagnostics.ProcessStartInfo "ffmpeg", "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`""
$psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.CreateNoWindow = $true
$ff = [Diagnostics.Process]::Start($psi)
Start-Sleep -Milliseconds 800
$sw.Restart()
try {
    Mark "개발용 입력 재현: 실제 키보드·마우스를 쓰지 않고 MCP 가상 입력만으로 조작한다"
    Wait 2.5
    M play_start | Out-Null
    Mark "PIE 시작 — 가상 입력은 마우스 잡기·창 포커스와 상관없이 게임에 들어간다"
    Wait 2.5
    Mark "input_key: W 를 1.2초 누름 → 앞으로 걷기"
    M input_key @{ key = "W"; action = "tap"; holdMs = 1200 } | Out-Null
    Wait 2
    Mark "input_key: Space 탭 → 점프"
    M input_key @{ key = "Space" } | Out-Null
    Wait 2
    Mark "input_mouse: 상대 이동(dx) → 시점 회전"
    for ($i = 0; $i -lt 30; $i++) { M input_mouse @{ action = "move"; dx = 12 } | Out-Null; Start-Sleep -Milliseconds 33 }
    Wait 1.5
    Mark "input_pad: 가상 게임패드 왼쪽 스틱 → 이동, 오른쪽 스틱 → 시점"
    M input_pad @{ action = "stick"; stick = "left"; x = 0; y = -1; holdMs = 1200 } | Out-Null
    Wait 1.4
    M input_pad @{ action = "stick"; stick = "right"; x = -1; y = 0; holdMs = 700 } | Out-Null
    Wait 1.2
    Mark "input_pad: South(A) 버튼 → 점프"
    M input_pad @{ action = "button"; button = "south" } | Out-Null
    Wait 2
    Mark "input_touch: 화면 왼쪽 절반 끌기 = 가상 스틱 이동"
    M input_touch @{ action = "hold"; id = 1; x = 0.25; y = 0.7; toX = 0.25; toY = 0.56; durationMs = 200; holdMs = 1200 } | Out-Null
    Wait 2
    Mark "input_touch: 오른쪽 절반 밀기 = 시점, 오른쪽 탭 = 점프"
    M input_touch @{ action = "swipe"; id = 2; x = 0.6; y = 0.5; toX = 0.85; toY = 0.5; durationMs = 500 } | Out-Null
    Wait 1.2
    M input_touch @{ action = "tap"; id = 3; x = 0.8; y = 0.4 } | Out-Null
    Wait 2
    Mark "input_sequence: 시간표 — D 0.6초 → A 0.6초 → Space (프레임 단위로 재생)"
    M input_sequence @{ steps = @(
        @{ atMs = 0; tool = "input_key"; args = @{ key = "D"; action = "tap"; holdMs = 600 } },
        @{ atMs = 700; tool = "input_key"; args = @{ key = "A"; action = "tap"; holdMs = 600 } },
        @{ atMs = 1400; tool = "input_key"; args = @{ key = "Space" } }
    ) } | Out-Null
    Wait 3
    M input_release_all | Out-Null
    M play_stop | Out-Null
    Wait 1
    Mark "editor_input: 에디터 UI 도 가상 포인터로 — 편집 메뉴 클릭"
    $r = J editor_ui_rect @{ name = "menu_edit" }
    M editor_input @{ action = "click"; x = $r.center[0]; y = $r.center[1] } | Out-Null
    Wait 2
    M editor_input @{ action = "key"; key = "Escape" } | Out-Null
    Wait 1
    Mark "editor_input: 콘솔 칸 클릭 → 한글 글자 입력 → Enter"
    $c = J editor_ui_rect @{ name = "console_input" }
    M editor_input @{ action = "click"; x = $c.center[0]; y = $c.center[1] } | Out-Null
    Wait 1
    foreach ($s in @("echo ", "가상 ", "입력으로 ", "친 ", "한글")) { M editor_input @{ action = "text"; text = $s } | Out-Null; Wait 0.35 }
    Wait 0.8
    M editor_input @{ action = "key"; key = "Return" } | Out-Null
    Wait 2
    Mark "Ctrl+Z 같은 단축키도 재현 — 큐브 만들기 → editor_input Ctrl+Z 로 취소"
    M object_create @{ kind = "cube"; name = "InputDemo_Cube" } | Out-Null
    Wait 1.5
    M editor_input @{ action = "click"; x = 900; y = 400 } | Out-Null
    Wait 0.6
    M editor_input @{ action = "key"; key = "Z"; mods = "ctrl" } | Out-Null
    Wait 2
    Mark "자동 시험: tools/mcp/test_input.ps1 (키보드·마우스·패드·터치·시간표·에디터 UI 18항목)"
    Wait 3
    Mark "끝"
    Wait 0.5
} finally {
    $ff.StandardInput.Write("q"); $ff.StandardInput.Flush()
    $ff.WaitForExit(15000) | Out-Null
    [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Raw, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
    [InDemo]::SetWindowPos($e.MainWindowHandle, [IntPtr]::new(-2), 0, 0, 0, 0, 0x0003) | Out-Null # 최상위 해제
    J input_release_all | Out-Null
    J scene_new @{ force = $true } | Out-Null
}
"녹화: $Raw"
