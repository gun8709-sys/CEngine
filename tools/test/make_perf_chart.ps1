param([string]$Out = "C:\CustomEngine\docs\images\optimization_result.png")
# 최적화 측정 결과 차트 (한글 라벨, 맑은 고딕). 값은 tools/test/perf_bench.ps1 측정치 (Release, RTX 환경, VSync 끔)
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$W = 1200; $H = 720
$bmp = New-Object Drawing.Bitmap $W, $H
$g = [Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = "AntiAlias"; $g.TextRenderingHint = "AntiAliasGridFit"
$g.Clear([Drawing.Color]::FromArgb(255, 30, 32, 36))
$fontPath = "C:\Windows\Fonts\malgun.ttf"
$pfc = New-Object Drawing.Text.PrivateFontCollection; $pfc.AddFontFile($fontPath)
$fam = $pfc.Families[0]
$title = New-Object Drawing.Font($fam, 22, [Drawing.FontStyle]::Bold)
$font = New-Object Drawing.Font($fam, 13)
$small = New-Object Drawing.Font($fam, 11)
$white = [Drawing.Brushes]::White
$gray = New-Object Drawing.SolidBrush([Drawing.Color]::FromArgb(255, 170, 170, 170))
$g.DrawString("CustomEngine 최적화 결과 — 프레임 시간 (ms, 낮을수록 좋음)", $title, $white, 30, 20)

function Draw-BarGroup($x, $y, $w, $h, $caption, $labels, $values, $maxV) {
    $g.DrawString($caption, $font, $white, $x, $y)
    $colors = @([Drawing.Color]::FromArgb(255, 200, 90, 80), [Drawing.Color]::FromArgb(255, 220, 160, 60), [Drawing.Color]::FromArgb(255, 110, 170, 220), [Drawing.Color]::FromArgb(255, 90, 190, 120))
    $barH = 34; $gap = 14; $top = $y + 34; $left = $x + 210
    for ($i = 0; $i -lt $values.Count; $i++) {
        $by = $top + $i * ($barH + $gap)
        $bw = [Math]::Max(4, ($w - 290) * $values[$i] / $maxV)
        $brush = New-Object Drawing.SolidBrush($colors[[Math]::Min($i, $colors.Count - 1)])
        $g.FillRectangle($brush, $left, $by, $bw, $barH)
        $g.DrawString($labels[$i], $small, $gray, $x, $by + 8)
        $g.DrawString(("{0:N2} ms" -f $values[$i]), $small, $white, $left + $bw + 8, $by + 8)
    }
}
$steps = @("최적화 전", "+ 절두체 컬링", "+ GPU 인스턴싱", "+ 목록 클리핑·행렬 캐시")
Draw-BarGroup 30 80 1140 230 "정육면체 20,000개 — 전체 보기 (드로콜 20,027 → 22)" $steps @(7.77, 6.93, 6.15, 2.65) 8.0
Draw-BarGroup 30 320 1140 230 "정육면체 20,000개 — 일부 보기 (컬링 15,838개, 그림자 캐스터 20,011 → 800)" $steps @(7.86, 5.65, 5.30, 2.05) 8.0
Draw-BarGroup 30 560 1140 140 "고폴리 바위 400개 (31.5M 삼각형) — 자동 LOD (meshoptimizer)" @("LOD 끔", "LOD 켬 (3.4M 삼각형)") @(3.58, 0.83) 8.0
$g.Dispose(); $bmp.Save($Out); $bmp.Dispose()
"저장: $Out"
