// The pixel shader: the source picture (a white texel when untextured) times the vertex color times a scale.
// User data: s[0:7] the source (T#), s[8:11] its sampler (S#), s12 = color scale (1/255, or 1/128 for the GS's
// modulate), s13 = alpha scale. s14: the primitive mask (after the user data). v0, v1: perspective i, j.
  s_mov_b32 m0, s14
  v_interp_p1_f32 v2, v0, attr0.x
  v_interp_p2_f32 v2, v1, attr0.x
  v_interp_p1_f32 v3, v0, attr0.y
  v_interp_p2_f32 v3, v1, attr0.y
  image_sample_lz v[8:11], v[2:3], s[0:7], s[8:11] dmask:0xf
  v_interp_p1_f32 v4, v0, attr1.x
  v_interp_p2_f32 v4, v1, attr1.x
  v_interp_p1_f32 v5, v0, attr1.y
  v_interp_p2_f32 v5, v1, attr1.y
  v_interp_p1_f32 v6, v0, attr1.z
  v_interp_p2_f32 v6, v1, attr1.z
  v_interp_p1_f32 v7, v0, attr1.w
  v_interp_p2_f32 v7, v1, attr1.w
  v_mul_f32 v4, s12, v4
  v_mul_f32 v5, s12, v5
  v_mul_f32 v6, s12, v6
  v_mul_f32 v7, s13, v7
  s_waitcnt vmcnt(0)
  v_mul_f32 v8, v8, v4
  v_mul_f32 v9, v9, v5
  v_mul_f32 v10, v10, v6
  v_mul_f32 v11, v11, v7
  // FP16_ABGR (compressed), what an 8_8_8_8 target takes: with 32_ABGR the console garbles blended pixels.
  v_cvt_pkrtz_f16_f32 v8, v8, v9
  v_cvt_pkrtz_f16_f32 v9, v10, v11
  exp mrt0 v8, v8, v9, v9 done compr vm
  s_endpgm
