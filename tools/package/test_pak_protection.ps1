param(
    [string]$Project = "C:\CustomEngine\Samples\BotShowcase",
    [string]$Package = "",            # 비우면 <프로젝트>\Packaged\Windows\<게임>-Development
    [string]$KeyFile = "",            # 비우면 CE_PAK_KEY_FILE 또는 <프로젝트>\Saved\Keys\ContentKeys.json
    [string]$BuildBin = "C:\CustomEngine\build\bin", # 키 자리 표식 확인 + 키 없는 실행 파일(Release)
    [int]$Port = 8766,
    [switch]$Repack # 에디터 MCP 로 다시 패키징: 같은 입력 같은 파일·다른 빌드 바꿔치기 거부·배치 유지(파일 변경·추가)·조각 저장 부분 읽기와 변조 검출
)
# 콘텐츠 보호 검증 (docs/PACKAGE_PROTECTION.md). 우리 패키지를 대상으로 노출·변조 검출을 확인한다.
#   Development 패키지(protectDevelopment 켬, 게임 MCP 포함)를 쓴다. 각 변조는 임시 사본에서 한다
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$ErrorActionPreference = "Stop"
$script:fail = 0
function Check($name, $ok, $detail = "") {
    if ($ok) { Write-Output ("  통과  {0} — {1}" -f $name, $detail) } else { Write-Output ("  실패  {0} — {1}" -f $name, $detail); $script:fail++ }
}
function CountBytes([byte[]]$hay, [byte[]]$needle) {
    $n = 0; $i = 0
    while ($true) {
        $i = [Array]::IndexOf($hay, $needle[0], $i)
        if ($i -lt 0 -or $i + $needle.Length -gt $hay.Length) { break }
        $m = $true
        for ($k = 1; $k -lt $needle.Length; $k++) { if ($hay[$i + $k] -ne $needle[$k]) { $m = $false; break } }
        if ($m) { $n++ }
        $i++
    }
    return $n
}
function PortOpen { try { $c = [Net.Sockets.TcpClient]::new(); $c.Connect("127.0.0.1", $Port); $c.Close(); return $true } catch { return $false } }
function Post($o) {
    $b = [Text.Encoding]::UTF8.GetBytes(($o | ConvertTo-Json -Depth 10 -Compress))
    $r = Invoke-WebRequest -Uri "http://127.0.0.1:$Port/mcp" -Method Post -Body $b -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 30
    return [Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray())
}
function Mcp($tool, $argsObj) {
    Post @{ jsonrpc = "2.0"; id = 1; method = "initialize"; params = @{ protocolVersion = "2025-06-18"; capabilities = @{}; clientInfo = @{ name = "test_pak"; version = "1" } } } | Out-Null
    return ((Post @{ jsonrpc = "2.0"; id = 2; method = "tools/call"; params = @{ name = $tool; arguments = $argsObj } }) | ConvertFrom-Json).result
}
function McpText($tool, $argsObj) { return ((Mcp $tool $argsObj).content | ForEach-Object { $_.text }) -join " " }
function GameState { return (Mcp "game_state" @{}).content[0].text | ConvertFrom-Json }
function EditorMcp($tool, $json) { return ((& "$PSScriptRoot\..\mcp\mcp_call.ps1" $tool $json) -join "") }

$script:procs = @()
# 실행: 시작이 거부되면 "거부"(종료 코드·로그의 거부 사유 포함), MCP 가 열리면 "시작"
function Launch($exe, $exeArgs) {
    if (PortOpen) { throw "포트 $Port 사용 중 (다른 게임을 먼저 끄세요)" }
    $dir = Split-Path $exe
    Get-ChildItem $dir -Recurse -Filter *.log -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    $env:CE_NO_DIALOGS = "1"
    try { $p = Start-Process -FilePath $exe -ArgumentList (@($exeArgs) + @("--mcp-port", "$Port")) -WorkingDirectory $dir -PassThru }
    finally { Remove-Item Env:CE_NO_DIALOGS -ErrorAction SilentlyContinue }
    $script:procs += $p
    for ($i = 0; $i -lt 80; $i++) {
        Start-Sleep -Milliseconds 250
        if ($p.HasExited) {
            Start-Sleep -Milliseconds 200
            $log = (Get-ChildItem $dir -Recurse -Filter *.log -ErrorAction SilentlyContinue | ForEach-Object { Get-Content $_.FullName -Raw -Encoding utf8 }) -join "`n"
            $reason = ([regex]::Match($log, "콘텐츠를 열 수 없음: ([^\r\n]*)")).Groups[1].Value
            return @{ state = "거부"; code = $p.ExitCode; reason = $reason; proc = $p }
        }
        if (PortOpen) { return @{ state = "시작"; proc = $p } }
    }
    return @{ state = "시간 초과"; proc = $p }
}
function StopGame($r) { if ($r.proc -and -not $r.proc.HasExited) { Stop-Process -Id $r.proc.Id -Force; $r.proc.WaitForExit(5000) | Out-Null } }
# 거부 판정: 종료 코드 1 + 로그의 거부 사유가 기대한 문구를 포함
function CheckRefused($name, $r, $expect) {
    $ok = $r.state -eq "거부" -and $r.code -eq 1 -and $r.reason -match $expect
    Check ("시작 거부: " + $name) $ok ("{0}, 종료 코드 {1}, 사유: {2}" -f $r.state, $r.code, $r.reason)
    StopGame $r
}

$gameJson = Get-Content (Join-Path $Project "*.ceproject") -Raw -Encoding utf8 | ConvertFrom-Json
if (-not $Package) { $Package = Join-Path $Project ("Packaged\Windows\" + $gameJson.gameName + "-Development") }
if (-not $KeyFile) { $KeyFile = if ($env:CE_PAK_KEY_FILE) { $env:CE_PAK_KEY_FILE } else { Join-Path $Project "Saved\Keys\ContentKeys.json" } }
$exe = Get-Item (Join-Path $Package ($gameJson.gameName + ".exe"))
$pak = Join-Path $Package "content.cepak"
$tmp = Join-Path $env:TEMP ("ce_pak_test_" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
Write-Output "패키지: $Package"

try {
    # A. 구조·빌드
    Check "content.cepak 있음" (Test-Path $pak) ("{0:N0} 바이트" -f (Get-Item $pak).Length)
    Check "원본 content·shaders·fonts 폴더 없음" (-not (Test-Path (Join-Path $Package "content")) -and -not (Test-Path (Join-Path $Package "shaders")) -and -not (Test-Path (Join-Path $Package "fonts")))
    $markerBytes = [Text.Encoding]::ASCII.GetBytes("CEPAK-KEYSLOT-01")
    foreach ($cfg in @("Release", "Shipping")) {
        $f = Join-Path $BuildBin "$cfg\ce_game.exe"
        if (Test-Path $f) { $n = CountBytes ([IO.File]::ReadAllBytes($f)) $markerBytes; Check "빌드 $cfg ce_game.exe 키 자리 표식 1곳" ($n -eq 1) "$n 곳" }
    }

    # B. 평문 노출 (Full 이면 0 이어야 한다)
    $pakBytes = [IO.File]::ReadAllBytes($pak)
    $flags = [BitConverter]::ToUInt32($pakBytes, 12)
    $full = ($flags -band 1) -ne 0
    $probes = @("CustomEngine.Scene", "CustomEngine.Manifest", "Demo2D", "manifest.json", "scenes/", '"guid"', "DXBC", "OTTO") | ForEach-Object { , [Text.Encoding]::UTF8.GetBytes($_) }
    $probes += , [byte[]](0x28, 0xB5, 0x2F, 0xFD) # zstd 프레임 매직 (Full 이면 압축 프레임도 보이지 않아야 한다)
    # 원본 콘텐츠 파일 3개에서 16바이트 표본
    Get-ChildItem (Join-Path $Project "Content") -Recurse -File | Where-Object { $_.Length -gt 256 -and $_.FullName -notmatch "\\source\\" } | Select-Object -First 3 | ForEach-Object {
        $b = [IO.File]::ReadAllBytes($_.FullName); $mid = [int]($b.Length / 2); $probes += , $b[$mid..($mid + 15)]
    }
    $hits = 0; foreach ($p in $probes) { $hits += CountBytes $pakBytes $p }
    if ($full) { Check "묶음 파일에 평문·압축 프레임 없음 (Full)" ($hits -eq 0) ("표본 {0}개, 발견 {1}건" -f $probes.Count, $hits) }
    else { Write-Output ("  참고  IndexOnly(무결성 전용): 표본 {0}개 중 평문·압축 프레임 발견 {1}건" -f $probes.Count, $hits) }

    # C. 실행 파일 안 키
    $exeBytes = [IO.File]::ReadAllBytes($exe.FullName)
    $keys = Get-Content $KeyFile -Raw -Encoding utf8 | ConvertFrom-Json
    $master = [byte[]]::new(32); for ($i = 0; $i -lt 32; $i++) { $master[$i] = [Convert]::ToByte($keys.master.Substring(2 * $i, 2), 16) }
    $rawHits = CountBytes $exeBytes $master
    $hexHits = CountBytes $exeBytes ([Text.Encoding]::ASCII.GetBytes($keys.master))
    Check "실행 파일에 키가 평문 그대로는 없음 (가림 수준, 보안 경계 아님)" ($rawHits -eq 0 -and $hexHits -eq 0) "마스터 키 바이트 $rawHits 건, 16진 문자열 $hexHits 건"
    Check "실행 파일에 키 자리 표식 없음 (주입 완료)" ((CountBytes $exeBytes $markerBytes) -eq 0)

    # D. 정상 실행 + 전체 검증·속도
    $r = Launch $exe.FullName @()
    Check "정상 패키지 시작" ($r.state -eq "시작") $r.state
    if ($r.state -eq "시작") {
        $text = McpText "console_exec" @{ command = "pak.selftest" }
        Check "pak.selftest" ($text -match "자가 진단 통과") $text
        $text = McpText "console_exec" @{ command = "pak.verify" }
        $mbps = [double]([regex]::Match($text, "\(([0-9.]+) MB/s\)").Groups[1].Value)
        Check "pak.verify 전체 파일 검증 + 속도 하한 50MB/s" (($text -match "실패 0개") -and $mbps -ge 50) $text
        $st = GameState
        Check "시작 씬이 묶음 파일에서 열림" ($st.objects -gt 0) ("씬 {0}, 오브젝트 {1}" -f $st.scene, $st.objects)
    }
    StopGame $r

    # E. 변조 시나리오 (임시 사본)
    function Fresh { if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }; Copy-Item $Package $tmp -Recurse; return (Join-Path $tmp $exe.Name) }
    function MutatePak([scriptblock]$f) { $p = Join-Path $tmp "content.cepak"; $b = [IO.File]::ReadAllBytes($p); $b = [byte[]](& $f $b); [IO.File]::WriteAllBytes($p, $b) }
    $indexOffset = [int64][BitConverter]::ToUInt64($pakBytes, 16)
    $e = Fresh
    $r = Launch $e @()
    Check "대조: 변조하지 않은 임시 사본은 시작" ($r.state -eq "시작") $r.state
    StopGame $r

    $cases = @(
        @{ name = "서명 바이트 변경"; expect = "서명"; f = { param($b) $b[$b.Length - 1] = $b[$b.Length - 1] -bxor 1; , $b } },
        @{ name = "목차 바이트 변경"; expect = "서명"; f = { param($b) $b[$indexOffset + 10] = $b[$indexOffset + 10] -bxor 1; , $b } },
        @{ name = "헤더 플래그 변경"; expect = "플래그|서명"; f = { param($b) $b[12] = $b[12] -bxor 4; , $b } },
        @{ name = "묶음 파일 잘림 (끝 100바이트)"; expect = "목차 위치"; f = { param($b) [Array]::Resize([ref]$b, $b.Length - 100); , $b } },
        @{ name = "묶음 파일 뒤에 바이트 덧붙임"; expect = "목차 위치"; f = { param($b) [Array]::Resize([ref]$b, $b.Length + 4); , $b } }
    )
    foreach ($c in $cases) {
        $e = Fresh
        MutatePak $c.f
        CheckRefused $c.name (Launch $e @()) $c.expect
    }
    # 데이터 바이트 변경 (데이터 영역 안 3곳): 시작은 되고, 해당 파일만 해시 검사로 거부.
    #   파일 사이 정렬 여백(0, 어느 파일에도 속하지 않음)은 건너뛰고 가장 가까운 데이터 바이트를 고른다
    function DataSpot([int64]$from, [int]$dir) { $i = $from; while ($i -gt 72 -and $i -lt $indexOffset -and $pakBytes[$i] -eq 0) { $i += $dir }; return $i }
    $dataSpots = @((DataSpot 256 1), (DataSpot ([int64](($indexOffset - 72) / 2) + 72) 1), (DataSpot ($indexOffset - 7) -1))
    foreach ($at in $dataSpots) {
        if ($at -lt 72 -or $at -ge $indexOffset) { Check "데이터 바이트 변경 위치 $at" $false "데이터 영역 밖"; continue }
        $e = Fresh
        MutatePak { param($b) $b[$at] = $b[$at] -bxor 0x40; , $b }
        $r = Launch $e @()
        $detail = $r.state; $ok = $false
        if ($r.state -eq "시작") { $detail = McpText "console_exec" @{ command = "pak.verify" }; $ok = $detail -match "실패 1개" -and $detail -match "해시가 맞지 않음" }
        Check ("데이터 바이트 변경 검출 (위치 $at)") $ok $detail
        StopGame $r
    }
    # 묶음 파일 대신 원본 content 폴더 (바꿔치기)
    $e = Fresh
    Remove-Item (Join-Path $tmp "content.cepak")
    Copy-Item (Join-Path $Project "Content") (Join-Path $tmp "content") -Recurse
    CheckRefused "묶음 파일 삭제 + 원본 content 폴더" (Launch $e @()) "묶음 파일이 없음"
    # game.json 변경 (시작 씬·설정 바꿔치기)
    $e = Fresh
    $gj = Join-Path $tmp "game.json"
    [IO.File]::WriteAllText($gj, ([IO.File]::ReadAllText($gj) -replace '"startScene"\s*:\s*"[^"]*"', '"startScene": "../fake.scene"'))
    CheckRefused "game.json 변경" (Launch $e @()) "game.json"
    # 키 없는 다른 빌드 실행 파일
    $unkeyed = Join-Path $BuildBin "Release\ce_game.exe"
    if (Test-Path $unkeyed) {
        $e = Fresh
        Copy-Item $unkeyed $e -Force
        CheckRefused "키 없는 다른 실행 파일" (Launch $e @()) "키가 없어"
    }
    # 원본 파일로 우회 불가: 바꾼 씬·셰이더를 디스크에 두고 (1) 정상 경로 (2) '..' 섞인 경로 (3) 묶음 밖 외부 경로
    $e = Fresh
    New-Item -ItemType Directory (Join-Path $tmp "content/scenes"), (Join-Path $tmp "shaders"), (Join-Path $tmp "ext") -Force | Out-Null
    $fake = '{"format":"CustomEngine.Scene","version":1,"name":"Fake","objects":[]}'
    foreach ($f in @("content/scenes/Demo2D.scene", "ext/Fake.scene")) { [IO.File]::WriteAllText((Join-Path $tmp $f), $fake) }
    Get-ChildItem (Join-Path $Project "..\..\build\bin\Release\shaders") -File -ErrorAction SilentlyContinue | Select-Object -First 3 | ForEach-Object { [IO.File]::WriteAllBytes((Join-Path $tmp "shaders\$($_.Name)"), [byte[]](1, 2, 3)) }
    $sceneCases = @(
        @{ name = "정상 경로 (디스크에 바꾼 씬)"; path = (Join-Path $tmp "content\scenes\Demo2D.scene"); want = "Demo2D" },
        @{ name = "'..' 섞인 경로"; path = (Join-Path $tmp "content\x\..\scenes\Demo2D.scene"); want = "Demo2D" },
        @{ name = "묶음 밖 외부 씬 (무시하고 시작 씬)"; path = (Join-Path $tmp "ext\Fake.scene"); want = "" }
    )
    foreach ($c in $sceneCases) {
        $r = Launch $e @("--scene", $c.path)
        $detail = $r.state; $ok = $false
        if ($r.state -eq "시작") {
            $st = GameState
            $ok = $st.scene -ne "Fake" -and $st.objects -gt 0 -and (-not $c.want -or $st.scene -eq $c.want)
            $detail = "씬 $($st.scene), 오브젝트 $($st.objects) (디스크 셰이더도 바뀐 상태)"
        }
        Check ("원본 파일로 우회 불가: " + $c.name) $ok $detail
        StopGame $r
    }

    # F. 다시 패키징: 같은 입력이면 같은 파일 / 다른 빌드 묶음 파일 바꿔치기 거부 / 배치 유지(패치 차분) / 조각 저장
    #   배치는 기준 배치(<프로젝트>/PakLayout, 없으면 처음 패키징 때 생김)를 이어 쓰고, 시험 빌드는 기준을 바꾸지 않는다.
    #   항목별 위치는 마지막 결과 배치(Saved/PakLayout/*.last.json)로 확인한다
    if ($Repack) {
        $proj = (EditorMcp project_get '{}') | ConvertFrom-Json
        $want = (($Project -replace '\\', '/').TrimEnd('/') + "/content").ToLower()
        if (($proj.contentDir -replace '\\', '/').ToLower() -ne $want) { throw "에디터에 열린 프로젝트가 다름: $($proj.contentDir)" }
        $layoutName = "$($gameJson.gameName)-windows-Development"
        $baseline = Join-Path $Project "PakLayout\$layoutName.json"
        $lastLayout = Join-Path $Project "Saved\PakLayout\$layoutName.last.json"
        function RepackWait {
            $before = (Get-Item $pak).LastWriteTimeUtc
            EditorMcp project_package '{"platform":"windows","level":"Development"}' | Out-Null
            $deadline = (Get-Date).AddMinutes(15)
            do { Start-Sleep 5; $s = (EditorMcp project_package_status '{}') | ConvertFrom-Json } while ($s.running -and (Get-Date) -lt $deadline)
            if ($s.running -or -not $s.succeeded) { throw "다시 패키징 실패: $($s.status)" }
            if ((Get-Item $pak).LastWriteTimeUtc -le $before) { throw "묶음 파일이 새로 만들어지지 않음" }
            return $s.status
        }
        # 경로 → 위치 (마지막 결과 배치)
        function Offsets { $m = @{}; foreach ($f in (Get-Content $lastLayout -Raw -Encoding utf8 | ConvertFrom-Json).files) { $m[$f.p] = [int64]$f.o }; return $m }
        # 1MB 블록 비교 (Steam 등은 파일을 약 1MB 블록으로 나눠 같은 블록을 다시 받지 않는다): 바뀐 블록 수 / 전체 블록 수
        function BlockDiff([byte[]]$a, [byte[]]$b) {
            $bs = 1MB; $n = [Math]::Ceiling([Math]::Max($a.Length, $b.Length) / $bs); $d = 0
            for ($k = 0; $k -lt $n; $k++) {
                $s = $k * $bs; $la = [Math]::Max(0, [Math]::Min($bs, $a.Length - $s)); $lb = [Math]::Max(0, [Math]::Min($bs, $b.Length - $s))
                if ($la -ne $lb) { $d++; continue }
                if (-not [Linq.Enumerable]::SequenceEqual([ArraySegment[byte]]::new($a, $s, $la), [ArraySegment[byte]]::new($b, $s, $lb))) { $d++ }
            }
            return @{ changed = $d; total = $n }
        }
        $old = [IO.File]::ReadAllBytes($pak)
        RepackWait | Out-Null
        Check "기준 배치 파일 있음" (Test-Path $baseline) $baseline
        $baselineText = Get-Content $baseline -Raw -Encoding utf8
        $new = [IO.File]::ReadAllBytes($pak)
        $same = $old.Length -eq $new.Length -and [Linq.Enumerable]::SequenceEqual($old, $new)
        Check "다시 묶어도 묶음 파일 전체 동일 (같은 입력 → 같은 바이트)" $same ("{0:N0} / {1:N0} 바이트" -f $old.Length, $new.Length)
        $off0 = Offsets
        # 파일 하나(game.json) 바꾼 빌드: 다른 파일 위치는 그대로
        $ver = $gameJson.version
        EditorMcp project_set '{"properties":{"version":"9.9.9-pak-test"}}' | Out-Null
        try { RepackWait | Out-Null } finally { EditorMcp project_set ('{"properties":{"version":"' + $ver + '"}}') | Out-Null }
        $chg = [IO.File]::ReadAllBytes($pak)
        $otherPak = Join-Path $env:TEMP "ce_pak_other.cepak"
        Copy-Item $pak $otherPak -Force
        $off1 = Offsets
        $moved = @($off0.Keys | Where-Object { $_ -ne "game.json" -and $off1[$_] -ne $off0[$_] })
        $bd = BlockDiff $new $chg
        Check "game.json 한 파일 변경: 다른 파일 위치 그대로" ($moved.Count -eq 0 -and $off1.Count -eq $off0.Count) ("옮겨진 파일 {0}개 / {1}, 바뀐 1MB 블록 {2} / {3}" -f $moved.Count, $off0.Count, $bd.changed, $bd.total)
        RepackWait | Out-Null # 원래 버전으로
        $base = [IO.File]::ReadAllBytes($pak)
        Check "원래 버전으로 되돌리면 처음과 같은 묶음 파일" ($base.Length -eq $old.Length -and [Linq.Enumerable]::SequenceEqual($old, $base))
        # 다른 빌드(버전만 다름)의 정상 서명된 묶음 파일을 이 실행 파일 옆에 두면 거부
        $e = Fresh
        Copy-Item $otherPak (Join-Path $tmp "content.cepak") -Force
        CheckRefused "다른 빌드 묶음 파일로 바꿔치기" (Launch $e @()) "짝인 묶음 파일이 아님"
        Remove-Item $otherPak -Force
        $baseIndex = [int64][BitConverter]::ToUInt64($base, 16)
        # 새 파일 추가: 경로순 맨 앞 파일(경로순으로 채우면 뒤 파일이 전부 밀린다) + 압축 안 되는 3MB 파일(조각 저장)
        $addDir = Join-Path $Project "Content\AAA_PakLayoutTest"
        New-Item -ItemType Directory $addDir -Force | Out-Null
        try {
            [IO.File]::WriteAllText((Join-Path $addDir "aaa_first.txt"), ("pak layout test " * 200))
            $rnd = [byte[]]::new(3MB); [Random]::new(1234).NextBytes($rnd); [IO.File]::WriteAllBytes((Join-Path $addDir "stream.bin"), $rnd)
            $status = RepackWait
            $add = [IO.File]::ReadAllBytes($pak)
            $addIndex = [int64][BitConverter]::ToUInt64($add, 16)
            $off2 = Offsets
            $moved = @($off0.Keys | Where-Object { $off2[$_] -ne $off0[$_] })
            $bd = BlockDiff $base $add
            Check "새 파일 2개 추가: 기존 파일 위치 그대로 (새 파일은 빈자리·끝에)" ($moved.Count -eq 0 -and $off2.Count -eq $off0.Count + 2) ("옮겨진 파일 {0}개, 바뀐 1MB 블록 {1} / {2} (새 데이터 {3:N0}바이트)" -f $moved.Count, $bd.changed, $bd.total, ($addIndex - $baseIndex))
            Check "시험 빌드는 기준 배치를 바꾸지 않음" ((Get-Content $baseline -Raw -Encoding utf8) -eq $baselineText) $status
            # 조각 저장 파일: 부분 읽기 검증 + 조각 하나 변조 검출
            $e = Fresh
            $r = Launch $e @()
            $detail = $r.state; $ok = $false
            if ($r.state -eq "시작") { $detail = McpText "console_exec" @{ command = "pak.verify" }; $ok = ($detail -match "실패 0개") -and ($detail -match "조각 저장 [1-9]") }
            Check "조각 저장 파일 전체·부분 읽기 검증" $ok $detail
            StopGame $r
            $streamAt = $off2["content/AAA_PakLayoutTest/stream.bin"]
            $spot = $streamAt + 4096 + 70000 # 조각표(48바이트 × 조각 수) 뒤 데이터의 두 번째 조각 안
            $e = Fresh
            MutatePak { param($b) $b[$spot] = $b[$spot] -bxor 0x40; , $b }
            $r = Launch $e @()
            $detail = $r.state; $ok = $false
            if ($r.state -eq "시작") { $detail = McpText "console_exec" @{ command = "pak.verify" }; $ok = ($detail -match "실패 1개") -and ($detail -match "stream\.bin") -and ($detail -match "조각") }
            Check "조각 저장 파일의 바이트 변경 검출 (위치 $spot)" $ok $detail
            StopGame $r
        } finally {
            Remove-Item $addDir -Recurse -Force -ErrorAction SilentlyContinue
        }
        RepackWait | Out-Null # 추가 파일을 뺀 원래 콘텐츠로
        $fin = [IO.File]::ReadAllBytes($pak)
        Check "추가 파일을 빼면 처음과 같은 묶음 파일 (기준 배치 기준)" ($fin.Length -eq $old.Length -and [Linq.Enumerable]::SequenceEqual($old, $fin)) ("{0:N0} 바이트" -f $fin.Length)
    }
}
finally {
    foreach ($p in $script:procs) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    Remove-Item Env:CE_NO_DIALOGS -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
    if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }
}

if ($script:fail -eq 0) { Write-Output "모두 통과" } else { Write-Output "실패 $script:fail 건"; exit 1 }
