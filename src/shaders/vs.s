// The vertex shader (GCN 2, the PS4's Liverpool; assembled by tools/build-shaders.sh). One vertex = 20 bytes:
// x, y (pixels of the target), u, v (pixels of the source), rgba (bytes), the layout of proviz::gs::Vertex.
// User data: s[0:3] the vertex buffer (V#, stride 20), s4 = 2/width, s5 = -2/height (pixels to clip space),
// s6 = 1/source width, s7 = 1/source height. v0: the vertex index.
// Out: param0 = (u, v) normalized, param1 = the color as 0..255 floats.
  buffer_load_dwordx4 v[1:4], v0, s[0:3], 0 idxen
  buffer_load_dword v5, v0, s[0:3], 0 idxen offset:16
  v_mov_b32 v10, 0
  v_mov_b32 v11, 1.0
  s_waitcnt vmcnt(0)
  v_mad_f32 v1, v1, s4, -1.0
  v_mad_f32 v2, v2, s5, 1.0
  v_mul_f32 v3, s6, v3
  v_mul_f32 v4, s7, v4
  v_cvt_f32_ubyte0 v6, v5
  v_cvt_f32_ubyte1 v7, v5
  v_cvt_f32_ubyte2 v8, v5
  v_cvt_f32_ubyte3 v9, v5
  exp param0 v3, v4, v10, v11
  exp param1 v6, v7, v8, v9
  exp pos0 v1, v2, v10, v11 done
  s_endpgm
