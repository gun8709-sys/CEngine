param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/polygon2d/polygon_raw.mp4",
      [string]$CloudTexture = "784a9a3678a198c69cdd0e9eb1af4a30", [switch]$SetupOnly)
# 2D 다각형 충돌체 시연 녹화 (에디터가 켜져 있어야 한다, BotShowcase Demo2D 씬 사용 — 저장하지 않는다):
#   오목 컵(PolyCup) 조각 나눔선 → 구름 스프라이트 외곽 자동 충돌체 → 플레이: 공이 컵 안에 쌓이고 구름이 굴러 떨어진다,
#   T자 트리거를 지나는 공은 들어옴·나감 알림이 한 번씩. 구간 시각을 $Out 옆 .txt 로 남겨 자막에 쓴다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $o = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 8) -Port $Port | Out-String
    if ($o.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $o" }
    return $o | ConvertFrom-Json
}
function X([string]$c) { M console_exec @{ command = $c } }
$marks = New-Object System.Collections.Generic.List[string]
$sw = [Diagnostics.Stopwatch]::StartNew()
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)) }

X "scene.open scenes/Demo2D.scene" | Out-Null
X "obj.set Player2D position 43 6 0" | Out-Null
X "obj.spawn empty PolyCup; obj.set PolyCup position 40 -1 0" | Out-Null
M component_add @{ id = "PolyCup"; type = "PolygonCollider2D"; properties = @{ points = "-3 0; 3 0; 3.5 3; 2.6 3; 2.2 0.8; 0.4 0.6; 0 1.4; -0.4 0.6; -2.2 0.8; -2.6 3; -3.5 3" } } | Out-Null
X "obj.spawn empty PolyZone; obj.set PolyZone position 47 5 0" | Out-Null
M component_add @{ id = "PolyZone"; type = "PolygonCollider2D"; properties = @{ points = "-2 -1; 2 -1; 2 1; 0.5 1; 0.5 3; -0.5 3; -0.5 1; -2 1"; isTrigger = $true } } | Out-Null
M component_add @{ id = "PolyZone"; type = "TriggerEvent2D"; properties = @{ eventName = "zone_in"; when = 0; cooldown = 0 } } | Out-Null
M component_add @{ id = "PolyZone"; type = "TriggerEvent2D"; properties = @{ eventName = "zone_out"; when = 1; cooldown = 0 } } | Out-Null
X "obj.spawn ground2d PolyFloor; obj.set PolyFloor position 44 -2 0; obj.set PolyFloor scale 2 1 1" | Out-Null
X "obj.spawn sprite PolyCloud; obj.set PolyCloud position 36.5 9 0; obj.set PolyCloud scale 9 9 1; comp.set PolyCloud SpriteRenderer texture $CloudTexture" | Out-Null
M component_add @{ id = "PolyCloud"; type = "Rigidbody2D" } | Out-Null
M component_add @{ id = "PolyCloud"; type = "PolygonCollider2D" } | Out-Null # 붙일 때 그림 외곽으로 자동
foreach ($i in 0..7) { X ("obj.spawn ball2d PolyBall{0}; obj.set PolyBall{0} position {1} {2} 0; obj.set PolyBall{0} scale 0.6 0.6 1" -f $i, (38.6 + ($i % 4) * 0.7), (9 + $i)) | Out-Null }
X "obj.spawn ball2d ZoneBall; obj.set ZoneBall position 47 10 0" | Out-Null
M viewport_set_camera @{ position = @(42.5, 3.5, 10); orthoHalfHeight = 7.5 } | Out-Null
# 플레이 화면도 같은 곳을 비추게 (따라가기 끔) + PIE 게임 화면에 충돌체 외곽 표시
X "comp.remove Camera2D CameraFollow2D; obj.set Camera2D position 42.5 3.5 10; comp.set Camera2D CameraComponent orthoSize 7.5; show.collision on" | Out-Null
if ($SetupOnly) { "장면만 구성"; return }

New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
M record_start @{ fps = 30 } | Out-Null # 경로를 주지 않으면 프로젝트 Saved/Recordings (프로젝트 밖 경로는 허용 안 됨) → 끝나고 복사
$sw.Restart()
X "obj.select PolyCup" | Out-Null; Mark "오목 다각형 PolygonCollider2D: 볼록 조각(8점 이하)으로 자동 분해 — 흐린 선이 조각 경계"
Start-Sleep -Milliseconds 3500
X "obj.select PolyCloud" | Out-Null; Mark "구름 스프라이트: 붙이는 순간 그림의 불투명 외곽을 따라 꼭짓점 생성"
Start-Sleep -Milliseconds 3500
X "obj.select PolyZone" | Out-Null; Mark "T자 트리거(노란 선): 조각 2개지만 들어옴·나감 알림은 한 번씩"
Start-Sleep -Milliseconds 3000
X "obj.select none" | Out-Null
M play_start @{ mode = "viewport"; captureMouse = $false } | Out-Null; Mark "플레이: 공은 컵 안쪽 오목한 바닥에, 구름은 제 모양대로 굴러 떨어진다"
Start-Sleep -Milliseconds 6000
$ev = (M events_recent).events
$in = @($ev | Where-Object { $_.name -eq "zone_in" }).Count; $outN = @($ev | Where-Object { $_.name -eq "zone_out" }).Count

Mark "T자 트리거 알림: 들어옴 $in 번 · 나감 $outN 번"
Start-Sleep -Milliseconds 2500
X 'collider2d.set PolyCup "-3.5 0; 3.5 0; 3.5 0.8; -3.5 0.8"' | Out-Null; Mark "플레이 중 점 바꾸기(collider2d.set): 모양만 다시 만들어 공을 밀어 올린다"
Start-Sleep -Milliseconds 3500
X "show.collision off" | Out-Null
M play_stop | Out-Null; Mark "정지 → 편집 상태로 복귀"
Start-Sleep -Milliseconds 1500
$rec = M record_stop
Copy-Item -Force $rec.path $Out
Mark "끝"
[IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
"녹화: $Out"
$marks
