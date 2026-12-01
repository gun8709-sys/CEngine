param([int]$Port = 8765, [switch]$Clear)
# 데모 텍스처 슬라이스: Items = 자동 자르기 + 이름(gem·key·heart·star·potion·shield·sword·ring), Panel = 전체 하나 + 테두리 6px
#   -Clear 면 두 텍스처의 슬라이스를 모두 지운다 (시연 녹화에서 처음부터 자르기를 보여 줄 때)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function Call([string]$tool, $argsObj) {
    $out = & $mcp $tool ($argsObj | ConvertTo-Json -Depth 10 -Compress) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out
}
if ($Clear) {
    Call texture_slice @{ asset = "Items"; mode = "clear" } | Out-Null
    Call texture_slice @{ asset = "Panel"; mode = "clear" } | Out-Null
    "슬라이스 지움"
    return
}
$r = Call texture_slice @{ asset = "Items"; mode = "auto" } | ConvertFrom-Json
$names = @("gem", "key", "heart", "star", "potion", "shield", "sword", "ring")
if ($r.slices.Count -ne $names.Count) { throw "Items 자동 자르기 결과 $($r.slices.Count)개 (기대 $($names.Count))" }
for ($i = 0; $i -lt $names.Count; $i++) {
    $pivot = if ($names[$i] -in @("key", "ring")) { @(0.5, 0.0) } else { @(0.5, 0.5) }
    Call texture_slice @{ asset = "Items"; mode = "edit"; index = $i; newName = $names[$i]; pivot = $pivot } | Out-Null
}
Call texture_slice @{ asset = "Panel"; mode = "single" } | Out-Null
Call texture_slice @{ asset = "Panel"; mode = "edit"; index = 0; border = @(6, 6, 6, 6) } | Out-Null
"슬라이스 완료: Items $($names.Count)개, Panel 1개(테두리 6px)"
