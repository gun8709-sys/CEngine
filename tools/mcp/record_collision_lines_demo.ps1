param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/collision_lines/collision_raw.mp4",
      [string]$CloudTexture = "784a9a3678a198c69cdd0e9eb1af4a30")
# 충돌체 굵은 외곽선 시연 녹화 (에디터가 켜져 있어야 한다, 새 씬 — 저장하지 않는다):
#   2D 굵기 1→3→8px · 선 클릭으로 선택(스프라이트 위에서도) · 3D 상자 충돌체 · 메시 충돌체 표시 옵션
#   구간 시각을 $Out 옆 .txt 로 남겨 자막에 쓴다. 끝나면 굵기를 원래 값으로 되돌린다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $o = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 8) -Port $Port | Out-String
    if ($o.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $o" }
    return $o | ConvertFrom-Json
}
function X([string]$c) { M console_exec @{ command = $c } }
function Screen([double]$x, [double]$y, [double]$z) { (M viewport_world_to_screen @{ points = @(, @($x, $y, $z)) }).points[0] }
function Click($p) { M editor_input @{ action = "click"; x = [double]$p[0]; y = [double]$p[1] } | Out-Null }
$marks = New-Object System.Collections.Generic.List[string]
$sw = $null
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)) }

$orig = ((X "settings.collisionWidth").output -replace '[^0-9.]', '')
try {
    M scene_new @{ force = $true } | Out-Null
    M panel_focus @{ name = "Viewport" } | Out-Null
    X "obj.spawn empty ColWall; obj.set ColWall position 0 0 0; comp.add ColWall BoxCollider2D; comp.set ColWall BoxCollider2D size 4 2" | Out-Null
    X "obj.spawn empty ColZone; obj.set ColZone position -3.5 1.5 0; comp.add ColZone CircleCollider2D; comp.set ColZone CircleCollider2D isTrigger true" | Out-Null
    X "obj.spawn sprite ColCloud; obj.set ColCloud position 2 0 0; obj.set ColCloud scale 10 10 1; comp.set ColCloud SpriteRenderer texture $CloudTexture; comp.set ColCloud SpriteRenderer sortingOrder 5" | Out-Null
    X "view.2d on; settings.collisionWidth 1; obj.select none" | Out-Null
    M viewport_set_camera @{ position = @(-0.5, 0.3, 10); orthoHalfHeight = 3 } | Out-Null
    Start-Sleep -Milliseconds 500
    M record_start @{ target = "editor" } | Out-Null
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Mark "변경 전 굵기 1px: 2D 충돌체 선이 가늘어 잘 안 보인다"
    Start-Sleep -Milliseconds 2500
    X "settings.collisionWidth 3" | Out-Null; Mark "엔진 설정 충돌체 선 굵기 3px (기본값)"
    Start-Sleep -Milliseconds 2500
    X "settings.collisionWidth 8" | Out-Null; Mark "8px: 파일 > 엔진 설정... 또는 settings.collisionWidth 로 1~16px 조절"
    Start-Sleep -Milliseconds 2500
    X "settings.collisionWidth 4" | Out-Null
    Click (Screen 2 -0.2 0); Mark "구름 스프라이트 위를 지나는 충돌체 변을 클릭 → ColWall 선택"
    Start-Sleep -Milliseconds 2500
    Click (Screen 2.8 -0.2 0); Mark "선에서 떨어진 구름 안쪽 클릭 → 구름(ColCloud) 선택"
    Start-Sleep -Milliseconds 2500
    Click (Screen -3.5 2.0 0); Mark "원형 트리거(노란 선) 테두리 클릭 → ColZone 선택"
    Start-Sleep -Milliseconds 2500

    # 3D
    M scene_new @{ force = $true } | Out-Null
    X "view.2d off; obj.spawn cube MeshCube; obj.set MeshCube position 0 0.5 0; obj.spawn empty WallBox; obj.set WallBox position 2.5 1 0; comp.add WallBox BoxCollider; comp.set WallBox BoxCollider size 1 2 3; obj.select none" | Out-Null
    M viewport_set_camera @{ position = @(4, 3, 6); lookAt = @(1, 0.5, 0) } | Out-Null
    Start-Sleep -Milliseconds 500
    Mark "3D: 메시 없는 상자 충돌체(보이지 않는 벽)는 항상 굵게 표시"
    Start-Sleep -Milliseconds 2500
    Click (Screen 3 2 1.5); Mark "보이지 않는 벽의 모서리 클릭 → WallBox 선택"
    Start-Sleep -Milliseconds 2500
    Click (Screen 0 0.5 0); Mark "큐브 선택: 메시 충돌체는 선택했을 때 초록 굵은 선 + 주황 선택 외곽선"
    Start-Sleep -Milliseconds 2500
    X "obj.select none" | Out-Null
    Mark "끝"
    $rec = M record_stop
    Copy-Item -Force $rec.path $Out
    [IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
    "녹화: $Out"
    $marks
} finally {
    X "settings.collisionWidth $orig" | Out-Null
}
