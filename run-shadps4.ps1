# Runs build/pkg (./build.ps1) in shadPS4. shadPS4's data lives in its folder's "user" directory (portable mode): the
# app's /data is user\data there, its log user\log\shad_log.txt; this script copies that log to build\shadps4.log.
param(
    [string]$ShadPS4 = "",
    # Seconds to let it run before closing it (0: until it is closed).
    [int]$Seconds = 0,
    # With -Seconds: also a picture of the window every this many seconds, into build\shots\shadps4-N.png.
    [int]$ShotEvery = 0
)
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
. (Join-Path $root "tools\env.ps1")
if (-not $ShadPS4) { $ShadPS4 = if ($env:SHADPS4) { $env:SHADPS4 } else { (Get-Command shadPS4.exe).Source } }
$dir = Split-Path $ShadPS4
New-Item -ItemType Directory -Force (Join-Path $dir "user") | Out-Null
$eboot = Join-Path $root "build\pkg\eboot.bin"
if (-not (Test-Path $eboot)) { throw "No build: run ./build.ps1 first" }

$p = Start-Process -FilePath $ShadPS4 -ArgumentList @("-g", "`"$eboot`"") -WorkingDirectory $dir -PassThru
if ($Seconds -gt 0) {
    $shots = Join-Path $root "build\shots"
    if ($ShotEvery -gt 0) { New-Item -ItemType Directory -Force $shots | Out-Null }
    $n = 0
    $start = Get-Date
    while (-not $p.HasExited -and ((Get-Date) - $start).TotalSeconds -lt $Seconds) {
        Start-Sleep -Milliseconds 500
        if ($ShotEvery -gt 0 -and ((Get-Date) - $start).TotalSeconds -ge ($n + 1) * $ShotEvery) {
            $n++
            $p.Refresh()
            try { & (Join-Path $root "tools\capture-window.ps1") -ProcessId $p.Id -Out (Join-Path $shots "shadps4-$n.png") } catch { Write-Warning $_ }
        }
    }
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
} else {
    $p.WaitForExit()
}
$log = Join-Path $dir "user\log\shad_log.txt"
if (Test-Path $log) { Copy-Item $log (Join-Path $root "build\shadps4.log") -Force }
