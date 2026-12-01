param([string]$Exe = "C:\CustomEngine\build\bin\Release\ce_editor.exe", [int]$Count = 20000, [string]$Shape = "cube")
# 구간별 CPU 시간 분포 (에디터 Release, VSync 끔). 씬은 저장하지 않는다.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$m = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
$p = Start-Process $Exe -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject --no-vsync" -PassThru
Start-Sleep 6
& $m debug_spawn_grid "{`"count`":$Count,`"spacing`":2.0,`"shape`":`"$Shape`"}" | Out-Null
foreach ($view in @(@{ n = "전체 보기"; c = '{"position":[0,60,40],"lookAt":[0,0,-70]}' }, @{ n = "일부 보기"; c = '{"position":[0,2,-60],"lookAt":[30,1,-60]}' })) {
    & $m viewport_set_camera $view.c | Out-Null
    Start-Sleep 4
    $s = (& $m profiler_stats "{}" | Out-String) | ConvertFrom-Json
    "== $($view.n): 프레임 $($s.frameMs) ms, 드로콜 $($s.render.drawCalls)"
    $s.cpu | ForEach-Object { "{0,-14} {1,6:N3}" -f $_.name, $_.avgMs }
}
Stop-Process $p.Id
