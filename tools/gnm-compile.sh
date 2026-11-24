#!/bin/sh
# Compiles PRO'VIZ's programs for the PS4's GPU inside the arcanist-ps4-mesa image (docker/mesa): build/gnm/*.vert/.frag
# (rust/ps4viz's dump-gnm-shaders) → SPIR-V (glslang) → GCN 2 code (Mesa's RADV on its null device) →
# build/gen/gnm_programs.bin, which the app carries. RADV_ADDRESS32_HI: the high half of the GPU addresses the
# programs' 32-bit pointers reach (gpu.c's U4N_ARENA_HI window).
set -e
dir=/src/build/gnm
mkdir -p /src/build/gen /tmp/radv-dump
for v in $dir/*.vert; do
    n=${v%.vert}
    glslangValidator -V --quiet --auto-map-locations -o $n.vert.spv $n.vert
    glslangValidator -V --quiet --auto-map-locations -o $n.frag.spv $n.frag
done
gcc -O2 -o /tmp/gnm-compile /src/tools/gnm-compile.c -lvulkan
RADV_PS4_DUMP=/tmp/radv-dump RADV_ADDRESS32_HI=${RADV_ADDRESS32_HI:-0x4} /tmp/gnm-compile $dir /src/build/gen/gnm_programs.bin 2>&1 \
    | grep -v "ac_compute_device_uuid"
