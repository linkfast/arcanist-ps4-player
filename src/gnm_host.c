// What PRO'VIZ's GNM backend (linkfast-proviz's native/gnm/u4ex_gnm.c, built into this app) asks of the app: GPU memory,
// this frame's memory in the window its programs' 32-bit pointers reach, room in the frame's command buffer, and its
// programs compiled ahead (build/gen/gnm_programs.bin, tools/gnm-compile.sh), carried in the ELF.
#include <orbis/libkernel.h>
#include <stdint.h>

#include "gpu.h"
#include "u4ex_gnm.h"

__asm__(".section .rodata\n"
        ".balign 256\n"
        ".global gnm_programs\n"
        "gnm_programs:\n"
        ".incbin \"build/gen/gnm_programs.bin\"\n"
        ".global gnm_programs_end\n"
        "gnm_programs_end:\n"
        ".text\n");
extern const uint32_t gnm_programs[], gnm_programs_end[];

void *u4n_host_alloc(uint64_t bytes, uint64_t align) { return gpu_mem_alloc(bytes, align); }

void u4n_host_free(void *p) { gpu_mem_free(p); }

void *u4n_host_arena(uint32_t bytes, uint32_t align) { return gpu_arena(bytes, align); }

uint32_t *u4n_host_commands(uint32_t dwords) { return gpu_commands(dwords); }

const uint32_t *u4n_host_programs(uint32_t *bytes)
{
    *bytes = (uint32_t)((const uint8_t *)gnm_programs_end - (const uint8_t *)gnm_programs);
    return gnm_programs;
}

uint64_t u4n_host_now_us(void) { return sceKernelGetProcessTime(); }
