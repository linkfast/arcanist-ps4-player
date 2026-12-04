# Arcanist Player for PS4: the OpenOrbis PS4 Toolchain (open source: clang/lld 18, musl + libc++ forks, create-fself,
# create-gp4, PkgTool.Core for the fPKG), LLVM's own AMDGPU assembler for the GPU's GCN shaders, and Rust nightly with its
# sources (pinned, the same toolchain the other players use) to build PRO'VIZ for x86-64 Orbis with -Zbuild-std.
FROM debian:bookworm-slim AS rust
ARG RUST_TOOLCHAIN=nightly-2026-11-13
RUN apt-get update && apt-get install -y --no-install-recommends curl ca-certificates gcc libc6-dev  && rm -rf /var/lib/apt/lists/*  && curl -sSfL https://sh.rustup.rs | sh -s -- -y --profile minimal --default-toolchain ${RUST_TOOLCHAIN}       --component rust-src,llvm-tools

# PkgTool.Core is a self-contained .NET Core 3.0 program: it needs OpenSSL 1.1, which Ubuntu 24.04 no longer has.
FROM ubuntu:20.04 AS ssl
RUN apt-get update && apt-get install -y --no-install-recommends libssl1.1 && rm -rf /var/lib/apt/lists/*

FROM ubuntu:24.04
ARG OO_VERSION=v0.5.4
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl git make cmake python3 python3-pil file xxd \
      clang-18 lld-18 llvm-18 gcc libc6-dev \
 && rm -rf /var/lib/apt/lists/* \
 && for t in clang clang++ ld.lld llvm-mc llvm-objcopy llvm-objdump llvm-readelf llvm-ar llvm-nm; do ln -sf /usr/bin/$t-18 /usr/local/bin/$t; done \
 && ln -sf /usr/bin/ld.lld-18 /usr/local/bin/ld.lld
# The toolchain release (pinned).
RUN mkdir -p /opt/oo && curl -sSfL https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/${OO_VERSION}/toolchain-llvm-18.tar.gz \
    | tar -xz -C /opt/oo \
 && d=$(dirname $(find /opt/oo -name create-fself -type f | head -1)) && echo "$d" > /opt/oo/bindir && chmod +x $d/* || true
COPY --from=ssl /usr/lib/x86_64-linux-gnu/libssl.so.1.1 /usr/lib/x86_64-linux-gnu/libcrypto.so.1.1 /usr/lib/x86_64-linux-gnu/
ENV DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 OO_PS4_TOOLCHAIN=/opt/oo/OpenOrbis/PS4Toolchain
COPY --from=rust /root/.cargo /root/.cargo
COPY --from=rust /root/.rustup /root/.rustup
ENV PATH="/root/.cargo/bin:${PATH}"
