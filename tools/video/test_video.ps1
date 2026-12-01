param([int]$Port = 8765, [string]$Video = "")
# 동영상 자동 시험 (에디터가 켜져 있어야 한다, docs/VIDEO.md). 열린 프로젝트의 Content 에 시험 동영상을 가져왔다가 끝에 지운다:
#   가져오기 정보 · 메시 화면 재생(프레임 갱신 속도) · UIImage 재생(패널 색 무시) · PIE 재생 · 패키징 압축 None/Balanced/Small (용량·로드 시간)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out | ConvertFrom-Json
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

$proj = M project_get
# 시험 영상: 없으면 ffmpeg 로 만든다 (8초 1080p30, 높은 비트레이트 + 스테레오 소리)
if (-not $Video) {
    $Video = Join-Path $proj.savedDir "VideoTest\HrTestClip.mp4"
    if (-not (Test-Path $Video)) {
        New-Item -ItemType Directory -Force (Split-Path $Video) | Out-Null
        ffmpeg -v error -y -f lavfi -i "mandelbrot=s=1920x1080:rate=30:end_scale=0.05" -f lavfi -i "sine=frequency=440:sample_rate=48000" `
            -t 8 -c:v libx264 -preset veryfast -crf 12 -pix_fmt yuv420p -c:a aac -b:a 256k -ac 2 $Video
    }
}
M scene_new @{ force = $true } | Out-Null
M asset_import @{ paths = @($Video -replace '\\', '/') } | Out-Null
$asset = (M asset_list @{ type = "video" }) | Where-Object { $_.name -like "HrTestClip*" } | Select-Object -Last 1
Check ($null -ne $asset) "동영상 애셋 생성"
$info = M asset_get @{ guid = $asset.guid }
Check ($info.width -eq 1920 -and $info.height -eq 1080 -and $info.hasAudio) "정보 $($info.width)x$($info.height) · $($info.duration)초 · 소리 $($info.hasAudio)"

try {
    # 메시 화면 (에디터 미리보기)
    M asset_place @{ guid = $asset.guid } | Out-Null
    Start-Sleep 1
    $a = M video_player_status @{ id = $asset.name }
    Start-Sleep 2
    $b = M video_player_status @{ id = $asset.name }
    $fps = ($b.revision - $a.revision) / [math]::Max(0.001, $b.time - $a.time)
    Check ($b.hasFrame -and $b.drawsOnMesh -and $b.width -eq 1920) "메시 화면 재생 (첫 프레임 $([math]::Round($b.firstFrameMs))ms)"
    Check ($fps -gt 20) "프레임 갱신 $([math]::Round($fps, 1)) fps (원본 30)"

    # UIImage (PIE)
    M object_create @{ kind = "ui_panel"; name = "HrVideoPanel" } | Out-Null
    M component_add @{ id = "HrVideoPanel"; type = "VideoPlayer"; properties = @{ video = $asset.guid } } | Out-Null
    M play_start @{ captureMouse = $false } | Out-Null
    Start-Sleep 2
    $u = M video_player_status @{ id = "HrVideoPanel" }
    Check ($u.playing -and $u.hasFrame -and $u.drawsOnUI) "PIE · UIImage 재생 (시각 $([math]::Round($u.time, 2))초)"
    M play_stop | Out-Null

    # 패키징 압축 (같은 원본을 세 설정으로)
    $none = M video_pack_test @{ guid = $asset.guid; compression = 0 }
    Check (-not $none.compressed -and $none.bytesAfter -eq $none.bytesBefore) "None: 원본 그대로 ($($none.note))"
    foreach ($c in 1, 2) {
        $r = M video_pack_test @{ guid = $asset.guid; compression = $c }
        $name = @("", "Balanced", "Small")[$c]
        Check ($r.compressed -and $r.bytesAfter -lt $r.bytesBefore) "${name}: $($r.note)"
        Check ($r.loadTimeOk -and $r.firstFrameAfterMs -gt 0) "${name}: 로드 시간 $([math]::Round($r.firstFrameBeforeMs))ms → $([math]::Round($r.firstFrameAfterMs))ms"
        if ($c -eq 2) { Check ($r.height -eq 720) "Small: 높이 720 ($($r.width)x$($r.height))" }
    }
} finally {
    M play_stop | Out-Null
    M scene_new @{ force = $true } | Out-Null
    # 가져온 파일 정리 (애셋 목록은 다음 검색 때 빠진다)
    $dir = $proj.contentDir
    Get-ChildItem $dir -Filter "HrTestClip*" -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
}
if ($fail) { "실패 $fail 개"; exit 1 } else { "동영상 시험 모두 통과" }
