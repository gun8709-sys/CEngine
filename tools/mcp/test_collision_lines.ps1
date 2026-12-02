param([int]$Port = 8765, [string]$SpriteTexture = "784a9a3678a198c69cdd0e9eb1af4a30")
# 충돌체 굵은 외곽선 시험 (에디터가 켜져 있어야 한다):
#   엔진 설정 굵기(settings.collisionWidth) · 2D 선 클릭 (스프라이트 위 선 우선, 여유 안/밖) · 3D BoxCollider 선 클릭 · 가려진 선 무시 · 굵기 1 도 클릭
# 주의: 현재 씬을 저장하지 않고 새 씬으로 바꾼다. 끝나면 굵기를 원래 값으로 되돌린다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out | ConvertFrom-Json
}
function X([string]$cmd) { M console_exec @{ command = $cmd } }
function Screen([double]$x, [double]$y, [double]$z) { (M viewport_world_to_screen @{ points = @(, @($x, $y, $z)) }).points[0] }
function SelectedName {
    $id = [string](M editor_get_state).selected
    if (-not $id) { return "" }
    return [string](M object_get @{ id = $id }).name
}
function ClickAt($p) {
    X "obj.select none" | Out-Null
    M editor_input @{ action = "click"; x = [double]$p[0]; y = [double]$p[1] } | Out-Null
    Start-Sleep -Milliseconds 300
    return SelectedName
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

$orig = ((X "settings.collisionWidth").output -replace '[^0-9.]', '')
try {
    M scene_new @{ force = $true } | Out-Null
    M panel_focus @{ name = "Viewport" } | Out-Null

    # 1) 엔진 설정: 범위 밖 값은 잘린다
    $o = (X "settings.collisionWidth 100").output
    Check ($o -match "16\.0px") "굵기 상한 16px ($($o.Trim()))"
    $o = (X "settings.collisionWidth 0").output
    Check ($o -match "1\.0px") "굵기 하한 1px ($($o.Trim()))"
    X "settings.collisionWidth 4" | Out-Null

    # 2) 2D: 충돌체만 있는 상자 (가로 4, 세로 2) + 그 오른쪽 변을 덮는 스프라이트 (그리기 순서 위)
    X "obj.spawn empty ColWall; obj.set ColWall position 0 0 0; comp.add ColWall BoxCollider2D; comp.set ColWall BoxCollider2D size 4 2" | Out-Null
    X "obj.spawn sprite ColCover; obj.set ColCover position 2 0 0; obj.set ColCover scale 10 10 1; comp.set ColCover SpriteRenderer texture $SpriteTexture; comp.set ColCover SpriteRenderer sortingOrder 5" | Out-Null
    X "view.2d on" | Out-Null
    M viewport_set_camera @{ position = @(0, 0, 10); orthoHalfHeight = 3 } | Out-Null
    Start-Sleep -Milliseconds 400
    $a = Screen 2 -0.2 0; $b = Screen 3 -0.2 0
    $pxPerM = [Math]::Abs($b[0] - $a[0])
    Check ($pxPerM -gt 100) "시험 배율 확인 (1m = $([Math]::Round($pxPerM))px)"
    Check ((ClickAt $a) -eq "ColWall") "스프라이트 위에 걸친 충돌체 오른쪽 변 클릭 → ColWall"
    Check ((ClickAt (Screen 2.8 -0.2 0)) -eq "ColCover") "변에서 떨어진 스프라이트 안쪽 클릭 → ColCover"
    # 굵기 4 기준(렌더 픽셀 = 화면 배율 s 배): 다른 물체 위에서는 반 굵기+1 = 3s 안만 선 우선, 빈 곳 여유는 반 굵기+3 = 5s
    $s = [double](M editor_get_state).viewportPixelScale
    if ($s -le 0) { $s = 1 }
    $o1 = 4 * $s; $o2 = 8 * $s
    Check ((ClickAt @(($a[0] + $o1), $a[1])) -eq "ColCover") ("스프라이트 위 선에서 {0:N1}px 옆 → ColCover (선이 가로채지 않음, 배율 {1})" -f $o1, $s)
    # 빈 곳: 여유(반 굵기 + 3px) 안이면 선, 밖이면 아무것도 아님
    $e = Screen -1 -1 0
    Check ((ClickAt @($e[0], ($e[1] + $o1))) -eq "ColWall") ("빈 곳 아래 변 {0:N1}px 바깥 → ColWall (여유 안)" -f $o1)
    Check ((ClickAt @($e[0], ($e[1] + $o2))) -eq "") ("빈 곳 아래 변 {0:N1}px 바깥 → 선택 없음 (여유 밖)" -f $o2)

    # 3) 3D: BoxCollider 만 있는 오브젝트 (원근 카메라)
    M scene_new @{ force = $true } | Out-Null
    X "obj.spawn empty ColBox3D; obj.set ColBox3D position 0 1 0; comp.add ColBox3D BoxCollider; comp.set ColBox3D BoxCollider size 2 2 2" | Out-Null
    X "view.2d off" | Out-Null
    M viewport_set_camera @{ position = @(4, 3, 6); lookAt = @(0, 1, 0) } | Out-Null
    Start-Sleep -Milliseconds 400
    Check ((ClickAt (Screen 1 2 1)) -eq "ColBox3D") "3D 상자 충돌체 꼭짓점 근처 선 클릭 → ColBox3D"
    Check ((ClickAt (Screen 1 0.5 1)) -eq "ColBox3D") "3D 상자 충돌체 세로 모서리 클릭 → ColBox3D"
    # 앞을 가리는 큐브가 있으면 뒤 선이 아니라 큐브
    X "obj.spawn cube ColCube; obj.set ColCube position 2.5 1.75 3.5" | Out-Null
    Start-Sleep -Milliseconds 300
    Check ((ClickAt (Screen 1 0.5 1)) -eq "ColCube") "큐브에 가려진 모서리 자리 클릭 → ColCube (가려진 선 무시)"
    X "obj.delete ColCube" | Out-Null

    # 4) 굵기 1 (보통 선) 도 선 클릭 가능
    X "settings.collisionWidth 1" | Out-Null
    Check ((ClickAt (Screen 1 0.5 1)) -eq "ColBox3D") "굵기 1px 에서도 모서리 클릭 → ColBox3D"
} finally {
    X "settings.collisionWidth $orig" | Out-Null
    X "view.2d off" | Out-Null
    M scene_new @{ force = $true } | Out-Null
}
if ($fail) { "실패 $fail 건"; exit 1 } else { "충돌체 선 시험 모두 통과" }
