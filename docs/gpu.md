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

## What shadPS4 needs (harmless on the console)

- Each program starts with `s_mov_b32 vcc_hi, <n>` (`0xBEEB03FF`) saying where the "OrbShdr" footer is, and carries that
  footer (length, a hash shadPS4 caches its translation by).
- The CB_COLOR0 registers are followed by a NOP holding the target's size (`0xC0001000`, `w | h << 16`).
- The command buffer ends with Gnm's 64-dword prepare-flip NOP (`0xC03E1000`, `0x68750777`), which the driver fills in.

## Next: PRO'VIZ's own shaders

The full U4 EX (near desktop) needs PRO'VIZ's GLSL compiled ahead to GCN code by an open compiler (Mesa's ACO for a
gfx7 chip, reassembled with llvm-mc) and a GNM backend in linkfast-proviz (feature `gnm`) — see `feasibility.md`.
