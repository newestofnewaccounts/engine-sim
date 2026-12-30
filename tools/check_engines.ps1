# Cloud build: runs the engine checks in 4 parts side by side. Each part gets its
# own copy of the app folder because loading an engine writes a session file.
$parts = 4
$source = Resolve-Path "package\$env:PACKAGE"
$running = foreach ($i in 0..($parts - 1)) {
  $folder = Join-Path $env:RUNNER_TEMP "check$i"
  New-Item -ItemType Directory -Force "$folder\bin" | Out-Null
  Copy-Item "$source\assets", "$source\es" $folder -Recurse
  Copy-Item build\Release\engine-sim-check.exe, "$source\bin\*.dll" "$folder\bin"
  Start-Process "$folder\bin\engine-sim-check.exe" "summary.md $i $parts" -WorkingDirectory "$folder\bin" -RedirectStandardOutput "$folder\log.txt" -NoNewWindow -PassThru
}
# Reading Handle now keeps the exit code available after the process ends
$running | ForEach-Object { $null = $_.Handle }
$running | Wait-Process

$failed = 0
$log = foreach ($i in 0..($parts - 1)) {
  $folder = Join-Path $env:RUNNER_TEMP "check$i"
  "===== part $i, exit code $($running[$i].ExitCode)"
  Get-Content "$folder\log.txt"
  if ($running[$i].ExitCode -ne 0) { $failed++ }
  if (Test-Path "$folder\bin\summary.md") { Get-Content "$folder\bin\summary.md" | Add-Content $env:GITHUB_STEP_SUMMARY }
}
$log | Tee-Object -FilePath "$env:RUNNER_TEMP\engine-check.txt"
exit $failed
