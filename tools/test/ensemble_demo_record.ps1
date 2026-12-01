param(
    [string]$Exe = "C:\CustomEngine\build\bin\Release\ce_editor.exe",
    [string]$Out = "C:/CustomEngine/build/shots/ensemble_demo.mp4"
)
# 앙상블 툴 시연 녹화: 에디터를 띄우고 MCP 로만 조작하면서(에디터에 포커스를 주지 않아도 됨)
# 에디터 창 전체를 MP4 로 녹화한다. 순서: Bot 선택 → 앙상블 편집기 열기 → 타임라인 스크럽 → 미리보기 재생 → PIE 에서 실제 재생.
# 씬·애셋은 바꾸지 않는다 (Content/Ensembles/BotGreeting.ensemble 과 Main 씬의 Bot 을 사용).
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$m = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function J($tool, $obj) { $a = if ($obj) { $obj | ConvertTo-Json -Depth 10 -Compress } else { "{}" }; (& $m $tool $a | Out-String) | ConvertFrom-Json }

$p = Start-Process $Exe -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject" -PassThru
Start-Sleep 8
$en = (@(J asset_list @{ type = "ensemble" }) | ForEach-Object { $_ } | Where-Object { $_.name -eq "BotGreeting" } | Select-Object -First 1).guid
if (-not $en) { "BotGreeting 앙상블이 없습니다 (tools/mcp/demo_scenario.ps1 먼저)"; Stop-Process $p.Id; exit 1 }
J viewport_set_camera @{ position = @(0, 2.2, 9); lookAt = @(0, 1, 3) } | Out-Null
Start-Sleep 1

J record_start @{ target = "editor"; path = $Out; fps = 30 } | Out-Null
Start-Sleep 1.5
J object_select @{ id = "Bot" } | Out-Null; Start-Sleep 1
J ensemble_open @{ guid = $en } | Out-Null; Start-Sleep 0.5
J viewport_set_camera @{ position = @(-0.3, 1.7, 5.6); lookAt = @(-1.5, 1.1, 3) } | Out-Null; Start-Sleep 1
# 타임라인 스크럽 (0 → 2.5초): 시간 커서·포즈·불꽃이 함께 움직인다
for ($t = 0.0; $t -le 2.5; $t += 0.05) { J ensemble_preview @{ target = "Bot"; time = $t; play = $false } | Out-Null; Start-Sleep -Milliseconds 60 }
Start-Sleep 1
# 처음부터 재생 (반복 켬 → 두 바퀴)
J ensemble_preview @{ target = "Bot"; time = 0; play = $true } | Out-Null
Start-Sleep 5.5
J ensemble_preview @{ target = "Bot"; time = 0; play = $false } | Out-Null; Start-Sleep 1
# 게임에서 실제 재생 (Bot 의 앙상블 플레이어가 시작 시 재생)
J play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null
Start-Sleep 6
J play_stop $null | Out-Null
Start-Sleep 1.5
$r = J record_stop $null
"녹화: $($r.path) — $([math]::Round($r.seconds,1))초, $($r.frames) 프레임, 버림 $($r.dropped)"
Stop-Process $p.Id
