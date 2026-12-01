param([string]$Out = "C:\CustomEngine\Samples\BotShowcase\Content\source\Chime.wav")
# 테스트용 효과음 합성 (저작권 없음): 0.7초 두 음 차임 + 감쇠, 44.1kHz 16비트 모노
$rate = 44100; $len = [int]($rate * 0.7)
$ms = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter($ms)
$w.Write([Text.Encoding]::ASCII.GetBytes("RIFF")); $w.Write([int](36 + $len * 2)); $w.Write([Text.Encoding]::ASCII.GetBytes("WAVEfmt "))
$w.Write([int]16); $w.Write([int16]1); $w.Write([int16]1); $w.Write([int]$rate); $w.Write([int]($rate * 2)); $w.Write([int16]2); $w.Write([int16]16)
$w.Write([Text.Encoding]::ASCII.GetBytes("data")); $w.Write([int]($len * 2))
for ($i = 0; $i -lt $len; $i++) {
    $t = $i / $rate
    $f = if ($t -lt 0.18) { 880 } else { 1318.5 }
    $env = [Math]::Exp(-4.0 * $t) * [Math]::Min(1.0, $t * 200)
    $s = [Math]::Sin(2 * [Math]::PI * $f * $t) * 0.6 + [Math]::Sin(4 * [Math]::PI * $f * $t) * 0.15
    $w.Write([int16]([Math]::Max(-32767, [Math]::Min(32767, $s * $env * 32767))))
}
$w.Flush(); [IO.File]::WriteAllBytes($Out, $ms.ToArray()); "작성: $Out"
