param([string]$Exe = "C:\CustomEngine\build\bin\Release\ce_editor.exe", [int]$Count = 20000, [string]$Label = "측정", [string]$Out = "")
# 최적화 측정: 에디터(Release)를 띄워 부하 오브젝트를 만들고 두 시점(전체 보기 / 일부만 보기)의 프레임 시간·렌더 통계를 잰다.
# 씬은 저장하지 않는다 (끝나면 에디터 종료).
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$m = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
$p = Start-Process $Exe -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject --no-vsync" -PassThru
Start-Sleep 6
function J($tool, $json) { (& $m $tool $json | Out-String) | ConvertFrom-Json }
J debug_spawn_grid "{`"count`":$Count,`"spacing`":2.0,`"shape`":`"cube`"}" | Out-Null
$results = @()
foreach ($view in @(@{ n = "전체 보기"; c = '{"position":[0,60,40],"lookAt":[0,0,-70]}' }, @{ n = "일부 보기"; c = '{"position":[0,2,-60],"lookAt":[30,1,-60]}' })) {
    J viewport_set_camera $view.c | Out-Null
    Start-Sleep 4   # 이동 평균이 안정되도록
    $s = J profiler_stats "{}"
    $render = ($s.cpu | Where-Object { $_.name -eq "렌더 기록" }).avgMs
    $results += [pscustomobject]@{ 단계 = $Label; 시점 = $view.n; 프레임ms = $s.frameMs; FPS = $s.fps; 렌더기록ms = $render; 드로콜 = $s.render.drawCalls; 삼각형 = $s.render.triangles; 컬링 = $s.render.culled; 그림자캐스터 = $s.render.shadowCasters }
}
Stop-Process $p.Id
$results | Format-Table -AutoSize | Out-String -Width 200
if ($Out) { $results | ConvertTo-Json | Set-Content $Out -Encoding utf8 }
