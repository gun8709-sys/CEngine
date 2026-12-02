param([int]$Port = 8765, [string]$Out = "C:/CustomEngine/build/videos/fpc_jump/fpc_jump_raw.mp4")
# 1인칭 점프 시연 녹화 (에디터가 켜져 있어야 한다, 데모 새 씬 — 저장하지 않는다):
#   고프레임(수백 FPS)에서 Space·패드 A 점프가 매번 되는지, 착지 직전 누른 점프(버퍼)가 받아지는지.
#   구간 시각을 $Out 옆 .txt 로 남겨 자막에 쓴다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $o = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 8) -Port $Port | Out-String
    if ($o.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $o" }
    return $o | ConvertFrom-Json
}
function Y { [double](M object_get @{ id = "Player" }).position[1] }
$marks = New-Object System.Collections.Generic.List[string]
$sw = $null
function Mark([string]$text) { $marks.Add(("{0:N2}|{1}" -f $sw.Elapsed.TotalSeconds, $text)) }

M scene_new @{ demo = $true; force = $true } | Out-Null
M play_start | Out-Null
Start-Sleep -Milliseconds 1000
M record_start @{ target = "viewport" } | Out-Null
$sw = [Diagnostics.Stopwatch]::StartNew()
try {
    $fps = [Math]::Round((M profiler_stats).fps)
    Mark "PIE $fps FPS: 예전에는 착지 뒤 1mm 떠 있는 동안 점프 입력이 버려졌다"
    Start-Sleep -Milliseconds 1500
    for ($i = 1; $i -le 3; $i++) {
        $y0 = Y
        M input_key @{ key = "Space" } | Out-Null
        Start-Sleep -Milliseconds 250
        Mark ("Space 점프 {0}번째: 높이 +{1:N2}m" -f $i, ((Y) - $y0))
        Start-Sleep -Milliseconds 900
    }
    $y0 = Y
    M input_pad @{ action = "button"; button = "south" } | Out-Null
    Start-Sleep -Milliseconds 250
    Mark ("패드 A 점프: 높이 +{0:N2}m" -f ((Y) - $y0))
    Start-Sleep -Milliseconds 900
    # 점프 버퍼: 떨어지는 중 착지 약 50ms 전에 누름 → 착지하자마자 다시 뛴다
    M input_key @{ key = "Space" } | Out-Null
    Start-Sleep -Milliseconds 640 # 체공 약 0.72초 — 착지 직전
    $yPress = Y
    M input_key @{ key = "Space" } | Out-Null
    Start-Sleep -Milliseconds 350
    Mark ("착지 직전(공중 {0:N2}m)에 Space → 착지와 함께 다시 점프 (점프 버퍼 0.1초, 지금 {1:N2}m)" -f $yPress, (Y))
    Start-Sleep -Milliseconds 1500
    Mark "끝"
} finally {
    $rec = M record_stop
    M play_stop | Out-Null
}
Copy-Item -Force $rec.path $Out
[IO.File]::WriteAllLines([IO.Path]::ChangeExtension($Out, ".txt"), $marks, [Text.UTF8Encoding]::new($false))
"녹화: $Out"
$marks
