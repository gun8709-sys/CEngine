param([int]$Port = 8765, [string]$Out = "$PSScriptRoot/../../build/videos/autotile")
# 자동 타일(규칙 타일) 시연 영상 — 에디터 MCP 로 한 단계씩 칠하고 뷰포트 렌더(viewport_capture)를 프레임으로 모아
# 한국어 자막을 붙인 mp4 를 만든다. 데스크톱 캡처가 필요 없어 화면이 잠겨 있어도 된다. 새 씬을 만든다 (저장 안 한 변경은 버려짐).
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $json = if ($argsObj -is [string]) { $argsObj } else { $argsObj | ConvertTo-Json -Depth 10 -Compress }
    $o = & $mcp $tool $json -Port $Port | Out-String
    if ($o.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $o" }
    return $o
}
$ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
if (-not $ffmpeg) { $ffmpeg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName }
if (-not $ffmpeg) { throw "ffmpeg 을 찾지 못했습니다" }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$frames = Join-Path $Out "frames"
Remove-Item -Recurse -Force $frames -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $frames | Out-Null

# ── 씬 ──
$src = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\source\2d")).Path -replace '\\', '/'
if (-not (Test-Path "$src/Terrain.png")) { & (Join-Path $PSScriptRoot "make_demo_sprites.ps1") 2>$null | Out-Null }
Call scene_new @{ force = $true } | Out-Null
foreach ($o in (Call scene_list_objects @{} | ConvertFrom-Json)) { Call object_delete @{ id = $o.id } | Out-Null }
$assets = Call asset_list @{} | ConvertFrom-Json
if (-not ($assets | Where-Object { $_.name -eq "Terrain" -and $_.type -eq "texture" })) {
    Call asset_import @{ paths = @("$src/Terrain.png") } | Out-Null
    $assets = Call asset_list @{} | ConvertFrom-Json
}
$tex = ($assets | Where-Object { $_.name -eq "Terrain" -and $_.type -eq "texture" } | Select-Object -First 1).guid
Call world_settings @{ properties = @{ solidBackground = $true; backgroundColor = @(0.53, 0.76, 0.95, 1); tonemapper = "None"; bloomIntensity = 0; shadows = $false } } | Out-Null
Call object_create @{ kind = "tilemap2d"; name = "Level"; position = @(0, 0, 0) } | Out-Null
Call component_set_properties @{ id = "Level"; component = "Tilemap"; properties = @{ tileset = $tex; tileWidth = 16; tileHeight = 16; cellSize = 1; filter = "Point" } } | Out-Null
Call tilemap_autotile @{ id = "Level"; action = "add_preset"; preset = "blob4"; first = 0; name = "풀땅" } | Out-Null
Call tilemap_autotile @{ id = "Level"; action = "add_preset"; preset = "row"; first = 16; name = "돌선반" } | Out-Null
Call console_exec @{ command = "view.2d true" } | Out-Null
Call console_exec @{ command = "obj.select none" } | Out-Null
Call component_remove @{ id = "Level"; component = "TilemapCollider2D" } | Out-Null  # 영상에서 충돌 외곽선을 가리지 않게
Call viewport_set_camera @{ position = @(6.5, 3, 10); orthoHalfHeight = 5 } | Out-Null
Start-Sleep -Milliseconds 300

$script:n = 0
$script:list = @()
function Shot([string]$caption, [double]$sec = 0.45) {
    Start-Sleep -Milliseconds 120
    Call viewport_capture @{} | Out-Null
    $f = Join-Path $frames ("f{0:D4}.png" -f $script:n)
    Copy-Item "$PSScriptRoot/../../Samples/BotShowcase/Saved/mcp_capture.png" $f
    $script:list += [pscustomobject]@{ file = $f; caption = $caption; sec = $sec }
    $script:n++
}
function Paint($cells, [string]$terrain) { Call tilemap_set_tiles @{ id = "Level"; terrain = $terrain; cells = $cells } | Out-Null }

$c1 = "자동 타일(규칙 타일) — 지형으로 칠하면 이웃에 맞는 타일이 저절로 골라진다"
Shot $c1 1.5
$c2 = "4방향 16칸 지형 '풀땅': 한 칸씩 칠할 때마다 양옆 칸의 끝 모양이 바뀐다"
foreach ($x in 0..7) { Paint @(, @($x, 0)) "풀땅"; Shot $c2 0.5 }
$c3 = "위로 쌓으면 아래 칸의 풀이 사라지고 흙으로 이어진다"
foreach ($y in 1..3) { foreach ($x in 1..6) { Paint @(, @($x, $y)) "풀땅" }; Shot $c3 0.7 }
$c4 = "사각형 채우기도 둘레 한 칸까지 다시 맞춘다"
Call tilemap_set_tiles @{ id = "Level"; terrain = "풀땅"; rect = @{ x0 = 9; y0 = 0; x1 = 12; y1 = 2 } } | Out-Null
Shot $c4 1.6
$c5 = "지우면 주변 칸이 다시 맞춰진다 (구멍·홈)"
foreach ($p in @(@(3, 3), @(4, 3), @(3, 2), @(10, 1))) { Paint @(, @($p[0], $p[1], -1)) "풀땅"; Shot $c5 0.7 }
$c6 = "가로 4칸 지형 '돌선반': 홀로 · 왼끝 · 가운데 · 오른끝"
foreach ($x in 1..5) { Paint @(, @($x, 6)) "돌선반"; Shot $c6 0.55 }
Paint @(, @(9, 5)) "돌선반"; Shot $c6 0.9
$c7 = "다른 지형끼리는 '같은 지형 아님' — 서로 끝 모양을 지킨다"
foreach ($x in 6..8) { Paint @(, @($x, 6)) "돌선반" }
Paint @(, @(7, 4)) "풀땅"; Paint @(, @(7, 5)) "풀땅"
Shot $c7 1.6
$c8 = "규칙을 바꾸면 칠해 둔 칸이 바로 다시 맞춰진다 (돌선반 양끝 규칙을 서로 바꿈)"
$rules = (Call tilemap_autotile @{ id = "Level"; action = "get" } | ConvertFrom-Json).rules
Call tilemap_autotile @{ id = "Level"; action = "set"; rules = (($rules -split "`n")[0] + "`n돌선반|18|...00...>16 ...01...>19 ...11...>18 ...10...>17") } | Out-Null
Shot $c8 1.4
Call undo @{} | Out-Null
Shot "실행 취소 (Ctrl+Z) 로 규칙과 칸이 함께 돌아온다" 1.6
$c9 = "실행 취소를 거듭하면 칠한 순서대로 되돌아간다"
foreach ($i in 1..10) { Call undo @{} | Out-Null; Shot $c9 0.3 }
foreach ($i in 1..10) { Call redo @{} | Out-Null }
Shot "다시 실행으로 마지막 상태 — 에디터 Tile Palette · MCP(tilemap_autotile) · 코드(PaintTerrain) 모두 같은 규칙" 2.5

# ── 자막 프레임 → 영상 ──
$capDir = Join-Path $Out "cap"
Remove-Item -Recurse -Force $capDir -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $capDir | Out-Null
$concat = @()
$i = 0
foreach ($e in $script:list) {
    $txt = Join-Path $capDir ("c{0:D4}.txt" -f $i)
    [IO.File]::WriteAllText($txt, $e.caption, [Text.UTF8Encoding]::new($false))
    $png = Join-Path $capDir ("c{0:D4}.png" -f $i)
    $tf = ($txt -replace '\\', '/') -replace ':', '\:'
    $vf = "scale=1600:-2:flags=neighbor,drawbox=x=0:y=ih-90:w=iw:h=90:color=black@0.6:t=fill,drawtext=textfile='$tf':fontfile='C\:/Windows/Fonts/malgunbd.ttf':expansion=none:fontsize=34:fontcolor=white:x=(w-tw)/2:y=h-64"
    & $ffmpeg -y -loglevel error -i $e.file -vf $vf $png
    $concat += "file '$($png -replace '\\', '/')'"
    $concat += "duration $($e.sec)"
    $i++
}
$concat += "file '$((Join-Path $capDir ("c{0:D4}.png" -f ($i - 1))) -replace '\\', '/')'"
$listFile = Join-Path $capDir "list.txt"
[IO.File]::WriteAllLines($listFile, $concat, [Text.UTF8Encoding]::new($false))
$mp4 = Join-Path $Out "autotile_demo.mp4"
& $ffmpeg -y -loglevel error -f concat -safe 0 -i $listFile -vf "fps=30,format=yuv420p" -c:v libx264 -crf 20 $mp4
"영상: $mp4 (프레임 $($script:list.Count)장)"
