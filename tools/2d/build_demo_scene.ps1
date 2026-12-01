param([int]$Port = 8765)
# 2D 데모 씬(Content/scenes/Demo2D.scene)을 에디터 MCP 로 만든다. 에디터가 켜져 있어야 한다.
#   1) tools/2d/make_demo_sprites.ps1 로 PNG 생성  2) 이 스크립트  → 씬 저장 후 다시 열어 2D 보기로 전환
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $out = & $mcp $tool $json -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
$src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
if (-not (Test-Path "$src/Crate.png")) { & (Join-Path $PSScriptRoot "make_demo_sprites.ps1") | Out-Null }

Call scene_new @{ force = $true } | Out-Null
# 텍스처 (이미 있으면 같은 이름 애셋을 다시 쓴다)
$assets = Call asset_list @{} | ConvertFrom-Json
$need = @("Hero", "Ground", "Coin", "Cloud", "Crate", "Ball") | Where-Object { $n = $_; -not ($assets | Where-Object { $_.name -eq $n -and $_.type -eq "texture" }) }
if ($need) { Call asset_import @{ paths = @($need | ForEach-Object { "$src/$_.png" }) } | Out-Null; $assets = Call asset_list @{} | ConvertFrom-Json }
function Guid([string]$name) { ($assets | Where-Object { $_.name -eq $name -and $_.type -eq "texture" } | Select-Object -First 1).guid }
$hero = Guid Hero; $ground = Guid Ground; $coin = Guid Coin; $cloud = Guid Cloud; $crate = Guid Crate; $ball = Guid Ball

# 새 씬 기본 오브젝트(빛·3D 카메라) 정리
foreach ($o in (Call scene_list_objects @{} | ConvertFrom-Json)) { Call object_delete @{ id = $o.id } | Out-Null }

# 월드: 단색 하늘 배경 · 톤매핑 없음(그림 색 그대로) · 블룸·그림자 끔
Call world_settings @{ properties = @{ solidBackground = $true; backgroundColor = @(0.47, 0.71, 0.93, 1); tonemapper = "None"; bloomIntensity = 0; shadows = $false; killZ = -15 } } | Out-Null

function Make([string]$kind, [string]$name, $pos) {
    Call object_create @{ kind = $kind; name = $name; position = $pos } | Out-Null
}
function SetComp([string]$id, [string]$comp, $props) { Call component_set_properties @{ id = $id; component = $comp; properties = $props } | Out-Null }

# 주인공 (8칸 시트: 0-1 대기, 2-5 달리기, 6 점프)
Make player2d "Player2D" @(0, 1, 0)
SetComp "Player2D" "SpriteRenderer" @{ texture = $hero; columns = 8; rows = 1; pixelsPerUnit = 16; size = @(0, 0); pivot = @(0.5, 0.0625); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 10 }
Call component_add @{ id = "Player2D"; type = "SpriteAnimator"; properties = @{ firstFrame = 0; lastFrame = 1; fps = 8 } } | Out-Null
SetComp "Player2D" "PlatformerController2D" @{ colliderSize = @(0.6, 0.8); idleFirst = 0; idleLast = 1; runFirst = 2; runLast = 5; jumpFrame = 6 }
# 키네마틱 몸체 + 충돌체: 상자를 밀고 동전 트리거에 닿는다
SetComp "Player2D" "BoxCollider2D" @{ size = @(0.6, 0.8); offset = @(0, 0.4) }

# 카메라 (직교 + 따라가기)
Make camera2d "Camera2D" @(0, 2.5, 10)
SetComp "Camera2D" "CameraComponent" @{ orthoSize = 5.5 }
SetComp "Camera2D" "CameraFollow2D" @{ target = "Player2D"; offset = @(0, 1.5); useBounds = $true; boundsMin = @(-6, 2); boundsMax = @(14, 12) }

# 발판 (타일 반복 + 같은 크기 충돌체)
$grounds = @(
    @("Ground", @(2, -0.5, 0), 26, 1),
    @("Platform_A", @(6, 1.5, 0), 4, 1),
    @("Platform_B", @(10.5, 3.5, 0), 3, 1),
    @("Platform_C", @(-6, 2, 0), 3, 1)
)
foreach ($g in $grounds) {
    Make ground2d $g[0] $g[1]
    SetComp $g[0] "SpriteRenderer" @{ texture = $ground; pixelsPerUnit = 16; size = @($g[2], $g[3]); tiled = $true; filter = "Point"; color = @(1, 1, 1, 1) }
    SetComp $g[0] "BoxCollider2D" @{ size = @($g[2], $g[3]) }
}

# 점수 글자 (왼쪽 위)
Call object_create @{ kind = "ui_text"; name = "Score" } | Out-Null
SetComp "Score" "UIRect" @{ anchorMin = @(0, 0); anchorMax = @(0, 0); pivot = @(0, 0); position = @(32, 24); size = @(400, 64) }
SetComp "Score" "UIText" @{ text = "코인 0"; fontSize = 44; alignH = "Left"; color = @(1, 0.86, 0.3, 1) }

# 물리 상자 피라미드 (동적 강체 + 상자 충돌체) — 왼쪽으로 가서 밀어 본다
$crates = @(@(-3.0, 0.5), @(-1.95, 0.5), @(-2.47, 1.5), @(11.5, 4.5))
for ($i = 0; $i -lt $crates.Count; $i++) {
    $n = "Crate_$i"
    Make crate2d $n @($crates[$i][0], $crates[$i][1], 0)
    SetComp $n "SpriteRenderer" @{ texture = $crate; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 4 }
}
# 물리 공 (원 충돌체, 튕김) — 발판 A 위로 떨어져 굴러 내려온다
Make ball2d "Ball" @(7.2, 6, 0)
SetComp "Ball" "SpriteRenderer" @{ texture = $ball; pixelsPerUnit = 20; size = @(0, 0); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 4 }
SetComp "Ball" "CircleCollider2D" @{ radius = 0.4; restitution = 0.55; density = 0.5 }

# 동전 (4칸 회전 애니메이션 + 트리거 + 수집)
$coins = @(@(6, 2.7), @(10.5, 4.7), @(-6, 3.2), @(2, 0.6), @(3, 0.6), @(4, 0.6))
for ($i = 0; $i -lt $coins.Count; $i++) {
    $n = "Coin_$i"
    Make sprite $n @($coins[$i][0], $coins[$i][1], 0)
    SetComp $n "SpriteRenderer" @{ texture = $coin; columns = 4; rows = 1; pixelsPerUnit = 24; filter = "Point"; sortingOrder = 5 }
    Call component_add @{ id = $n; type = "SpriteAnimator"; properties = @{ firstFrame = 0; lastFrame = 3; fps = 8 } } | Out-Null
    Call component_add @{ id = $n; type = "CircleCollider2D"; properties = @{ radius = 0.3; isTrigger = $true } } | Out-Null
    Call component_add @{ id = $n; type = "Collectible2D"; properties = @{ counterText = "Score" } } | Out-Null
}

# 구름 (뒤쪽, 반투명)
$clouds = @(@(-8, 8), @(3, 9.5), @(13, 8.5), @(22, 10))
for ($i = 0; $i -lt $clouds.Count; $i++) {
    $n = "Cloud_$i"
    Make sprite $n @($clouds[$i][0], $clouds[$i][1], -1)
    SetComp $n "SpriteRenderer" @{ texture = $cloud; pixelsPerUnit = 8; filter = "Point"; sortingOrder = -10; color = @(1, 1, 1, 0.9) }
}

Call scene_save @{ path = "Content/scenes/Demo2D.scene" } | Out-Null
Call scene_open @{ path = "Content/scenes/Demo2D.scene" } | Out-Null
"완료: Content/scenes/Demo2D.scene"
