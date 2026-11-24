# Patches Mesa's RADV (25.2.8) for compiling the PS4's shaders ahead (tools/gnm-compile): run on its null device
# (RADV_FORCE_FAMILY), it writes each shader it makes — its machine code and where its arguments are — into
# $RADV_PS4_DUMP/<stage>.txt, and takes the high 32 bits of its 32-bit pointers from $RADV_ADDRESS32_HI (the PS4's GPU
# addresses are above 4 GiB).
import sys

root = sys.argv[1]


def patch(path, old, new):
    p = f"{root}/{path}"
    s = open(p).read()
    if old not in s:
        sys.exit(f"patch-radv: not found in {path}: {old[:60]!r}")
    open(p, "w").write(s.replace(old, new, 1))


patch("src/amd/vulkan/winsys/null/radv_null_winsys.c",
      "   gpu_info->address32_hi = gpu_info->gfx_level >= GFX9 ? 0xffff8000u : 0x0;\n",
      "   gpu_info->address32_hi = gpu_info->gfx_level >= GFX9 ? 0xffff8000u : 0x0;\n"
      "   if (getenv(\"RADV_ADDRESS32_HI\"))\n"
      "      gpu_info->address32_hi = (uint32_t)strtoul(getenv(\"RADV_ADDRESS32_HI\"), NULL, 0);\n")

DUMP = r'''
static void
radv_ps4_dump(const struct radv_shader *shader, const uint8_t *code, uint32_t code_size)
{
   const char *dir = getenv("RADV_PS4_DUMP");
   if (!dir)
      return;
   const struct radv_shader_info *info = &shader->info;
   char path[512];
   snprintf(path, sizeof path, "%s/%s.txt", dir, info->stage == MESA_SHADER_VERTEX ? "vs" : info->stage == MESA_SHADER_FRAGMENT ? "ps" : "other");
   FILE *f = fopen(path, "w");
   if (!f)
      return;
   const struct ac_shader_config *c = &shader->config;
   fprintf(f, "stage %d\nexec_size %u\ncode_size %u\n", (int)info->stage, shader->exec_size, code_size);
   fprintf(f, "num_sgprs %u\nnum_vgprs %u\nrsrc1 0x%x\nrsrc2 0x%x\nfloat_mode 0x%x\nscratch %u\nlds %u\n", c->num_sgprs, c->num_vgprs,
           c->rsrc1, c->rsrc2, c->float_mode, c->scratch_bytes_per_wave, c->lds_size);
   fprintf(f, "spi_ps_input_ena 0x%x\nspi_ps_input_addr 0x%x\n", c->spi_ps_input_ena, c->spi_ps_input_addr);
   fprintf(f, "regs_rsrc1 0x%x\nregs_rsrc2 0x%x\n", info->regs.pgm_rsrc1, info->regs.pgm_rsrc2);
   fprintf(f, "user_data_0 0x%x\n", info->user_data_0);
   for (int i = 0; i < AC_UD_MAX_UD; i++)
      if (info->user_sgprs_locs.shader_data[i].sgpr_idx >= 0)
         fprintf(f, "ud %d %d %u\n", i, info->user_sgprs_locs.shader_data[i].sgpr_idx, info->user_sgprs_locs.shader_data[i].num_sgprs);
   for (int i = 0; i < MAX_SETS; i++)
      if (info->user_sgprs_locs.descriptor_sets_enabled & (1u << i))
         fprintf(f, "set %d %d %u\n", i, info->user_sgprs_locs.descriptor_sets[i].sgpr_idx, info->user_sgprs_locs.descriptor_sets[i].num_sgprs);
   fprintf(f, "loads_push_constants %d\nloads_dynamic_offsets %d\ninline_push_constant_mask 0x%llx\n", info->loads_push_constants,
           info->loads_dynamic_offsets, (unsigned long long)info->inline_push_constant_mask);
   if (info->stage == MESA_SHADER_VERTEX) {
      fprintf(f, "param_exports %u\nwrites_pointsize %d\nclip_dist_mask 0x%x\ncull_dist_mask 0x%x\n", info->outinfo.param_exports,
              info->outinfo.writes_pointsize, info->outinfo.clip_dist_mask, info->outinfo.cull_dist_mask);
      for (int i = 0; i < 32; i++)
         if (info->outinfo.vs_output_param_offset[VARYING_SLOT_VAR0 + i] != AC_EXP_PARAM_UNDEFINED)
            fprintf(f, "param %d %u\n", i, info->outinfo.vs_output_param_offset[VARYING_SLOT_VAR0 + i]);
      fprintf(f, "vb_desc_usage_mask 0x%x\nper_attribute_vb_descs %d\ninput_slot_usage_mask 0x%x\nnum_attributes %u\nhas_prolog %d\n",
              info->vs.vb_desc_usage_mask, info->vs.use_per_attribute_vb_descs, info->vs.input_slot_usage_mask, info->vs.num_attributes,
              info->vs.has_prolog);
      fprintf(f, "spi_vs_out_config 0x%x\nspi_shader_pos_format 0x%x\npa_cl_vs_out_cntl 0x%x\n", info->regs.spi_vs_out_config,
              info->regs.spi_shader_pos_format, info->regs.pa_cl_vs_out_cntl);
   }
   if (info->stage == MESA_SHADER_FRAGMENT) {
      fprintf(f, "input_mask 0x%x\nnum_inputs %u\nfloat32_shaded_mask 0x%x\nexplicit_shaded_mask 0x%x\nfloat16_shaded_mask 0x%x\n",
              info->ps.input_mask, info->ps.num_inputs, info->ps.float32_shaded_mask, info->ps.explicit_shaded_mask,
              info->ps.float16_shaded_mask);
      fprintf(f, "spi_shader_col_format 0x%x\ncb_shader_mask 0x%x\ncolors_written 0x%x\ncan_discard %d\nwrites_z %d\nhas_epilog %d\n",
              info->ps.spi_shader_col_format, info->ps.cb_shader_mask, info->ps.colors_written, info->ps.can_discard, info->ps.writes_z,
              info->ps.has_epilog);
      fprintf(f, "spi_ps_in_control 0x%x\ndb_shader_control 0x%x\nspi_shader_z_format 0x%x\n", info->regs.ps.spi_ps_in_control,
              info->regs.ps.db_shader_control, info->regs.ps.spi_shader_z_format);
      fprintf(f, "reads_frag_coord_mask 0x%x\nreads_front_face %d\nreads_pcoord %d\n", info->ps.reads_frag_coord_mask, info->ps.reads_front_face,
              info->ps.has_pcoord);
   }
   fprintf(f, "code");
   for (uint32_t i = 0; i + 4 <= code_size; i += 4) {
      uint32_t w;
      memcpy(&w, code + i, 4);
      fprintf(f, " %08x", w);
   }
   fprintf(f, "\n");
   fclose(f);
}

VkResult
radv_shader_create_uncached('''

patch("src/amd/vulkan/radv_shader.c", "\nVkResult\nradv_shader_create_uncached(", DUMP)
patch("src/amd/vulkan/radv_shader.c",
      "      shader->ir_string = bin->ir_size ? strdup(layout.ir) : NULL;\n",
      "      radv_ps4_dump(shader, layout.code, bin->code_size);\n"
      "      shader->ir_string = bin->ir_size ? strdup(layout.ir) : NULL;\n")
print("patch-radv: done")
