param(
    [Parameter(Mandatory = $true)][string]$Tool,
    [string]$ArgsJson = "{}",
    [int]$Port = 8765,
    [string]$SaveImage = ""
)
# CustomEngine 에디터 MCP 도구 호출 (테스트·스크립트용). 예:
#   tools/mcp/mcp_call.ps1 editor_get_state
#   tools/mcp/mcp_call.ps1 asset_import '{"paths":["C:/CustomEngine/Samples/BotShowcase/Content/source/Bot.fbx"]}'
#   tools/mcp/mcp_call.ps1 tools/list            (도구 목록)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$url = "http://127.0.0.1:$Port/mcp"
function Post($obj) {
    $body = [Text.Encoding]::UTF8.GetBytes(($obj | ConvertTo-Json -Depth 20 -Compress))
    $r = Invoke-WebRequest -Uri $url -Method Post -Body $body -ContentType "application/json; charset=utf-8" -UseBasicParsing -TimeoutSec 90
    if ($r.Content -is [byte[]]) { return [Text.Encoding]::UTF8.GetString($r.Content) }
    return [Text.Encoding]::UTF8.GetString($r.RawContentStream.ToArray())
}
Post @{ jsonrpc = "2.0"; id = 1; method = "initialize"; params = @{ protocolVersion = "2025-06-18"; capabilities = @{}; clientInfo = @{ name = "mcp_call.ps1"; version = "1" } } } | Out-Null
Post @{ jsonrpc = "2.0"; method = "notifications/initialized" } | Out-Null
if ($Tool -eq "tools/list") {
    $res = Post @{ jsonrpc = "2.0"; id = 2; method = "tools/list" } | ConvertFrom-Json
    $res.result.tools | ForEach-Object { "{0,-26} {1}" -f $_.name, $_.description }
    return
}
$argsObj = $ArgsJson | ConvertFrom-Json
$res = Post @{ jsonrpc = "2.0"; id = 2; method = "tools/call"; params = @{ name = $Tool; arguments = $argsObj } } | ConvertFrom-Json
if ($res.error) { "오류: " + $res.error.message; exit 1 }
foreach ($c in $res.result.content) {
    if ($c.type -eq "text") { $c.text }
    elseif ($c.type -eq "image" -and $SaveImage) { [IO.File]::WriteAllBytes($SaveImage, [Convert]::FromBase64String($c.data)); "이미지 저장: $SaveImage" }
    elseif ($c.type -eq "image") { "(이미지 " + $c.mimeType + ", " + $c.data.Length + " base64 글자)" }
}
if ($res.result.isError) { exit 1 }
