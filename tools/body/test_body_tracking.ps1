param(
    [Parameter(Mandatory = $true)][string]$Video,   # 사람이 나오는 mp4 (H.264). 저장소에 넣지 않는다 — 시험할 때만 지정
    [string[]]$Images = @(),                        # 사람이 나오는 PNG (선택) — body.image 로 한 장씩 검사
    [int]$Port = 8765,
    [double]$Seconds = 8,
    [string]$OutDir = "$env:TEMP\ce_body_test",
    [switch]$Frames                                 # 0.25초마다 뷰포트를 저장 (시연 영상용)
)
# 몸 추적 자동 시험 (에디터가 프로젝트를 연 상태, 에디터 MCP 사용). docs/BODY_TRACKING.md
#   1) 추론 런타임·기본 모델 (body.status / body.image)
#   2) 빈 영상에서는 사람을 찾지 않음, 없는 모델 경로는 오류
#   3) 주어진 PNG 에서 사람을 찾음 + 골격 PNG 저장
#   4) PIE: UI 패널(VideoPlayer + BodyTracker, 입력 VideoPlayer) → 추적 결과 수·초당 결과·찾은 비율·관절 좌표가 움직이는지
# 임시 애셋(BodyTest_clip)과 씬 변경은 끝나면 지운다 (씬 저장 안 함)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
New-Item -ItemType Directory -Force $OutDir | Out-Null
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function Call([string]$tool, $obj) {
    $json = if ($obj -is [string]) { $obj } else { $obj | ConvertTo-Json -Compress -Depth 8 }
    return (& $mcp $tool $json -Port $Port 2>&1 | Out-String)
}
function Console([string]$cmd) {
    $r = Call console_exec @{ command = $cmd }
    try { return ($r | ConvertFrom-Json) } catch { return [pscustomobject]@{ ok = $false; output = $r } }
}
# body.status/body.image 출력의 관절 줄 → @{ 이름 = @(x, y, 점수) }
function Joints([string]$text) {
    $j = @{}
    foreach ($m in [regex]::Matches($text, '(?m)^\s+([a-z_]+)\s+x=([-0-9.]+) y=([-0-9.]+) 점수=([0-9.]+)')) {
        $j[$m.Groups[1].Value] = @([double]$m.Groups[2].Value, [double]$m.Groups[3].Value, [double]$m.Groups[4].Value)
    }
    return $j
}
$projDir = ((Call editor_get_state '{}') | ConvertFrom-Json).projectDir
if (-not $projDir) { $projDir = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase")).Path }
$content = Join-Path $projDir "Content"

"1) 추론 런타임"
$s = Console "body.status"
Check ($s.output -match "추론 런타임: 사용 가능") "ONNX Runtime 로드 ($(($s.output -split "`n")[0]))"

"2) 빈 영상·잘못된 모델"
Add-Type -AssemblyName System.Drawing
$blank = Join-Path $OutDir "blank.png"
$bmp = New-Object System.Drawing.Bitmap 640, 480
$g = [System.Drawing.Graphics]::FromImage($bmp); $g.Clear([System.Drawing.Color]::FromArgb(90, 110, 130)); $g.Dispose()
$bmp.Save($blank, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
$r = Console ("body.image " + ($blank -replace '\\', '/'))
Check ($r.ok -and $r.output -match "찾음 아니오") "사람 없는 단색 영상 → 찾지 않음"
$r = Console ("body.image " + ($blank -replace '\\', '/') + " """" C:/no/such/model.onnx")
Check (-not $r.ok -and $r.output -match "모델 파일을 읽지 못했습니다") "없는 모델 경로 → 오류"

"3) 이미지"
foreach ($img in $Images) {
    $out = Join-Path $OutDir ([IO.Path]::GetFileNameWithoutExtension($img) + "_skeleton.png")
    $r = Console ("body.image " + ($img -replace '\\', '/') + " " + ($out -replace '\\', '/'))
    $j = Joints $r.output
    $ms = [regex]::Match($r.output, '추론 ([0-9.]+)ms').Groups[1].Value
    Check ($r.ok -and $r.output -match "찾음 예" -and $j.Count -eq 19) "$([IO.Path]::GetFileName($img)): 사람 찾음, 관절 19개, ${ms}ms"
    if ($j.Count -eq 19) {
        # 해부학적 순서: 어깨가 엉덩이보다 위, 코가 어깨보다 위 (서 있는 사람)
        Check ($j["nose"][1] -lt $j["neck"][1] -and $j["neck"][1] -lt $j["pelvis"][1]) "  코 < 목 < 골반 (세로 순서)"
    }
    Check (Test-Path $out) "  골격 PNG 저장 ($out)"
}

"4) PIE — 동영상 입력 추적"
$clip = Join-Path $content "BodyTest_clip.mp4"
Copy-Item $Video $clip -Force
Call scene_new '{"force":true}' | Out-Null
Call asset_import @{ paths = @($clip -replace '\\', '/') } | Out-Null
$guid = (Get-Content (Join-Path $content "BodyTest_clip.video") -Raw -Encoding utf8 | ConvertFrom-Json).guid # 방금 만든 애셋 파일에서 (목록에는 지운 예전 애셋이 남을 수 있다)
Check ([bool]$guid) "동영상 애셋 가져오기 ($guid)"
$p = (Call object_create @{ kind = "ui_panel"; name = "BodyTest_Panel" }) | ConvertFrom-Json
$id = $p.id
Call component_set_properties @{ id = $id; component = "UIRect"; properties = @{ size = @(1024, 576) } } | Out-Null
Call component_set_properties @{ id = $id; component = "UIImage"; properties = @{ cornerRadius = 0 } } | Out-Null
Call component_add @{ id = $id; type = "VideoPlayer"; properties = @{ video = $guid; loop = $true; volume = 0; target = "UIImage" } } | Out-Null
Call component_add @{ id = $id; type = "BodyTracker"; properties = @{ source = "VideoPlayer"; mirror = $false } } | Out-Null
Call play_start '{"mode":"viewport","captureMouse":false}' | Out-Null
$t0 = Get-Date
$samples = @(); $n = 0
while (((Get-Date) - $t0).TotalSeconds -lt $Seconds) {
    $st = Console "body.status true"
    $line = ($st.output -split "`n" | Where-Object { $_ -match "^\[BodyTest_Panel\]" -and $_ -match "결과" } | Select-Object -Last 1)
    $j = Joints $st.output
    $samples += [pscustomobject]@{ line = $line; detected = ($line -match "찾음 예"); pelvis = $j["pelvis"]; lw = $j["left_wrist"] }
    if ($Frames) { & $mcp viewport_capture '{}' -Port $Port -SaveImage (Join-Path $OutDir ("frame_{0:D4}.png" -f $n)) | Out-Null }
    $n++
    Start-Sleep -Milliseconds 250
}
& $mcp viewport_capture '{}' -Port $Port -SaveImage (Join-Path $OutDir "pie_last.png") | Out-Null
$last = [string]($samples | Where-Object { $_.line } | Select-Object -Last 1).line
"  " + $last
$results = [int]([regex]::Match($last, '결과 ([0-9]+)개').Groups[1].Value)
$rate = [double]([regex]::Match($last, '([0-9.]+)회/초').Groups[1].Value)
$ms = [double]([regex]::Match($last, '평균 추론 ([0-9.]+)ms').Groups[1].Value)
$det = @($samples | Where-Object { $_.detected }).Count / [math]::Max(1, $samples.Count)
Check ($last -match "추적 중 \(동영상\)") "상태 '추적 중 (동영상)'"
Check ($results -ge [int]($Seconds * 10)) "추적 결과 ${results}개 (≥ 초당 10)"
Check ($rate -ge 10) "초당 결과 ${rate}회"
Check ($ms -gt 0 -and $ms -lt 50) "평균 추론 ${ms}ms (< 50ms)"
Check ($det -ge 0.8) ("사람을 찾은 비율 {0:P0} (≥ 80%)" -f $det)
$px = @($samples | Where-Object { $_.pelvis } | ForEach-Object { $_.pelvis[0] })
$wx = @($samples | Where-Object { $_.lw } | ForEach-Object { "{0:N2},{1:N2}" -f $_.lw[0], $_.lw[1] } | Select-Object -Unique)
Check ($wx.Count -ge 5) "손목 좌표가 시간에 따라 바뀜 (서로 다른 값 $($wx.Count)개)"
if ($px.Count) { "  골반 x 범위: {0:N2} ~ {1:N2}" -f ($px | Measure-Object -Minimum).Minimum, ($px | Measure-Object -Maximum).Maximum }
$log = (Call log_get '{"count":200,"filter":"몸 추적"}')
Call play_stop '{}' | Out-Null
Start-Sleep -Milliseconds 500
$s = Console "body.status"
Check ($s.output -notmatch "추적 중") "정지 후 추적기 정지"

"5) 모델 불러오기 실패 — 게임이 죽지 않고 상태로 알림"
Call scene_new '{"force":true}' | Out-Null
$p2 = (Call object_create @{ kind = "ui_panel"; name = "BodyTest_BadModel" }) | ConvertFrom-Json
Call component_add @{ id = $p2.id; type = "BodyTracker"; properties = @{ source = "Manual"; modelPath = "C:/no/such/model.onnx" } } | Out-Null
Call play_start '{"mode":"viewport","captureMouse":false}' | Out-Null
Start-Sleep -Milliseconds 2000
$s = Console "body.status"
Check ($s.output -match "BodyTest_BadModel\].*모델 불러오기 실패") "없는 모델 → 상태 '모델 불러오기 실패'"
$alive = Call editor_get_state '{}'
Check ($alive -match "playingInEditor|scene") "에디터가 계속 응답"
Call play_stop '{}' | Out-Null

# 정리: 씬 변경 버림, 임시 애셋 삭제
Call scene_new '{"force":true}' | Out-Null
Get-ChildItem $content -Filter "BodyTest_clip*" | Remove-Item -Force -ErrorAction SilentlyContinue
""
if ($fail -eq 0) { "몸 추적 시험: 모두 통과" } else { "몸 추적 시험: 실패 $fail개" }
exit $fail
