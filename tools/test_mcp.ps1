# Cloud build: talks to the packaged Claude server the way Claude does.
$out = Join-Path $env:RUNNER_TEMP 'mcp sounds'
$meta = '"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}'
$folder = $out | ConvertTo-Json
$lines = @(
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"test","version":"1"}}}'
  '{"jsonrpc":"2.0","method":"notifications/initialized"}'
  '{"jsonrpc":"2.0","id":2,"method":"server/discover","params":{' + $meta + '}}'
  '{"jsonrpc":"2.0","id":3,"method":"tools/list","params":{' + $meta + '}}'
  '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"make_engine_sound","arguments":{"engine":"GM LS (V8)","sound":"overrun","rpm":4000,"seconds":2,"folder":' + $folder + '}}}'
  '{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"make_engine_sound","arguments":{"custom_engine":{"layout":"flat","cylinders":4,"liters":2.5,"cam":"race"},"sound":"idle","seconds":2,"folder":' + $folder + ',"file_name":"..\\boxer idle"}}}'
  '{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"make_engine_sound","arguments":{"engine":"GM LS (V8)","sound":"wide_open","rpm":20000,"seconds":1,"folder":' + $folder + '}}}'
  '{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"make_engine_sound","arguments":{"engine":"GM LS (V8)","sound":"idle","folder":"relative"}}}'
  '{"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"make_engine_sound","arguments":{"engine":5,"sound":"idle"}}}'
  '{"jsonrpc":"2.0","id":9,"method":"ping","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"1999-01-01"}}}'
  'not json'
)

$raw = @($lines | & 'package-light\engine-sounds-light\engine-sounds-mcp.exe')
$raw | ForEach-Object { Write-Host $_ }
$r = @($raw | ForEach-Object { $_ | ConvertFrom-Json })

$script:failed = 0
function Test-That($name, $ok) {
  if ($ok) { Write-Host "[ OK ] MCP $name" } else { Write-Host "[FAIL] MCP $name"; $script:failed++ }
}
Test-That 'one reply per request' ($r.Count -eq 10)
Test-That 'older handshake' ($r[0].result.protocolVersion -eq '2025-06-18')
Test-That 'discover' ($r[1].result.supportedVersions -contains '2026-07-28' -and $r[1].result.resultType -eq 'complete')
Test-That 'tool list' ($r[2].result.tools[0].inputSchema.properties.engine.enum.Count -ge 20)
Test-That 'built-in engine' (-not $r[3].result.isError -and (Test-Path "$out\GM LS (V8) - Overrun - 4000rpm.wav"))
Test-That 'custom engine, name kept inside the folder' (-not $r[4].result.isError -and (Test-Path "$out\..-boxer idle.wav"))
Test-That 'rpm limited to redline' (-not $r[5].result.isError -and -not (Test-Path "$out\*20000rpm.wav"))
Test-That 'relative folder refused' $r[6].result.isError
Test-That 'wrong type refused' $r[7].result.isError
Test-That 'unknown protocol refused' ($r[8].error.code -eq -32022)
Test-That 'bad JSON refused' ($r[9].error.code -eq -32700)
exit $script:failed
