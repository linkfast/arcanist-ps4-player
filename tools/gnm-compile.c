// Compiles PRO'VIZ's programs (build/gnm: <name>.vert/.frag as Vulkan GLSL turned to SPIR-V, programs.txt) into GCN 2
// machine code for the PS4 with Mesa's RADV on its null device (the arcanist-ps4-mesa image, docker/mesa: RADV patched to
// write each shader's code and where its arguments are). Writes one file, gnm_programs.bin, that proviz's GNM backend
// (native/gnm/u4ex_gnm.c) reads: the layout is u4ex_gnm.h's U4nBlob.
//   gnm-compile <dir> <out.bin>      (RADV_PS4_DUMP and RADV_ADDRESS32_HI set by tools/gnm-compile.sh)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define MAGIC 0x314E4755u // "UGN1"
#define VERTEX_BINDING 9

typedef struct {
    char name[32];
    uint32_t vs_offset, vs_dwords, ps_offset, ps_dwords; // in dwords from the blob's start
    uint32_t vs_rsrc1, vs_rsrc2, ps_rsrc1, ps_rsrc2;
    int32_t vs_push, vs_set, vs_base_vertex, ps_push, ps_set; // user SGPRs, -1 when unused
    int32_t vs_hi, ps_hi;                                     // the pointers' high half (user data 12)
    uint32_t vs_user_sgprs, ps_user_sgprs;
    uint32_t spi_vs_out_config, spi_shader_pos_format, pa_cl_vs_out_cntl;
    uint32_t spi_ps_input_ena, spi_ps_input_addr, spi_ps_in_control, spi_shader_col_format, spi_shader_z_format;
    uint32_t cb_shader_mask, db_shader_control, num_inputs;
    uint32_t ps_input_cntl[32];
    uint32_t textures;
} Program;

typedef struct {
    uint32_t code[65536];
    uint32_t dwords;
    uint32_t rsrc1, rsrc2, scratch, num_vgprs, num_sgprs;
    int ud[32][2];
    int set0[2];
    uint32_t spi_vs_out_config, spi_shader_pos_format, pa_cl_vs_out_cntl;
    int param[32];
    uint32_t ena, addr, in_control, col_format, z_format, cb_mask, db_control, input_mask, num_inputs, f32_mask, explicit_mask, f16_mask;
} Dump;

static void die(const char *what, const char *more)
{
    fprintf(stderr, "gnm-compile: %s %s\n", what, more ? more : "");
    exit(1);
}

static unsigned char *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f)
        die("can't read", p);
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = malloc(*n + 1);
    if (fread(d, 1, *n, f) != *n)
        die("short read", p);
    d[*n] = 0;
    fclose(f);
    return d;
}

static void read_dump(const char *path, Dump *d)
{
    memset(d, 0, sizeof *d);
    for (int i = 0; i < 32; i++)
        d->ud[i][0] = -1, d->param[i] = -1;
    d->set0[0] = -1;
    FILE *f = fopen(path, "r");
    if (!f)
        die("no dump (is this the patched RADV?)", path);
    char key[64];
    while (fscanf(f, "%63s", key) == 1) {
        unsigned v = 0;
        if (!strcmp(key, "code")) {
            while (fscanf(f, "%x", &v) == 1 && d->dwords < 65536)
                d->code[d->dwords++] = v;
            break;
        } else if (!strcmp(key, "ud")) {
            int i, s, n;
            if (fscanf(f, "%d %d %d", &i, &s, &n) == 3 && i < 32)
                d->ud[i][0] = s, d->ud[i][1] = n;
        } else if (!strcmp(key, "set")) {
            int i, s, n;
            if (fscanf(f, "%d %d %d", &i, &s, &n) == 3 && i == 0)
                d->set0[0] = s, d->set0[1] = n;
        } else if (!strcmp(key, "param")) {
            int i, o;
            if (fscanf(f, "%d %d", &i, &o) == 2 && i < 32)
                d->param[i] = o;
        } else {
            if (fscanf(f, "%x", &v) != 1) {
                fscanf(f, "%*s");
                continue;
            }
#define K(name, field) else if (!strcmp(key, name)) d->field = v;
            if (0) {
            }
            K("rsrc1", rsrc1) K("rsrc2", rsrc2) K("scratch", scratch) K("num_vgprs", num_vgprs) K("num_sgprs", num_sgprs)
            K("spi_vs_out_config", spi_vs_out_config) K("spi_shader_pos_format", spi_shader_pos_format)
            K("pa_cl_vs_out_cntl", pa_cl_vs_out_cntl) K("spi_ps_input_ena", ena) K("spi_ps_input_addr", addr)
            K("spi_ps_in_control", in_control) K("spi_shader_col_format", col_format) K("spi_shader_z_format", z_format)
            K("cb_shader_mask", cb_mask) K("db_shader_control", db_control) K("input_mask", input_mask)
            K("num_inputs", num_inputs) K("float32_shaded_mask", f32_mask) K("explicit_shaded_mask", explicit_mask)
            K("float16_shaded_mask", f16_mask)
#undef K
        }
    }
    fclose(f);
    // The scratch counts in decimal in the dump; anything above zero means the shader spills (no scratch ring here).
}

static VkDevice dev;
static VkPipelineLayout layouts[4];
static VkRenderPass pass;

static VkShaderModule module(const char *path)
{
    size_t n;
    unsigned char *code = slurp(path, &n);
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = (uint32_t *)code};
    VkShaderModule m;
    if (vkCreateShaderModule(dev, &ci, NULL, &m) != VK_SUCCESS)
        die("bad SPIR-V", path);
    free(code);
    return m;
}

static void setup(void)
{
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS)
        die("no Vulkan", NULL);
    uint32_t n = 1;
    VkPhysicalDevice pd;
    if (vkEnumeratePhysicalDevices(inst, &n, &pd) < 0 || n == 0)
        die("no RADV device (RADV_FORCE_FAMILY?)", NULL);
    float prio = 1;
    VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q};
    if (vkCreateDevice(pd, &dci, NULL, &dev) != VK_SUCCESS)
        die("no device", NULL);
    // Set 0 as gnm.rs fills it: the uniforms (a dynamic uniform buffer), 1… textures, the vertices (a dynamic storage
    // buffer). Dynamic buffers live in RADV's push area (uniforms first, vertices next); textures in the set, 96 bytes each.
    for (uint32_t t = 0; t < 4; t++) {
        VkDescriptorSetLayoutBinding b[5];
        uint32_t nb = 0;
        b[nb++] = (VkDescriptorSetLayoutBinding){0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_ALL_GRAPHICS, NULL};
        for (uint32_t i = 0; i < t; i++)
            b[nb++] = (VkDescriptorSetLayoutBinding){1 + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, NULL};
        b[nb++] = (VkDescriptorSetLayoutBinding){VERTEX_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo dsl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nb, .pBindings = b};
        VkDescriptorSetLayout set;
        if (vkCreateDescriptorSetLayout(dev, &dsl, NULL, &set) != VK_SUCCESS)
            die("set layout", NULL);
        VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set};
        if (vkCreatePipelineLayout(dev, &pli, NULL, &layouts[t]) != VK_SUCCESS)
            die("pipeline layout", NULL);
    }
    // A half-float picture (the shows' HDR targets): the pixel shader exports 16-bit floats, which 8-bit targets take too.
    VkAttachmentDescription att[2] = {
        {0, VK_FORMAT_R16G16B16A16_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL},
        {0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL}};
    VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_GENERAL}, depth = {1, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
                                .pColorAttachments = &color, .pDepthStencilAttachment = &depth};
    VkRenderPassCreateInfo rpi = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = att, .subpassCount = 1, .pSubpasses = &sub};
    if (vkCreateRenderPass(dev, &rpi, NULL, &pass) != VK_SUCCESS)
        die("render pass", NULL);
}

static void compile(const char *dir, const char *name, uint32_t textures)
{
    char vp[512], fp[512];
    snprintf(vp, sizeof vp, "%s/%s.vert.spv", dir, name);
    snprintf(fp, sizeof fp, "%s/%s.frag.spv", dir, name);
    VkShaderModule mv = module(vp), mf = module(fp);
    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = mv, .pName = "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = mf, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport v = {0, 0, 64, 64, 0, 1};
    VkRect2D sc = {{0, 0}, {64, 64}};
    VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &v, .scissorCount = 1, .pScissors = &sc};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = 1, .depthWriteEnable = 1, .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL};
    VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xF};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba};
    VkGraphicsPipelineCreateInfo gpi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                        .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
                                        .pDepthStencilState = &ds, .pColorBlendState = &cb, .layout = layouts[textures], .renderPass = pass};
    VkPipeline pipe;
    if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe) != VK_SUCCESS)
        die("RADV didn't compile", name);
    vkDestroyPipeline(dev, pipe, NULL);
    vkDestroyShaderModule(dev, mv, NULL);
    vkDestroyShaderModule(dev, mf, NULL);
}

// SPI_PS_INPUT_CNTL_n as RADV makes it (radv_cmd_buffer.c's offset_to_ps_input): the VS's parameter slot, flat unless
// interpolated as a 32-bit float.
static uint32_t ps_input(int offset, int interpolated, int fp16)
{
    if (offset < 0)
        return 0x20u; // OFFSET 0x20, DEFAULT_VAL 0: undefined, zero
    uint32_t c = (uint32_t)offset;
    if (fp16)
        c |= 1u << 19 | 1u << 20; // FP16_INTERP_MODE, ATTR0_VALID
    else if (!interpolated)
        c |= 1u << 10; // FLAT_SHADE
    return c;
}

int main(int argc, char **argv)
{
    if (argc < 3)
        die("usage: gnm-compile <dir> <out.bin>", NULL);
    const char *dir = argv[1];
    const char *dumpdir = getenv("RADV_PS4_DUMP");
    if (!dumpdir)
        die("RADV_PS4_DUMP not set", NULL);
    setup();
    char path[512];
    snprintf(path, sizeof path, "%s/programs.txt", dir);
    FILE *list = fopen(path, "r");
    if (!list)
        die("no list", path);
    static Program programs[64];
    static uint32_t code[1 << 20];
    uint32_t count = 0, at = 0;
    char name[64];
    unsigned textures;
    static Dump vs, ps;
    while (fscanf(list, "%63s %u", name, &textures) == 2 && count < 64) {
        if (textures > 3)
            die("more than 3 textures:", name);
        compile(dir, name, textures);
        snprintf(path, sizeof path, "%s/vs.txt", dumpdir);
        read_dump(path, &vs);
        snprintf(path, sizeof path, "%s/ps.txt", dumpdir);
        read_dump(path, &ps);
        remove(path);
        snprintf(path, sizeof path, "%s/vs.txt", dumpdir);
        remove(path);
        if (vs.scratch || ps.scratch)
            die("spills to scratch (not supported):", name);
        Program *p = &programs[count++];
        memset(p, 0, sizeof *p);
        snprintf(p->name, sizeof p->name, "%s", name);
        p->textures = textures;
        // Code: 256-byte aligned for SPI_SHADER_PGM_LO (in dwords: 64), room for the shadPS4 header and footer added at load.
        at = (at + 63) & ~63u;
        p->vs_offset = at;
        p->vs_dwords = vs.dwords;
        memcpy(code + at, vs.code, vs.dwords * 4);
        at += vs.dwords;
        at = (at + 63) & ~63u;
        p->ps_offset = at;
        p->ps_dwords = ps.dwords;
        memcpy(code + at, ps.code, ps.dwords * 4);
        at += ps.dwords;
        p->vs_rsrc1 = vs.rsrc1;
        p->vs_rsrc2 = vs.rsrc2;
        p->ps_rsrc1 = ps.rsrc1;
        p->ps_rsrc2 = ps.rsrc2;
        // radv_shader_args.h: AC_UD_PUSH_CONSTANTS 1, AC_UD_VS_BASE_VERTEX_START_INSTANCE 19 (VS).
        p->vs_push = vs.ud[1][0];
        p->vs_set = vs.set0[0];
        p->vs_base_vertex = vs.ud[19][0];
        p->ps_push = ps.ud[1][0];
        p->ps_set = ps.set0[0];
        p->vs_hi = vs.ud[12][0];
        p->ps_hi = ps.ud[12][0];
        p->vs_user_sgprs = (vs.rsrc2 >> 1) & 0x1F;
        p->ps_user_sgprs = (ps.rsrc2 >> 1) & 0x1F;
        for (int i = 0; i < 32; i++) {
            if (i == 0 || i == 1 || i == 12 || i == 19)
                continue;
            if (vs.ud[i][0] >= 0 || ps.ud[i][0] >= 0) {
                char why[96];
                snprintf(why, sizeof why, "%s uses user data %d", name, i);
                die("unexpected argument:", why);
            }
        }
        p->spi_vs_out_config = vs.spi_vs_out_config;
        p->spi_shader_pos_format = vs.spi_shader_pos_format;
        p->pa_cl_vs_out_cntl = vs.pa_cl_vs_out_cntl;
        p->spi_ps_input_ena = ps.ena;
        p->spi_ps_input_addr = ps.addr;
        p->spi_ps_in_control = ps.in_control;
        p->spi_shader_col_format = ps.col_format;
        p->spi_shader_z_format = ps.z_format;
        p->cb_shader_mask = ps.cb_mask;
        p->db_shader_control = ps.db_control;
        uint32_t n = 0;
        for (int i = 0; i < 32; i++)
            if (ps.input_mask & (1u << i)) {
                int interp = (ps.f32_mask >> n) & 1, f16 = (ps.f16_mask >> n) & 1;
                if (n < 32)
                    p->ps_input_cntl[n] = ps_input(vs.param[i], interp, f16);
                n++;
            }
        p->num_inputs = n;
        printf("%-14s vs %4u dw (%2u vgprs, %2u sgprs, user %u)  ps %4u dw (%2u vgprs, inputs %u, textures %u)\n", name, vs.dwords,
               vs.num_vgprs, vs.num_sgprs, p->vs_user_sgprs, ps.dwords, ps.num_vgprs, n, textures);
    }
    fclose(list);
    // The blob: magic, count, the programs, the code.
    uint32_t header = 2 + count * (uint32_t)(sizeof(Program) / 4);
    header = (header + 63) & ~63u;
    for (uint32_t i = 0; i < count; i++)
        programs[i].vs_offset += header, programs[i].ps_offset += header;
    FILE *out = fopen(argv[2], "wb");
    if (!out)
        die("can't write", argv[2]);
    uint32_t head[2] = {MAGIC, count};
    fwrite(head, 4, 2, out);
    fwrite(programs, sizeof(Program), count, out);
    static const uint32_t zero[64];
    fwrite(zero, 4, header - 2 - count * (uint32_t)(sizeof(Program) / 4), out);
    fwrite(code, 4, at, out);
    fclose(out);
    printf("%u programs, %u KiB of code\n", count, (unsigned)(at * 4 / 1024));
    return 0;
}
