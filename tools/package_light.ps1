# Cloud build: puts the Light Edition together in package-light/engine-sounds-light
$ErrorActionPreference = 'Stop'
$light = 'package-light\engine-sounds-light'
$bundle = 'build\mcpb'
New-Item -ItemType Directory -Force $light, $bundle | Out-Null

foreach ($folder in $light, $bundle) {
  Copy-Item assets, es $folder -Recurse
  Copy-Item build\Release\engine-sounds-mcp.exe $folder
  Copy-Item LICENSE "$folder\LICENSE.txt"
  foreach ($dll in 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') {
    Copy-Item "$env:WINDIR\System32\$dll" $folder
  }
}

Copy-Item build\Release\engine-sounds-app.exe "$light\Engine Sounds.exe"
Copy-Item LIGHT-EDITION.txt "$light\README.txt"

Copy-Item tools\mcpb\manifest.json $bundle
npx --yes @anthropic-ai/mcpb pack $bundle "$light\engine-sounds.mcpb"
if ($LASTEXITCODE -ne 0) { throw 'mcpb pack failed' }

Get-ChildItem $light -Recurse -File | Measure-Object Length -Sum | ForEach-Object { "Light package: $($_.Count) files, $([math]::Round($_.Sum / 1MB, 1)) MB" }
