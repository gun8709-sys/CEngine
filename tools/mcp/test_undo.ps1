param([int]$Port = 8765)
# 실행 취소 강화 자동 시험 (에디터가 켜져 있어야 한다. 현재 씬은 버리고 빈 씬으로 시작):
#   이름 붙은 항목 · 변화 없는 항목 자동 제거(다시 실행 목록 보존) · 저장 지점 기준 dirty · 기록 점프 · 애셋(슬라이스) 실행 취소
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    Start-Sleep -Milliseconds 250 # 에디터가 프레임을 넘겨 EndFrame(변화 확인)을 돌게
    return $out | ConvertFrom-Json
}
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }
function Hist() { M undo_history }
function PosX() { $o = & $mcp object_get '{"id":"Undo_Cube"}' -Port $Port | Out-String; try { ($o | ConvertFrom-Json).position[0] } catch { $null } }

$tmpScene = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Saved\ce_undo_test.scene")) -replace "\\", "/" # 프로젝트 폴더 안이어야 저장된다
M scene_new @{ force = $true } | Out-Null
$h = Hist
Check ($h.applied -eq 0 -and -not $h.dirty) "새 씬: 기록 0, 저장 상태"

M object_create @{ kind = "cube"; name = "Undo_Cube" } | Out-Null
$x0 = PosX # 만든 자리 (뷰포트 카메라 앞이라 시험마다 다를 수 있다)
$moveX = if ($null -ne $x0 -and [Math]::Abs($x0 - 3) -lt 0.01) { 4 } else { 3 }
M object_set_properties @{ id = "Undo_Cube"; properties = @{ position = @($moveX, 0, 0) } } | Out-Null
$h = Hist
Check ($h.applied -eq 2) "만들기 + 이동 = 항목 2개 (지금 $($h.applied))"
Check ($h.entries[0].label -eq "만들기: Cube") "항목 이름 '$($h.entries[0].label)'"
Check ($h.undoLabel -like "속성 (MCP)*") "실행 취소 이름 '$($h.undoLabel)'"

M object_set_properties @{ id = "Undo_Cube"; properties = @{ position = @($moveX, 0, 0) } } | Out-Null
$h = Hist
Check ($h.applied -eq 2) "같은 값으로 설정 = 항목이 늘지 않음 (지금 $($h.applied))"

M undo | Out-Null
$x = PosX
Check ($null -ne $x -and [Math]::Abs($x - $x0) -lt 0.001) "실행 취소 → 이동 전 위치 (큐브는 남아 있음, x=$x)"
M object_set_properties @{ id = "Undo_Cube"; properties = @{ name = "Undo_Cube" } } | Out-Null
$h = Hist
Check ($h.canRedo -and $h.applied -eq 1) "변화 없는 편집은 다시 실행 목록을 지우지 않음"
M redo | Out-Null
Check ((PosX) -eq $moveX) "다시 실행 → x=$moveX"

M scene_save @{ path = $tmpScene } | Out-Null
Check (-not (Hist).dirty) "저장 직후 저장 상태"
M undo | Out-Null
Check ((Hist).dirty) "저장 후 실행 취소 → 저장 안 됨"
M redo | Out-Null
Check (-not (Hist).dirty) "다시 실행으로 저장 지점 복귀 → 저장 상태"
M undo @{ steps = 2 } | Out-Null
$h = Hist
Check ($h.applied -eq 0 -and (PosX) -eq $null -and $h.dirty) "두 번 실행 취소 → 큐브 없음, 저장 안 됨"
M undo_jump @{ applied = 2 } | Out-Null
$h = Hist
Check ($h.applied -eq 2 -and (PosX) -eq $moveX -and -not $h.dirty) "기록 점프(2) → 큐브 x=$moveX, 저장 상태"

# 애셋 실행 취소: Items 텍스처 슬라이스를 하나로 바꿨다가 되돌린다 (원래 파일로 복구)
M object_select @{ id = "" } | Out-Null
M sprite_editor_open @{ asset = "Items" } | Out-Null # 편집기가 감시 중이어도 항목은 하나만 생겨야 한다
$orig = M texture_slice @{ asset = "Items" }
M texture_slice @{ asset = "Items"; mode = "single" } | Out-Null
$h = Hist
Check ($h.applied -eq 3 -and $h.entries[2].asset -ne "") "슬라이스 변경 = 애셋 항목 '$($h.undoLabel)'"
M undo | Out-Null
$now = M texture_slice @{ asset = "Items" }
Check ($now.slices.Count -eq $orig.slices.Count -and $now.slices[0].name -eq $orig.slices[0].name) "애셋 실행 취소 → 슬라이스 $($now.slices.Count)개 복구 (원래 $($orig.slices.Count)개)"
M redo | Out-Null
Check ((M texture_slice @{ asset = "Items" }).slices.Count -eq 1) "애셋 다시 실행 → 슬라이스 1개"
M undo | Out-Null # 원래대로 두고 끝낸다
Check ((M texture_slice @{ asset = "Items" }).slices.Count -eq $orig.slices.Count) "끝: 텍스처 원래대로"
Check (-not (Hist).dirty) "애셋 실행 취소는 씬 저장 상태를 바꾸지 않음"

# 앙상블 "길이를 클립에 맞춤" 자동 보정이 실행 취소를 막지 않는지 (보정은 기록에 남지 않아야 한다)
$clip = (M asset_list @{ type = "anim" }) | ForEach-Object { $_ } | Select-Object -First 1 # PS5 는 JSON 배열을 한 덩어리로 주므로 풀어서
$en = M asset_create @{ type = "ensemble"; folder = "UndoTest"; name = "UndoTest_Ens" }
M ensemble_open @{ guid = $en.guid } | Out-Null
Start-Sleep -Milliseconds 400
$base = (Hist).applied
M ensemble_add_track @{ guid = $en.guid; kind = "animation" } | Out-Null
M ensemble_add_task @{ guid = $en.guid; track = 0; type = "PlayAnimationTask"; start = 0; duration = 0.123; properties = @{ clip = $clip.guid } } | Out-Null
Start-Sleep -Milliseconds 1200
$h1 = (Hist).applied
Start-Sleep -Milliseconds 1200
$dur = (M asset_get @{ guid = $en.guid }).ensemble.tracks[0].tasks[0].duration
Check ($clip.guid -is [string] -and [math]::Abs($dur - 0.123) -gt 0.01) "태스크 길이가 클립에 맞춰짐 (0.123 → $dur)"
Check ($h1 -eq $base + 2 -and (Hist).applied -eq $h1) "앙상블 트랙·태스크 추가 = 항목 2개, 길이 보정은 기록 안 남음 ($base → $h1)"
M undo | Out-Null
Start-Sleep -Milliseconds 1200
$h = Hist
Check ($h.applied -eq $h1 - 1 -and $h.canRedo) "앙상블 실행 취소가 다시 보정으로 막히지 않음 (적용 $($h.applied))"
M undo | Out-Null
Start-Sleep -Milliseconds 800
Check ((M asset_get @{ guid = $en.guid }).ensemble.tracks.Count -eq 0) "앙상블 트랙 추가까지 되돌림"
M ensemble_open @{ guid = "" } | Out-Null
M undo_clear | Out-Null
Check ((Hist).entries.Count -eq 0) "기록 지우기"
M scene_new @{ force = $true } | Out-Null
Remove-Item $tmpScene -ErrorAction SilentlyContinue
Remove-Item (Join-Path $PSScriptRoot "..\..\Samples\BotShowcase\Content\UndoTest") -Recurse -Force -ErrorAction SilentlyContinue # 시험용 앙상블
if ($fail) { "결과: 실패 $fail 건"; exit 1 } else { "결과: 모두 통과"; exit 0 }
