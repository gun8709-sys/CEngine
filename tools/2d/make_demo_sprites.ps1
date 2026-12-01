param([string]$OutDir = "$PSScriptRoot/../../content/source/2d")
# 2D 데모용 픽셀 아트를 코드로 그려 PNG 로 저장한다 (외부 그림 없이 라이선스 문제 없는 오리지널 그림).
#   Hero.png   : 16x16 칸 8개 (0-1 대기, 2-5 달리기, 6 점프, 7 = 0 과 같음) — 안테나 달린 작은 로봇
#   Ground.png : 16x16 풀·흙 타일 (타일 반복용)
#   Coin.png   : 16x16 칸 4개 회전 동전
#   Cloud.png  : 32x16 구름
#   Crate.png  : 16x16 나무 상자 (물리 상자)
#   Ball.png   : 16x16 공 (원 충돌체)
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

"완료: $OutDir (Hero.png, Ground.png, Coin.png, Cloud.png, Crate.png, Ball.png)"
