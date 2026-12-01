param([Parameter(Mandatory)][string]$Raw, [Parameter(Mandatory)][string]$Out, [string]$Title = "")
# 녹화 원본(.mp4)과 같은 이름의 구간 기록(.txt, "초|자막" 줄)으로 한국어 자막을 입힌다 (맑은 고딕 굵게).
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$marksPath = [IO.Path]::ChangeExtension($Raw, ".txt")
$marks = Get-Content $marksPath -Encoding utf8 | Where-Object { $_ -match '\|' } | ForEach-Object { $p = $_.Split('|', 2); [pscustomobject]@{ t = [double]$p[0]; s = $p[1] } }
$dir = Join-Path ([IO.Path]::GetTempPath()) ("ce_caption_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force $dir | Out-Null
$font = "C\:/Windows/Fonts/malgunbd.ttf"
$parts = @()
for ($i = 0; $i -lt $marks.Count - 1; $i++) {
    $tf = Join-Path $dir "c$i.txt"
    [IO.File]::WriteAllText($tf, $marks[$i].s, [Text.UTF8Encoding]::new($false))
    $tfe = ($tf -replace '\\', '/') -replace ':', '\:'
    $parts += "drawtext=fontfile='$font':textfile='$tfe':expansion=none:fontsize=30:fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=14:x=(w-text_w)/2:y=h-text_h-40:enable='between(t,$($marks[$i].t),$($marks[$i + 1].t))'"
}
if ($Title) {
    $tt = Join-Path $dir "title.txt"
    [IO.File]::WriteAllText($tt, $Title, [Text.UTF8Encoding]::new($false))
    $tte = ($tt -replace '\\', '/') -replace ':', '\:'
    $parts += "drawtext=fontfile='$font':textfile='$tte':expansion=none:fontsize=24:fontcolor=white:box=1:boxcolor=0x2060c0@0.8:boxborderw=10:x=w-text_w-24:y=24"
}
$vf = Join-Path $dir "vf.txt"
[IO.File]::WriteAllText($vf, ($parts -join ","), [Text.UTF8Encoding]::new($false))
ffmpeg -v error -y -i $Raw -/vf $vf -c:v libx264 -crf 20 -pix_fmt yuv420p -movflags +faststart $Out
$code = $LASTEXITCODE
Remove-Item -Recurse -Force $dir
if ($code -ne 0) { throw "ffmpeg 실패 ($code)" }
"자막 영상: $Out"
