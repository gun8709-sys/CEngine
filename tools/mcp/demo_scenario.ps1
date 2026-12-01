# MCP 시나리오: 데모 씬에 FBX 캐릭터 2종 + 앙상블 연출을 구성하고 저장, 화면 캡처.
# 에디터가 떠 있어야 한다 (기본 포트 8765). 애셋이 없으면 가져온다.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$m = Join-Path $PSScriptRoot "mcp_call.ps1"
function J($tool, $obj) { $a = if ($obj) { $obj | ConvertTo-Json -Depth 10 -Compress } else { "{}" }; (& $m $tool $a | Out-String) | ConvertFrom-Json }
function Guid($type, $name) { $list = @(J asset_list @{ type = $type }) | ForEach-Object { $_ }; ($list | Where-Object { $_.name -eq $name } | Select-Object -First 1).guid }

$src = "C:/CustomEngine/Samples/BotShowcase/Content/source"
if (-not (Guid mesh "Bot")) { J asset_import @{ paths = @("$src/Bot.fbx", "$src/BotHeavy.fbx", "$src/Bot_Dance.fbx") } | Out-Null }
if (-not (Guid sound "Chime")) { J asset_import @{ paths = @("$src/Chime.wav") } | Out-Null }
$bot = Guid mesh "Bot"; $heavy = Guid mesh "BotHeavy"
$wave = Guid anim "Bot_Wave"; $dance = Guid anim "Bot_Dance_Dance"; $chime = Guid sound "Chime"
$fx = Guid effect "Sparks"; if (-not $fx) { $fx = (J asset_create @{ type = "effect"; name = "Sparks"; folder = "Effects" }).guid }
$en = Guid ensemble "BotGreeting"
if (-not $en) {
    $en = (J asset_create @{ type = "ensemble"; name = "BotGreeting"; folder = "Ensembles"; properties = @{ duration = 2.5; loop = $true } }).guid
    J ensemble_add_track @{ guid = $en; kind = "animation"; name = "몸동작" } | Out-Null
    J ensemble_add_track @{ guid = $en; kind = "effect"; name = "불꽃" } | Out-Null
    J ensemble_add_track @{ guid = $en; kind = "sound"; name = "효과음" } | Out-Null
    J ensemble_add_track @{ guid = $en; kind = "event"; name = "이벤트" } | Out-Null
    J ensemble_add_task @{ guid = $en; track = 0; type = "PlayAnimationTask"; start = 0; duration = 2.0; properties = @{ clip = $wave } } | Out-Null
    J ensemble_add_task @{ guid = $en; track = 1; type = "SpawnEffectTask"; start = 0.4; duration = 1.2; properties = @{ effect = $fx; offset = @(0, 1.9, 0) } } | Out-Null
    J ensemble_add_task @{ guid = $en; track = 2; type = "PlaySoundTask"; start = 0.4; duration = 0.7; properties = @{ sound = $chime } } | Out-Null
    J ensemble_add_task @{ guid = $en; track = 3; type = "LogEventTask"; start = 1.0; duration = 0; properties = @{ message = "인사 절정" } } | Out-Null
}
if (-not (@(J scene_list_objects @{ filter = "Bot" }) | ForEach-Object { $_ } | Where-Object { $_.name -eq "Bot" })) {
    J asset_place @{ guid = $bot; position = @(-1.5, 0, 3) } | Out-Null
    J asset_place @{ guid = $heavy; position = @(1.5, 0, 3) } | Out-Null
    J component_set_properties @{ id = "BotHeavy"; component = "Animator"; properties = @{ clip = $dance } } | Out-Null
    J component_set_properties @{ id = "Bot"; component = "Animator"; properties = @{ clip = $wave } } | Out-Null
    J component_add @{ id = "Bot"; type = "EnsemblePlayer"; properties = @{ ensemble = $en } } | Out-Null
}
J scene_save $null
J object_select @{ id = "Bot" } | Out-Null
J ensemble_open @{ guid = $en } | Out-Null
J ensemble_preview @{ target = "Bot"; time = 0.9; play = $false } | Out-Null
J viewport_set_camera @{ position = @(0, 2.2, 9); lookAt = @(0, 1, 3) } | Out-Null
Start-Sleep -Milliseconds 800
& $m editor_capture '{"path":"C:/CustomEngine/build/shots/mcp_editor.png"}'
