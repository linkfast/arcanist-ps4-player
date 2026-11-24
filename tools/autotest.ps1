# Drives the real app in shadPS4 with a script of made-up input (src/autotest.h has the commands): puts the script in the
# emulator's /data (user\data\arcanist\autotest.txt next to shadPS4.exe), runs build/pkg, captures the window whenever
# the script says "mark <name>" (build/autotest/<name>.png), and prints the script's log when it quits. The script file
# is removed afterwards, so the app runs normally again. ${NAME} in a script is the variable NAME from .env.
#   ./tools/autotest.ps1 -Script tests/autotest/signin.txt
param(
    [Parameter(Mandatory)][string]$Script,
    [int]$TimeoutSeconds = 300,
    [string]$ShadPS4 = ""
)
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "env.ps1")
$root = Split-Path $PSScriptRoot
if (-not $ShadPS4) { $ShadPS4 = if ($env:SHADPS4) { $env:SHADPS4 } else { (Get-Command shadPS4.exe).Source } }
$emuDir = Split-Path $ShadPS4
$data = Join-Path $emuDir "user\data\arcanist"
$out = Join-Path $root "build\autotest"
New-Item -ItemType Directory -Force $data, $out | Out-Null
Remove-Item "$out\*.png", "$data\mark-*", "$data\ack-*", "$data\autotest.log", "$data\trace.log" -ErrorAction SilentlyContinue

# The script with plain line ends and no BOM (the app reads it with fgets).
$text = (Get-Content -Raw $Script) -replace "`r`n", "`n"
$names = [regex]::Matches($text, '\$\{(\w+)\}') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique
$missing = @($names | Where-Object { -not [Environment]::GetEnvironmentVariable($_) })
if ($missing.Count) { throw "Set $($missing -join ', ') in .env (see .env.example) for $Script" }
foreach ($n in $names) { $text = $text.Replace("`${$n}", [Environment]::GetEnvironmentVariable($n)) }
[IO.File]::WriteAllText((Join-Path $data "autotest.txt"), $text, (New-Object Text.UTF8Encoding $false))

$eboot = Join-Path $root "build\pkg\eboot.bin"
Get-Process shadPS4 -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $ShadPS4 } | Stop-Process
$p = Start-Process $ShadPS4 -ArgumentList @("-g", "`"$eboot`"") -PassThru -WorkingDirectory $emuDir
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
$taken = @{}
try {
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
        foreach ($m in Get-ChildItem "$data\mark-*" -ErrorAction SilentlyContinue) {
            $name = $m.Name.Substring(5)
            if ($taken[$name]) { continue }
            $taken[$name] = $true
            # A moment for the frame the mark asked for.
            Start-Sleep -Milliseconds 400
            try {
                $p.Refresh()
                & (Join-Path $PSScriptRoot "capture-window.ps1") -ProcessId $p.Id -Out (Join-Path $out "$name.png")
                Write-Host "captured $name"
            } catch { Write-Host "no capture of ${name}: $_" }
            # The app waits for this before going on.
            New-Item -ItemType File -Force (Join-Path $data "ack-$name") | Out-Null
        }
        if (Test-Path "$data\autotest.log") {
            if ((Get-Content "$data\autotest.log" -Tail 1) -like "quit*") { break }
        }
        Start-Sleep -Milliseconds 200
    }
} finally {
    Start-Sleep -Seconds 1
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -ErrorAction SilentlyContinue }
    Remove-Item (Join-Path $data "autotest.txt"), "$data\mark-*", "$data\ack-*" -ErrorAction SilentlyContinue
    $log = Join-Path $emuDir "user\log\shad_log.txt"
    if (Test-Path $log) { Copy-Item $log (Join-Path $root "build\shadps4.log") -Force }
}
$log = Join-Path $data "autotest.log"
if (Test-Path $log) { Get-Content $log } else { Write-Host "no log" }
