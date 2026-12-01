param([int]$Port = 8765)
# 타일맵 데모 씬(Content/scenes/Tilemap2D.scene)을 에디터 MCP 로 만든다. 에디터가 켜져 있어야 한다.
#   Level  : 타일맵 + 타일맵 충돌체 (땅·벽돌·돌 계단·나무 발판·얼음·금 블록)
#   Decor  : 타일맵 (충돌 없음, 덤불·꽃·사다리·표지판)
#   주인공·카메라·동전·물리 상자 (타일맵 충돌 위에서 움직인다)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $out = & $mcp $tool $json -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
$src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
if (-not (Test-Path "$src/Tiles.png")) { & (Join-Path $PSScriptRoot "make_demo_sprites.ps1") 2>$null | Out-Null }

Call scene_new @{ force = $true } | Out-Null
$assets = Call asset_list @{} | ConvertFrom-Json
$need = @("Hero", "Coin", "Cloud", "Crate", "Tiles") | Where-Object { $n = $_; -not ($assets | Where-Object { $_.name -eq $n -and $_.type -eq "texture" }) }
if ($need) { Call asset_import @{ paths = @($need | ForEach-Object { "$src/$_.png" }) } | Out-Null; $assets = Call asset_list @{} | ConvertFrom-Json }
function Guid([string]$name) { ($assets | Where-Object { $_.name -eq $name -and $_.type -eq "texture" } | Select-Object -First 1).guid }
$hero = Guid Hero; $coin = Guid Coin; $cloud = Guid Cloud; $crate = Guid Crate; $tiles = Guid Tiles
foreach ($o in (Call scene_list_objects @{} | ConvertFrom-Json)) { Call object_delete @{ id = $o.id } | Out-Null }
Call world_settings @{ properties = @{ solidBackground = $true; backgroundColor = @(0.53, 0.76, 0.95, 1); tonemapper = "None"; bloomIntensity = 0; shadows = $false; killZ = -15 } } | Out-Null

function Make([string]$kind, [string]$name, $pos) { Call object_create @{ kind = $kind; name = $name; position = $pos } | Out-Null }
function SetComp([string]$id, [string]$comp, $props) { Call component_set_properties @{ id = $id; component = $comp; properties = $props } | Out-Null }
function Paint([string]$id, $cells) { Call tilemap_set_tiles @{ id = $id; cells = $cells } | Out-Null }
function Fill([string]$id, [int]$x0, [int]$y0, [int]$x1, [int]$y1, [int]$t) { Call tilemap_set_tiles @{ id = $id; rect = @{ x0 = $x0; y0 = $y0; x1 = $x1; y1 = $y1; tile = $t } } | Out-Null }

# ── 레벨 타일맵 (칸 1m, 원점 0,0) ──
Make tilemap2d "Level" @(0, 0, 0)
SetComp "Level" "Tilemap" @{ tileset = $tiles; tileWidth = 16; tileHeight = 16; cellSize = 1; filter = "Point"; sortingOrder = 0 }
Fill "Level" -14 -4 22 -2 1          # 흙
Fill "Level" -14 -1 22 -1 0          # 풀 윗면 (땅 위 = y 0)
Paint "Level" @(@(-14, -1, 6), @(22, -1, 7))
Paint "Level" @(@(-12, -3, 8), @(-5, -2, 8), @(4, -3, 8), @(13, -2, 8), @(19, -3, 8))
Fill "Level" 3 1 6 1 3               # 벽돌 발판 (위 y=2)
Fill "Level" 9 0 10 0 2              # 돌 계단
Fill "Level" 11 0 12 1 2
Fill "Level" 13 0 14 2 9
Fill "Level" -7 3 -4 3 4             # 나무 발판
Fill "Level" -11 0 -11 4 3           # 왼쪽 벽돌 기둥
Fill "Level" 16 4 19 4 5             # 얼음 발판
Paint "Level" @(@(7, 5, 11), @(8, 5, 11))  # 금 블록
Paint "Level" @(@(20, 0, 10), @(21, 0, 10), @(21, 1, 10))

# ── 장식 타일맵 (충돌 없음, 뒤쪽) ──
Make tilemap2d "Decor" @(0, 0, 0)
Call component_remove @{ id = "Decor"; component = "TilemapCollider2D" } | Out-Null
SetComp "Decor" "Tilemap" @{ tileset = $tiles; tileWidth = 16; tileHeight = 16; cellSize = 1; filter = "Point"; sortingOrder = -1 }
Paint "Decor" @(@(-9, 0, 12), @(-2, 0, 13), @(1, 0, 12), @(7, 0, 13), @(8, 0, 12), @(17, 0, 13), @(-6, 4, 13), @(4, 2, 12), @(-4, 0, 15))
Fill "Decor" -12 0 -12 4 14           # 사다리 (장식)

# ── 주인공 · 카메라 ──
Make player2d "Player2D" @(0, 0.5, 0)
SetComp "Player2D" "SpriteRenderer" @{ texture = $hero; columns = 8; rows = 1; pixelsPerUnit = 16; size = @(0, 0); pivot = @(0.5, 0.0625); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 10 }
Call component_add @{ id = "Player2D"; type = "SpriteAnimator"; properties = @{ firstFrame = 0; lastFrame = 1; fps = 8 } } | Out-Null
SetComp "Player2D" "PlatformerController2D" @{ colliderSize = @(0.6, 0.8); idleFirst = 0; idleLast = 1; runFirst = 2; runLast = 5; jumpFrame = 6 }
SetComp "Player2D" "BoxCollider2D" @{ size = @(0.6, 0.8); offset = @(0, 0.4) }
Make camera2d "Camera2D" @(0, 3, 10)
SetComp "Camera2D" "CameraComponent" @{ orthoSize = 6 }
SetComp "Camera2D" "CameraFollow2D" @{ target = "Player2D"; offset = @(0, 2); useBounds = $true; boundsMin = @(-6, 3); boundsMax = @(15, 12) }

# ── 물리 상자 (벽돌 발판 위로 떨어진다) · 동전 ──
Make crate2d "Crate" @(4.5, 6, 0)
SetComp "Crate" "SpriteRenderer" @{ texture = $crate; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 4 }
Call object_create @{ kind = "ui_text"; name = "Score" } | Out-Null
SetComp "Score" "UIRect" @{ anchorMin = @(0, 0); anchorMax = @(0, 0); pivot = @(0, 0); position = @(32, 24); size = @(400, 64) }
SetComp "Score" "UIText" @{ text = "코인 0"; fontSize = 44; alignH = "Left"; color = @(1, 0.86, 0.3, 1) }
$coins = @(@(2.5, 0.6), @(5.5, 2.6), @(-5.5, 4.6), @(12, 2.6), @(17.5, 5.6), @(7.5, 6.6))
for ($i = 0; $i -lt $coins.Count; $i++) {
    $n = "Coin_$i"
    Make sprite $n @($coins[$i][0], $coins[$i][1], 0)
    SetComp $n "SpriteRenderer" @{ texture = $coin; columns = 4; rows = 1; pixelsPerUnit = 24; filter = "Point"; sortingOrder = 5 }
    Call component_add @{ id = $n; type = "SpriteAnimator"; properties = @{ firstFrame = 0; lastFrame = 3; fps = 8 } } | Out-Null
    Call component_add @{ id = $n; type = "CircleCollider2D"; properties = @{ radius = 0.3; isTrigger = $true } } | Out-Null
    Call component_add @{ id = $n; type = "Collectible2D"; properties = @{ counterText = "Score" } } | Out-Null
}
$clouds = @(@(-8, 9), @(4, 10.5), @(15, 9.5))
for ($i = 0; $i -lt $clouds.Count; $i++) {
    $n = "Cloud_$i"
    Make sprite $n @($clouds[$i][0], $clouds[$i][1], -1)
    SetComp $n "SpriteRenderer" @{ texture = $cloud; pixelsPerUnit = 8; filter = "Point"; sortingOrder = -10; color = @(1, 1, 1, 0.9) }
}
Call tile_tool @{ tool = "none" } | Out-Null
Call scene_save @{ path = "Content/scenes/Tilemap2D.scene" } | Out-Null
Call scene_open @{ path = "Content/scenes/Tilemap2D.scene" } | Out-Null
"완료: Content/scenes/Tilemap2D.scene"
