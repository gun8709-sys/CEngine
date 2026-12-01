param([int]$Port = 8765)
# 아틀라스·9-슬라이스 데모 씬(Content/scenes/Atlas2D.scene)을 에디터 MCP 로 만든다. 에디터가 켜져 있어야 한다.
#   Items 텍스처를 자동 자르기 → 이름 붙인 슬라이스(gem·key·heart·…)를 수집 아이템 스프라이트로 쓴다
#   Panel 텍스처 = 테두리 6px 9-슬라이스 → 월드 표지판(SpriteRenderer)과 화면 UI 패널(UIImage)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $out = & $mcp $tool $json -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
$src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
if (-not (Test-Path "$src/Items.png")) { & (Join-Path $PSScriptRoot "make_demo_sprites.ps1") 2>$null | Out-Null }

Call scene_new @{ force = $true } | Out-Null
$assets = Call asset_list @{} | ConvertFrom-Json
$need = @("Hero", "Cloud", "Tiles", "Items", "Panel") | Where-Object { $n = $_; -not ($assets | Where-Object { $_.name -eq $n -and $_.type -eq "texture" }) }
if ($need) { Call asset_import @{ paths = @($need | ForEach-Object { "$src/$_.png" }) } | Out-Null; $assets = Call asset_list @{} | ConvertFrom-Json }
function Guid([string]$name) { ($assets | Where-Object { $_.name -eq $name -and $_.type -eq "texture" } | Select-Object -First 1).guid }
$hero = Guid Hero; $cloud = Guid Cloud; $tiles = Guid Tiles; $items = Guid Items; $panel = Guid Panel

# ── 슬라이스: 아이템 자동 자르기 + 이름, 패널 하나 + 테두리 ──
$itemNames = @("gem", "key", "heart", "star", "potion", "shield", "sword", "ring")
& (Join-Path $PSScriptRoot "slice_demo_textures.ps1") -Port $Port | Out-Null

foreach ($o in (Call scene_list_objects @{} | ConvertFrom-Json)) { Call object_delete @{ id = $o.id } | Out-Null }
Call world_settings @{ properties = @{ solidBackground = $true; backgroundColor = @(0.53, 0.76, 0.95, 1); tonemapper = "None"; bloomIntensity = 0; shadows = $false; killZ = -15 } } | Out-Null
function Make([string]$kind, [string]$name, $pos) { Call object_create @{ kind = $kind; name = $name; position = $pos } | Out-Null }
function SetComp([string]$id, [string]$comp, $props) { Call component_set_properties @{ id = $id; component = $comp; properties = $props } | Out-Null }

# 땅 (타일맵)
Make tilemap2d "Level" @(0, 0, 0)
SetComp "Level" "Tilemap" @{ tileset = $tiles; tileWidth = 16; tileHeight = 16; cellSize = 1; filter = "Point" }
Call tilemap_set_tiles @{ id = "Level"; rect = @{ x0 = -12; y0 = -4; x1 = 24; y1 = -2; tile = 1 } } | Out-Null
Call tilemap_set_tiles @{ id = "Level"; rect = @{ x0 = -12; y0 = -1; x1 = 24; y1 = -1; tile = 0 } } | Out-Null
Call tilemap_set_tiles @{ id = "Level"; rect = @{ x0 = 9; y0 = 1; x1 = 12; y1 = 1; tile = 4 } } | Out-Null

# 주인공 · 카메라
Make player2d "Player2D" @(-6, 0.5, 0)
SetComp "Player2D" "SpriteRenderer" @{ texture = $hero; columns = 8; rows = 1; pixelsPerUnit = 16; size = @(0, 0); pivot = @(0.5, 0.0625); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 10 }
Call component_add @{ id = "Player2D"; type = "SpriteAnimator"; properties = @{ firstFrame = 0; lastFrame = 1; fps = 8 } } | Out-Null
SetComp "Player2D" "PlatformerController2D" @{ colliderSize = @(0.6, 0.8); idleFirst = 0; idleLast = 1; runFirst = 2; runLast = 5; jumpFrame = 6 }
SetComp "Player2D" "BoxCollider2D" @{ size = @(0.6, 0.8); offset = @(0, 0.4) }
Make camera2d "Camera2D" @(0, 3, 10)
SetComp "Camera2D" "CameraComponent" @{ orthoSize = 5.5 }
SetComp "Camera2D" "CameraFollow2D" @{ target = "Player2D"; offset = @(0, 2.5); useBounds = $true; boundsMin = @(-3, 3); boundsMax = @(16, 10) }

# 표지판: 같은 패널 텍스처 — 왼쪽은 9-슬라이스, 오른쪽은 그냥 늘이기
Make sprite "Sign_Sliced" @(-2, 2.6, 0)
SetComp "Sign_Sliced" "SpriteRenderer" @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(4, 2.4); drawMode = "Sliced"; filter = "Point"; sortingOrder = -2 }
Make sprite "Sign_Simple" @(3, 2.6, 0)
SetComp "Sign_Simple" "SpriteRenderer" @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(4, 2.4); drawMode = "Simple"; filter = "Point"; sortingOrder = -2 }

# 수집 아이템 (아틀라스 슬라이스 이름으로) — Collectible2D 만 붙이면 원 트리거가 자동으로 붙는다
$placed = @(@("gem", 0.5, 0.6), @("key", 2, 0.5), @("heart", 3.5, 0.6), @("star", 5, 0.6), @("potion", 6.5, 0.6), @("shield", 10.5, 2.6), @("sword", 15, 0.7), @("ring", 16.5, 0.5))
foreach ($p in $placed) {
    $n = "Item_" + $p[0]
    Make sprite $n @($p[1], $p[2], 0)
    SetComp $n "SpriteRenderer" @{ texture = $items; sprite = $p[0]; pixelsPerUnit = 16; filter = "Point"; sortingOrder = 5 }
    Call component_add @{ id = $n; type = "Collectible2D"; properties = @{ counterText = "Score"; counterPrefix = "아이템 " } } | Out-Null
}

# 화면 UI: 9-슬라이스 패널 + 글자
Call object_create @{ kind = "ui_panel"; name = "HudPanel" } | Out-Null
SetComp "HudPanel" "UIRect" @{ anchorMin = @(0, 0); anchorMax = @(0, 0); pivot = @(0, 0); position = @(20, 16); size = @(330, 96) }
SetComp "HudPanel" "UIImage" @{ texture = $panel; sprite = "Panel"; sliced = $true; borderScale = 4; color = @(1, 1, 1, 1); cornerRadius = 0 }
Call object_create @{ kind = "ui_text"; name = "Score" } | Out-Null
Call object_reparent @{ id = "Score"; parent = "HudPanel" } 2>$null | Out-Null
SetComp "Score" "UIRect" @{ anchorMin = @(0, 0); anchorMax = @(1, 1); pivot = @(0.5, 0.5); position = @(0, 0); size = @(0, 0) }
SetComp "Score" "UIText" @{ text = "아이템 0"; fontSize = 40; alignH = "Center"; color = @(0.35, 0.2, 0.08, 1) }
$clouds = @(@(-8, 9), @(4, 10), @(15, 9))
for ($i = 0; $i -lt $clouds.Count; $i++) {
    $n = "Cloud_$i"
    Make sprite $n @($clouds[$i][0], $clouds[$i][1], -1)
    SetComp $n "SpriteRenderer" @{ texture = $cloud; pixelsPerUnit = 8; filter = "Point"; sortingOrder = -10; color = @(1, 1, 1, 0.9) }
}
Call scene_save @{ path = "Content/scenes/Atlas2D.scene" } | Out-Null
Call scene_open @{ path = "Content/scenes/Atlas2D.scene" } | Out-Null
"완료: Content/scenes/Atlas2D.scene"
