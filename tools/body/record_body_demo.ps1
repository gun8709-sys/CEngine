param([int]$Port = 8765, [string]$OutDir = "C:\CustomEngine\build\videos\body_tracking")
# 몸 추적 시연 녹화 (에디터 MCP): 동영상 두 개를 VideoPlayer → BodyTracker(입력 VideoPlayer) 로 PIE 에서 추적하며 뷰포트를 녹화한다.
# 시험 영상은 저장소에 넣지 않는다 — Wikimedia Commons 에서 받은 것을 $env:TEMP\bt_dl 에 둔다 (출처는 자막에)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
New-Item -ItemType Directory -Force $OutDir | Out-Null
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $obj) {
    $json = if ($obj -is [string]) { $obj } else { $obj | ConvertTo-Json -Compress -Depth 8 }
    return (& $mcp $tool $json -Port $Port 2>&1 | Out-String)
}
$state = (Call project_get '{}') | ConvertFrom-Json
$content = $state.contentDir
$clips = @(
    @{ src = "$env:TEMP\bt_dl\solo.mp4"; name = "BodyDemo_solo"; seconds = 14; mirror = $false },
    @{ src = "$env:TEMP\bt_dl\charleston.mp4"; name = "BodyDemo_dance"; seconds = 12; mirror = $false }
)
$i = 0
foreach ($c in $clips) {
    $i++
    $dst = Join-Path $content "$($c.name).mp4"
    Copy-Item $c.src $dst -Force
    Call scene_new '{"force":true}' | Out-Null
    Call asset_import @{ paths = @($dst -replace '\\', '/') } | Out-Null
    $guid = (Get-Content (Join-Path $content "$($c.name).video") -Raw -Encoding utf8 | ConvertFrom-Json).guid
    $p = (Call object_create @{ kind = "ui_panel"; name = "BodyDemo_Panel" }) | ConvertFrom-Json
    Call component_set_properties @{ id = $p.id; component = "UIRect"; properties = @{ size = @(1280, 720) } } | Out-Null
    Call component_set_properties @{ id = $p.id; component = "UIImage"; properties = @{ cornerRadius = 0 } } | Out-Null
    Call component_add @{ id = $p.id; type = "VideoPlayer"; properties = @{ video = $guid; loop = $true; volume = 0; target = "UIImage" } } | Out-Null
    Call component_add @{ id = $p.id; type = "BodyTracker"; properties = @{ source = "VideoPlayer"; mirror = $c.mirror } } | Out-Null
    Call play_start '{"mode":"viewport","captureMouse":false}' | Out-Null
    Start-Sleep -Milliseconds 1500
    $rec = (Call record_start @{ target = "viewport" }) | ConvertFrom-Json # 녹화 경로는 프로젝트 Saved/Recordings 안만 허용
    $path = Join-Path $OutDir "clip$i.mp4"
    Start-Sleep -Seconds $c.seconds
    Call record_stop '{}' | Out-Null
    Copy-Item $rec.path $path -Force
    Remove-Item $rec.path -ErrorAction SilentlyContinue
    $st = (Call console_exec @{ command = "body.status" }) | ConvertFrom-Json
    ($st.output -split "`n" | Where-Object { $_ -match "^\[BodyDemo_Panel\].*결과" }) | Select-Object -Last 1 | Set-Content (Join-Path $OutDir "clip$i.txt") -Encoding utf8
    Call play_stop '{}' | Out-Null
    Call scene_new '{"force":true}' | Out-Null
    Get-ChildItem $content -Filter "$($c.name)*" | Remove-Item -Force -ErrorAction SilentlyContinue
    "clip$i 녹화: $path"
}
