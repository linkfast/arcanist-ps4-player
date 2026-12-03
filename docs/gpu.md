# The GPU: GNM without Sony's tools

The PS4's GPU (Liverpool: AMD GCN 2, the Sea Islands family) is driven directly: `src/gpu.c` writes PM4 command
buffers itself and hands them to `libSceGnmDriver` (in every firmware) with `sceGnmSubmitAndFlipCommandBuffers`.
Shaders are GCN machine code assembled by LLVM's own AMDGPU assembler (`tools/build-shaders.sh`:
`llvm-mc -arch=amdgcn -mcpu=bonaire`). Nothing of Sony's SDK, PSSL compiler or Piglet's shader compiler is used.

## One pipeline

Everything (the screens, text, covers, PRO'VIZ's GS lists) is triangles of 20-byte vertices — x, y (pixels), u, v
(pixels of the source), RGBA bytes — the layout of `proviz::gs::Vertex`:

- `src/shaders/vs.s`: reads the vertex from a buffer (V# in user SGPRs, indexed by the vertex id), pixels → clip
  space, u/v → normalized.
- `src/shaders/ps.s`: the source picture (a white texel when untextured) × the vertex color × a scale (1/255, or 1/128
  for the GS's "128 = 1.0" modulate).
- Blends: opaque, add, alpha, subtract (Cd − Cs), premultiplied.
- Render targets and textures are linear (tile mode 8, display linear aligned), RGBA8; the screen buffers are B, G, R, A
  (the video out's A8R8G8B8).

Each frame: `sceGnmDrawInitDefaultHardwareState350`, caches invalidated (the CPU wrote vertices and pictures), state,
draws; a barrier (CB flush, TC invalidate) before a picture drawn this frame is sampled; an end-of-pipe label; the
prepare-flip packet; submit and flip; the CPU waits for the flip.

## What the console needs (shadPS4 does not care)

- The render target sets `BLEND_CLAMP` and `SIMPLE_FLOAT` (`CB_COLOR0_INFO`).
- The pixel shader exports `FP16_ABGR` (compressed). With `32_ABGR` into an 8-bit target, blended pixels come out
  garbled (green fills, yellow text, vertical stripes).
- The package carries `sce_module/libc.prx`, `libSceFios2.prx` and `sce_sys/about/right.sprx` (from OpenOrbis), or
  firmware 11.00 says the data is corrupted.

## What shadPS4 needs (harmless on the console)

- Each program starts with `s_mov_b32 vcc_hi, <n>` (`0xBEEB03FF`) saying where the "OrbShdr" footer is, and carries that
  footer (length, a hash shadPS4 caches its translation by).
- The CB_COLOR0 registers are followed by a NOP holding the target's size (`0xC0001000`, `w | h << 16`).
- The command buffer ends with Gnm's 64-dword prepare-flip NOP (`0xC03E1000`, `0x68750777`), which the driver fills in.

## PRO'VIZ in full: its own programs on GNM

U4 EX in full and HighPulse draw with PRO'VIZ's own GLSL, compiled ahead into GCN 2 code by an open compiler — Mesa's
RADV/ACO, on its null device (no GPU needed), built from source in `docker/mesa` — and drawn by PRO'VIZ's GNM backend
(linkfast-proviz's `gnm` feature: `src/u4ex/gnm.rs`, `native/gnm/u4ex_gnm.c`, `src/ps4.rs`), whose commands go into this
app's command buffer (`src/gnm_host.c`).

The build (`build.ps1`):
1. `rust/ps4viz`'s `dump-gnm-shaders` writes every program as Vulkan GLSL (`proviz::u4ex::gnm_glsl`): the vertex shaders
   read their own vertices from a storage buffer as uniforms describe them, so one compiled program serves every vertex
   layout the renderer draws it with.
2. `tools/gnm-compile.sh` (image `arcanist-ps4-mesa`): glslang → SPIR-V → RADV → `build/gen/gnm_programs.bin` (the
   code and, per program, where RADV put each argument and the registers it wants), carried in the ELF.

`docker/mesa/patch-radv.py` changes RADV for this:
- it writes each shader's code and arguments (`RADV_PS4_DUMP`);
- 32-bit pointers' high half (`RADV_ADDRESS32_HI`; the app maps the frame's arena at `0x4_0000_0000`, `src/gpu.c`)
  comes from an argument right after the descriptor set's pointer instead of a constant — shadPS4 only follows pointers
  built from arguments or memory, and reads each as two user data registers in a row (the backend also writes the high
  half after the push area's pointer, past what the GPU loads);
- `ford(a, b)` becomes two `v_cmp_eq` (shadPS4 has no `v_cmp_o`).

Should the full show fail to start, the GS lists (above) take its place.
