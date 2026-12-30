# Cloud build: opens both apps and saves pictures of them, also as text in the
# log, because the look can't be checked any other way there.
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct R { public int L, T, Rt, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, int m, IntPtr w, IntPtr l);
}
'@
try { Set-DisplayResolution -Width 1920 -Height 1080 -Force -ErrorAction Stop; Start-Sleep 2 } catch { Write-Host "Resolution: $_" }
New-Item -ItemType Directory -Force screenshots | Out-Null

function Save-Picture($process, $name) {
  $process.Refresh()
  if ($process.HasExited) { Write-Host "[FAIL] $name : the app closed with code $($process.ExitCode)"; return }
  [W]::SetForegroundWindow($process.MainWindowHandle) | Out-Null
  Start-Sleep 1
  $r = New-Object W+R
  [W]::GetWindowRect($process.MainWindowHandle, [ref]$r) | Out-Null
  $w = $r.Rt - $r.L; $h = $r.B - $r.T
  if ($w -le 0 -or $h -le 0) { Write-Host "[FAIL] $name : no window"; return }
  $bitmap = New-Object System.Drawing.Bitmap $w, $h
  $g = [System.Drawing.Graphics]::FromImage($bitmap)
  $g.CopyFromScreen($r.L, $r.T, 0, 0, $bitmap.Size)
  $path = Join-Path (Resolve-Path screenshots) "$name.jpg"
  $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Jpeg)
  Write-Host "[ OK ] picture $name ${w}x$h"
  $text = [Convert]::ToBase64String([IO.File]::ReadAllBytes($path))
  for ($i = 0; $i -lt $text.Length; $i += 4000) { Write-Host "IMG|$name|$($text.Substring($i, [Math]::Min(4000, $text.Length - $i)))" }
}
function Send-Command($process, $id, $code) {
  [W]::SendMessage($process.MainWindowHandle, 0x111, [IntPtr]($id + $code * 65536), [IntPtr]::Zero) | Out-Null
}

$app = Start-Process 'package-light\engine-sounds-light\Engine Sounds.exe' -PassThru
Start-Sleep 5
Save-Picture $app 'light-start'
Send-Command $app 403 0   # other theme
Save-Picture $app 'light-glossy'
Send-Command $app 403 0
$app.Refresh()
[W]::SendMessage([W]::GetDlgItem($app.MainWindowHandle, 100), 0x186, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # LB_SETCURSEL 0
Send-Command $app 100 1   # selection changed
Send-Command $app 204 0   # Redline
Send-Command $app 400 0   # Make sound
Start-Sleep 25
Save-Picture $app 'light-builder'
Write-Host "Memory: $([math]::Round($app.WorkingSet64 / 1MB)) MB"
Get-ChildItem "$env:USERPROFILE\Music\Engine Sounds" -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "Made: $($_.Name) $($_.Length) bytes" }
if (-not $app.HasExited) { $app.Kill() }

$full = Start-Process "package\$env:PACKAGE\bin\engine-sim-app.exe" -PassThru
Start-Sleep 15
Save-Picture $full 'full-first-run'
if (-not $full.HasExited) { [System.Windows.Forms.SendKeys]::SendWait('{ESC}'); Start-Sleep 3; Save-Picture $full 'full-main' }
if (-not $full.HasExited) { $full.Kill() }
Remove-Item "package\$env:PACKAGE\bin\simple_settings.ini", "package\$env:PACKAGE\bin\error_log.log", "package\$env:PACKAGE\assets\simple_session.mr" -ErrorAction SilentlyContinue
Remove-Item 'package-light\engine-sounds-light\assets\simple_session.mr', 'package-light\engine-sounds-light\assets\error_log.log', 'package-light\engine-sounds-light\engine-sounds.ini' -ErrorAction SilentlyContinue
exit 0
