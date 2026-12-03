param([int]$Port = 8765, [int[]]$Fps = @(30, 60, 144, 0))
# 프레임률 의존성 시험 일괄 실행: test_fps_obb.ps1, test_fps_platform.ps1 를 프레임률 상한(t.maxfps)마다 돌려 표로 요약한다.
# 에디터 ce_editor 가 켜져 있어야 한다. 하나라도 실패하면 종료 코드 1.
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$rows = @()
$bad = 0
foreach ($f in $Fps) {
    foreach ($name in @("test_fps_obb.ps1", "test_fps_platform.ps1")) {
        $out = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $dir $name) -Port $Port -Fps $f 2>&1 | ForEach-Object { "$_" }
        $code = $LASTEXITCODE
        $out | Where-Object { $_ -match "^\s*실패" } | ForEach-Object { "[$name @ $f fps] $_" }
        if ($code -ne 0) { $bad++ }
        $fails = @($out | Where-Object { $_ -match "^\s*실패" }).Count
        $rows += [pscustomobject]@{ 상한 = $(if ($f -gt 0) { "$f fps" } else { "제한 없음" }); 시험 = $name; 결과 = $(if ($code -eq 0) { "통과" } else { "실패" }); 실패항목 = $fails }
    }
}
$rows | Format-Table -AutoSize | Out-String -Width 200
if ($bad) { "프레임률 시험 실패 $bad 건"; exit 1 } else { "프레임률 시험 모두 통과" }
