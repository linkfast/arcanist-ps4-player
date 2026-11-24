#!/bin/sh
# Builds build/libps4viz.a for the PS4's Jaguar inside the arcanist-ps4-dev image (see build.ps1): a custom target
# (rust/x86_64-ps4-orbis.json, std built from source), and on the host the self-test (build/selftest-host.txt, to compare
# with what the console logs).
set -e
cd /src/rust/ps4viz
export CARGO_TARGET_DIR=/src/build/rust
cargo build --release --bins
cargo build -Zbuild-std=std,panic_abort -Zjson-target-spec --release --lib --target /src/rust/x86_64-ps4-orbis.json
cp "$CARGO_TARGET_DIR/x86_64-ps4-orbis/release/libps4viz.a" /src/build/libps4viz.a
"$CARGO_TARGET_DIR/release/selftest-host" > /src/build/selftest-host.txt
cat /src/build/selftest-host.txt
