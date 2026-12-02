param([int]$Port = 8765, [switch]$Mouse)
# 자동 타일(규칙 타일) 자동 시험 — 에디터가 켜져 있어야 한다. 새 씬을 만들므로 저장 안 한 변경은 버려진다.
#   · 4방향 16칸 프리셋: 사각형 채우기의 모서리·변·안쪽 타일, 한 칸 칠하기·지우기 때 이웃 갱신
#   · 가로 4칸 프리셋, 직접 쓴 규칙(대각선 조건·규칙 순서), 다른 타일과의 경계, 실행 취소
#   · -Mouse : 실제 마우스로 뷰포트에 지형을 칠해 같은 결과가 나오는지 확인
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $out = & $mcp $tool $json -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
function TryCall([string]$tool, $argsObj) {
    $json = $argsObj | ConvertTo-Json -Depth 10 -Compress
    return (& $mcp $tool $json -Port $Port | Out-String)
}
$script:fail = 0
function Check([string]$what, $got, $want) {
    if ("$got" -eq "$want") { "  통과: $what = $got" } else { "  실패: $what = $got (기대 $want)"; $script:fail++ }
}
function Cells([string]$id) {
    $map = @{}
    foreach ($c in (Call tilemap_get @{ id = $id } | ConvertFrom-Json).cells) { $map["$($c[0]),$($c[1])"] = [int]$c[2] }
    return $map
}
function At($map, [int]$x, [int]$y) { if ($map.ContainsKey("$x,$y")) { $map["$x,$y"] } else { -1 } }

$src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
if (-not (Test-Path "$src/Terrain.png")) { & (Join-Path $PSScriptRoot "make_demo_sprites.ps1") 2>$null | Out-Null }
Call scene_new @{ force = $true } | Out-Null
$assets = Call asset_list @{} | ConvertFrom-Json
if (-not ($assets | Where-Object { $_.name -eq "Terrain" -and $_.type -eq "texture" })) {
    Call asset_import @{ paths = @("$src/Terrain.png") } | Out-Null
    $assets = Call asset_list @{} | ConvertFrom-Json
}
$terrainTex = ($assets | Where-Object { $_.name -eq "Terrain" -and $_.type -eq "texture" } | Select-Object -First 1).guid
Call object_create @{ kind = "tilemap2d"; name = "AutoTest"; position = @(0, 0, 0) } | Out-Null
Call component_set_properties @{ id = "AutoTest"; component = "Tilemap"; properties = @{ tileset = $terrainTex; tileWidth = 16; tileHeight = 16; cellSize = 1; filter = "Point" } } | Out-Null

"[1] 프리셋 추가"
$r = Call tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "blob4"; first = 0; name = "풀땅" } | ConvertFrom-Json
Check "지형 수" $r.terrains.Count 1
Check "풀땅 규칙 수" $r.terrains[0].rules.Count 16
$r = Call tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "row"; first = 16; name = "돌선반" } | ConvertFrom-Json
Check "지형 수" $r.terrains.Count 2

"[2] 사각형 채우기 (x 0~5, y 0~2)"
$r = Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; rect = @{ x0 = 0; y0 = 0; x1 = 5; y1 = 2 } } | ConvertFrom-Json
Check "바뀐 칸" $r.changed 18
$m = Cells "AutoTest"
Check "왼위 모서리 (오른2+아래4)" (At $m 0 2) 6
Check "오른위 모서리 (아래4+왼8)" (At $m 5 2) 12
Check "왼아래 모서리 (위1+오른2)" (At $m 0 0) 3
Check "오른아래 모서리 (위1+왼8)" (At $m 5 0) 9
Check "윗변 (오른+아래+왼)" (At $m 2 2) 14
Check "왼변 (위+오른+아래)" (At $m 0 1) 7
Check "안쪽" (At $m 2 1) 15

"[3] 한 칸 칠하기·지우기 때 이웃 갱신"
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; cells = @(, @(10, 5)) } | Out-Null
Check "홀로 있는 칸" (At (Cells "AutoTest") 10 5) 0
$r = Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; cells = @(, @(11, 5)) } | ConvertFrom-Json
Check "바뀐 칸 (새 칸 + 이웃)" $r.changed 2
$m = Cells "AutoTest"
Check "왼쪽 칸 (오른2)" (At $m 10 5) 2
Check "오른쪽 칸 (왼8)" (At $m 11 5) 8
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; cells = @(, @(11, 5, -1)) } | Out-Null
$m = Cells "AutoTest"
Check "지운 칸" (At $m 11 5) -1
Check "남은 칸이 다시 홀로" (At $m 10 5) 0
# 사각형 윗변 가운데 칸을 지우면 아래 칸의 위쪽이 열린다
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; cells = @(, @(2, 2, -1)) } | Out-Null
$m = Cells "AutoTest"
Check "지운 칸 아래 (오른+아래+왼)" (At $m 2 1) 14
Check "지운 칸 왼쪽 (아래+왼)" (At $m 1 2) 12
Check "지운 칸 오른쪽 (오른+아래)" (At $m 3 2) 6

"[4] 실행 취소"
Call undo @{} | Out-Null
$m = Cells "AutoTest"
Check "되돌린 칸" (At $m 2 2) 14
Check "되돌린 아래 칸" (At $m 2 1) 15

"[5] 가로 4칸 (돌선반)"
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "돌선반"; rect = @{ x0 = 20; y0 = 0; x1 = 23; y1 = 0 } } | Out-Null
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = 1; cells = @(, @(25, 0)) } | Out-Null
$m = Cells "AutoTest"
Check "왼끝" (At $m 20 0) 17
Check "가운데" (At $m 21 0) 18
Check "오른끝" (At $m 23 0) 19
Check "홀로" (At $m 25 0) 16
# 다른 지형(풀땅)이 붙어도 돌선반에게는 '같은 지형 아님'
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; cells = @(, @(24, 0)) } | Out-Null
$m = Cells "AutoTest"
Check "다른 지형 옆 오른끝 그대로" (At $m 23 0) 19
Check "풀땅 홀로" (At $m 24 0) 0

"[6] 일반 타일은 지형 아님"
Call tilemap_set_tiles @{ id = "AutoTest"; cells = @(, @(9, 5, 30)) } | Out-Null
Call tilemap_autotile @{ id = "AutoTest"; action = "refresh" } | Out-Null
Check "일반 타일 옆 지형 칸" (At (Cells "AutoTest") 10 5) 0

"[7] 직접 쓴 규칙 (대각선·순서)"
# 지형 A (타일 20~22, 다른 지형과 겹치지 않게): 오른위(비트 2)가 같은 지형이면 22, 위가 같은 지형이면 21, 아니면 기본 20
$rules = "A|20|..1.....>22 .1......>21`n" + (Call tilemap_autotile @{ id = "AutoTest"; action = "get" } | ConvertFrom-Json).rules
$r = Call tilemap_autotile @{ id = "AutoTest"; action = "set"; rules = $rules } | ConvertFrom-Json
Check "지형 수" $r.terrains.Count 3
Check "A 첫 규칙" $r.terrains[0].rules[0].pattern "..1....."
Call tilemap_set_tiles @{ id = "AutoTest"; clear = $true } | Out-Null
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "A"; cells = @(@(0, 0), @(1, 1), @(0, 1)) } | Out-Null
$m = Cells "AutoTest"
Check "오른위+위 모두 있음 → 앞 규칙" (At $m 0 0) 22
Check "아무 이웃 조건 없음 → 기본" (At $m 1 1) 20
# 규칙을 바꾸면 칠해 둔 칸도 다시 맞춘다 (순서 바꾸기)
$rules2 = "A|20|.1......>21 ..1.....>22`n" + ((Call tilemap_autotile @{ id = "AutoTest"; action = "get" } | ConvertFrom-Json).rules -split "`n" | Select-Object -Skip 1) -join "`n"
Call tilemap_autotile @{ id = "AutoTest"; action = "set"; rules = $rules2 } | Out-Null
Check "순서 바꾼 뒤 → 위 규칙" (At (Cells "AutoTest") 0 0) 21

"[8] 잘못된 입력"
Check "없는 지형 이름" ((TryCall tilemap_set_tiles @{ id = "AutoTest"; terrain = "없음"; cells = @(, @(0, 0)) }).Contains("찾지 못했")) True
Check "범위 밖 지형 번호" ((TryCall tilemap_set_tiles @{ id = "AutoTest"; terrain = 9; cells = @(, @(0, 0)) }).Contains("범위 밖")) True
$r = Call tilemap_autotile @{ id = "AutoTest"; action = "set"; rules = "깨짐|x|abc`nB|2|1111111>3 11111111>9 ..1.....>7" } | ConvertFrom-Json
Check "깨진 줄은 건너뜀" $r.terrains.Count 1
Check "잘못된 조건은 건너뜀" $r.terrains[0].rules.Count 2

"[10] 리뷰 보강: 겹침·인자·일반 칠하기·지형 기억"
Call tilemap_autotile @{ id = "AutoTest"; action = "set"; rules = "" } | Out-Null
Call tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "blob4"; first = 0; name = "풀땅" } | Out-Null
Call tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "row"; first = 16; name = "돌선반" } | Out-Null
Check "겹치는 프리셋 거부" ((TryCall tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "row"; first = 14 }).Contains("겹칩니다")) True
Check "같은 이름 거부" ((TryCall tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "row"; first = 40; name = "풀땅" }).Contains("같은 이름")) True
Check "겹치는 규칙 문자열 거부" ((TryCall tilemap_autotile @{ id = "AutoTest"; action = "set"; rules = "X|3|`nY|3|" }).Contains("두 지형 이상")) True
Check "rules 없는 set 거부" ((TryCall tilemap_autotile @{ id = "AutoTest"; action = "set" }).Contains("rules")) True
Check "거부 뒤 지형 그대로" ((Call tilemap_autotile @{ id = "AutoTest"; action = "get" } | ConvertFrom-Json).terrains.Count) 2
Check "좌표 범위 밖 거부" ((TryCall tilemap_set_tiles @{ id = "AutoTest"; cells = @(, @(2000000, 0, 1)) }).Contains("1000000")) True
# 일반 타일 지우기·놓기도 이웃 지형 칸을 다시 맞춘다
Call tilemap_set_tiles @{ id = "AutoTest"; clear = $true } | Out-Null
Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "풀땅"; cells = @(@(10, 5), @(11, 5)) } | Out-Null
$r = Call tilemap_set_tiles @{ id = "AutoTest"; cells = @(, @(11, 5, -1)) } | ConvertFrom-Json
Check "일반 지우기 뒤 이웃 (홀로)" (At (Cells "AutoTest") 10 5) 0
Check "일반 지우기 바뀐 칸 (지운 칸 + 이웃)" $r.changed 2
Call tilemap_set_tiles @{ id = "AutoTest"; cells = @(, @(10, 6, 30)) } | Out-Null
Check "일반 타일 위 칸 (지형 아님 → 그대로)" (At (Cells "AutoTest") 10 5) 0
# 일괄 칠하기: 한 번에 여러 칸 (가로 3칸 → 왼끝·가운데·오른끝)
$r = Call tilemap_set_tiles @{ id = "AutoTest"; terrain = "돌선반"; cells = @(@(0, 9), @(1, 9), @(2, 9)) } | ConvertFrom-Json
$m = Cells "AutoTest"
Check "일괄 칠하기 바뀐 칸" $r.changed 3
Check "일괄 왼끝·가운데·오른끝" "$(At $m 0 9),$(At $m 1 9),$(At $m 2 9)" "17,18,19"
# 에디터 칠하기 지형은 타일맵 + 이름으로 기억 (번호가 바뀌어도 같은 지형, 다른 타일맵에서는 끔)
Call object_select @{ id = "AutoTest" } | Out-Null
$r = Call tile_tool @{ terrain = "돌선반" } | ConvertFrom-Json
Check "고른 지형 번호" $r.terrain 1
Call tilemap_autotile @{ id = "AutoTest"; action = "remove"; terrain = "풀땅" } | Out-Null
$r = Call tile_tool @{} | ConvertFrom-Json
Check "앞 지형 삭제 뒤에도 같은 지형 (번호 0)" "$($r.terrain) $($r.terrainName)" "0 돌선반"
Call undo @{} | Out-Null
$r = Call tile_tool @{} | ConvertFrom-Json
Check "실행 취소 뒤 다시 번호 1" $r.terrain 1
Call object_create @{ kind = "tilemap2d"; name = "AutoOther"; position = @(0, 20, 0) } | Out-Null
Call tilemap_autotile @{ id = "AutoOther"; action = "add_preset"; preset = "row"; first = 16; name = "돌선반" } | Out-Null
Call object_select @{ id = "AutoOther" } | Out-Null
$r = Call tile_tool @{} | ConvertFrom-Json
Check "다른 타일맵에서는 끔 (이름이 같아도)" $r.terrain -1
Call object_delete @{ id = "AutoOther" } | Out-Null
Call object_select @{ id = "AutoTest" } | Out-Null

if ($Mouse) {
    "[9] 마우스로 뷰포트에 칠하기"
    Call tilemap_autotile @{ id = "AutoTest"; action = "set"; rules = "" } | Out-Null
    Call tilemap_autotile @{ id = "AutoTest"; action = "add_preset"; preset = "blob4"; first = 0; name = "풀땅" } | Out-Null
    Call tilemap_set_tiles @{ id = "AutoTest"; clear = $true } | Out-Null
    Call console_exec @{ command = "view.2d true" } | Out-Null
    Call panel_focus @{ name = "Viewport" } | Out-Null  # 다른 시험이 연 탭(Sprite Editor 등)이 뷰포트를 가리지 않게
    Call editor_input @{ action = "key"; key = "Escape" } | Out-Null  # 앞 시험이 남긴 팝업·눌린 입력 정리
    Call editor_input @{ action = "release" } | Out-Null
    Call object_select @{ id = "AutoTest" } | Out-Null
    Call viewport_set_camera @{ position = @(3, 2, 10); orthoHalfHeight = 6 } | Out-Null
    Call tile_tool @{ tool = "rect"; terrain = "풀땅" } | Out-Null
    Start-Sleep -Milliseconds 300
    $pts = (Call viewport_world_to_screen @{ points = @(@(0.5, 0.5, 0), @(5.5, 3.5, 0)) } | ConvertFrom-Json).points
    Call editor_input @{ action = "drag"; x = [double]$pts[0][0]; y = [double]$pts[0][1]; toX = [double]$pts[1][0]; toY = [double]$pts[1][1]; durationMs = 400 } | Out-Null
    Start-Sleep -Milliseconds 900
    $m = Cells "AutoTest"
    Check "마우스 사각형 왼위" (At $m 0 3) 6
    Check "마우스 사각형 오른아래" (At $m 5 0) 9
    Check "마우스 사각형 안쪽" (At $m 2 2) 15
    # 브러시 끌기 (가로 한 줄) → 왼끝 2 · 가운데 10 · 오른끝 8
    Call tile_tool @{ tool = "brush"; terrain = "풀땅" } | Out-Null
    $pts = (Call viewport_world_to_screen @{ points = @(@(0.5, 6.5, 0), @(4.5, 6.5, 0), @(2.5, 6.5, 0)) } | ConvertFrom-Json).points
    Call editor_input @{ action = "drag"; x = [double]$pts[0][0]; y = [double]$pts[0][1]; toX = [double]$pts[1][0]; toY = [double]$pts[1][1]; durationMs = 400 } | Out-Null
    Start-Sleep -Milliseconds 900
    $m = Cells "AutoTest"
    Check "브러시 끌기 한 줄" "$(At $m 0 6),$(At $m 1 6),$(At $m 2 6),$(At $m 3 6),$(At $m 4 6)" "2,10,10,10,8"
    # 지우개로 가운데 칸 → 양옆이 끝 모양으로
    Call tile_tool @{ tool = "erase" } | Out-Null
    Call editor_input @{ action = "click"; x = [double]$pts[2][0]; y = [double]$pts[2][1] } | Out-Null
    Start-Sleep -Milliseconds 600
    $m = Cells "AutoTest"
    Check "지우개 뒤 왼쪽·지운 칸·오른쪽" "$(At $m 1 6),$(At $m 2 6),$(At $m 3 6)" "8,-1,2"
    $h = Call undo_history @{} | ConvertFrom-Json
    Check "지우개 한 번 = 실행 취소 한 단위" $h.undoLabel "타일 지우기"
    Call tile_tool @{ tool = "none" } | Out-Null
    Call console_exec @{ command = "view.2d false" } | Out-Null  # 다음 시험이 2D 보기·카메라 위치에 영향받지 않게
}

if ($script:fail -eq 0) { "자동 타일 시험: 모두 통과" } else { "자동 타일 시험: 실패 $($script:fail)건"; exit 1 }
