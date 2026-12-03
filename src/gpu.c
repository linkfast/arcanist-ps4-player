// See gpu.h. Register numbers and fields are the Sea Islands (CIK) ones from AMD's public documentation, as Mesa
// (radeonsi) and shadPS4 name them; the PS4's GPU is that family.
#include "gpu.h"

#include <orbis/GnmDriver.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <string.h>

#include "log.h"
#include "shaders.h"

// --- PM4 -------------------------------------------------------------------------------------------------------------

#define OP_NOP 0x10
#define OP_INDEX_TYPE 0x2A
#define OP_DRAW_INDEX_AUTO 0x2D
#define OP_NUM_INSTANCES 0x2F
#define OP_EVENT_WRITE 0x46
#define OP_EVENT_WRITE_EOP 0x47
#define OP_ACQUIRE_MEM 0x58
#define OP_SET_CONTEXT_REG 0x69
#define OP_SET_SH_REG 0x76
#define OP_SET_UCONFIG_REG 0x79

#define CONTEXT_BASE 0xA000
#define SH_BASE 0x2C00
#define UCONFIG_BASE 0xC000

// Context registers.
#define DB_RENDER_CONTROL 0xA000
#define DB_Z_INFO 0xA010
#define DB_STENCIL_INFO 0xA011
#define PA_SC_SCREEN_SCISSOR_TL 0xA00C
#define PA_SC_WINDOW_OFFSET 0xA080
#define PA_SC_WINDOW_SCISSOR_TL 0xA081
#define PA_SC_CLIPRECT_RULE 0xA083
#define CB_TARGET_MASK 0xA08E
#define CB_SHADER_MASK 0xA08F
#define PA_SC_GENERIC_SCISSOR_TL 0xA090
#define PA_SC_VPORT_SCISSOR_0_TL 0xA094
#define PA_SC_VPORT_ZMIN_0 0xA0B4
#define PA_CL_VPORT_XSCALE 0xA10F
#define SPI_PS_INPUT_CNTL_0 0xA191
#define SPI_VS_OUT_CONFIG 0xA1B1
#define SPI_PS_INPUT_ENA 0xA1B3
#define SPI_PS_INPUT_ADDR 0xA1B4
#define SPI_INTERP_CONTROL_0 0xA1B5
#define SPI_PS_IN_CONTROL 0xA1B6
#define SPI_BARYC_CNTL 0xA1B8
#define SPI_SHADER_POS_FORMAT 0xA1C3
#define SPI_SHADER_Z_FORMAT 0xA1C4
#define SPI_SHADER_COL_FORMAT 0xA1C5
#define CB_BLEND0_CONTROL 0xA1E0
#define DB_DEPTH_CONTROL 0xA200
#define CB_COLOR_CONTROL 0xA202
#define DB_SHADER_CONTROL 0xA203
#define PA_CL_CLIP_CNTL 0xA204
#define PA_SU_SC_MODE_CNTL 0xA205
#define PA_CL_VTE_CNTL 0xA206
#define PA_CL_VS_OUT_CNTL 0xA207
#define PA_SC_MODE_CNTL_0 0xA292
#define VGT_GS_MODE 0xA290
#define VGT_SHADER_STAGES_EN 0xA2D5
#define PA_SC_AA_CONFIG 0xA2F8
#define PA_SU_VTX_CNTL 0xA2F9
#define PA_CL_GB_VERT_CLIP_ADJ 0xA2FA
#define PA_SC_AA_MASK_X0Y0_X1Y0 0xA30E
#define CB_COLOR0_BASE 0xA318
// SH registers.
#define SPI_SHADER_PGM_LO_PS 0x2C08
#define SPI_SHADER_USER_DATA_PS_0 0x2C0C
#define SPI_SHADER_PGM_LO_VS 0x2C48
#define SPI_SHADER_USER_DATA_VS_0 0x2C4C
// Uconfig.
#define VGT_PRIMITIVE_TYPE 0xC242

#define CMD_DWORDS (1u << 20)       // 4 MiB of commands a frame (PRO'VIZ's too)
#define VERTEX_BYTES (16u << 20)    // 16 MiB of vertices a frame (800k)
#define FLIP_PACKET_DWORDS 64

static struct {
    Video *video;
    uint32_t *cmd;
    uint32_t used;
    uint8_t *vertices;
    uint32_t vertices_used; // in vertices
    volatile uint64_t *label;
    uint64_t frame;
    uint64_t vs, ps;     // GPU addresses of the programs
    GpuImage screens[VIDEO_BUFFERS];
    GpuImage white;
    GpuImage *target;
    int failed;
    uint8_t *arena; // this frame's memory inside the 4 GiB window at GPU_ARENA_VA
    uint32_t arena_used;
} G;

// PRO'VIZ's programs reach their uniforms and descriptors through 32-bit pointers whose high half is fixed when they are
// compiled (RADV_ADDRESS32_HI in tools/gnm-compile.sh): that memory lives in a window mapped at this address.
#define GPU_ARENA_VA 0x400000000ull
#define ARENA_BYTES (64u << 20)

static inline uint32_t f2u(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static inline void emit(uint32_t v)
{
    if (G.used < CMD_DWORDS - FLIP_PACKET_DWORDS - 16)
        G.cmd[G.used++] = v;
    else
        G.failed = 1;
}

static inline void packet(uint32_t op, uint32_t body)
{
    emit(0xC0000000u | ((body - 1) & 0x3FFF) << 16 | op << 8);
}

static void set_regs(uint32_t op, uint32_t base, uint32_t reg, const uint32_t *v, uint32_t n)
{
    packet(op, n + 1);
    emit(reg - base);
    for (uint32_t i = 0; i < n; i++)
        emit(v[i]);
}

static void ctx(uint32_t reg, uint32_t v) { set_regs(OP_SET_CONTEXT_REG, CONTEXT_BASE, reg, &v, 1); }
static void ctxn(uint32_t reg, const uint32_t *v, uint32_t n) { set_regs(OP_SET_CONTEXT_REG, CONTEXT_BASE, reg, v, n); }
static void shn(uint32_t reg, const uint32_t *v, uint32_t n) { set_regs(OP_SET_SH_REG, SH_BASE, reg, v, n); }
static void uconfig(uint32_t reg, uint32_t v) { set_regs(OP_SET_UCONFIG_REG, UCONFIG_BASE, reg, &v, 1); }

// --- Programs ---------------------------------------------------------------------------------------------------------

// The footer shadPS4 looks for after a program (Sony's tools write it; the GPU never reads it): "OrbShdr", the length,
// a hash it caches the translation by. A program starts with `s_mov_b32 vcc_hi, <n>` saying where the footer is.
typedef struct __attribute__((packed)) {
    uint8_t signature[7];
    uint8_t version;
    uint32_t bits; // pssl_or_cg:1 cached:1 type:4 source_type:2 length:24
    uint8_t chunk_usage_base_offset_in_dw;
    uint8_t num_input_usage_slots;
    uint8_t flags;
    uint8_t reserved3;
    uint64_t shader_hash;
    uint32_t crc32;
} BinaryInfo;

static uint64_t load_program(const uint32_t *code, uint32_t dwords, uint64_t hash)
{
    uint32_t body = 2 + dwords;
    if (body & 1)
        body++; // the footer sits at an even dword
    uint32_t total = body * 4 + sizeof(BinaryInfo);
    uint32_t *mem = video_alloc(total, 0x10000);
    if (!mem)
        return 0;
    memset(mem, 0, total);
    mem[0] = 0xBEEB03FFu; // s_mov_b32 vcc_hi, literal
    mem[1] = body / 2 - 1;
    memcpy(mem + 2, code, dwords * 4);
    if (2 + dwords < body)
        mem[2 + dwords] = 0xBF800000u; // s_nop 0
    BinaryInfo *info = (BinaryInfo *)(mem + body);
    memcpy(info->signature, "OrbShdr", 7);
    info->version = 1;
    info->bits = (body * 4) << 8;
    info->shader_hash = hash;
    return (uint64_t)(uintptr_t)mem;
}

// --- The heap -------------------------------------------------------------------------------------------------------
// One block of direct memory, handed out first-fit; the bookkeeping lives in ordinary memory (the block is
// write-combined: slow to read from the CPU).

#define HEAP_BYTES (768ull << 20)
#define HEAP_SPANS 8192

typedef struct {
    uint64_t at, size;
} Span;

static struct {
    uint8_t *base;
    Span free[HEAP_SPANS];
    int free_count;
    Span used[HEAP_SPANS];
    int used_count;
} H;

static int heap_init(void)
{
    H.base = video_alloc(HEAP_BYTES, 0x200000);
    if (!H.base)
        return -1;
    H.free[0] = (Span){0, HEAP_BYTES};
    H.free_count = 1;
    H.used_count = 0;
    return 0;
}

void *gpu_mem_alloc(uint64_t size, uint64_t align)
{
    if (align < 256)
        align = 256;
    size = (size + 255) & ~255ull;
    for (int i = 0; i < H.free_count; i++) {
        Span f = H.free[i];
        uint64_t at = (f.at + align - 1) & ~(align - 1);
        if (at + size > f.at + f.size)
            continue;
        if (H.used_count >= HEAP_SPANS || H.free_count + 1 >= HEAP_SPANS)
            break;
        // What is left before and after the piece stays free.
        uint64_t before = at - f.at, after = f.at + f.size - (at + size);
        if (before && after) {
            memmove(&H.free[i + 2], &H.free[i + 1], (size_t)(H.free_count - i - 1) * sizeof(Span));
            H.free[i] = (Span){f.at, before};
            H.free[i + 1] = (Span){at + size, after};
            H.free_count++;
        } else if (before) {
            H.free[i] = (Span){f.at, before};
        } else if (after) {
            H.free[i] = (Span){at + size, after};
        } else {
            memmove(&H.free[i], &H.free[i + 1], (size_t)(H.free_count - i - 1) * sizeof(Span));
            H.free_count--;
        }
        H.used[H.used_count++] = (Span){at, size};
        return H.base + at;
    }
    app_log("gpu: heap full (%llu bytes asked)", (unsigned long long)size);
    return NULL;
}

void gpu_mem_free(void *p)
{
    if (!p)
        return;
    uint64_t at = (uint64_t)((uint8_t *)p - H.base);
    int u = -1;
    for (int i = H.used_count - 1; i >= 0; i--)
        if (H.used[i].at == at) {
            u = i;
            break;
        }
    if (u < 0)
        return;
    Span s = H.used[u];
    H.used[u] = H.used[--H.used_count];
    // Back into the sorted free list, joined with its neighbours.
    int i = 0;
    while (i < H.free_count && H.free[i].at < s.at)
        i++;
    int join_prev = i > 0 && H.free[i - 1].at + H.free[i - 1].size == s.at;
    int join_next = i < H.free_count && s.at + s.size == H.free[i].at;
    if (join_prev && join_next) {
        H.free[i - 1].size += s.size + H.free[i].size;
        memmove(&H.free[i], &H.free[i + 1], (size_t)(H.free_count - i - 1) * sizeof(Span));
        H.free_count--;
    } else if (join_prev) {
        H.free[i - 1].size += s.size;
    } else if (join_next) {
        H.free[i].at = s.at;
        H.free[i].size += s.size;
    } else if (H.free_count < HEAP_SPANS) {
        memmove(&H.free[i + 1], &H.free[i], (size_t)(H.free_count - i) * sizeof(Span));
        H.free[i] = s;
        H.free_count++;
    }
}

// --- Resources --------------------------------------------------------------------------------------------------------

// T#: a 2D RGBA8 picture, linear (tile mode 8, "display linear aligned").
static void image_desc(uint32_t t[8], const GpuImage *img)
{
    uint64_t a = (uint64_t)(uintptr_t)img->mem >> 8;
    t[0] = (uint32_t)a;
    t[1] = (uint32_t)(a >> 32) & 0xFF;
    t[1] |= 10u << 20; // DATA_FORMAT 8_8_8_8 (NUM_FORMAT UNORM = 0)
    t[2] = (img->width - 1) | (img->height - 1) << 14;
    // DST_SEL: X=4 Y=5 Z=6 W=7; a B, G, R, A picture reads red from Z.
    uint32_t sx = img->bgra ? 6 : 4, sz = img->bgra ? 4 : 6;
    t[3] = sx | 5u << 3 | sz << 6 | 7u << 9 | 8u << 20 /* TILING_INDEX */ | 9u << 28 /* TYPE 2D */;
    t[4] = (img->pitch - 1) << 13;
    t[5] = 0;
    t[6] = 0;
    t[7] = 0;
}

// S#: clamped, bilinear.
static void sampler_desc(uint32_t s[4], int linear)
{
    s[0] = 2u | 2u << 3 | 2u << 6; // CLAMP_X/Y/Z: last texel
    s[1] = 0;
    s[2] = linear ? (1u << 20 | 1u << 22) : 0; // XY_MAG_FILTER, XY_MIN_FILTER bilinear
    s[3] = 0;
}

// V#: the frame's vertices from `first`, 20 bytes each.
static void vertex_desc(uint32_t v[4], uint32_t first, uint32_t count)
{
    uint64_t a = (uint64_t)(uintptr_t)(G.vertices + (uint64_t)first * sizeof(GpuVertex));
    v[0] = (uint32_t)a;
    v[1] = ((uint32_t)(a >> 32) & 0xFFFF) | (uint32_t)sizeof(GpuVertex) << 16;
    v[2] = count;
    // DST_SEL XYZW, NUM_FORMAT FLOAT (7), DATA_FORMAT 32 (4): a valid format, or loads give 0.
    v[3] = 4u | 5u << 3 | 6u << 6 | 7u << 9 | 7u << 12 | 4u << 15;
}

int gpu_image_create(GpuImage *img, uint32_t width, uint32_t height)
{
    memset(img, 0, sizeof *img);
    img->width = width;
    img->height = height;
    img->pitch = (width + 63) & ~63u;
    uint64_t size = (uint64_t)img->pitch * height * 4;
    img->mem = gpu_mem_alloc(size, 0x100);
    if (!img->mem)
        return -1;
    memset(img->mem, 0, size);
    return 0;
}

void gpu_image_free(GpuImage *img)
{
    gpu_mem_free(img->mem);
    img->mem = NULL;
}

GpuImage *gpu_screen(void) { return &G.screens[G.video->current]; }
GpuImage *gpu_previous(void) { return &G.screens[(G.video->current + VIDEO_BUFFERS - 1) % VIDEO_BUFFERS]; }

static int arena_init(void)
{
    off_t phys = 0;
    int rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), ARENA_BYTES, 0x200000, 3, &phys);
    if (rc < 0) {
        app_log("gpu: arena: AllocateDirectMemory 0x%08x", rc);
        return -1;
    }
    void *addr = (void *)(uintptr_t)GPU_ARENA_VA;
    // 0x10: at exactly that address (MAP_FIXED).
    rc = sceKernelMapDirectMemory(&addr, ARENA_BYTES, 0x33, 0x10, phys, 0x200000);
    if (rc < 0 || (uintptr_t)addr != GPU_ARENA_VA) {
        app_log("gpu: arena: MapDirectMemory at 0x%llx: 0x%08x (got %p)", (unsigned long long)GPU_ARENA_VA, rc, addr);
        return -1;
    }
    G.arena = addr;
    return 0;
}

uint32_t *gpu_commands(uint32_t n)
{
    if (G.used + n >= CMD_DWORDS - FLIP_PACKET_DWORDS - 16) {
        G.failed = 1;
        return NULL;
    }
    uint32_t *c = G.cmd + G.used;
    G.used += n;
    return c;
}

void *gpu_arena(uint32_t bytes, uint32_t align)
{
    if (!G.arena)
        return NULL;
    uint32_t at = (G.arena_used + align - 1) & ~(align - 1);
    if (at + bytes > ARENA_BYTES) {
        G.failed = 1;
        return NULL;
    }
    G.arena_used = at + bytes;
    return G.arena + at;
}

int gpu_init(Video *video)
{
    memset(&G, 0, sizeof G);
    G.video = video;
    if (heap_init() != 0)
        return -1;
    if (arena_init() != 0)
        app_log("gpu: no arena: PRO'VIZ's full shows can't draw");
    G.cmd = video_alloc(CMD_DWORDS * 4, 0x10000);
    G.vertices = video_alloc(VERTEX_BYTES, 0x10000);
    G.label = video_alloc(0x10000, 0x10000);
    if (!G.cmd || !G.vertices || !G.label)
        return -1;
    *G.label = 0;
    G.vs = load_program(shader_vs, sizeof shader_vs / 4, 0xA7C0A1157E700001ull);
    G.ps = load_program(shader_ps, sizeof shader_ps / 4, 0xA7C0A1157E700003ull);
    if (!G.vs || !G.ps)
        return -1;
    for (int i = 0; i < VIDEO_BUFFERS; i++) {
        G.screens[i].mem = video->buffer[i];
        G.screens[i].width = VIDEO_W;
        G.screens[i].height = VIDEO_H;
        G.screens[i].pitch = VIDEO_W;
        G.screens[i].bgra = 1;
    }
    if (gpu_image_create(&G.white, 64, 1) != 0)
        return -1;
    memset(G.white.mem, 0xFF, 64 * 4);
    app_log("gpu: GNM ready (vs at 0x%llx, ps at 0x%llx)", (unsigned long long)G.vs, (unsigned long long)G.ps);
    return 0;
}

// --- Frame ------------------------------------------------------------------------------------------------------------

static void static_state(void)
{
    // No depth or stencil.
    ctx(DB_RENDER_CONTROL, 0);
    ctx(DB_Z_INFO, 0);
    ctx(DB_STENCIL_INFO, 0);
    ctx(DB_DEPTH_CONTROL, 0);
    ctx(DB_SHADER_CONTROL, 0);
    // Rasterizer: no culling, D3D clip space, pixel centers at .5, one sample.
    ctx(PA_SU_SC_MODE_CNTL, 0);
    ctx(PA_CL_CLIP_CNTL, 1u << 19 /* DX_CLIP_SPACE_DEF */);
    ctx(PA_CL_VTE_CNTL, 0x3Fu | 1u << 10 /* VTX_W0_FMT */);
    ctx(PA_CL_VS_OUT_CNTL, 0);
    ctx(PA_SU_VTX_CNTL, 1u | 2u << 1 | 5u << 3);
    uint32_t gb[4] = {f2u(1.0f), f2u(1.0f), f2u(1.0f), f2u(1.0f)};
    ctxn(PA_CL_GB_VERT_CLIP_ADJ, gb, 4);
    ctx(PA_SC_MODE_CNTL_0, 0);
    ctx(PA_SC_AA_CONFIG, 0);
    uint32_t aa[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    ctxn(PA_SC_AA_MASK_X0Y0_X1Y0, aa, 2);
    ctx(PA_SC_CLIPRECT_RULE, 0xFFFF);
    ctx(PA_SC_WINDOW_OFFSET, 0);
    // VS + PS only.
    ctx(VGT_SHADER_STAGES_EN, 0);
    ctx(VGT_GS_MODE, 0);
    uconfig(VGT_PRIMITIVE_TYPE, 4 /* DI_PT_TRILIST */);
    packet(OP_INDEX_TYPE, 1);
    emit(0);
    packet(OP_NUM_INSTANCES, 1);
    emit(1);
    // Shader interface: two parameters (uv, color), position as 4 floats, color out as 4 floats.
    ctx(SPI_VS_OUT_CONFIG, 1u << 1);
    ctx(SPI_SHADER_POS_FORMAT, 4);
    ctx(SPI_SHADER_Z_FORMAT, 0);
    ctx(SPI_SHADER_COL_FORMAT, 4 /* FP16_ABGR */);
    ctx(SPI_PS_INPUT_ENA, 1u << 1 /* PERSP_CENTER */);
    ctx(SPI_PS_INPUT_ADDR, 1u << 1);
    ctx(SPI_INTERP_CONTROL_0, 0);
    ctx(SPI_PS_IN_CONTROL, 2 /* NUM_INTERP */);
    ctx(SPI_BARYC_CNTL, 0);
    uint32_t inputs[2] = {0, 1};
    ctxn(SPI_PS_INPUT_CNTL_0, inputs, 2);
    ctx(CB_TARGET_MASK, 0xF);
    ctx(CB_SHADER_MASK, 0xF);
    ctx(CB_COLOR_CONTROL, 1u << 4 /* MODE NORMAL */ | 0xCCu << 16 /* ROP3 copy */);
    // Programs. RSRC1: VGPRS = (n-1)/4, SGPRS = (n-1)/8, FLOAT_MODE 0xC0, DX10_CLAMP. RSRC2: USER_SGPR.
    uint32_t vs[4] = {(uint32_t)(G.vs >> 8), (uint32_t)(G.vs >> 40), 2u | 1u << 6 | 0xC0u << 12 | 1u << 21, 8u << 1};
    shn(SPI_SHADER_PGM_LO_VS, vs, 4);
    uint32_t ps[4] = {(uint32_t)(G.ps >> 8), (uint32_t)(G.ps >> 40), 2u | 2u << 6 | 0xC0u << 12 | 1u << 21, 14u << 1};
    shn(SPI_SHADER_PGM_LO_PS, ps, 4);
}

void gpu_restore_state(void)
{
    static_state();
    if (G.target)
        gpu_target(G.target);
}

void gpu_begin_frame(void)
{
    G.arena_used = 0;
    G.used = 0;
    G.vertices_used = 0;
    G.failed = 0;
    G.target = NULL;
    G.used += sceGnmDrawInitDefaultHardwareState350(G.cmd, 256);
    // The CPU wrote this frame's vertices and pictures: drop what the GPU's caches hold.
    packet(OP_ACQUIRE_MEM, 6);
    emit(1u << 22 | 1u << 23 | 1u << 27 | 1u << 29); // TCL1, TC, SH_KCACHE, SH_ICACHE
    emit(0xFFFFFFFFu);
    emit(0);
    emit(0);
    emit(0);
    emit(10);
    static_state();
}

GpuVertex *gpu_vertices(uint32_t n, uint32_t *first)
{
    if ((uint64_t)(G.vertices_used + n) * sizeof(GpuVertex) > VERTEX_BYTES) {
        G.failed = 1;
        return NULL;
    }
    *first = G.vertices_used;
    G.vertices_used += n;
    return (GpuVertex *)(G.vertices + (uint64_t)*first * sizeof(GpuVertex));
}

void gpu_target(GpuImage *t)
{
    G.target = t;
    uint64_t base = (uint64_t)(uintptr_t)t->mem >> 8;
    uint32_t cb[13];
    cb[0] = (uint32_t)base;                            // BASE
    cb[1] = t->pitch / 8 - 1;                          // PITCH: TILE_MAX
    cb[2] = t->pitch * t->height / 64 - 1;             // SLICE: TILE_MAX
    cb[3] = 0;                                         // VIEW
    cb[4] = 0xAu << 2 | (t->bgra ? 1u : 0u) << 11 | 1u << 15 | 1u << 17; // INFO: FORMAT 8_8_8_8, UNORM, COMP_SWAP (ALT for B, G, R, A), BLEND_CLAMP, SIMPLE_FLOAT (blending on UNORM needs both on real hardware)
    cb[5] = 8;                                         // ATTRIB: TILE_MODE_INDEX linear aligned
    cb[6] = 0;                                         // (DCC)
    cb[7] = 0;                                         // CMASK
    cb[8] = 0;                                         // CMASK_SLICE
    cb[9] = 0;                                         // FMASK
    cb[10] = 0;                                        // FMASK_SLICE
    cb[11] = 0;                                        // CLEAR_WORD0
    cb[12] = 0;                                        // CLEAR_WORD1
    ctxn(CB_COLOR0_BASE, cb, 13);
    // Gnm follows the CB registers with a NOP holding the target's size; shadPS4 reads it (the GPU skips it).
    emit(0xC0001000u);
    emit(t->width | t->height << 16);
    uint32_t wh = t->width | t->height << 16;
    uint32_t screen[2] = {0, wh};
    ctxn(PA_SC_SCREEN_SCISSOR_TL, screen, 2);
    uint32_t window[2] = {1u << 31, wh};
    ctxn(PA_SC_WINDOW_SCISSOR_TL, window, 2);
    ctxn(PA_SC_GENERIC_SCISSOR_TL, window, 2);
    ctxn(PA_SC_VPORT_SCISSOR_0_TL, window, 2);
    uint32_t z[2] = {f2u(0.0f), f2u(1.0f)};
    ctxn(PA_SC_VPORT_ZMIN_0, z, 2);
    uint32_t vp[6] = {f2u(t->width * 0.5f), f2u(t->width * 0.5f), f2u(t->height * -0.5f), f2u(t->height * 0.5f),
                      f2u(1.0f), f2u(0.0f)};
    ctxn(PA_CL_VPORT_XSCALE, vp, 6);
}

void gpu_scissor(int x, int y, int w, int h)
{
    if (!G.target)
        return;
    int x1 = x + w, y1 = y + h;
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    x1 = x1 > (int)G.target->width ? (int)G.target->width : x1;
    y1 = y1 > (int)G.target->height ? (int)G.target->height : y1;
    if (x1 <= x || y1 <= y)
        x1 = x + 1, y1 = y + 1;
    uint32_t r[2] = {1u << 31 | (uint32_t)x | (uint32_t)y << 16, (uint32_t)x1 | (uint32_t)y1 << 16};
    ctxn(PA_SC_GENERIC_SCISSOR_TL, r, 2);
}

void gpu_scissor_off(void)
{
    if (G.target)
        gpu_scissor(0, 0, (int)G.target->width, (int)G.target->height);
}

static uint32_t blend_control(int blend)
{
    // SRCBLEND[4:0] COMB_FCN[7:5] DESTBLEND[12:8], the same for alpha [28:16], ENABLE[30].
    // Factors: ZERO 0, ONE 1, SRC_ALPHA 4, ONE_MINUS_SRC_ALPHA 5. Functions: ADD 0, DST_MINUS_SRC 4.
    uint32_t src, fn, dst;
    switch (blend) {
    case GPU_ADD: src = 1, fn = 0, dst = 1; break;
    case GPU_ALPHA: src = 4, fn = 0, dst = 5; break;
    case GPU_SUBTRACT: src = 1, fn = 4, dst = 1; break;
    case GPU_PREMULTIPLIED: src = 1, fn = 0, dst = 5; break;
    default: return 0;
    }
    uint32_t c = src | fn << 5 | dst << 8;
    return c | c << 16 | 1u << 30;
}

void gpu_draw(const GpuImage *source, int blend, float color_scale, float alpha_scale, uint32_t first, uint32_t count)
{
    if (!G.target || count < 3)
        return;
    const GpuImage *src = source ? source : &G.white;
    ctx(CB_BLEND0_CONTROL, blend_control(blend));
    uint32_t vs_user[8];
    vertex_desc(vs_user, first, count);
    vs_user[4] = f2u(2.0f / G.target->width);
    vs_user[5] = f2u(-2.0f / G.target->height);
    vs_user[6] = f2u(1.0f / src->width);
    vs_user[7] = f2u(1.0f / src->height);
    shn(SPI_SHADER_USER_DATA_VS_0, vs_user, 8);
    uint32_t ps_user[14];
    image_desc(ps_user, src);
    sampler_desc(ps_user + 8, source != NULL && !source->nearest);
    ps_user[12] = f2u(color_scale);
    ps_user[13] = f2u(alpha_scale);
    shn(SPI_SHADER_USER_DATA_PS_0, ps_user, 14);
    packet(OP_DRAW_INDEX_AUTO, 2);
    emit(count - count % 3);
    emit(2 /* SOURCE_SELECT auto index */);
}

void gpu_clear(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (!G.target)
        return;
    uint32_t first;
    GpuVertex *v = gpu_vertices(6, &first);
    if (!v)
        return;
    float w = (float)G.target->width, h = (float)G.target->height;
    const float xy[6][2] = {{0, 0}, {w, 0}, {0, h}, {w, 0}, {w, h}, {0, h}};
    for (int i = 0; i < 6; i++)
        v[i] = (GpuVertex){xy[i][0], xy[i][1], 0, 0, {r, g, b, a}};
    gpu_draw(NULL, GPU_OPAQUE, 1.0f / 255, 1.0f / 255, first, 6);
}

void gpu_barrier(void)
{
    // Write the color caches back (CACHE_FLUSH_AND_INV_EVENT), then wait for them and invalidate the texture caches.
    packet(OP_EVENT_WRITE, 1);
    emit(0x16);
    packet(OP_ACQUIRE_MEM, 6);
    emit(1u << 6 | 1u << 22 | 1u << 23 | 1u << 25); // CB0_DEST_BASE, TCL1, TC, CB
    emit(0xFFFFFFFFu);
    emit(0);
    emit(0);
    emit(0);
    emit(10);
}

void gpu_end_frame(void)
{
    G.frame++;
    // When everything is drawn and written back: the frame's number in the label.
    uint64_t label = (uint64_t)(uintptr_t)G.label;
    packet(OP_EVENT_WRITE_EOP, 5);
    emit(0x14 | 5u << 8); // CACHE_FLUSH_AND_INV_TS_EVENT, index 5
    emit((uint32_t)label);
    emit(((uint32_t)(label >> 32) & 0xFFFF) | 1u << 29); // DATA_SEL: 32 bits
    emit((uint32_t)G.frame);
    emit(0);
    // The flip request the driver fills in (the last 64 dwords of the buffer).
    uint32_t *flip = G.cmd + G.used;
    memset(flip, 0, FLIP_PACKET_DWORDS * 4);
    flip[0] = 0xC03E1000u; // NOP, 63 dwords
    flip[1] = 0x68750777u; // "prepare flip"
    G.used += FLIP_PACKET_DWORDS;
    if (G.failed)
        app_log("gpu: frame %llu ran out of command or vertex room", (unsigned long long)G.frame);

    video_wait_buffer(G.video, G.video->current);
    void *dcb[1] = {G.cmd};
    uint32_t size[1] = {G.used * 4};
    int rc = sceGnmSubmitAndFlipCommandBuffers(1, dcb, size, NULL, NULL, (uint32_t)G.video->handle,
                                               (uint32_t)G.video->current, ORBIS_VIDEO_OUT_FLIP_VSYNC, G.frame);
    if (rc != 0)
        app_log("gpu: SubmitAndFlip failed 0x%08x", rc);
    sceGnmSubmitDone();
    // Until the GPU is done and the frame is on screen (then the other buffer and this frame's memory are free).
    for (int spins = 0; *G.label < G.frame && spins < 200000; spins++)
        sceKernelUsleep(50);
    video_wait_flip(G.video, G.frame);
    G.video->current = (G.video->current + 1) % VIDEO_BUFFERS;
}
