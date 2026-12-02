param([int]$Port = 8765)
# 개발용 콘솔 자동 시험 (에디터가 켜져 있어야 한다, docs/CONSOLE.md):
#   명령 이름 후보 · 인자 후보(enum·오브젝트·앞 인자 기반 컴포넌트/속성) · 값 검사 오류 · ';' 여러 명령 · 변수 · mcp 틀 · 기록
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$mcp = Join-Path $PSScriptRoot "mcp_call.ps1"
function M([string]$tool, $a = @{}) {
    $out = & $mcp $tool ($a | ConvertTo-Json -Compress -Depth 10) -Port $Port | Out-String
    if ($out.TrimStart().StartsWith("오류:")) { throw "$tool 실패: $out" }
    return $out | ConvertFrom-Json
}
function G([string]$text) { M console_guide @{ text = $text } }
function X([string]$cmd) { M console_exec @{ command = $cmd } }
$fail = 0
function Check([bool]$ok, [string]$msg) { if ($ok) { "  통과: $msg" } else { "  실패: $msg"; $script:fail++ } }

M scene_new @{ force = $true } | Out-Null

$g = G "obj.sp"
Check ($g.items.Count -ge 1 -and $g.items[0].value -eq "obj.spawn") "명령 이름 후보: obj.sp → obj.spawn"
Check ($g.applied -eq "obj.spawn ") "Tab 완성 결과 '$($g.applied)'"
$g = G "obj.spawn cu"
Check ($g.usage -like "*▶<kind:enum>*" -and $g.items[0].value -eq "cube") "enum 인자 후보·강조 ($($g.usage))"
$g = G "obj.spawn banana "
Check ($g.error -like "*kind*") "잘못된 enum 값 즉시 오류: $($g.error)"

$r = X "obj.spawn cube ConsoleBox; obj.set ConsoleBox position 1 2 3"
Check ($r.ok) "';' 로 두 명령 실행"
$o = M object_get @{ id = "ConsoleBox" }
Check ($o.position[1] -eq 2) "obj.set position 1 2 3 → y=$($o.position[1])"

$g = G "comp.set ConsoleBox "
Check (($g.items | Where-Object { $_.value -eq "MeshRenderer" }) -ne $null) "앞 인자(오브젝트)의 컴포넌트 후보"
$g = G "comp.set ConsoleBox MeshRenderer rough"
Check ($g.items[0].value -eq "roughness" -and $g.items[0].detail -like "*=*") "앞 인자(컴포넌트)의 속성 후보 + 현재 값 ($($g.items[0].detail))"
$r = X "comp.set ConsoleBox MeshRenderer roughness 0.25"
$o = M object_get @{ id = "ConsoleBox" }
$mr = $o.components | Where-Object { $_.type -eq "MeshRenderer" }
Check ([math]::Abs($mr.roughness - 0.25) -lt 0.001) "comp.set 적용 (roughness $($mr.roughness))"

$r = X "obj.set ConsoleBox active maybe"
Check (-not $r.ok -and $r.output -like "*on/off*") "bool 속성에 잘못된 값 → 오류 (조용히 무시하지 않음)"
X "obj.set ConsoleBox name 2024" | Out-Null
Check ((M object_get @{ id = "2024" }).name -eq "2024") "문자열 속성에 숫자 모양 값 (이름 2024)"
X "obj.set 2024 name ConsoleBox" | Out-Null
$g = G 'obj.select "My '
Check (-not $g.error) "따옴표 안의 공백은 다음 인자로 넘어가지 않음"
$r = X 'echo "a;b \"c\""'
Check ($r.ok -and $r.output -eq 'a;b "c"') "따옴표 안 ';' · \`" ($($r.output))"
$r = X "gc.config 30"
Check ($r.ok -and $r.output -like "*interval = 30*") "숫자 인자: $($r.output)"
$r = X "gc.config abc"
Check (-not $r.ok -and $r.output -like "*숫자*") "숫자 아님 → 오류"
$r = X "nosuch.command"
Check (-not $r.ok) "알 수 없는 명령 → 오류"
$r = X "gc.config 60 1 512 9"
Check (-not $r.ok -and $r.output -like "*너무 많*") "인자 초과 → 오류"

$g = G "mcp object_create "
Check ($g.items.Count -eq 1 -and $g.items[0].value -like '{"kind"*') "mcp 도구 JSON 틀"
$r = X 'mcp object_get {"id":"ConsoleBox"}'
Check ($r.ok -and $r.output -like "*ConsoleBox*") "mcp 도구 직접 호출"

$r = X "help log.level"
Check ($r.ok -and $r.output -like "*verbose*") "help <명령> 에 enum 값"
$r = X "history"
Check ($r.output -like "*obj.spawn cube ConsoleBox*") "기록"
X "obj.delete ConsoleBox; gc.config 60 1" | Out-Null
M scene_new @{ force = $true } | Out-Null
if ($fail) { "실패 $fail 개"; exit 1 } else { "콘솔 시험 모두 통과" }
