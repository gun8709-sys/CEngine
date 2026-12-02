param(
    [string]$Exe = "C:\CustomEngine\build\bin\Debug\ce_game.exe",
    [int]$Port = 8766,
    [string]$Project = "C:/CustomEngine/Samples/BotShowcase/BotShowcase.ceproject",
    [string]$Scene = "C:/CustomEngine/Samples/BotShowcase/Content/scenes/Demo2D.scene",
    [switch]$ExpectNoMcp,   # Shipping 패키지: MCP 포트가 열리지 않아야 통과
    [switch]$KeepRunning,   # 시험 뒤 게임을 끄지 않음 (시연 녹화용)
    [switch]$NoLaunch       # 이미 떠 있는 게임에 붙음
)
# 개발 빌드 게임 exe 의 MCP(docs/DEV_TOOLS.md) 시험: 입력 재현(키보드·패드)이 실제 게임 플레이에 반영되는지, 화면 캡처·상태 조회·종료.
#   tools/mcp/test_game_mcp.ps1                                  (엔진 Debug ce_game)
#   tools/mcp/test_game_mcp.ps1 -Exe <패키지>\<게임>.exe         (패키지 Development: game.json 의 시작 씬)
#   tools/mcp/test_game_mcp.ps1 -Exe <패키지>\<게임>.exe -ExpectNoMcp   (패키지 Shipping: 개발 도구 없음 확인)
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$url = "http://127.0.0.1:$Port/mcp"
$script:fail = 0
$script:id = 1
function Check($name, $ok, $detail = "") {
    if ($ok) { Write-Output ("  통과  " + $name + $(if ($detail) { " — $detail" } else { "" })) }
    else { Write-Output ("  실패  " + $name + $(if ($detail) { " — $detail" } else { "" })); $script:fail++ }
}
function Post($obj) {
    $body = [Text.Encoding]::UTF8.GetBytes(($obj | ConvertTo-Json -Depth 20 -Compress))
    $r = Invoke-WebRequest -Uri $url -Method Post -Body $body -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 30
    $text = if ($r.Content -is [byte[]]) { [Text.Encoding]::UTF8.GetString($r.Content) } else { [Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray()) }
    if ($text) { return $text | ConvertFrom-Json }
}
function Call($tool, $arguments = @{}) {
    $script:id++
    $res = Post @{ jsonrpc = "2.0"; id = $script:id; method = "tools/call"; params = @{ name = $tool; arguments = $arguments } }
    if ($res.error) { throw "$tool 오류: $($res.error.message)" }
    if ($res.result.isError) { throw "$tool 실패: $($res.result.content[0].text)" }
    $out = [ordered]@{ json = ($res.result.content[0].text | ConvertFrom-Json); images = @($res.result.content | Where-Object { $_.type -eq "image" }) }
    return $out
}
function PortOpen {
    try { $c = [Net.Sockets.TcpClient]::new(); $c.Connect("127.0.0.1", $Port); $c.Close(); return $true } catch { return $false }
}
function PlayerPos {
    $o = (Call "object_get" @{ id = "Player2D" }).json
    return @([double]$o.worldPosition[0], [double]$o.worldPosition[1])
}

$proc = $null
if (-not $NoLaunch) {
    if (PortOpen) { throw "포트 $Port 가 이미 사용 중입니다 (다른 게임을 먼저 끄세요)" }
    $exeArgs = @()
    if ($Exe -like "*\build\bin\*") { $exeArgs = @("--project", $Project, "--scene", $Scene) }
    else { $exeArgs = @("--scene", (Join-Path (Split-Path $Exe) "content/scenes/Demo2D.scene")) } # 패키지: 패키지 안의 같은 씬
    $exeArgs += @("--mcp-port", "$Port")
    Write-Output "게임 실행: $Exe $($exeArgs -join ' ')"
    $proc = Start-Process -FilePath $Exe -ArgumentList $exeArgs -WorkingDirectory (Split-Path $Exe) -PassThru
}

if ($ExpectNoMcp) {
    Start-Sleep -Seconds 6
    Check "게임 실행 중" (-not $proc.HasExited)
    Check "MCP 포트 $Port 닫힘 (개발 도구 없음)" (-not (PortOpen))
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
    if ($script:fail) { Write-Output "실패 $($script:fail)건"; exit 1 }
    Write-Output "모두 통과"; exit 0
}

$deadline = (Get-Date).AddSeconds(20)
while (-not (PortOpen)) { if ((Get-Date) -gt $deadline) { throw "게임 MCP 포트 $Port 가 열리지 않았습니다" }; Start-Sleep -Milliseconds 300 }
$script:id++
$init = Post @{ jsonrpc = "2.0"; id = $script:id; method = "initialize"; params = @{ protocolVersion = "2025-06-18"; capabilities = @{}; clientInfo = @{ name = "test_game_mcp"; version = "1" } } }
Check "initialize" ($init.result.serverInfo.name -eq "CustomEngine Game") $init.result.serverInfo.name
Start-Sleep -Seconds 2 # 착지 대기

$st = (Call "game_state").json
Check "game_state" ($st.playing -and $st.objects -gt 0) "단계 $($st.buildLevel), 씬 $($st.scene), 오브젝트 $($st.objects), 창 $($st.window -join 'x'), 포커스 $($st.focused)"
$tools = (Post @{ jsonrpc = "2.0"; id = 900; method = "tools/list" }).result.tools.name
Check "도구 목록 (input_* 7개 + 게임 7개)" ($tools.Count -ge 14) ($tools -join ",")

# 1) 점프: 시작 위치(위가 트인 곳)에서 Space → 잠시 뒤 y 가 올라감
$y0 = (PlayerPos)[1]
Call "input_key" @{ key = "Space"; holdMs = 250 } | Out-Null
Start-Sleep -Milliseconds 250
$y1 = (PlayerPos)[1]
Check "키보드 Space → 점프" ($y1 - $y0 -gt 0.3) ("y {0:N2} → {1:N2}" -f $y0, $y1)
Start-Sleep -Milliseconds 1200

# 2) 키보드: 오른쪽 0.8초 → x 증가 (이 위치 위에는 발판이 있어 점프 시험은 먼저 한다)
$p0 = PlayerPos
Call "input_key" @{ key = "Right"; holdMs = 800 } | Out-Null
Start-Sleep -Milliseconds 1300
$p1 = PlayerPos
Check "키보드 Right → 오른쪽 이동" ($p1[0] - $p0[0] -gt 0.5) ("x {0:N2} → {1:N2}" -f $p0[0], $p1[0])

# 3) 패드: 왼쪽 스틱 왼쪽 0.8초 → x 감소, 남쪽 버튼 점프
$p2 = PlayerPos
Call "input_pad" @{ action = "stick"; stick = "left"; x = -1; y = 0; holdMs = 800 } | Out-Null
Start-Sleep -Milliseconds 1300
$p3 = PlayerPos
Check "패드 왼쪽 스틱 → 왼쪽 이동" ($p2[0] - $p3[0] -gt 0.5) ("x {0:N2} → {1:N2}" -f $p2[0], $p3[0])
$y2 = (PlayerPos)[1]
Call "input_pad" @{ action = "button"; button = "south"; holdMs = 250 } | Out-Null
Start-Sleep -Milliseconds 250
$y3 = (PlayerPos)[1]
Check "패드 south → 점프" ($y3 - $y2 -gt 0.3) ("y {0:N2} → {1:N2}" -f $y2, $y3)
Start-Sleep -Milliseconds 1200

# 4) 시간표: 오른쪽 누른 채 점프
$p4 = PlayerPos
Call "input_sequence" @{ steps = @(@{ atMs = 0; tool = "input_key"; args = @{ key = "Right"; holdMs = 600 } }, @{ atMs = 100; tool = "input_key"; args = @{ key = "Space"; holdMs = 200 } }) } | Out-Null
Start-Sleep -Milliseconds 350
$p5 = PlayerPos
Check "input_sequence (오른쪽 + 점프)" (($p5[0] -gt $p4[0]) -and ($p5[1] - $p4[1] -gt 0.3)) ("({0:N2},{1:N2}) → ({2:N2},{3:N2})" -f $p4[0], $p4[1], $p5[0], $p5[1])
Start-Sleep -Milliseconds 1200

# 5) 입력 상태·해제
Call "input_key" @{ key = "D"; action = "down" } | Out-Null
Start-Sleep -Milliseconds 100
$is = (Call "input_state").json
Check "input_state 에 누른 키" (@($is.keysDown) -contains "D") ("keysDown " + (@($is.keysDown) -join ","))
Call "input_release_all" | Out-Null
Start-Sleep -Milliseconds 100
$is = (Call "input_state").json
Check "input_release_all" (@($is.keysDown).Count -eq 0)

# 6) 캡처·로그·콘솔
$cap = Call "game_capture" @{ path = "C:/CustomEngine/build/videos/game_mcp_capture.png" }
Check "game_capture (PNG 이미지)" ($cap.images.Count -eq 1 -and (Test-Path $cap.json.path)) $cap.json.path
$lg = (Call "log_get" @{ count = 5; filter = "MCP" }).json
Check "log_get" (@($lg.lines).Count -ge 1) (@($lg.lines)[-1])
$cx = (Call "console_exec" @{ command = "help" }).json
Check "console_exec" ($cx.ok) ("출력 {0}글자" -f $cx.output.Length)

if (-not $KeepRunning) {
    Call "game_quit" | Out-Null
    $deadline = (Get-Date).AddSeconds(10)
    while ((PortOpen) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 200 }
    if ($proc) { $proc.WaitForExit(5000) | Out-Null }
    Check "game_quit → 정상 종료" ((-not $proc) -or $proc.HasExited) $(if ($proc -and $proc.HasExited) { "종료 코드 $($proc.ExitCode)" })
}
if ($script:fail) { Write-Output "실패 $($script:fail)건"; exit 1 }
Write-Output "모두 통과"
