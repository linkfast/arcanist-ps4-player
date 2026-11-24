# Mesa's RADV (only), built from source with docker/mesa/patch-radv.py, to compile PRO'VIZ's shaders ahead for the PS4's
# GPU (GCN 2, "bonaire") on its null device — no GPU needed: tools/gnm-compile.sh. ACO is RADV's own compiler: no LLVM.
FROM ubuntu:24.04
ARG MESA_VERSION=25.2.8
ARG MESA_SHA256=097842f3e49d996868b38688db87b006f7d4541e93ce86d2f341d8b3e7be7c93
# Mesa 25.2 wants Meson 1.4 or newer (Ubuntu 24.04 has 1.3): Meson from PyPI, pinned.
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl xz-utils python3 python3-pip python3-mako python3-yaml python3-packaging ninja-build pkg-config \
      gcc g++ libdrm-dev libelf-dev zlib1g-dev libexpat1-dev libzstd-dev bison flex glslang-tools spirv-tools \
      libvulkan-dev libvulkan1 \
 && rm -rf /var/lib/apt/lists/* \
 && pip3 install --break-system-packages --no-cache-dir meson==1.5.2
RUN curl -sSfL -o /tmp/mesa.tar.xz https://archive.mesa3d.org/mesa-${MESA_VERSION}.tar.xz \
 && echo "${MESA_SHA256}  /tmp/mesa.tar.xz" | sha256sum -c - \
 && tar -xJf /tmp/mesa.tar.xz -C /tmp && rm /tmp/mesa.tar.xz
COPY patch-radv.py /tmp/patch-radv.py
RUN python3 /tmp/patch-radv.py /tmp/mesa-${MESA_VERSION} \
 && cd /tmp/mesa-${MESA_VERSION} \
 && (meson setup build --prefix=/opt/mesa -Dbuildtype=release -Dvulkan-drivers=amd -Dgallium-drivers= -Dplatforms= \
      -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled \
      -Dvideo-codecs= -Dvulkan-layers= -Dtools= >/tmp/meson.log 2>&1 || (tail -40 /tmp/meson.log; exit 1)) \
 && (ninja -C build install >/tmp/ninja.log 2>&1 || (tail -60 /tmp/ninja.log; exit 1)) \
 && cd / && rm -rf /tmp/mesa-${MESA_VERSION}
ENV VK_ICD_FILENAMES=/opt/mesa/share/vulkan/icd.d/radeon_icd.x86_64.json RADV_FORCE_FAMILY=bonaire \
    MESA_SHADER_CACHE_DISABLE=1 RADV_DEBUG=nocache
