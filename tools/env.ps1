# Reads .env at the repository's root into this process's environment (dot-sourced by build.ps1, run-vita3k.ps1 and
# tools/autotest.ps1). KEY=VALUE lines, # starts a comment line; a variable already set in the environment wins.
# .env is not committed: copy .env.example and fill it in.
$envFile = Join-Path (Split-Path $PSScriptRoot) ".env"
if (Test-Path $envFile) {
    foreach ($line in Get-Content $envFile) {
        $l = $line.Trim()
        if (-not $l -or $l.StartsWith("#")) { continue }
        $i = $l.IndexOf("=")
        if ($i -lt 1) { continue }
        $key = $l.Substring(0, $i).Trim()
        $value = $l.Substring($i + 1).Trim().Trim('"')
        if (-not [Environment]::GetEnvironmentVariable($key)) { [Environment]::SetEnvironmentVariable($key, $value) }
    }
}

# Vita3K.exe: VITA3K, else one on the PATH.
function Find-Vita3K {
    if ($env:VITA3K) { return $env:VITA3K }
    $found = Get-Command Vita3K.exe -ErrorAction SilentlyContinue
    if ($found) { return $found.Source }
    throw "Vita3K not found: set VITA3K in .env (see .env.example) or use -Vita3K"
}
