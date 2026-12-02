param([string]$OutDir = "$PSScriptRoot/../../Samples/BotShowcase/Content/source/2d")
# 2D 데모용 픽셀 아트를 코드로 그려 PNG 로 저장한다 (외부 그림 없이 라이선스 문제 없는 오리지널 그림).
#   Hero.png   : 16x16 칸 8개 (0-1 대기, 2-5 달리기, 6 점프, 7 = 0 과 같음) — 안테나 달린 작은 로봇
#   Ground.png : 16x16 풀·흙 타일 (타일 반복용)
#   Coin.png   : 16x16 칸 4개 회전 동전
#   Cloud.png  : 32x16 구름
#   Crate.png  : 16x16 나무 상자 (물리 상자)
#   Ball.png   : 16x16 공 (원 충돌체)
#   Tiles.png  : 타일셋 16x16 칸 8x2 (땅·돌·벽돌·발판·얼음·장식)
#   Items.png  : 아이템 아틀라스 64x32 (크기 제각각 8개 — 자동 자르기)
#   Panel.png  : 9-슬라이스 패널 24x24 (테두리 6px)
#   Terrain.png: 자동 타일 지형 16x16 칸 4x5 (4방향 16칸 풀땅 + 가로 돌 선반 4칸)
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force $OutDir | Out-Null

function New-Sheet([int]$w, [int]$h) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    for ($y = 0; $y -lt $h; $y++) { for ($x = 0; $x -lt $w; $x++) { $bmp.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(0, 0, 0, 0)) } }
    return $bmp
}
function C([string]$hex) { return [System.Drawing.ColorTranslator]::FromHtml($hex) }
function Rect($bmp, [int]$x0, [int]$y0, [int]$w, [int]$h, $col) {
    for ($y = $y0; $y -lt $y0 + $h; $y++) { for ($x = $x0; $x -lt $x0 + $w; $x++) {
        if ($x -ge 0 -and $y -ge 0 -and $x -lt $bmp.Width -and $y -lt $bmp.Height) { $bmp.SetPixel($x, $y, $col) } } }
}
# 투명이 아닌 픽셀 둘레에 외곽선
function Outline($bmp, [int]$ox, [int]$w, [int]$h, $col) {
    $solid = @{}
    for ($y = 0; $y -lt $h; $y++) { for ($x = 0; $x -lt $w; $x++) { if ($bmp.GetPixel($ox + $x, $y).A -gt 0) { $solid["$x,$y"] = 1 } } }
    for ($y = 0; $y -lt $h; $y++) { for ($x = 0; $x -lt $w; $x++) {
        if ($solid.ContainsKey("$x,$y")) { continue }
        foreach ($d in @(@(1,0),@(-1,0),@(0,1),@(0,-1))) {
            if ($solid.ContainsKey("$($x+$d[0]),$($y+$d[1])")) { $bmp.SetPixel($ox + $x, $y, $col); break }
        } } }
}

# ── 주인공 로봇 ──
$hero = New-Sheet 128 16
$body = C "#3FA7F5"; $bodyDark = C "#2A78C2"; $light = C "#9AD8FF"; $eye = C "#FFFFFF"; $pupil = C "#1B1F2A"
$leg = C "#5C6475"; $ant = C "#FFCF40"; $line = C "#141821"
# 프레임별 (몸 y 오프셋, 왼발 x, 왼발 y, 오른발 x, 오른발 y, 팔 위로?)
$frames = @(
    @(0, 5, 13, 9, 13, $false),   # 0 대기
    @(1, 5, 13, 9, 13, $false),   # 1 대기 (숨쉬기)
    @(0, 4, 13, 10, 12, $false),  # 2 달리기
    @(1, 6, 13, 8, 13, $false),   # 3
    @(0, 10, 13, 4, 12, $false),  # 4
    @(1, 8, 13, 6, 13, $false),   # 5
    @(-1, 4, 11, 10, 12, $true),  # 6 점프
    @(0, 5, 13, 9, 13, $false)    # 7
)
for ($i = 0; $i -lt 8; $i++) {
    $f = $frames[$i]; $ox = $i * 16; $by = 4 + $f[0]
    # 다리 (2x2)
    Rect $hero ($ox + $f[1]) $f[2] 2 2 $leg
    Rect $hero ($ox + $f[3]) $f[4] 2 2 $leg
    # 몸 (둥근 사각형 8x8)
    Rect $hero ($ox + 4) ($by + 1) 8 7 $body
    Rect $hero ($ox + 5) $by 6 1 $body
    Rect $hero ($ox + 5) ($by + 8) 6 1 $bodyDark
    Rect $hero ($ox + 4) ($by + 6) 8 2 $bodyDark
    Rect $hero ($ox + 5) ($by + 1) 2 1 $light
    # 눈 (오른쪽을 본다)
    Rect $hero ($ox + 8) ($by + 2) 3 3 $eye
    Rect $hero ($ox + 10) ($by + 3) 1 2 $pupil
    # 안테나
    Rect $hero ($ox + 7) ($by - 2) 1 2 $leg
    Rect $hero ($ox + 7) ($by - 3) 1 1 $ant
    # 팔
    if ($f[5]) { Rect $hero ($ox + 3) ($by + 0) 1 3 $leg; Rect $hero ($ox + 12) ($by + 0) 1 3 $leg }
    else { Rect $hero ($ox + 3) ($by + 4) 1 2 $leg; Rect $hero ($ox + 12) ($by + 4) 1 2 $leg }
    Outline $hero $ox 16 16 $line
}
$hero.Save("$OutDir/Hero.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 땅 타일 ──
$g = New-Sheet 16 16
Rect $g 0 0 16 16 (C "#8A5A3B")
$rnd = New-Object System.Random 7
for ($k = 0; $k -lt 14; $k++) { Rect $g $rnd.Next(0, 15) $rnd.Next(5, 15) 2 1 (C "#6E4530") }
for ($k = 0; $k -lt 6; $k++) { Rect $g $rnd.Next(0, 15) $rnd.Next(6, 15) 1 1 (C "#A8754F") }
Rect $g 0 0 16 4 (C "#58B947")
Rect $g 0 0 16 1 (C "#8BE070")
foreach ($x in @(1, 4, 6, 9, 12, 14)) { Rect $g $x 4 1 1 (C "#58B947") }
foreach ($x in @(2, 7, 11)) { Rect $g $x 5 1 1 (C "#3F8E33") }
$g.Save("$OutDir/Ground.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 동전 (4칸 회전) ──
$coin = New-Sheet 64 16
$gold = C "#FFC83D"; $goldDark = C "#D9921A"; $shine = C "#FFF3B0"
$widths = @(10, 6, 2, 6)
for ($i = 0; $i -lt 4; $i++) {
    $ox = $i * 16; $w = $widths[$i]; $x0 = $ox + 8 - [int]($w / 2)
    Rect $coin $x0 3 $w 10 $gold
    Rect $coin ($x0 + 1) 2 ([Math]::Max($w - 2, 1)) 1 $gold
    Rect $coin ($x0 + 1) 13 ([Math]::Max($w - 2, 1)) 1 $goldDark
    if ($w -ge 6) { Rect $coin ($x0 + [int]($w / 2) - 1) 5 2 6 $goldDark; Rect $coin ($x0 + 1) 4 1 3 $shine }
    Outline $coin $ox 16 16 (C "#7A4A10")
}
$coin.Save("$OutDir/Coin.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 구름 ──
$cl = New-Sheet 32 16
$white = C "#FFFFFF"; $shade = C "#DDE8F5"
Rect $cl 4 8 24 5 $white
Rect $cl 8 5 9 4 $white
Rect $cl 16 3 8 6 $white
Rect $cl 2 10 2 3 $white
Rect $cl 28 9 2 4 $white
Rect $cl 4 12 26 1 $shade
$cl.Save("$OutDir/Cloud.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 나무 상자 (물리 상자) ──
$cr = New-Sheet 16 16
$wood = C "#B9793F"; $woodDark = C "#8A5428"; $woodLight = C "#D99A5B"; $edge = C "#4A2A12"
Rect $cr 0 0 16 16 $edge
Rect $cr 1 1 14 14 $wood
Rect $cr 1 1 14 2 $woodDark; Rect $cr 1 13 14 2 $woodDark; Rect $cr 1 1 2 14 $woodDark; Rect $cr 13 1 2 14 $woodDark
for ($k = 0; $k -lt 10; $k++) { Rect $cr (3 + $k) (3 + $k) 1 1 $woodDark; Rect $cr (4 + $k) (3 + $k) 1 1 $woodDark }
Rect $cr 3 4 4 1 $woodLight; Rect $cr 9 10 3 1 $woodLight
$cr.Save("$OutDir/Crate.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 공 (원 충돌체) ──
$ball = New-Sheet 16 16
$red = C "#F05A4F"; $redDark = C "#B83A33"; $white = C "#FFFFFF"
for ($y = 0; $y -lt 16; $y++) { for ($x = 0; $x -lt 16; $x++) {
    $dx = $x - 7.5; $dy = $y - 7.5; $d = [Math]::Sqrt($dx * $dx + $dy * $dy)
    if ($d -le 7.6) { $ball.SetPixel($x, $y, $(if ($d -gt 6.6) { $edge } elseif ($dy -gt 2) { $redDark } else { $red })) } } }
Rect $ball 4 4 2 2 $white
Rect $ball 2 7 12 2 $white
$ball.Save("$OutDir/Ball.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 타일셋 (16x16 칸 8x2, 왼쪽 위 0번) ──
#  0 풀 윗면  1 흙  2 돌 블록  3 벽돌  4 나무 발판  5 얼음  6 풀 왼끝  7 풀 오른끝
#  8 자갈 흙  9 금 간 돌  10 철판  11 금 블록  12 덤불(장식)  13 꽃(장식)  14 사다리(장식)  15 표지판(장식)
$ts = New-Sheet 128 32
function T([int]$i) { return @((($i % 8) * 16), ([math]::Floor($i / 8) * 16)) }
function TR([int]$i, [int]$x, [int]$y, [int]$w, [int]$h, $col) { $o = T $i; Rect $ts ($o[0] + $x) ($o[1] + $y) $w $h $col }
$dirt = C "#8A5A3B"; $dirtD = C "#6E4530"; $dirtL = C "#A8754F"; $grass = C "#58B947"; $grassL = C "#8BE070"; $grassD = C "#3F8E33"
$stone = C "#8E96A3"; $stoneD = C "#646B78"; $stoneL = C "#B7BEC9"; $brick = C "#B5523B"; $brickD = C "#7E3526"; $mortar = C "#D9C3A5"
$plank = C "#C48A4A"; $plankD = C "#8A5A2B"; $ice = C "#A8E4F5"; $iceL = C "#E6FAFF"; $iceD = C "#6FC0DD"
$metal = C "#9BA7B4"; $metalD = C "#5F6B78"; $gold = C "#FFC83D"; $goldD = C "#D9921A"; $goldL = C "#FFF3B0"
$rnd = New-Object System.Random 11
foreach ($i in @(0, 1, 6, 7, 8)) { TR $i 0 0 16 16 $dirt; for ($k = 0; $k -lt 10; $k++) { TR $i $rnd.Next(0, 15) $rnd.Next(2, 15) 2 1 $dirtD } }
foreach ($i in @(0, 6, 7)) { TR $i 0 0 16 4 $grass; TR $i 0 0 16 1 $grassL; foreach ($x in @(1, 5, 9, 13)) { TR $i $x 4 1 1 $grass }; foreach ($x in @(3, 11)) { TR $i $x 5 1 1 $grassD } }
TR 6 0 0 2 16 $grassD; TR 6 0 0 1 16 $grass
TR 7 14 0 2 16 $grassD; TR 7 15 0 1 16 $grass
for ($k = 0; $k -lt 7; $k++) { TR 8 $rnd.Next(1, 13) $rnd.Next(1, 13) 3 2 $stoneD; }
# 돌 블록 · 금 간 돌
foreach ($i in @(2, 9)) { TR $i 0 0 16 16 $stone; TR $i 0 0 16 1 $stoneL; TR $i 0 0 1 16 $stoneL; TR $i 0 15 16 1 $stoneD; TR $i 15 0 1 16 $stoneD }
TR 2 4 5 3 2 $stoneD; TR 2 10 10 2 2 $stoneD
foreach ($pt in @(@(8, 2), @(7, 3), @(7, 4), @(8, 5), @(9, 6), @(9, 7), @(8, 8), @(10, 8), @(11, 9), @(7, 9), @(6, 10))) { TR 9 $pt[0] $pt[1] 1 1 $stoneD }
# 벽돌
TR 3 0 0 16 16 $mortar
foreach ($row in 0..3) { $y = $row * 4; $off = if ($row % 2) { 4 } else { 0 }
    for ($x = -8 + $off; $x -lt 16; $x += 8) { $x0 = [Math]::Max($x, 0); $w = [Math]::Min($x + 7, 16) - $x0; if ($w -gt 0) { TR 3 $x0 $y $w 3 $brick; TR 3 $x0 ($y + 2) $w 1 $brickD } } }
# 나무 발판 (위쪽 절반만 — 얇은 발판 느낌)
TR 4 0 0 16 6 $plank; TR 4 0 5 16 1 $plankD; TR 4 0 0 16 1 (C "#E0A868"); TR 4 3 1 1 1 $plankD; TR 4 12 1 1 1 $plankD; TR 4 7 2 2 1 $plankD
# 얼음
TR 5 0 0 16 16 $ice; TR 5 0 0 16 2 $iceL; TR 5 0 14 16 2 $iceD; TR 5 3 4 1 5 $iceL; TR 5 4 4 1 2 $iceL; TR 5 11 8 3 1 $iceL
# 철판
TR 10 0 0 16 16 $metal; TR 10 0 0 16 1 $stoneL; TR 10 0 15 16 1 $metalD; TR 10 15 0 1 16 $metalD
foreach ($pt in @(@(2, 2), @(13, 2), @(2, 13), @(13, 13))) { TR 10 $pt[0] $pt[1] 1 1 $metalD }
# 금 블록
TR 11 0 0 16 16 $gold; TR 11 0 0 16 2 $goldL; TR 11 0 14 16 2 $goldD; TR 11 0 0 2 16 $goldL; TR 11 14 0 2 16 $goldD; TR 11 5 5 6 6 $goldD; TR 11 6 6 4 4 $gold
# 덤불 · 꽃 · 사다리 · 표지판 (장식, 투명 배경)
$bush = C "#3F9E3A"; $bushL = C "#6BCB52"
TR 12 2 8 12 8 $bush; TR 12 4 5 8 4 $bush; TR 12 5 6 3 2 $bushL; TR 12 9 9 3 2 $bushL
TR 13 7 8 1 8 $grassD; TR 13 5 4 5 4 (C "#FF6F91"); TR 13 7 5 1 2 (C "#FFE14D"); TR 13 5 10 2 1 $grass; TR 13 8 12 2 1 $grass
TR 14 2 0 2 16 $plankD; TR 14 12 0 2 16 $plankD; foreach ($y in @(2, 7, 12)) { TR 14 4 $y 8 2 $plank }
TR 15 7 8 2 8 $plankD; TR 15 1 2 14 7 $plank; TR 15 1 8 14 1 $plankD; TR 15 3 4 10 1 $plankD; TR 15 3 6 7 1 $plankD
foreach ($i in @(12, 13, 14, 15)) { $o = T $i; Outline $ts $o[0] 16 16 (C "#1D2A1A") }
$ts.Save("$OutDir/Tiles.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 아이템 아틀라스 (64x32, 크기가 제각각인 그림을 빽빽하게 — 자동 자르기 시연) ──
#  보석 · 열쇠 · 하트 · 별 · 물약 · 방패 (위 줄 3개, 아래 줄 3개)
$it = New-Sheet 64 32
$ln = C "#1B1F2A"
function IR([int]$x, [int]$y, [int]$w, [int]$h, $col) { Rect $it $x $y $w $h $col }
# 보석 (1,1) 12x13
$g1 = C "#38D6C4"; $g2 = C "#1E9C9A"; $g3 = C "#B8FFF6"
IR 3 1 8 2 $g1; IR 2 3 10 3 $g1; IR 3 6 8 3 $g2; IR 4 9 6 2 $g2; IR 5 11 4 2 $g2; IR 6 13 2 1 $g2; IR 4 3 3 2 $g3
# 열쇠 (16,4) 15x7
$k1 = C "#FFC83D"; $k2 = C "#C98A14"
IR 16 4 6 6 $k1; IR 18 6 2 2 (C "#00000000"); IR 22 6 8 2 $k1; IR 27 8 2 2 $k2; IR 24 8 2 2 $k2; IR 16 9 6 1 $k2
# 하트 (35,2) 12x11
$h1 = C "#F0475A"; $h2 = C "#B5283C"
IR 36 2 4 2 $h1; IR 42 2 4 2 $h1; IR 35 4 12 3 $h1; IR 36 7 10 2 $h1; IR 37 9 8 1 $h2; IR 38 10 6 1 $h2; IR 39 11 4 1 $h2; IR 40 12 2 1 $h2; IR 37 4 2 2 (C "#FFB3BD")
# 별 (50,1) 13x13
$s1 = C "#FFE14D"; $s2 = C "#E0A81E"
IR 55 1 3 3 $s1; IR 50 4 13 3 $s1; IR 52 7 9 2 $s1; IR 52 9 3 3 $s2; IR 58 9 3 3 $s2; IR 51 12 3 2 $s2; IR 59 12 3 2 $s2; IR 55 7 3 3 $s1
# 물약 (3,17) 10x14
$p1 = C "#9B5CF0"; $p2 = C "#6A31B8"; $gl = C "#DCE6F2"
IR 6 17 4 2 (C "#8A5A2B"); IR 7 19 2 3 $gl; IR 4 22 8 2 $gl; IR 3 24 10 6 $p1; IR 4 30 8 1 $p2; IR 3 27 10 3 $p2; IR 5 25 2 2 (C "#E2C8FF")
# 방패 (20,17) 12x14
$sh1 = C "#4F7FD9"; $sh2 = C "#2F4F96"; $shg = C "#FFC83D"
IR 20 17 12 8 $sh1; IR 21 25 10 3 $sh1; IR 23 28 6 2 $sh2; IR 25 30 2 1 $sh2; IR 25 18 2 11 $shg; IR 21 21 10 2 $shg
# 작은 검 (38,16) 6x16 · 반지 (50,22) 9x8
IR 40 16 2 10 (C "#C9D3DE"); IR 41 16 1 10 (C "#FFFFFF"); IR 38 26 6 2 (C "#8A5A2B"); IR 40 28 2 3 (C "#5C3A1E"); IR 40 31 2 1 $k1
IR 51 22 7 2 $k1; IR 50 24 2 4 $k1; IR 57 24 2 4 $k1; IR 51 28 7 2 $k2; IR 53 20 3 2 (C "#38D6C4")
foreach ($ox in @(0)) { Outline $it 0 64 32 $ln }
$it.Save("$OutDir/Items.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 9-슬라이스 패널 (24x24, 테두리 6px: 나무 틀 + 모서리 못, 가운데 양피지) ──
$pn = New-Sheet 24 24
$wd = C "#8A5428"; $wdL = C "#C48A4A"; $wdD = C "#5A3418"; $par = C "#F3E3B8"; $parD = C "#E2CC95"; $nail = C "#D9DEE6"
Rect $pn 0 0 24 24 $wd
Rect $pn 1 1 22 1 $wdL; Rect $pn 1 1 1 22 $wdL; Rect $pn 1 22 22 1 $wdD; Rect $pn 22 1 1 22 $wdD
Rect $pn 0 0 24 1 $wdD; Rect $pn 0 23 24 1 $wdD; Rect $pn 0 0 1 24 $wdD; Rect $pn 23 0 1 24 $wdD
Rect $pn 6 6 12 12 $par; Rect $pn 6 6 12 1 $parD; Rect $pn 6 6 1 12 $parD
Rect $pn 5 5 14 1 $wdD; Rect $pn 5 18 14 1 $wdD; Rect $pn 5 5 1 14 $wdD; Rect $pn 18 5 1 14 $wdD
foreach ($pt in @(@(2, 2), @(20, 2), @(2, 20), @(20, 20))) { Rect $pn $pt[0] $pt[1] 2 2 $nail; Rect $pn ($pt[0] + 1) ($pt[1] + 1) 1 1 (C "#8E96A3") }
$pn.Save("$OutDir/Panel.png", [System.Drawing.Imaging.ImageFormat]::Png)

# ── 자동 타일 지형 (64x80, 16x16 칸 4x5) ──
#  0~15  : 4방향 16칸 풀땅 — 번호 = 이웃 마스크 (위 1 · 오른 2 · 아래 4 · 왼 8, 비트가 있으면 그쪽에 같은 땅)
#  16~19 : 가로 돌 선반 — 홀로 · 왼끝 · 가운데 · 오른끝
$tr = New-Sheet 64 80
function TT([int]$i, [int]$x, [int]$y, [int]$w, [int]$h, $col) { Rect $tr ((($i % 4) * 16) + $x) (([math]::Floor($i / 4) * 16) + $y) $w $h $col }
function TP([int]$i, [int]$x, [int]$y, $col) { $tr.SetPixel((($i % 4) * 16) + $x, ([math]::Floor($i / 4) * 16) + $y, $col) }
$edge = C "#4A2E1E"; $clear = [System.Drawing.Color]::FromArgb(0, 0, 0, 0)
$rnd2 = New-Object System.Random 7
for ($m = 0; $m -lt 16; $m++) {
    $n = ($m -band 1) -ne 0; $e = ($m -band 2) -ne 0; $s = ($m -band 4) -ne 0; $w = ($m -band 8) -ne 0
    TT $m 0 0 16 16 $dirt
    for ($k = 0; $k -lt 9; $k++) { TT $m $rnd2.Next(2, 13) $rnd2.Next(5, 13) 2 1 $dirtD }
    if (-not $n) { TT $m 0 0 16 4 $grass; TT $m 0 0 16 1 $grassL; foreach ($x in @(1, 5, 9, 13)) { TT $m $x 4 1 1 $grass }; foreach ($x in @(3, 11)) { TT $m $x 5 1 1 $grassD } }
    if (-not $w) { TT $m 0 0 1 16 $edge; if (-not $n) { TT $m 0 0 1 5 $grassD } }
    if (-not $e) { TT $m 15 0 1 16 $edge; if (-not $n) { TT $m 15 0 1 5 $grassD } }
    if (-not $s) { TT $m 0 14 16 2 $dirtD; TT $m 0 15 16 1 $edge }
    # 바깥 모서리는 둥글게
    if (-not $n -and -not $w) { TP $m 0 0 $clear }
    if (-not $n -and -not $e) { TP $m 15 0 $clear }
    if (-not $s -and -not $w) { TP $m 0 15 $clear }
    if (-not $s -and -not $e) { TP $m 15 15 $clear }
}
# 돌 선반 (위 7px)
foreach ($i in 16..19) { TT $i 0 0 16 7 $stone; TT $i 0 0 16 1 $stoneL; TT $i 0 6 16 1 $stoneD; TT $i 4 3 2 1 $stoneD; TT $i 11 2 2 1 $stoneD }
foreach ($i in @(16, 17)) { TT $i 0 0 1 7 $stoneD; TP $i 0 0 $clear; TP $i 0 6 $clear; TT $i 1 1 1 5 $stoneL }
foreach ($i in @(16, 19)) { TT $i 15 0 1 7 $stoneD; TP $i 15 0 $clear; TP $i 15 6 $clear }
$tr.Save("$OutDir/Terrain.png", [System.Drawing.Imaging.ImageFormat]::Png)


"완료: $OutDir (Hero.png, Ground.png, Coin.png, Cloud.png, Crate.png, Ball.png, Tiles.png, Items.png, Panel.png, Terrain.png)"
