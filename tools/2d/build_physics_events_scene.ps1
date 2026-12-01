param([int]$Port = 8765)
# 물리 보강 + 이벤트 데모 씬(Content/scenes/PhysicsEvents2D.scene)을 에디터 MCP 로 만든다. 에디터가 켜져 있어야 한다.
#   상자를 밀어(밀기 속도) 발판 스위치에 올림(트리거 이벤트 'plate') → 문 열림(이벤트 받기: 끄기) · 안내 글자 바뀜
#   풍차(경첩 + 모터) · 진자(거리 조인트) · 용수철 상자(거리 조인트 용수철, 타이머 이벤트로 튕김)
#   레버(트리거 이벤트 'cart_go') → 수레 바퀴 모터(바퀴 조인트) 출발 · 유령 공(레이어 Ghost: 땅하고만 부딪힘)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $out = & $mcp $tool $json -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
$src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
Call scene_new @{ force = $true } | Out-Null
$assets = Call asset_list @{} | ConvertFrom-Json
$need = @("Hero", "Cloud", "Tiles", "Crate", "Ball", "Panel") | Where-Object { $n = $_; -not ($assets | Where-Object { $_.name -eq $n -and $_.type -eq "texture" }) }
if ($need) { Call asset_import @{ paths = @($need | ForEach-Object { "$src/$_.png" }) } | Out-Null; $assets = Call asset_list @{} | ConvertFrom-Json }
function Guid([string]$name) { ($assets | Where-Object { $_.name -eq $name -and $_.type -eq "texture" } | Select-Object -First 1).guid }
$hero = Guid Hero; $cloud = Guid Cloud; $tiles = Guid Tiles; $crate = Guid Crate; $ball = Guid Ball; $panel = Guid Panel
if (-not ((Call texture_slice @{ asset = "Panel" } | ConvertFrom-Json).slices)) {
    Call texture_slice @{ asset = "Panel"; mode = "single" } | Out-Null
    Call texture_slice @{ asset = "Panel"; mode = "edit"; index = 0; border = @(6, 6, 6, 6) } | Out-Null
}
foreach ($o in (Call scene_list_objects @{} | ConvertFrom-Json)) { Call object_delete @{ id = $o.id } | Out-Null }
Call world_settings @{ properties = @{ solidBackground = $true; backgroundColor = @(0.55, 0.78, 0.95, 1); tonemapper = "None"; bloomIntensity = 0; shadows = $false; killZ = -15; layerNames = "Default,Player,Enemy,Item,Ground,Ghost" } } | Out-Null

function Make([string]$kind, [string]$name, $pos) { Call object_create @{ kind = $kind; name = $name; position = $pos } | Out-Null }
function SetComp([string]$id, [string]$comp, $props) { Call component_set_properties @{ id = $id; component = $comp; properties = $props } | Out-Null }
function Add([string]$id, [string]$type, $props = @{}) { Call component_add @{ id = $id; type = $type; properties = $props } | Out-Null }
function Sprite([string]$name, $pos, $props) { Call object_create @{ kind = "empty"; name = $name; position = $pos } | Out-Null; Add $name "SpriteRenderer" $props }

# ── 땅 (타일맵, 레이어 4 Ground) ──
Make tilemap2d "Level" @(0, 0, 0)
SetComp "Level" "Tilemap" @{ tileset = $tiles; tileWidth = 16; tileHeight = 16; cellSize = 1; filter = "Point" }
SetComp "Level" "TilemapCollider2D" @{ layer = 4 }
Call tilemap_set_tiles @{ id = "Level"; rect = @{ x0 = -14; y0 = -4; x1 = 32; y1 = -2; tile = 1 } } | Out-Null
Call tilemap_set_tiles @{ id = "Level"; rect = @{ x0 = -14; y0 = -1; x1 = 32; y1 = -1; tile = 0 } } | Out-Null
Call tilemap_set_tiles @{ id = "Level"; rect = @{ x0 = -14; y0 = 0; x1 = -14; y1 = 6; tile = 3 } } | Out-Null

# ── 주인공 · 카메라 · 안내 글자 ──
Make player2d "Player2D" @(-11, 0.5, 0)
SetComp "Player2D" "SpriteRenderer" @{ texture = $hero; columns = 8; rows = 1; pixelsPerUnit = 16; size = @(0, 0); pivot = @(0.5, 0.0625); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 10 }
Add "Player2D" "SpriteAnimator" @{ firstFrame = 0; lastFrame = 1; fps = 8 }
SetComp "Player2D" "PlatformerController2D" @{ colliderSize = @(0.6, 0.8); idleFirst = 0; idleLast = 1; runFirst = 2; runLast = 5; jumpFrame = 6; pushSpeed = 2.5; maxPushMass = 10 }
SetComp "Player2D" "BoxCollider2D" @{ size = @(0.6, 0.8); offset = @(0, 0.4); layer = 1 }
Make camera2d "Camera2D" @(0, 3, 10)
SetComp "Camera2D" "CameraComponent" @{ orthoSize = 5.5 }
SetComp "Camera2D" "CameraFollow2D" @{ target = "Player2D"; offset = @(0, 2.5); useBounds = $true; boundsMin = @(-6, 3); boundsMax = @(26, 10) }
Call object_create @{ kind = "ui_text"; name = "Status" } | Out-Null
SetComp "Status" "UIRect" @{ anchorMin = @(0, 0); anchorMax = @(0, 0); pivot = @(0, 0); position = @(28, 20); size = @(900, 60) }
SetComp "Status" "UIText" @{ text = "상자를 밀어 빨간 발판에 올리면 문이 열린다"; fontSize = 36; alignH = "Left"; color = @(0.08, 0.12, 0.3, 1) }

# ── 상자 밀기 ──
Make crate2d "Crate_Push" @(-8, 0.5, 0)
SetComp "Crate_Push" "SpriteRenderer" @{ texture = $crate; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 4 }

# ── 발판 스위치 → 문 ──
Sprite "Plate" @(-3, 0.1, 0) @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(1.4, 0.2); drawMode = "Sliced"; filter = "Point"; color = @(1, 0.55, 0.45, 1); sortingOrder = 3 }
Add "Plate" "TriggerEvent2D" @{ eventName = "plate"; otherName = "Crate_Push"; once = $true }
SetComp "Plate" "BoxCollider2D" @{ size = @(1.4, 0.6); offset = @(0, 0.3) }
Sprite "Door" @(0, 1.5, 0) @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(1, 3); drawMode = "Sliced"; filter = "Point"; sortingOrder = 2 }
Add "Door" "BoxCollider2D" @{ size = @(1, 3) }
Add "Door" "EventResponse" @{ eventName = "plate"; action = "SetActive"; flag = $false; delay = 0.3 }
Add "Door" "EventResponse" @{ eventName = "plate"; action = "SetText"; target = "Status"; text = "문이 열렸다! 레버를 밟으면 수레가 출발" }

# ── 풍차 (경첩 + 모터) ──
Sprite "Windmill" @(4, 4.2, 0) @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(4, 0.35); drawMode = "Sliced"; filter = "Point"; sortingOrder = 1 }
Add "Windmill" "HingeJoint2D" @{ useMotor = $true; motorSpeed = 120; maxMotorTorque = 500 }
SetComp "Windmill" "Rigidbody2D" @{ gravityScale = 0 }

# ── 진자 (거리 조인트, 막대처럼 단단하게) ──
Sprite "Pendulum" @(10.5, 5.2, 0) @{ texture = $ball; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; sortingOrder = 4 }
Add "Pendulum" "Rigidbody2D"
Call component_remove @{ id = "Pendulum"; component = "BoxCollider2D" } | Out-Null
Add "Pendulum" "CircleCollider2D" @{ radius = 0.45; density = 3 }
Add "Pendulum" "DistanceJoint2D" @{ autoConnectedAnchor = $false; connectedAnchor = @(8.5, 7); spring = $false }

# ── 용수철 상자 (거리 조인트 용수철) + 타이머 이벤트로 3초마다 튕김 ──
Make crate2d "Crate_Spring" @(13.5, 3.5, 0)
SetComp "Crate_Spring" "SpriteRenderer" @{ texture = $crate; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 4 }
Add "Crate_Spring" "DistanceJoint2D" @{ autoConnectedAnchor = $false; connectedAnchor = @(13.5, 7.2); anchor = @(0, 0.5); spring = $true; frequency = 1.2; dampingRatio = 0.1 }
Call object_create @{ kind = "empty"; name = "Timer_Bounce"; position = @(13.5, 7.2, 0) } | Out-Null
Add "Timer_Bounce" "EventSender" @{ eventName = "bounce"; when = "Timer"; interval = 3 }
Add "Timer_Bounce" "EventResponse" @{ eventName = "bounce"; action = "Impulse2D"; target = "Crate_Spring"; vector = @(0, 6) }

# ── 레버 → 수레 (바퀴 조인트 모터) ──
Sprite "Lever" @(16, 0.1, 0) @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(1.4, 0.2); drawMode = "Sliced"; filter = "Point"; color = @(0.5, 0.8, 1, 1); sortingOrder = 3 }
Add "Lever" "TriggerEvent2D" @{ eventName = "cart_go"; otherComponent = "PlatformerController2D"; once = $true }
SetComp "Lever" "BoxCollider2D" @{ size = @(1.4, 0.6); offset = @(0, 0.3) }
Add "Lever" "EventResponse" @{ eventName = "cart_go"; action = "SetText"; target = "Status"; text = "수레 출발! (바퀴 조인트 모터)" }
Sprite "Cart" @(19, 1.05, 0) @{ texture = $panel; sprite = "Panel"; pixelsPerUnit = 16; size = @(2.2, 0.6); drawMode = "Sliced"; filter = "Point"; color = @(0.8, 0.9, 1, 1); sortingOrder = 4 }
Add "Cart" "Rigidbody2D"
foreach ($w in @(@("Wheel_L", 18.3), @("Wheel_R", 19.7))) {
    Sprite $w[0] @($w[1], 0.4, 0) @{ texture = $ball; pixelsPerUnit = 22; size = @(0, 0); filter = "Point"; color = @(0.4, 0.4, 0.45, 1); sortingOrder = 5 }
    Add $w[0] "WheelJoint2D" @{ connectedObject = "Cart"; useMotor = $false; motorSpeed = -540; maxMotorTorque = 60 }
    Call component_remove @{ id = $w[0]; component = "BoxCollider2D" } | Out-Null
    Add $w[0] "CircleCollider2D" @{ radius = 0.36; friction = 1.2 }
    Add $w[0] "EventResponse" @{ eventName = "cart_go"; action = "SetMotorSpeed"; number = -540 }
}

# ── 충돌 레이어: 유령 공(Ghost) 은 땅(Ground)하고만 부딪혀 상자 더미를 지나간다 ──
foreach ($c in @(@("Crate_G0", 26, 0.5), @("Crate_G1", 26, 1.5), @("Crate_G2", 26, 2.5))) {
    Make crate2d $c[0] @($c[1], $c[2], 0)
    SetComp $c[0] "SpriteRenderer" @{ texture = $crate; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; color = @(1, 1, 1, 1); sortingOrder = 4 }
}
Sprite "GhostBall" @(26, 6.5, 0) @{ texture = $ball; pixelsPerUnit = 16; size = @(0, 0); filter = "Point"; color = @(0.7, 0.85, 1, 0.6); sortingOrder = 6 }
Add "GhostBall" "Rigidbody2D"
Call component_remove @{ id = "GhostBall"; component = "BoxCollider2D" } | Out-Null
Add "GhostBall" "CircleCollider2D" @{ radius = 0.45; restitution = 0.4; layer = 5; collidesWith = 16 }

$clouds = @(@(-8, 9), @(6, 10), @(20, 9.5))
for ($i = 0; $i -lt $clouds.Count; $i++) {
    $n = "Cloud_$i"
    Make sprite $n @($clouds[$i][0], $clouds[$i][1], -1)
    SetComp $n "SpriteRenderer" @{ texture = $cloud; pixelsPerUnit = 8; filter = "Point"; sortingOrder = -10; color = @(1, 1, 1, 0.9) }
}
Call scene_save @{ path = "Content/scenes/PhysicsEvents2D.scene" } | Out-Null
Call scene_open @{ path = "Content/scenes/PhysicsEvents2D.scene" } | Out-Null
"완료: Content/scenes/PhysicsEvents2D.scene"
