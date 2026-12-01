param([string]$OutDir = "C:\CustomEngine\Samples\BotShowcase\Content\source\textures", [int]$Size = 256)
# 테스트용 절차 텍스처 생성 (저작권 없음): 벽돌 베이스컬러(sRGB) / 노멀맵(OpenGL, 초록 위) / ORM(R 차폐, G 거칠기, B 금속)
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force $OutDir | Out-Null
$N = $Size
$bw = 64; $bh = 32; $mortar = 3
function Height([double]$x, [double]$y) {
    $row = [Math]::Floor($y / $bh)
    $ox = if ($row % 2 -eq 1) { $bw / 2 } else { 0 }
    $lx = (($x + $ox) % $bw); $ly = $y % $bh
    $d = [Math]::Min([Math]::Min($lx, $bw - $lx), [Math]::Min($ly, $bh - $ly))
    if ($d -lt $mortar) { return 0.0 }
    $e = [Math]::Min(1.0, ($d - $mortar) / 3.0)
    $noise = [Math]::Sin($x * 0.9 + $row * 7.1) * [Math]::Cos($y * 1.3 + $row) * 0.06
    return 0.75 * $e + 0.25 + $noise
}
$h = New-Object 'double[,]' $N, $N
for ($y = 0; $y -lt $N; $y++) { for ($x = 0; $x -lt $N; $x++) { $h[$x, $y] = Height $x $y } }
$albedo = New-Object Drawing.Bitmap $N, $N; $normal = New-Object Drawing.Bitmap $N, $N; $orm = New-Object Drawing.Bitmap $N, $N
$rnd = New-Object Random 7
for ($y = 0; $y -lt $N; $y++) {
    for ($x = 0; $x -lt $N; $x++) {
        $v = $h[$x, $y]
        if ($v -le 0.0) { $c = [Drawing.Color]::FromArgb(255, 150, 145, 138); $rough = 240; $ao = 150 }
        else {
            $row = [Math]::Floor($y / $bh); $tone = (($row * 37 + [Math]::Floor(($x + ($row % 2) * 32) / $bw) * 53) % 40) - 20
            $r = [Math]::Max(0, [Math]::Min(255, 150 + $tone + $rnd.Next(-8, 8))); $g = [Math]::Max(0, [Math]::Min(255, 62 + $tone / 2 + $rnd.Next(-6, 6))); $b = [Math]::Max(0, [Math]::Min(255, 45 + $rnd.Next(-5, 5)))
            $c = [Drawing.Color]::FromArgb(255, $r, $g, $b); $rough = 200; $ao = 255
        }
        $albedo.SetPixel($x, $y, $c)
        $hl = $h[(($x - 1 + $N) % $N), $y]; $hr = $h[(($x + 1) % $N), $y]; $hu = $h[$x, (($y - 1 + $N) % $N)]; $hd = $h[$x, (($y + 1) % $N)]
        $dx = ($hr - $hl) * 3.0; $dy = ($hd - $hu) * 3.0
        $nx = -$dx; $ny = $dy; $nz = 1.0  # OpenGL 규약: +Y(초록) = 텍스처 위쪽
        $len = [Math]::Sqrt($nx * $nx + $ny * $ny + $nz * $nz)
        $normal.SetPixel($x, $y, [Drawing.Color]::FromArgb(255, [int](($nx / $len * 0.5 + 0.5) * 255), [int](($ny / $len * 0.5 + 0.5) * 255), [int](($nz / $len * 0.5 + 0.5) * 255)))
        $orm.SetPixel($x, $y, [Drawing.Color]::FromArgb(255, $ao, $rough, 0))
    }
}
$albedo.Save("$OutDir\Brick_BaseColor.png"); $normal.Save("$OutDir\Brick_Normal.png"); $orm.Save("$OutDir\Brick_ORM.png")
# 금속 바둑판 (금속 칸 / 비금속 칸)
$chk = New-Object Drawing.Bitmap $N, $N; $chkOrm = New-Object Drawing.Bitmap $N, $N
for ($y = 0; $y -lt $N; $y++) { for ($x = 0; $x -lt $N; $x++) {
    $m = (([Math]::Floor($x / 32) + [Math]::Floor($y / 32)) % 2) -eq 0
    $chk.SetPixel($x, $y, $(if ($m) { [Drawing.Color]::FromArgb(255, 230, 200, 140) } else { [Drawing.Color]::FromArgb(255, 40, 44, 52) }))
    $chkOrm.SetPixel($x, $y, $(if ($m) { [Drawing.Color]::FromArgb(255, 255, 70, 255) } else { [Drawing.Color]::FromArgb(255, 255, 180, 0) }))
} }
$chk.Save("$OutDir\Checker_BaseColor.png"); $chkOrm.Save("$OutDir\Checker_ORM.png")
"생성: $OutDir"
