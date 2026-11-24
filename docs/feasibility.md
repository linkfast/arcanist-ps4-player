# Feasibility: Arcanist Player for PS4 (and PS5)

Status: phase 0, 2026-11-23.

## What is already proven

- **Build** (`docker/Dockerfile`, image `arcanist-ps4-dev`): the OpenOrbis PS4 Toolchain v0.5.4 (open source: clang/lld
  18, OpenOrbis' musl and libc++, `create-fself`, `create-gp4`, `PkgTool.Core`) builds the toolchain's own sample into a
  `.pkg` (fPKG) inside Docker. `PkgTool.Core` is a self-contained .NET Core 3.0 program: it needs OpenSSL 1.1, copied
  from an Ubuntu 20.04 stage.
- **Rust / PRO'VIZ**: the linkfast-proviz crate builds for the console with a custom target,
  `rust/x86_64-ps4-orbis.json` (x86-64, `cpu = btver2` — the Jaguar —, PIC for OpenOrbis' `-pie` link, std through std's
  "zkvm" platform layer over OpenOrbis' musl, as on the Wii U), with `-Zbuild-std`. No engine change was needed.

## The GPU (the hard part)

The PS4's GPU is GCN (Liverpool, Sea Islands / gfx7 class). The routes:

| Route | What it needs | Verdict |
|---|---|---|
| Piglet (`libScePigletv2VSH`, GLES 2 in the firmware) compiling GLSL at run time | `libSceShaccVSH.sprx`, Sony's compiler: not on retail firmwares, only on devkits; homebrew that uses it copies it from other releases | **No**: a Sony binary we would have to distribute or tell users to fetch |
| Piglet with precompiled shader binaries (`glShaderBinary`) | binaries made by Piglet's own compiler (ioQuake3-PS4 captured them on a console that had ShaccVSH; no open compiler for Piglet's container is known) | **No** for the same reason |
| Piglet with `libScePrecompiledShaders` (the firmware's own few shaders, what the OpenOrbis piglet sample uses) | nothing extra | Only a couple of fixed texture shaders: not enough for PRO'VIZ |
| **GNM directly** (`libSceGnmDriver`, in every firmware, stubs in OpenOrbis): our own PM4 command buffers, our own GCN shaders assembled with LLVM's open AMDGPU assembler (`llvm-mc -triple=amdgcn -mcpu=gfx700`, already in the image), memory from `sceKernelAllocateDirectMemory`, flips through `sceVideoOut` | Writing the GPU setup (registers, render targets, shader resources) by hand from AMD's public Sea Islands documentation and Mesa's register headers | **Yes — chosen.** Fully open, no Sony binaries; it is also what shadPS4 emulates best (it is how games drive the GPU) |

Plan for PRO'VIZ on GNM, in steps:

1. **`proviz::gs` lists** (as on the PS2/PSP/Vita): a couple of hand-written GCN shaders (textured / coloured triangles)
   draw HighPulse and U4 EX's GS version, and the app's UI. Quick and certain.
2. **Full PRO'VIZ (near-desktop U4 EX and HighPulse)**: PRO'VIZ's own GLSL compiled ahead of time to GCN machine code by
   an open compiler — Mesa's ACO (RADV, which takes the SPIR-V that linkfast-proviz already has in `src/u4ex/spv`) run
   for a gfx7 chip with no GPU present, its code reassembled with `llvm-mc` — and a GNM backend in linkfast-proviz
   (behind a `gnm` feature, like `gx2` for the Wii U) that sets up resources the way that code expects. This is the
   research part; step 1 keeps the app working meanwhile.

## The rest of the app

Audio: `sceAudioOut` (48 kHz stereo s16 ports). Network: `libSceNet` sockets (stubs in OpenOrbis) for HTTP to the
Arcanist on the LAN; HTTPS later with mbedTLS (open) rather than the system's ssl/http modules. Pad: `scePad`
(DualShock 4; on the PS5 the DualSense through the PS4 compatibility layer). Text input: `sceImeDialog`. Decoding: dr_mp3 /
dr_flac as on the Vita; anything else converted to MP3 by the server. 1080p UI (the PS4's video out is 1920×1080).

## PS5

Two kinds of homebrew exist:
- **PS4 fPKGs in backward compatibility** (etaHEN on an exploitable PS5): the PS4 build as it is. GNM and the PS4 GPU
  path run under the PS5's compatibility mode. **The practical first PS5 target**: same package, nothing to port.
- **Native PS5 ELF payloads** (ps5-payload-sdk, open source, loaded by etaHEN's ELF loader) and native titles
  (ps5link-sdk): the GPU is RDNA 2 behind Sony's private AGC interface; the only open work so far (ps5link-sdk) hand-writes
  shaders in RDNA 2 assembly with `llvm-mc` and borrows a vertex shader from another project. A native PS5 PRO'VIZ is
  possible later by the same approach as step 2 above (Mesa can compile for RDNA 2 too), but it is a second backend.
  Not before the PS4 build works on a PS5.

## Testing

- shadPS4 (PS4 emulator, open source) is not in `C:\emu` yet. Latest stable: v0.21.0 (2026-10-30),
  `shadps4-win64-sdl-0.21.0.zip`, ~32 MB, from github.com/shadps4-emu/shadPS4. Its networking is partial: the Arcanist
  part may need the real console.
- No PS5 emulator exists: the PS5 needs the real console.
