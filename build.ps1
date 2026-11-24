# Builds the app in Docker (Docker Desktop must be running): PRO'VIZ for the PS4 (Rust, rust/build-ps4viz.sh), the GPU's
# shaders (tools/build-shaders.sh) and then the C program with the OpenOrbis toolchain (Makefile): build/pkg/ (what
# shadPS4 runs) and build/IV0000-ARCP40001_00-ARCANISTPLAYER00.pkg (the fPKG for a console with GoldHEN).
# The image (docker/Dockerfile) is built the first time.
param(
    [string]$Image = "arcanist-ps4-dev",
    # The linkfast-proviz repository (PRO'VIZ is one crate for every platform; it is used, never copied): PROVIZ_PATH
    # in .env, else ..\linkfast-proviz.
    [string]$ProvizPath = "",
    [string]$Version = "0.0.0-dev",
    # Extra C defines, e.g. -Define TOUR (tour mode) or AUTOTEST.
    [string[]]$Define = @(),
    [switch]$Clean
)
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
. (Join-Path $root "tools\env.ps1")
if (-not $ProvizPath) { $ProvizPath = if ($env:PROVIZ_PATH) { $env:PROVIZ_PATH } else { Join-Path (Split-Path $root) "linkfast-proviz" } }
if (-not (Test-Path "$ProvizPath\Cargo.toml")) { throw "linkfast-proviz not found at $ProvizPath (use -ProvizPath)" }

docker image inspect $Image *> $null
if ($LASTEXITCODE -ne 0) {
    docker build -t $Image "$root\docker"
    if ($LASTEXITCODE -ne 0) { throw "Image build failed" }
}

$cleanFirst = if ($Clean) { "make clean && " } else { "" }
$defs = ($Define | ForEach-Object { "-D$_" }) -join " "
# PRO'VIZ's programs for the GPU: their GLSL (rust/ps4viz's dump-gnm-shaders), then compiled by Mesa's RADV in its own image
# (docker/mesa, built the first time).
docker image inspect arcanist-ps4-mesa *> $null
if ($LASTEXITCODE -ne 0) {
    docker build -t arcanist-ps4-mesa "$root\docker\mesa"
    if ($LASTEXITCODE -ne 0) { throw "Mesa image build failed" }
}
$steps = "${cleanFirst}sh rust/build-ps4viz.sh && (cd rust/ps4viz && CARGO_TARGET_DIR=/src/build/rust cargo run -q --release --bin dump-gnm-shaders -- /src/build/gnm)"
docker run --rm -v "${root}:/src" -v "${ProvizPath}:/deps/linkfast-proviz:ro" -v arcanist-ps4-cargo:/root/.cargo/registry `
    -w /src $Image sh -c $steps
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
docker run --rm -v "${root}:/src" -w /src arcanist-ps4-mesa sh tools/gnm-compile.sh
if ($LASTEXITCODE -ne 0) { throw "Compiling PRO'VIZ's programs failed ($LASTEXITCODE)" }
$steps = "sh tools/build-shaders.sh && make -j8 APP_VERSION=$Version EXTRA_CFLAGS='$defs'"
docker run --rm -v "${root}:/src" -v "${ProvizPath}:/deps/linkfast-proviz:ro" -v arcanist-ps4-cargo:/root/.cargo/registry `
    -w /src $Image sh -c $steps
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
Write-Host "Built $root\build\pkg (shadPS4) and the .pkg in $root\build"
