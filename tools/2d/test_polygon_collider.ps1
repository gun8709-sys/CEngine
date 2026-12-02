param([int]$Port = 8765, [string]$SpriteTexture = "784a9a3678a198c69cdd0e9eb1af4a30")
# 2D 다각형 충돌체 자동 시험 (에디터가 켜져 있어야 한다, docs/2D.md):
#   오목 컵(U자) 분해 → 공이 컵 바닥에 앉는다 · 변 교차(나비) → 볼록 껍질 · 잘못된 점 · 스프라이트 외곽 맞추기 · 실행 취소
#   SpriteTexture = 외곽을 딸 텍스처 GUID (기본 BotShowcase Cloud)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out | ConvertFrom-Json
}
function X([string]$cmd) { M console_exec @{ command = $cmd } }
function Info([string]$name) {
    $r = X "collider2d.info $name"
    $h = @{}
    foreach ($kv in ($r.output.Trim() -split ' ')) { $p = $kv -split '='; if ($p.Count -eq 2) { $h[$p[0]] = [double]$p[1] } }
    return $h
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

# 주의: 현재 씬을 저장하지 않고 새 씬으로 바꾼다
M scene_new @{ force = $true } | Out-Null

# 1) 오목 U자 컵: 볼록 조각 여러 개 (각 8점 이하)
$cup = "-2 0; 2 0; 2 2; 1.5 2; 1.5 0.5; -1.5 0.5; -1.5 2; -2 2"
X "obj.spawn empty PolyCup; obj.set PolyCup position 0 0 0; comp.add PolyCup PolygonCollider2D" | Out-Null
X ('comp.set PolyCup PolygonCollider2D points "' + $cup + '"') | Out-Null
$i = Info "PolyCup"
Check ($i.valid -eq 1 -and $i.simple -eq 1) "U자 컵 점 읽기 (points=$($i.points))"
Check ($i.pieces -ge 3 -and $i.maxPieceVerts -le 8) "오목 → 볼록 조각 $($i.pieces)개, 조각 최대 $($i.maxPieceVerts)점"

# 2) 변이 교차하는 나비 모양 → 볼록 껍질로 대신
X 'obj.spawn empty PolyBow; obj.set PolyBow position 10 0 0; comp.add PolyBow PolygonCollider2D; comp.set PolyBow PolygonCollider2D points "0 0; 3 2; 3 0; 0 1"' | Out-Null
$i = Info "PolyBow"
Check ($i.valid -eq 1 -and $i.simple -eq 0 -and $i.pieces -eq 1) "변 교차 → 볼록 껍질 1조각 (simple=$($i.simple))"

# 3) 잘못된 점
X 'comp.set PolyBow PolygonCollider2D points "0 0; 1"' | Out-Null
$i = Info "PolyBow"
Check ($i.valid -eq 0) "형식이 틀린 점 → valid=0"
X 'comp.set PolyBow PolygonCollider2D points "0 0; 1 1; 2 2"' | Out-Null
$i = Info "PolyBow"
Check ($i.valid -eq 0) "일직선 3점 → valid=0"

# 4) 스프라이트 외곽 맞추기 + 실행 취소
X "obj.spawn sprite PolySprite; obj.set PolySprite position -10 3 0; comp.set PolySprite SpriteRenderer texture $SpriteTexture" | Out-Null
X "comp.add PolySprite PolygonCollider2D" | Out-Null # 붙일 때 스프라이트가 있으면 자동으로 외곽을 딴다
$i = Info "PolySprite"
Check ($i.valid -eq 1 -and $i.points -gt 5 -and $i.points -le 32) "붙일 때 스프라이트 외곽 자동 (꼭짓점 $($i.points)개, 조각 $($i.pieces)개)"
$o = M object_get @{ id = "PolySprite" }
$autoPts = ($o.components | Where-Object { $_.type -eq "PolygonCollider2D" }).points
X 'comp.set PolySprite PolygonCollider2D points "0 0; 1 0; 0 1"' | Out-Null
$r = X "collider2d.fit PolySprite 1.5 12"
$i = Info "PolySprite"
Check ($r.ok -and $i.points -le 12 -and $i.points -ge 3) "collider2d.fit 최대 12점 → $($i.points)점 ($($r.output.Trim()))"
X "undo" | Out-Null
$o = M object_get @{ id = "PolySprite" }
Check ((($o.components | Where-Object { $_.type -eq "PolygonCollider2D" }).points) -eq "0 0; 1 0; 0 1") "맞추기 실행 취소 → 이전 점"
Check ($autoPts -ne "") "자동 외곽 문자열: $autoPts"
$r = X "collider2d.fit PolyCup"
Check (-not $r.ok) "스프라이트 없는 오브젝트 맞추기 → 오류"

# 5) 물리: 공이 컵 안쪽 바닥(y=0.5)에 앉는다 (볼록 껍질이었다면 y=2 위에 앉음)
X "obj.spawn ball2d PolyBall; obj.set PolyBall position 0 5 0" | Out-Null
# 6) T자 트리거 (조각 여러 개): 공이 조각 경계를 지나도 들어옴·나감 알림은 한 번씩
X "obj.spawn empty PolyZone; obj.set PolyZone position 20 0 0" | Out-Null
M component_add @{ id = "PolyZone"; type = "PolygonCollider2D"; properties = @{ points = "-3 -1; 3 -1; 3 1; 0.5 1; 0.5 3; -0.5 3; -0.5 1; -3 1"; isTrigger = $true } } | Out-Null
M component_add @{ id = "PolyZone"; type = "TriggerEvent2D"; properties = @{ eventName = "zoneIn"; when = 0; cooldown = 0 } } | Out-Null
M component_add @{ id = "PolyZone"; type = "TriggerEvent2D"; properties = @{ eventName = "zoneOut"; when = 1; cooldown = 0 } } | Out-Null
$i = Info "PolyZone"
Check ($i.pieces -ge 2) "T자 트리거 조각 $($i.pieces)개 (MCP 초기 points 가 자동 맞추기보다 우선)"
X "obj.spawn ball2d ZoneBall; obj.set ZoneBall position 20 6 0" | Out-Null
try {
    M play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null
    Start-Sleep -Milliseconds 3000
    $i = Info "PolyCup"
    Check ($i.shapes -eq $i.pieces) "플레이 중 Box2D 모양 수 = 조각 수 ($($i.shapes))"
    $b = M object_get @{ id = "PolyBall" }
    $y = [double]$b.position[1]
    Check ($y -gt 0.5 -and $y -lt 1.6) ("공이 컵 바닥에 앉음 y={0:N3} (0.5 + 반지름 근처)" -f $y)
    Check ([math]::Abs([double]$b.position[0]) -lt 1.5) ("공이 컵 안에 있음 x={0:N3}" -f [double]$b.position[0])
    $ev = (M events_recent).events
    $in = @($ev | Where-Object { $_.name -eq "zoneIn" }).Count
    $out = @($ev | Where-Object { $_.name -eq "zoneOut" }).Count
    Check ($in -eq 1 -and $out -eq 1) "조각 경계를 지나도 들어옴 $in 번 · 나감 $out 번 (각 1번이어야)"
    # 7) 플레이 중 점 바꾸기 → 모양만 다시 만든다 (두꺼운 판 윗면 0.8 이 공을 밀어 올림)
    $r = X 'collider2d.set PolyCup "-2 0; 2 0; 2 0.8; -2 0.8"'
    $i = Info "PolyCup"
    Check ($r.ok -and $i.shapes -eq 1) "플레이 중 collider2d.set → 모양 1개로 다시 만듦 ($($r.output.Trim()))"
    Start-Sleep -Milliseconds 1500
    $b = M object_get @{ id = "PolyBall" }
    Check ([double]$b.position[1] -gt 1.15) ("새 모양(윗면 0.8)이 공을 밀어 올림 y={0:N3}" -f [double]$b.position[1])
} finally {
    M play_stop | Out-Null
    Start-Sleep -Milliseconds 500
    M scene_new @{ force = $true } | Out-Null
}
if ($fail -eq 0) { "2D 다각형 충돌체 시험 모두 통과" } else { "실패 $fail 건"; exit 1 }
