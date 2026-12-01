param([string]$Exe = "C:\CustomEngine\build\bin\Release\ce_editor.exe", [string]$Out = "C:\CustomEngine\build\shots")
# 게임 UI 검증: MCP 로 캔버스·패널·텍스트·버튼·진행 막대·자동 배치를 만들고 캡처 → 플레이 → 클릭 이벤트 확인.
# 씬은 저장하지 않는다 (끝나면 에디터 종료).
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$OutF = $Out -replace "\\", "/"
$m = Join-Path $PSScriptRoot "..\mcp\mcp_call.ps1"
function J($tool, $json) { (& $m $tool $json | Out-String) | ConvertFrom-Json }
$p = Start-Process $Exe -ArgumentList "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject" -PassThru
Start-Sleep 6
$panel = J object_create '{"kind":"ui_panel","name":"UITest_Panel"}'
J component_set_properties "{`"id`":`"$($panel.id)`",`"component`":`"UIRect`",`"properties`":{`"size`":[640,560]}}" | Out-Null
J component_add "{`"id`":`"$($panel.id)`",`"type`":`"UILayout`",`"properties`":{`"spacing`":18,`"padding`":28,`"alignV`":`"Top`"}}" | Out-Null
$title = J object_create "{`"kind`":`"ui_text`",`"name`":`"UITest_Title`",`"parent`":`"$($panel.id)`"}"
J component_set_properties "{`"id`":`"$($title.id)`",`"component`":`"UIText`",`"properties`":{`"text`":`"자체 엔진 게임 UI`",`"fontSize`":48}}" | Out-Null
J component_set_properties "{`"id`":`"$($title.id)`",`"component`":`"UIRect`",`"properties`":{`"size`":[560,70]}}" | Out-Null
$body = J object_create "{`"kind`":`"ui_text`",`"name`":`"UITest_Body`",`"parent`":`"$($panel.id)`"}"
J component_set_properties "{`"id`":`"$($body.id)`",`"component`":`"UIText`",`"properties`":{`"text`":`"한글·English 123 — 긴 문장은 영역 폭에서 자동으로 줄바꿈됩니다. 버튼을 누르면 이벤트가 발생합니다.`",`"fontSize`":26,`"alignH`":`"Left`",`"color`":[0.85,0.88,0.95,1]}}" | Out-Null
J component_set_properties "{`"id`":`"$($body.id)`",`"component`":`"UIRect`",`"properties`":{`"size`":[560,100]}}" | Out-Null
$hp = J object_create "{`"kind`":`"ui_progress`",`"name`":`"UITest_HP`",`"parent`":`"$($panel.id)`"}"
J component_set_properties "{`"id`":`"$($hp.id)`",`"component`":`"UIProgressBar`",`"properties`":{`"value`":0.7}}" | Out-Null
J component_set_properties "{`"id`":`"$($hp.id)`",`"component`":`"UIRect`",`"properties`":{`"size`":[560,30]}}" | Out-Null
$btn = J object_create "{`"kind`":`"ui_button`",`"name`":`"UITest_Start`",`"parent`":`"$($panel.id)`"}"
J component_set_properties "{`"id`":`"$($btn.id)`",`"component`":`"UIButton`",`"properties`":{`"eventName`":`"start_game`"}}" | Out-Null
$btn2 = J object_create "{`"kind`":`"ui_button`",`"name`":`"UITest_Quit`",`"parent`":`"$($panel.id)`"}"
J component_set_properties "{`"id`":`"$($btn2.id)`",`"component`":`"UIButton`",`"properties`":{`"eventName`":`"quit`",`"interactable`":false}}" | Out-Null
# 오른쪽 위 고정 HUD (앵커 = 오른쪽 위)
$hud = J object_create '{"kind":"ui_text","name":"UITest_HUD"}'
J component_set_properties "{`"id`":`"$($hud.id)`",`"component`":`"UIRect`",`"properties`":{`"anchorMin`":[1,0],`"anchorMax`":[1,0],`"pivot`":[1,0],`"position`":[-30,24],`"size`":[420,50]}}" | Out-Null
J component_set_properties "{`"id`":`"$($hud.id)`",`"component`":`"UIText`",`"properties`":{`"text`":`"점수 12,345`",`"fontSize`":36,`"alignH`":`"Right`",`"color`":[1,0.85,0.3,1]}}" | Out-Null
J object_select "{`"id`":`"$($btn.id)`"}" | Out-Null
Start-Sleep 1
& $m viewport_capture "{`"path`":`"$OutF/ui_edit.png`"}" | Out-Null
$lay = J ui_layout '{}'
"레이아웃 노드 $($lay.nodes.Count)개 (뷰포트 $($lay.width)x$($lay.height))"
$lay.nodes | ForEach-Object { "{0,-16} [{1}]" -f $_.name, (($_.rect | ForEach-Object { [math]::Round($_) }) -join ",") }
# 플레이 → 클릭
J play_start '{"mode":"viewport"}' | Out-Null
Start-Sleep 2
$pie = (J scene_list_objects '{"filter":"UITest_Start"}')
$pid2 = ($pie | Select-Object -First 1).id
if (-not $pid2) { $pid2 = $pie.objects[0].id }
"클릭: " + (& $m ui_click "{`"id`":`"$pid2`"}" | Out-String)
$q = (J scene_list_objects '{"filter":"UITest_Quit"}'); $qid = ($q | Select-Object -First 1).id; if (-not $qid) { $qid = $q.objects[0].id }
"비활성 버튼 클릭: " + (& $m ui_click "{`"id`":`"$qid`"}" | Out-String)
"이벤트: " + (& $m ui_events '{}' | Out-String)
& $m viewport_capture "{`"path`":`"$OutF/ui_play.png`"}" | Out-Null
J play_stop '{}' | Out-Null
(& $m log_get '{"filter":"UI","count":10}' | Out-String)
Stop-Process $p.Id
