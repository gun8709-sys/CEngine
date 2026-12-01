param([int]$Port = 8765, [string]$Raw = "C:/CustomEngine/build/videos/project_raw.mkv", [int]$Seconds = 400, [string]$Config = "Release")
# 엔진·프로젝트 분리 + GC·델타 직렬화 시연 (바탕화면 녹화, ffmpeg gdigrab). docs/PROJECTS.md, docs/GC.md
#   준비: SpinDemo C++ 프로젝트 (ce_editor --new-project "%USERPROFILE%/CustomEngine Projects" --name SpinDemo --template cpp)
#         + Release 빌드 (ce_editor --build-project <파일> --config Release), 씬에 SpinCube(SpinDemoSpinner) 저장, 파일 연결 등록
#   1) 프로젝트 브라우저 (최근·새 프로젝트)  2) 엔진과 분리된 프로젝트 폴더  3) .ceproject 열기 → 프로젝트 전용 에디터
#   4) 새 C++ 컴포넌트 → 빌드하고 다시 열기 → PIE·Standalone  5) 증분 GC·델타 직렬화
# 끝나면 같은 이름 .txt 에 "초|자막" → tools/2d/caption_video.ps1 로 자막
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$root = "C:/CustomEngine"
$eng = "$root/build/bin/$Config/ce_editor.exe"
$projDir = ("$env:USERPROFILE/CustomEngine Projects/SpinDemo") -replace '\\', '/'
$proj = "$projDir/SpinDemo.ceproject"
$mcp = Join-Path (Split-Path $PSScriptRoot) "mcp/mcp_call.ps1"
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class PdIn {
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
[PdIn]::SetProcessDPIAware() | Out-Null
function M([string]$tool, $obj = @{}) { & $mcp $tool ($obj | ConvertTo-Json -Depth 8 -Compress) -Port $Port | Out-String }
function J([string]$tool, $obj = @{}) { try { (M $tool $obj) | ConvertFrom-Json } catch { $null } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)); Write-Host "  [$("{0:N1}" -f $sw.Elapsed.TotalSeconds)s] $text" }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { Write-Host "  통과: $msg" } else { Write-Host "  실패: $msg"; $script:fail++ } }
function WaitMcp([int]$sec = 90) { for ($i = 0; $i -lt $sec * 2; $i++) { try { $r = & $mcp project_get '{}' -Port $Port 2>$null | Out-String; if ($r -and -not $r.StartsWith("오류")) { return ($r | ConvertFrom-Json) } } catch {}; Start-Sleep -Milliseconds 500 }; return $null }
function WaitProc([string]$name, [int]$sec = 120) { for ($i = 0; $i -lt $sec * 4; $i++) { $p = Get-Process $name -ErrorAction SilentlyContinue | Select-Object -First 1; if ($p -and $p.MainWindowHandle -ne 0) { return $p }; Start-Sleep -Milliseconds 250 }; return $null }
function WaitGone([string]$name, [int]$sec = 30) { for ($i = 0; $i -lt $sec * 4; $i++) { if (-not (Get-Process $name -ErrorAction SilentlyContinue)) { return $true }; Start-Sleep -Milliseconds 250 }; return $false }
function Front($p, [bool]$max = $false) {
    $p.Refresh()
    if ($max) { [PdIn]::ShowWindow($p.MainWindowHandle, 9) | Out-Null; [PdIn]::SetWindowPos($p.MainWindowHandle, [IntPtr]::Zero, 0, 0, 1920, 1080, 0x0040) | Out-Null }
    [PdIn]::KDown(0x12); [PdIn]::KUp(0x12)
    [PdIn]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 400
}
function MoveTo([string]$name) {
    $r = J editor_ui_rect @{ name = $name }
    if (-not $r) { Write-Host "  (항목 없음: $name)"; return $false }
    [PdIn]::SetCursorPos([int]$r.center[0], [int]$r.center[1]) | Out-Null
    return $true
}
function Click([string]$name) {
    if (-not (MoveTo $name)) { return $false }
    Start-Sleep -Milliseconds 450
    [PdIn]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60; [PdIn]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 350
    return $true
}
function TypeText([string]$s) {
    foreach ($ch in $s.ToCharArray()) {
        $up = [char]::IsUpper($ch)
        $vk = [byte][char]::ToUpper($ch)
        if ($up) { [PdIn]::KDown(0x10) }
        [PdIn]::KDown($vk); [PdIn]::KUp($vk)
        if ($up) { [PdIn]::KUp(0x10) }
        Start-Sleep -Milliseconds 70
    }
}
function Key([byte]$vk, [bool]$ctrl = $false) { if ($ctrl) { [PdIn]::KDown(0x11) }; [PdIn]::KDown($vk); [PdIn]::KUp($vk); if ($ctrl) { [PdIn]::KUp(0x11) }; Start-Sleep -Milliseconds 150 }

# ── 준비 ──
Get-Process ce_editor, ce_game, SpinDemoEditor, SpinDemo -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item "$projDir/Source/SpinDemo/SpinDemoPulse.*" -ErrorAction SilentlyContinue
# 지난 시연에서 만든 컴포넌트를 빼고 프로젝트 에디터를 다시 빌드해 둔다 (녹화 전, 화면 밖)
& $eng --build-project $proj --config $Config 2>&1 | Select-String "error|완료" | ForEach-Object { "  " + $_.Line }
New-Item -ItemType Directory -Force (Split-Path $Raw) | Out-Null
# 표준 입력으로 q 를 보내 정상 종료한다 (강제 종료하면 마지막 몇 초가 파일에 안 남는다)
$psi = New-Object Diagnostics.ProcessStartInfo "ffmpeg", "-v error -y -f gdigrab -framerate 30 -t $Seconds -offset_x 0 -offset_y 0 -video_size 1920x1080 -i desktop -c:v libx264 -preset ultrafast -pix_fmt yuv420p `"$Raw`""
$psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true; $psi.CreateNoWindow = $true
$ff = [Diagnostics.Process]::Start($psi)
Start-Sleep -Milliseconds 800
$sw.Restart()

# ── 1) 프로젝트 브라우저 ──
Mark "엔진 에디터(ce_editor.exe)를 프로젝트 없이 실행 → 프로젝트 브라우저 (최근 프로젝트: C++ / 콘텐츠 전용)"
$b = Start-Process $eng -PassThru
$bp = WaitProc ce_editor 20
Check ($null -ne $bp) "프로젝트 브라우저 창"
if ($bp) { Front $bp }
Start-Sleep 6
Stop-Process -Id $b.Id -Force -ErrorAction SilentlyContinue
Mark "새 프로젝트 탭: 빈 / C++ / 샘플 템플릿 — 기본 위치는 엔진 밖 사용자 폴더"
$b = Start-Process $eng -ArgumentList "--project-browser --browser-tab new" -PassThru
$bp = WaitProc ce_editor 20
if ($bp) { Front $bp }
Start-Sleep 6
Stop-Process -Id $b.Id -Force -ErrorAction SilentlyContinue

# ── 2) 프로젝트 폴더 ──
Mark "프로젝트 폴더는 엔진(C:\CustomEngine)과 따로: SpinDemo.ceproject · Content · Source · SpinDemo.slnx · Binaries · Saved"
$shell = New-Object -ComObject Shell.Application
$before = @($shell.Windows() | ForEach-Object { $_.HWND })
Start-Process explorer.exe -ArgumentList "`"$($projDir -replace '/', '\')`""
Start-Sleep 3
$win = $shell.Windows() | Where-Object { $before -notcontains $_.HWND } | Select-Object -First 1
if ($win) { [PdIn]::SetWindowPos([IntPtr]$win.HWND, [IntPtr]::Zero, 360, 200, 1200, 640, 0x0040) | Out-Null; [PdIn]::SetForegroundWindow([IntPtr]$win.HWND) | Out-Null }
Start-Sleep 5
if ($win) { $win.Quit() }

# ── 3) .ceproject 열기 ──
Mark ".ceproject 열기(파일 연결) → 엔진 에디터가 C++ 모듈을 보고 프로젝트 전용 SpinDemoEditor.exe 로 넘김"
Start-Process $proj
$ed = WaitProc SpinDemoEditor 60
Check ($null -ne $ed) "SpinDemoEditor 실행"
$info = WaitMcp
Check ($info -and $info.compiledModule -eq "SpinDemo") "프로젝트 모듈이 들어간 에디터 (compiledModule=$($info.compiledModule))"
Front $ed $true
M crash_mark_seen @{} | Out-Null
Click "crash_ok" | Out-Null
$objs = J scene_list_objects @{}
$cube = $objs.objects | Where-Object { $_.name -eq "SpinCube" } | Select-Object -First 1
if (-not $cube) { $cube = $objs | Where-Object { $_.name -eq "SpinCube" } | Select-Object -First 1 }
Check ($null -ne $cube) "씬의 SpinCube"
M object_select @{ id = $cube.id } | Out-Null
Start-Sleep 2
Mark "Source/SpinDemo 의 C++ 컴포넌트 SpinDemoSpinner 가 Details·컴포넌트 메뉴에 그대로 — PIE"
M play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null
Start-Sleep 5
M play_stop @{} | Out-Null
Start-Sleep 1

# ── 4) 새 C++ 컴포넌트 ──
Mark "파일 > 프로젝트: 솔루션 생성·열기, 새 C++ 컴포넌트, C++ 모듈 다시 빌드, 파일 연결"
Front $ed
Check (Click "menu_file") "파일 메뉴"
Start-Sleep -Milliseconds 600
MoveTo "menu_project" | Out-Null
Start-Sleep 3
Check (Click "menu_new_cpp") "새 C++ 컴포넌트 메뉴"
Start-Sleep 1
Mark "새 C++ 컴포넌트 'SpinDemoPulse' → Source/SpinDemo 에 .h/.cpp 생성 + 솔루션 재생성"
Check (Click "cpp_name") "이름 칸"
Key 0x41 $true # Ctrl+A
Set-Clipboard -Value "SpinDemoPulse" # 한글 IME 상태와 상관없게 붙여넣기
Key 0x56 $true # Ctrl+V
Start-Sleep -Milliseconds 500
Check (Click "cpp_create") "만들기"
Start-Sleep 4
Check (Test-Path "$projDir/Source/SpinDemo/SpinDemoPulse.cpp") "SpinDemoPulse.cpp 생성"

Mark "코드 작성 (시연은 스크립트가 파일을 고침): 크기가 숨 쉬듯 커졌다 작아지는 컴포넌트"
$h = @'
#pragma once
#include "ce/Components.h"

// 크기를 사인파로 키웠다 줄이는 컴포넌트 (시연용)
class SpinDemoPulse : public ce::Component
{
    CE_CLASS(SpinDemoPulse, ce::Component)
public:
    float amount = 0.35f; // 크기 변화 비율
    float speed = 1.5f;   // 초당 횟수

    void BeginPlay() override;
    void Tick(float dt) override;

private:
    float m_time = 0.0f;
    ce::Vec3 m_base{ 1, 1, 1 };
};
'@
$cpp = @'
#include "SpinDemoPulse.h"

#include "ce/GameObject.h"

#include <cmath>

CE_IMPLEMENT_CLASS(SpinDemoPulse, "SpinDemo 숨쉬기")
{
    type.Property(&SpinDemoPulse::amount, "amount", "크기 변화").Speed(0.01f);
    type.Property(&SpinDemoPulse::speed, "speed", "속도").Speed(0.05f);
}

void SpinDemoPulse::BeginPlay()
{
    m_base = Owner()->scale;
}

void SpinDemoPulse::Tick(float dt)
{
    m_time += dt;
    const float s = 1.0f + amount * std::sin(m_time * speed * 6.2831853f);
    Owner()->scale = m_base * s;
}
'@
[IO.File]::WriteAllText("$projDir/Source/SpinDemo/SpinDemoPulse.h", ($h -replace "`r?`n", "`r`n"), [Text.UTF8Encoding]::new($false))
[IO.File]::WriteAllText("$projDir/Source/SpinDemo/SpinDemoPulse.cpp", ($cpp -replace "`r?`n", "`r`n"), [Text.UTF8Encoding]::new($false))
$np = Start-Process notepad.exe -ArgumentList "`"$($projDir -replace '/', '\')\Source\SpinDemo\SpinDemoPulse.cpp`"" -PassThru
Start-Sleep 2
$npw = Get-Process notepad -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if ($npw) { [PdIn]::SetWindowPos($npw.MainWindowHandle, [IntPtr]::Zero, 460, 160, 1000, 720, 0x0040) | Out-Null; [PdIn]::SetForegroundWindow($npw.MainWindowHandle) | Out-Null }
Start-Sleep 5
Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force
Front $ed
Mark "빌드하고 다시 열기 → 에디터를 닫고 엔진 에디터가 프로젝트 모듈을 다시 빌드 (빌드 출력 실시간)"
Check (Click "cpp_build_reopen") "빌드하고 다시 열기"
WaitGone SpinDemoEditor 20 | Out-Null
$bp = WaitProc ce_editor 30
if ($bp) { Front $bp }
$ed = WaitProc SpinDemoEditor 240
Check ($null -ne $ed) "빌드 후 SpinDemoEditor 다시 실행"
$info = WaitMcp
Front $ed $true
Mark "다시 열린 에디터에 SpinDemoPulse 가 등록됨 → SpinCube 에 추가하고 PIE (회전 + 상하 + 크기)"
$objs = J scene_list_objects @{}
$cube = $objs.objects | Where-Object { $_.name -eq "SpinCube" } | Select-Object -First 1
if (-not $cube) { $cube = $objs | Where-Object { $_.name -eq "SpinCube" } | Select-Object -First 1 }
$added = J component_add @{ id = $cube.id; type = "SpinDemoPulse" }
Check ($added -and ($added.components | Where-Object { $_.type -eq "SpinDemoPulse" })) "SpinDemoPulse 추가"
M object_select @{ id = $cube.id } | Out-Null
Start-Sleep 2
M play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null
Start-Sleep 6
M play_stop @{} | Out-Null
Mark "Standalone = 프로젝트 게임 실행 파일 SpinDemo.exe (같은 모듈 포함)"
M play_start @{ mode = "standalone" } | Out-Null
$g = WaitProc SpinDemo 20
Check ($null -ne $g) "SpinDemo.exe 실행"
Start-Sleep 5
M play_stop @{} | Out-Null
Get-Process SpinDemo -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1

# ── 5) GC · 델타 직렬화 ──
Front $ed
M panel_focus @{ name = "Output Log" } | Out-Null
M debug_spawn_grid @{ count = 20000; spacing = 2.0; shape = "cube" } | Out-Null
M gc_config @{ intervalSeconds = 3; budgetMs = 1 } | Out-Null
Mark "증분 GC: 루트(월드·애셋 참조)에서 닿지 않는 오브젝트·애셋 회수. 기본 60초 주기, 프레임당 1ms 예산 (시연은 3초 주기)"
Start-Sleep 8
$s = J gc_stats @{}
Mark ("오브젝트 {0}개를 {1}단계(프레임)로 나눠 표시 — 한 단계 최대 {2:N2}ms, 한 주기 합 {3:N1}ms" -f $s.lastMarked, $s.lastSteps, $s.lastMaxStepMs, $s.lastTotalMs)
Start-Sleep 5
M scene_open @{ path = "$projDir/Content/scenes/Main.scene"; force = $true } | Out-Null
$v = J serialization_verify @{}
$ratio = if ($v.report -match "(\d+)바이트 → 델타 (\d+)바이트 \((\d+)%\)") { "전체 $($Matches[1])B → 델타 $($Matches[2])B ($($Matches[3])%)" } else { $v.report }
Check ($v.ok) "델타 직렬화 검증"
Mark "델타 직렬화: 클래스별 기본 오브젝트(CDO)와 다른 값만 저장 — 이 씬 $ratio, 다시 읽어 전체 값 일치 확인"
Start-Sleep 6
Mark "끝 — docs/PROJECTS.md, docs/GC.md"
Start-Sleep 2
$ff.StandardInput.Write("q"); $ff.StandardInput.Close()
if (-not $ff.WaitForExit(20000)) { Stop-Process -Id $ff.Id -Force -ErrorAction SilentlyContinue }
$txt = [IO.Path]::ChangeExtension($Raw, ".txt")
[IO.File]::WriteAllLines($txt, $marks, [Text.UTF8Encoding]::new($false))
Get-Process ce_editor, SpinDemoEditor, SpinDemo -ErrorAction SilentlyContinue | Stop-Process -Force
"녹화 길이 기준: $("{0:N1}" -f $sw.Elapsed.TotalSeconds)s"
if ($fail -eq 0) { "결과: 모두 통과 ($Raw)" } else { "결과: 실패 $fail" }
