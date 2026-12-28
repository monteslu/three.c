/* The WebGPU frame (included by renderer.c after renderer_gen.inc; built
 * with T3_WGPU). The CPU side of a render is the one the GLES path runs
 * (scene walk, lists, sorting, batching, lights, the generated programs'
 * fills); here the draws are recorded on a WebGPU pass into r187's linear
 * RGBA16F target, and r187's own output pass writes the output texture. */
#ifdef T3_WGPU

static WGPUTextureView wgpu_dfg(t3_renderer *r) {
  return t3_wgpu_data_texture(r->wgpu, &r->wg_dfg, T3_GEN_DFG_LUT_SIZE, T3_GEN_DFG_LUT_SIZE, WGPUTextureFormat_RG16Float, t3_gen_dfg_lut, T3_GEN_DFG_LUT_SIZE * 4);
}

/* bind every group of gl for this draw: stream its uniform struct and extra
 * buffers, bind its textures; dynamic offsets in binding order */
static t3_texture *vp_sampler(t3_renderer *r) {
  if (!r->vp_sampler) {
    r->vp_sampler = t3_texture_new(1, 1, NULL);
    r->vp_sampler->mag_filter = T3_NEAREST;
    r->vp_sampler->min_filter = T3_LINEAR_MIPMAP_LINEAR;
  }
  return r->vp_sampler;
}
/* ufloat: each group's textures bound with a 32-bit float format the device cannot filter (t3_wgpu_state.ufloat),
 * for the pipeline the caller sets after (a bind group may be set before its pipeline) */
static bool wgpu_bind_groups(t3_renderer *r, t3_gen_gl *gl, const t3_material *m, const t3_object *o, const t3_geometry *g,
                             WGPUTextureView output_view, uint32_t *ufloat) {
  t3_wgpu *w = r->wgpu;
  for (int gi = 0; gi < gl->n_groups; gi++) {
    ufloat[gi] = 0;
    const t3_bk_group_layout *L = gl->src->groups[gi];
    struct dynoff { uint32_t binding, off; } dyn[8];
    int nd = 0;
    if (gl->bytes[gi]) {
      /* a block no op wrote since it was streamed (the frame's camera and
       * lights, between draws) keeps its offset: the bind group set is skipped */
      /* a block marked changed that holds what was last streamed (the next of a run of draws whose per-draw values are
       * the same: InstancedMeshes placed by their instances under one material, say) keeps its offset too, and so
       * its bind group set is skipped */
      /* (T3_TEST_WGPU_BLOCKS=1: every changed block streamed, a test's reference; =2: a changed block kept unread, a
       * test's control that must draw a different picture) */
      static int bmode = -1;
      if (bmode < 0) { const char *e = getenv("T3_TEST_WGPU_BLOCKS"); bmode = e ? atoi(e) : 0; }
      /* (what was last streamed is compared where it was streamed: the stage holds it while its serial is the same) */
      bool keep = gl->wtok[gi] && gl->wtok[gi] == t3_wgpu_stage_serial(w) &&
                  (!gl->dirty[gi] || bmode == 2 || (bmode != 1 && !memcmp(t3_wgpu_staged(w, gl->woff[gi]), gl->mirror[gi], gl->bytes[gi])));
      /* (a block of frame values alone, no draw's: another program's block of the same bytes is streamed once and bound
       * once, its group shared, t3_wgpu_stream_shared and t3_wgpu_bind_group_ex) */
      bool frame_only = (gl->frame_groups >> gi & 1) && !(gl->draw_groups >> gi & 1);
      uint32_t o = frame_only ? t3_wgpu_stream_shared(w, &gl->wtok[gi], &gl->woff[gi], gl->mirror[gi], gl->bytes[gi], !keep)
                              : t3_wgpu_stream_keep(w, &gl->wtok[gi], &gl->woff[gi], gl->mirror[gi], gl->bytes[gi], !keep);
      dyn[nd++] = (struct dynoff){ L->uniform_binding, o };
      gl->dirty[gi] = false;
    }
    for (int bi = 0; bi < gl->n_buffers; bi++) {
      if ((int)gl->buf[bi].point != gi) continue;
      const void *data = NULL;
      float tmp[4 * 256];
      if (gl->buf[bi].kind == T3_SRC_BONES && o && o->type == T3_SKINNED_MESH) data = ((const t3_skinned_mesh *)o)->skeleton->bone_matrices;
      else if (gl->buf[bi].mirror) data = gl->buf[bi].mirror;   /* an extension's buffer, as its hook left it */
      else {
        /* (morph influences, or zeros for a buffer with no source here) */
        uint32_t bytes = gl->buf[bi].bytes < sizeof tmp ? gl->buf[bi].bytes : (uint32_t)sizeof tmp;
        memset(tmp, 0, bytes);
        if (gl->buf[bi].kind == T3_SRC_MORPH_INFLUENCES && o) {
          const t3_mesh *mesh = (const t3_mesh *)o;
          for (int k = 0; k < g->morph_count && k < 256; k++) tmp[k * 4] = mesh->morph_influences ? mesh->morph_influences[k] : 0;
        }
        data = tmp;
      }
      dyn[nd++] = (struct dynoff){ gl->buf[bi].ubo, t3_wgpu_stream(w, data, gl->buf[bi].bytes) };
    }
    for (int a = 1; a < nd; a++) for (int b = a; b > 0 && dyn[b - 1].binding > dyn[b].binding; b--) { struct dynoff t = dyn[b]; dyn[b] = dyn[b - 1]; dyn[b - 1] = t; }
    WGPUTextureView views[T3_GEN_MAX_TEXTURES];   /* (the first nt are set: what the bind group reads and compares) */
    WGPUSampler samplers[T3_GEN_MAX_TEXTURES];
    int nt = 0;
    for (uint32_t t = 0; t < L->n_textures && t < T3_GEN_MAX_TEXTURES; t++) {
      uint8_t kind = gl->wtex_kind[gi][t], arg = gl->wtex_arg[gi][t];
      const t3_texture *utx = NULL;   /* the slot's texture, for its format */
      bool uf = false;
      switch (kind) {
      case T3_SRC_DFG: views[nt] = wgpu_dfg(r); samplers[nt] = t3_wgpu_sampler(w, NULL, false); break;
      case T3_SRC_OUTPUT: views[nt] = output_view; samplers[nt] = t3_wgpu_sampler(w, NULL, false); break;
      case T3_SRC_SHADOW_DIR: case T3_SRC_SHADOW_SPOT: case T3_SRC_SHADOW_POINT: case T3_SRC_SHADOW_NONE: {
        const t3_light *l = gen_shadow_light(r, kind, arg);
        struct gen_shadow *sh = l ? gen_shadow_of(r, l, false) : NULL;
        if (!sh || !sh->wg) return false;
        views[nt] = t3_wgpu_depth_map(w, &sh->wg, sh->w, sh->h, sh->cube, NULL);
        samplers[nt] = t3_wgpu_compare_sampler(w, r->shadow_map_type != T3_BASIC_SHADOW_MAP);
        break;
      }
      case T3_SRC_ENV: case T3_SRC_BG: case T3_SRC_PMREM: {
        const t3_texture *tx = kind == T3_SRC_BG ? r->aux.bg : kind == T3_SRC_PMREM ? r->aux.pm_src : r->aux.env;
        if (!tx) return false;
        views[nt] = t3_wgpu_texture(w, (t3_texture *)tx);
        utx = tx;
        samplers[nt] = t3_wgpu_sampler(w, tx, false);
        if (!views[nt]) return false;
        break;
      }
      case T3_SRC_VIEWPORT:   /* transmission's framebuffer copy, this side's */
        views[nt] = (WGPUTextureView)r->wg_vp_view[m && m->side == T3_BACK_SIDE];
        samplers[nt] = t3_wgpu_sampler(w, vp_sampler(r), false);
        uf = t3_wgpu_format_unfilterable(w, (WGPUTextureFormat)r->wg_cur_src_format);
        if (!views[nt]) return false;
        break;
      case T3_SRC_MORPH: {
        if (!g || !g->morph_count) return false;
        void **slot = t3_wgpu_geometry_morph_slot((t3_geometry *)g);
        views[nt] = t3_wgpu_array_current(*slot, g->version);
        if (!views[nt]) {
          int mw, mh;
          float *data = gen_morph_data(g, &mw, &mh);
          views[nt] = t3_wgpu_array_texture(w, slot, g->version, mw, mh, g->morph_count, data);
          free(data);
        }
        samplers[nt] = NULL;
        break;
      }
      case T3_SRC_EXT: {   /* (gen_fill_ext has checked it is set) */
        t3_texture *tx = gl->ext_tex[arg].tex;
        views[nt] = t3_wgpu_texture(w, tx);
        utx = tx;
        /* a DepthTexture the extension samples with compare (r187's
         * texture(depth).compare(ref), a comparison sampler in the layout):
         * a LessEqual comparison sampler, linear unless the texture is nearest */
        samplers[nt] = L->textures[t].compare_sampler ? t3_wgpu_compare_sampler(w, tx->mag_filter != T3_NEAREST)
                                                      : t3_wgpu_sampler(w, tx, false);
        if (!views[nt]) return false;
        break;
      }
      case T3_SRC_BATCH_INDIRECT: case T3_SRC_BATCH_MATRICES: {
        if (!o || o->type != T3_BATCHED_MESH) return false;
        const t3_batched_mesh *bm = (const t3_batched_mesh *)o;
        t3_texture *tx = kind == T3_SRC_BATCH_INDIRECT ? bm->indirect_texture : bm->matrices_texture;
        views[nt] = t3_wgpu_texture(w, tx);
        utx = tx;
        samplers[nt] = t3_wgpu_sampler(w, tx, false);
        if (!views[nt]) return false;
        break;
      }
      case T3_SRC_IES: {
        t3_texture *tx = arg < r->ls.num_spot ? r->ls.spot[arg]->ies_map : NULL;
        if (!tx) return false;
        views[nt] = t3_wgpu_texture(w, tx);
        utx = tx;
        samplers[nt] = t3_wgpu_sampler(w, tx, false);
        if (!views[nt]) return false;
        break;
      }
      case T3_SRC_MAT: {
        const t3_texture *tx = m ? gen_tex(m, arg) : NULL;
        if (!tx) return false;
        views[nt] = t3_wgpu_texture(w, (t3_texture *)tx);
        utx = tx;
        samplers[nt] = t3_wgpu_sampler(w, tx, false);
        if (!views[nt]) return false;
        break;
      }
      default: return false;
      }
      /* a 32-bit float texture on a device that cannot filter it: an unfilterable-float slot with a nearest
       * sampler (r187 WebGPUBindingUtils), where the declared filterable slot would be an invalid bind group */
      if (utx && t3_wgpu_texture_unfilterable(w, utx)) uf = true;
      if (uf && !L->textures[t].compare_sampler) {
        if (L->textures[t].has_sampler) samplers[nt] = t3_wgpu_sampler_nearest(w, kind == T3_SRC_VIEWPORT ? vp_sampler(r) : utx);
        if (t < 32) ufloat[gi] |= 1u << t;
      }
      nt++;
    }
    WGPUBindGroup bg = t3_wgpu_bind_group_ex(w, gl, gi, views, samplers, ufloat[gi]);
    uint32_t offs[8];
    for (int k = 0; k < nd; k++) offs[k] = dyn[k].off;
    t3_wgpu_set_bind_group(w, gi, bg, nd, offs);
  }
  return true;
}


/* the key of a render's instance runs (t3__instance_runs): the renderer and its stamp, never 0 (no key), and another for
 * every stamp (the stamp times an odd number: a bijection; 0.187.54's stamp | 1 gave two stamps one key, so a render
 * could take the runs found for the one before it). T3_TEST_IRUNS_KEY_OLD=1: 0.187.54's key (a test's control) */
static uint32_t iruns_key(const t3_renderer *r) {
  static int old = -1;
  if (old < 0) old = getenv("T3_TEST_IRUNS_KEY_OLD") != NULL;
  if (old) return ((uint32_t)((uintptr_t)r >> 4) * 2654435761u ^ r->stamp) | 1u;
  uint32_t k = (uint32_t)((uintptr_t)r >> 4) * 2654435761u ^ r->stamp * 0x9E3779B1u;
  return k ? k : 1;
}
/* one draw with program gl; state: the material whose render state (side,
 * depth, blending) applies (a shadow caster's is a copy with r187's shadow
 * side) */
/* transmission's framebuffer copy on WebGPU: the pass ends, the colour
 * attachment drawn so far is copied (with its mipmaps), and the pass goes on
 * with LOAD, as r187 WebGPUBackend.copyFramebufferToTexture */
/* a draw of this render's lists copies the colour mid-pass (transmission) */
static bool wgpu_lists_transmit(const t3_renderer *r) {
  const render_list *ls[2] = { &r->opaque, &r->transparent };
  for (int l = 0; l < 2; l++)
    for (int i = 0; i < ls[l]->n; i++) {
      const t3_material *m = ls[l]->items[i].material;
      if (m && m->type == T3_MESH_PHYSICAL_MATERIAL && m->transmission > 0) return true;
    }
  return false;
}
static void wgpu_viewport_copy(t3_renderer *r, int which) {
  if (r->vp_done[which]) return;
  r->vp_done[which] = true;
  if (!r->wg_cur_src) { gen_note(r, "transmission: no colour attachment to copy (a depth-only target)"); return; }
  t3_wgpu *w = r->wgpu;
  t3_wgpu_end_pass(w);
  if (r->wg_cur_later) {
    /* keep_multisampled: the colour so far into its resolve view first (an empty pass that loads and resolves) */
    t3_wgpu_pass R = r->wg_cur_pass;
    R.resolve = (WGPUTextureView)r->wg_cur_later;
    R.load_color = R.load_depth = true;
    t3_wgpu_begin_pass(w, &R);
    t3_wgpu_end_pass(w);
  }
  r->wg_vp_view[which] = t3_wgpu_viewport_copy(w, &r->wg_vp[which], (WGPUTextureView)r->wg_cur_src, (WGPUTextureFormat)r->wg_cur_src_format,
                                               r->wg_cur_w, r->wg_cur_h, r->wg_flip);
  t3_wgpu_pass P = r->wg_cur_pass;
  P.load_color = P.load_depth = true;
  t3_wgpu_begin_pass(w, &P);
}

/* ── render objects ─────────────────────────────────────────────────────
 * As r187's RenderObject: what one (object, material, group, pass) draws with is kept from draw to draw, its program
 * and its plan (pipeline, vertex buffers and offsets, index buffer), and a draw whose inputs are what they were reuses
 * them instead of choosing the program, building the pipeline state and planning the buffers again. The inputs are
 * held as a signature: the renderer's program inputs (lights, fog, environment, shadows; taken once a render stamp),
 * the pass (formats, samples, flip, MRT, reversed depth), the material (all it holds and its textures' settings, taken
 * once a frame; its side apart, which a render's backside pass changes), the object (receives shadow, instance
 * attributes and their versions) and the geometry (its version, every attribute and its version, the index). A plan
 * also holds only while no vertex buffer three.c made has moved (t3_wgpu_buf_moves). Skinned, morphed and batched
 * draws plan every draw. */
#define RO_VB 8
struct wgpu_plan {
  WGPURenderPipeline pipe;
  WGPUBuffer vbs[RO_VB]; uint64_t voffs[RO_VB];
  uint32_t base_vertex, first_instance, ifmt, ifirst;
  WGPUBuffer ib;
  int nvb, rec_n;    /* (rec_n: the instances the instance record holds, -1 none: a count above it plans again) */
  uint32_t ufloat[T3_GEN_MAX_GROUPS];   /* (the textures the bind groups bound unfilterable: other ones plan again) */
  uint8_t topology;
};
struct wgpu_ro {
  const t3_object *o; const t3_material *m; const t3_group *grp;
  uint32_t oid, mid, frame;   /* (frame: r->ro_frame of its last draw) */
  uint8_t pass;
  uint64_t ctx;                 /* (key) the renderer's program inputs and the pass's targets: a render with other lights, or a
                                 * depth prepass, keeps render objects of its own */
  bool planned;
  uint64_t sig;                 /* the program's inputs (gl was chosen with them) */
  uint64_t dsig, dsig_now;      /* the plan's inputs: the program's and every buffer's version (when planned, and now) */
  t3_gen_gl *gl;
  uint32_t moves;
  struct wgpu_plan plan;
};
static bool ro_test_off(void) {
  static int off = -1;   /* T3_TEST_RO_OFF=1: no render objects (every draw chooses and plans in full; a test's reference) */
  if (off < 0) off = getenv("T3_TEST_RO_OFF") != NULL;
  return off;
}
static int ro_test_verify(void) {
  /* T3_TEST_RO_VERIFY=1: a draw that reuses its render object also chooses and plans in full and aborts on any
   * difference (a check of the signature); =2: the signature leaves the material out and nothing is checked (a test's
   * control, which a material changed between frames must catch) */
  static int v = -1;
  if (v < 0) { const char *e = getenv("T3_TEST_RO_VERIFY"); v = e ? atoi(e) : 0; }
  return v;
}
static inline uint64_t ro_mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ (h >> 32); }
static uint64_t ro_bytes(uint64_t h, const void *p, size_t n) {
  const uint8_t *b = p;
  size_t i = 0;
  for (; i + 8 <= n; i += 8) { uint64_t v; memcpy(&v, b + i, 8); h = ro_mix(h, v); }
  uint64_t t = 0;
  memcpy(&t, b + i, n - i);
  return ro_mix(h, t ^ (uint64_t)n << 56);
}
/* the material's signature: what chooses its program and its pipeline state (gen_state_key, gen_caster_program_b,
 * wgpu_plan_draw) but its side, which a render's backside pass changes, and the settings of its textures the program
 * depends on; taken once a frame. (Each value hashed on its own with its place and the hashes summed: no chain of
 * multiplies; T3_TEST_RO_VERIFY=1 checks the choice it keeps.) */
static uint64_t ro_texture(uint64_t h, uint64_t k, const t3_texture *t) {
  h += ro_mix((uintptr_t)t, k * 0xD6E8FEB86659FD93ull);
  if (t) {
    h += ro_mix((uint64_t)(uint32_t)t->wrap_s | (uint64_t)(uint32_t)t->wrap_t << 16 | (uint64_t)(uint32_t)t->mag_filter << 32 | (uint64_t)(uint32_t)t->min_filter << 48,
                (k + 1) * 0xD6E8FEB86659FD93ull);
    h += ro_mix((uint64_t)(uint32_t)t->channel | (uint64_t)(uint32_t)t->format << 8 | (uint64_t)(uint32_t)t->mapping << 24 | (uint64_t)t->is_cube << 40 |
                (uint64_t)(uint32_t)t->type << 48, (k + 2) * 0xD6E8FEB86659FD93ull);
  }
  return h;
}
static uint64_t ro_material_sig(t3_material *m) {
  uint32_t epoch = t3_wgpu_memo_epoch();
  if (m->_sig_epoch == epoch) return m->_sig;
  uint64_t h = 0x51ED270B27D3A5C1ull, k = 0;
#define MS(x) (h += ro_mix((uint64_t)(x), ++k * 0x9FB21C651E98DF25ull))
#define MF(x) do { float f_ = (x); uint32_t u_; memcpy(&u_, &f_, 4); MS(u_); } while (0)
  MS((uint64_t)m->type | (uint64_t)m->extension << 16 | (uint64_t)(uint32_t)m->combine << 32 | (uint64_t)(uint32_t)m->shadow_side << 40);
  MS((uint64_t)m->transparent | (uint64_t)m->depth_test << 1 | (uint64_t)m->depth_write << 2 | (uint64_t)m->vertex_colors << 3 |
     (uint64_t)m->flat_shading << 4 | (uint64_t)m->wireframe << 5 | (uint64_t)m->fog << 6 | (uint64_t)m->alpha_to_coverage << 7 |
     (uint64_t)m->premultiplied_alpha << 8 | (uint64_t)m->color_write << 9 | (uint64_t)m->dithering << 10 | (uint64_t)m->size_attenuation << 11 |
     (uint64_t)m->tone_mapped << 12 | (uint64_t)m->shadow_dither << 13 | (uint64_t)(uint32_t)m->depth_func << 16 | (uint64_t)(uint32_t)m->blending << 24);
  MS((uint64_t)(uint32_t)m->blend_src | (uint64_t)(uint32_t)m->blend_dst << 16 | (uint64_t)(uint32_t)m->blend_equation << 32);
  MS((uint64_t)(uint32_t)m->blend_src_alpha | (uint64_t)(uint32_t)m->blend_dst_alpha << 16 | (uint64_t)(uint32_t)m->blend_equation_alpha << 32);
  MF(m->alpha_test); MF(m->clearcoat); MF(m->sheen); MF(m->diffuse_roughness); MF(m->iridescence); MF(m->anisotropy); MF(m->transmission); MF(m->dispersion);
  const t3_texture *tx[] = { m->map, m->normal_map, m->ao_map, m->emissive_map, m->roughness_map, m->metalness_map, m->alpha_map,
                             m->env_map, m->light_map, m->gradient_map, m->clearcoat_normal_map, m->specular_map,
                             m->clearcoat_map, m->clearcoat_roughness_map, m->sheen_color_map, m->sheen_roughness_map, m->iridescence_map, m->iridescence_thickness_map, m->anisotropy_map, m->transmission_map, m->thickness_map, m->specular_intensity_map, m->specular_color_map, m->diffuse_roughness_map };
  for (size_t i = 0; i < sizeof tx / sizeof tx[0]; i++) { h = ro_texture(h, k + 1, tx[i]); k += 3; }
#undef MS
#undef MF
  m->_sig_epoch = epoch;
  m->_sig = h;
  return h;
}
/* the renderer's program inputs (once a render stamp: the lights are set up before a render's first draw) */
static uint64_t ro_context(t3_renderer *r) {
  if (r->ro_ctx_stamp == r->stamp && r->ro_ctx) return r->ro_ctx;
  uint64_t h = 0x2545F4914F6CDD1Dull;
  const t3_texture *e = r->environment;
  h = ro_mix(h, (uintptr_t)e);
  if (e) h = ro_bytes(h, e, sizeof *e);
  h = ro_mix(h, (uintptr_t)r->fog);
  if (r->fog) h = ro_mix(h, (uint64_t)r->fog->type);
  h = ro_mix(h, (uint64_t)r->shadow_map_enabled | (uint64_t)r->forward_shadows << 1 | (uint64_t)r->cover_on << 2 | (uint64_t)r->auto_instancing << 3);
  h = ro_mix(h, (uintptr_t)r->cover_ext); h = ro_mix(h, (uintptr_t)r->cover_hook); h = ro_mix(h, (uintptr_t)r->cover_user);
  const int num[4] = { r->ls.num_dir, r->ls.num_point, r->ls.num_spot, r->ls.num_hemi };
  t3_light *const *arr[4] = { r->ls.dir, r->ls.point, r->ls.spot, r->ls.hemi };
  for (int t = 0; t < 4; t++) {
    h = ro_mix(h, (uint64_t)num[t]);
    for (int i = 0; i < num[t]; i++) {
      const t3_light *l = arr[t][i];
      h = ro_mix(h, (uintptr_t)l);
      h = ro_mix(h, (uint64_t)l->base.cast_shadow | (uint64_t)(l->shadow != NULL) << 1);
      h = ro_mix(h, (uintptr_t)l->ies_map);
    }
  }
  h = ro_mix(h, (uint64_t)r->ls.num_dir_shadows << 32 | (uint64_t)r->ls.num_spot_shadows << 16 | (uint64_t)r->ls.num_point_shadows);
  r->ro_ctx = h | 1;
  r->ro_ctx_stamp = r->stamp;
  return r->ro_ctx;
}
/* the draw's signatures (see above): the program's, returned, 0 when the draw is not kept (skinned, morphed, batched,
 * another kind); and the plan's in *plan, the program's with the versions of every buffer the draw reads (instances
 * moved every frame choose no program again) */
static uint64_t ro_signature(t3_renderer *r, const render_item *it, uint8_t pass, uint64_t *plan, uint64_t *ctx) {
  const t3_object *o = it->object;
  const t3_geometry *g = it->geometry;
  if (it->batch_count > 0 || (o->type != T3_MESH && o->type != T3_INSTANCED_MESH) || g->morph_count || !g->attributes[T3_ATTR_POSITION]) return 0;
  /* (each value hashed on its own with its place, the hashes summed: no chain of multiplies a value long) */
  uint64_t c = ro_context(r), h = 0x3C6EF372FE94F82Bull, v = 0x7F4A7C159E3779B9ull, k = 0;
#define RO_H(acc, x) (acc += ro_mix((uint64_t)(x), ++k * 0xD6E8FEB86659FD93ull))
  RO_H(c, (uint64_t)(uint32_t)r->wg_pass_format << 32 | (uint32_t)r->wg_depth_format);
  RO_H(c, (uint64_t)r->wg_samples | (uint64_t)r->wg_flip << 8 | (uint64_t)r->rendering_shadows << 9 | (uint64_t)r->depth_prepass << 10 |
          (uint64_t)r->reversed_depth << 11 | (uint64_t)r->gen_direct << 12 | (uint64_t)r->wg_mrt_blended << 13 |
          (uint64_t)(r->depth_render && !r->depth_shadow) << 14 |
          (uint64_t)it->material->side << 20 |   /* (each side of a two-pass material keeps its own render object) */
          (uint64_t)r->wg_mrt_n << 16 | (uint64_t)pass << 24 | (uint64_t)t3_gen_tables_serial() << 32);
  RO_H(c, gen_encoding(r, true));   /* (programs that end otherwise) */
  for (int i = 0; i < r->wg_mrt_n; i++) RO_H(c, r->wg_mrt_fmt[i]);
  RO_H(c, (uintptr_t)r->wgpu);
  *ctx = ro_mix(c, 0xA0761D6478BD642Full);
  /* (the rest reads only the item's material, object and geometry: the same for each pass of one render, so taken once
   * a render an item; T3_TEST_RO_SIG_EVERY=1: every pass, as before) */
  static int every = -1;
  if (every < 0) every = getenv("T3_TEST_RO_SIG_EVERY") != NULL;
  if (!every && it->ro_stamp == r->stamp + 1u) { *plan = ro_mix(it->ro_h, it->ro_v); return it->ro_h; }
  if (ro_test_verify() != 2) RO_H(h, ro_material_sig(it->material));
  RO_H(h, (uint64_t)it->material->side | (uint64_t)o->receive_shadow << 8 | (uint64_t)o->type << 16);
  if (o->type == T3_INSTANCED_MESH) {
    const t3_instanced_mesh *im = (const t3_instanced_mesh *)o;
    const bool ad = t3_wgpu_by_address();   /* (a test's control) */
    RO_H(h, ad ? (uintptr_t)im->instance_matrix : im->instance_matrix ? im->instance_matrix->id : 0);
    if (im->instance_matrix) RO_H(v, im->instance_matrix->version);
    RO_H(h, ad ? (uintptr_t)im->instance_color : im->instance_color ? im->instance_color->id : 0);
    if (im->instance_color) RO_H(v, im->instance_color->version);
  }
  RO_H(h, (uintptr_t)g);
  RO_H(h, (uint64_t)g->id << 32 | g->version);
  for (int s = 0; s < T3_ATTR_COUNT; s++) {
    const t3_attribute *a = g->attributes[s];
    if (!a) { k++; continue; }
    RO_H(h, (uintptr_t)a ^ (uint64_t)a->item_size << 59);
    RO_H(v, a->version);
  }
  RO_H(h, (uint64_t)g->named_count);
  for (int i = 0; i < g->named_count; i++) {
    const t3_attribute *a = g->named[i].attribute;
    if (!a) { k++; continue; }
    RO_H(h, (uintptr_t)a ^ (uint64_t)a->item_size << 59);
    RO_H(v, a->version);
  }
  RO_H(h, (uintptr_t)g->index);
  if (g->index) RO_H(v, g->index->version);
#undef RO_H
  h = ro_mix(h, 0x94D049BB133111EBull) | 1;
  *plan = ro_mix(h, v);
  render_item *w = (render_item *)it;
  w->ro_h = h, w->ro_v = v, w->ro_stamp = r->stamp + 1u;
  return h;
}
static uint64_t ro_slot_hash(const t3_object *o, const t3_material *m, const t3_group *grp, uint8_t pass, uint64_t ctx) {
  uint64_t h = ro_mix(ro_mix(ro_mix((uintptr_t)o, (uintptr_t)m), (uintptr_t)grp), pass ^ ctx);
  return h ^ (h >> 29);
}
/* the table of render objects made again (cap pairs): the dense entries, those drawn in the last 120 renders kept when
 * sweep is set (their objects may be gone otherwise: an entry only compares the object's address and id) */
static bool ro_rehash(t3_renderer *r, uint32_t cap, bool sweep) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < r->ro_n; i++)
    if (!sweep || r->ro_frame - r->ro[i].frame < 120) r->ro[n++] = r->ro[i];
  r->ro_n = n;
  while (cap < 2 * (n + 1)) cap *= 2;
  uint32_t *t = calloc((size_t)cap * 2, sizeof *t);
  if (!t) return false;
  for (uint32_t i = 0; i < n; i++) {
    const struct wgpu_ro *e = &r->ro[i];
    uint32_t h = (uint32_t)ro_slot_hash(e->o, e->m, e->grp, e->pass, e->ctx), k = h & (cap - 1);
    while (t[k * 2 + 1]) k = (k + 1) & (cap - 1);
    t[k * 2] = h; t[k * 2 + 1] = i + 1;
  }
  free(r->ro_slots);
  r->ro_slots = t, r->ro_cap = cap;
  return true;
}
/* the item's render object (made on its first draw), NULL when none can be kept; valid until the next one is asked */
static struct wgpu_ro *ro_of(t3_renderer *r, const render_item *it, uint8_t pass, uint64_t ctx) {
  if (ro_test_off()) return NULL;
  if (!r->ro_frame) r->ro_frame = 1;
  if (r->ro_frame - r->ro_swept > 600) { r->ro_swept = r->ro_frame; if (r->ro_slots && !ro_rehash(r, 256, true)) return NULL; }
  if (!r->ro_slots || (r->ro_n + 1) * 2 > r->ro_cap) {
    if (!ro_rehash(r, r->ro_cap ? r->ro_cap : 256, true)) return NULL;
    if ((r->ro_n + 1) * 2 > r->ro_cap && !ro_rehash(r, r->ro_cap * 2, false)) return NULL;
  }
  const t3_object *o = it->object;
  const t3_material *m = it->material;
  /* (the object remembers where its last render object of the pass was, a colour pass's and a depth-only one's apart:
   * tried first, by its key) */
  int hs = (pass == 1) * 2 + (!r->wg_pass_format || r->depth_prepass);
  uint32_t hint = o->_ro_hint[hs];
  if (hint && hint <= r->ro_n) {
    struct wgpu_ro *e = &r->ro[hint - 1];
    if (e->o == o && e->m == m && e->grp == it->group && e->pass == pass && e->ctx == ctx && e->oid == o->id && e->mid == m->id) {
      e->frame = r->ro_frame;
      return e;
    }
  }
  uint32_t h = (uint32_t)ro_slot_hash(o, m, it->group, pass, ctx), mask = r->ro_cap - 1, k = h & mask;
  for (;; k = (k + 1) & mask) {
    uint32_t i = r->ro_slots[k * 2 + 1];
    if (!i) break;
    if (r->ro_slots[k * 2] != h) continue;
    struct wgpu_ro *e = &r->ro[i - 1];
    if (e->o == o && e->m == m && e->grp == it->group && e->pass == pass && e->ctx == ctx) {
      if (e->oid != o->id || e->mid != m->id) { e->oid = o->id; e->mid = m->id; e->sig = e->dsig = 0; e->planned = false; }   /* (another object at the address) */
      e->frame = r->ro_frame;
      ((t3_object *)o)->_ro_hint[hs] = i;
      return e;
    }
  }
  if (r->ro_n == r->ro_ecap) {
    uint32_t cap = r->ro_ecap ? r->ro_ecap * 2 : 256;
    struct wgpu_ro *grown = realloc(r->ro, (size_t)cap * sizeof *grown);
    if (!grown) return NULL;
    r->ro = grown, r->ro_ecap = cap;
  }
  struct wgpu_ro *e = &r->ro[r->ro_n++];
  r->ro_slots[k * 2] = h; r->ro_slots[k * 2 + 1] = r->ro_n;
  memset(e, 0, sizeof *e);
  e->o = o; e->m = m; e->grp = it->group; e->pass = pass; e->ctx = ctx; e->oid = o->id; e->mid = m->id;
  e->frame = r->ro_frame;
  ((t3_object *)o)->_ro_hint[hs] = r->ro_n;
  return e;
}

/* material.wireframe on a mesh: its triangles' edges drawn as a line list over the geometry's wireframe index, the draw
 * range and group counted twice (r187's getIndex and rangeFactor); a shadow caster draws solid (r187's override
 * material has no wireframe) */
static bool wgpu_wire(const t3_material *m, const t3_object *o) {
  return m->wireframe && (o->type == T3_MESH || o->type == T3_INSTANCED_MESH || o->type == T3_SKINNED_MESH);
}
/* the draw's plan: its pipeline, vertex buffers and index; false when the draw cannot be made (skipped) */
static bool wgpu_plan_draw(t3_renderer *r, const render_item *it, t3_gen_gl *gl, const t3_material *state, const uint32_t *ufloat,
                           struct wgpu_plan *P, WGPUBuffer *vbs, uint64_t *voffs) {
  t3_object *o = it->object;
  t3_geometry *g = it->geometry;
  bool batched = it->batch_count > 0;
  t3_wgpu *w = r->wgpu;
  /* the pipeline state */
  t3_wgpu_state st;
  memset(&st, 0, sizeof st);
  st.topology = o->type == T3_LINE_SEGMENTS || wgpu_wire(state, o) ? 1 : o->type == T3_LINE ? 2 : o->type == T3_POINTS ? 3 : 0;
  st.cull = state->side == T3_DOUBLE_SIDE ? 0 : state->side == T3_BACK_SIDE ? 2 : 1;
  st.reversed = r->reversed_depth;
  st.depth_test = state->depth_test; st.depth_write = state->depth_write; st.depth_func = (uint8_t)state->depth_func;
  st.blend = blend_enabled(state) ? (uint8_t)state->blending : 0;
  st.premult = state->premultiplied_alpha;
  if (st.blend == T3_CUSTOM_BLENDING) {   /* the same fields the GL path reads (renderer.c apply_blending) */
    st.bf[0] = (uint8_t)(state->blend_src - 200); st.bf[1] = (uint8_t)(state->blend_dst - 200); st.bf[2] = (uint8_t)(state->blend_equation - 100);
    st.bf[3] = state->blend_src_alpha < 0 ? 255 : (uint8_t)(state->blend_src_alpha - 200);
    st.bf[4] = state->blend_dst_alpha < 0 ? 255 : (uint8_t)(state->blend_dst_alpha - 200);
    st.bf[5] = state->blend_equation_alpha < 0 ? 255 : (uint8_t)(state->blend_equation_alpha - 100);
  }
  st.color_write = state->color_write && !r->depth_prepass;   /* a depth prepass: the colour program, no colour written */
  st.instance = batched ? 2 : o->type == T3_INSTANCED_MESH ? 1 : 0;
  st.color = (WGPUTextureFormat)r->wg_pass_format;
  st.depth = (WGPUTextureFormat)r->wg_depth_format;
  if (r->wg_mrt_n && st.color) {   /* MRT: the extra targets this draw's program writes (opaque, unless blended ones may) */
    st.mrt_n = (uint8_t)r->wg_mrt_n;
    for (int k = 0; k < r->wg_mrt_n; k++) st.mrt_fmt[k] = (WGPUTextureFormat)r->wg_mrt_fmt[k];
    int n = gl->src->outputs > 1 && st.color_write && (!st.blend || r->wg_mrt_blended) ? gl->src->outputs - 1 : 0;
    st.mrt_write = (uint8_t)(n < r->wg_mrt_n ? n : r->wg_mrt_n);
  }
  st.samples = (uint8_t)r->wg_samples;
  st.a2c = state->alpha_to_coverage && st.samples > 1;   /* (r187 WebGPUPipelineUtils: alphaToCoverage && sampleCount > 1) */
  if (!st.depth) st.depth_test = st.depth_write = 0;
  /* vertex buffers in the manifest's attribute order */
  int nvb = 0, ns = 0;
  uint32_t first_instance = 0;
  /* the geometry's interleaved buffer (its static float attributes side by side): one bind for all the program reads
   * of it, each at its offset (an input with more components than the geometry's items reads its own buffer) */
  uint8_t ioff[T3_WGPU_INTER_SLOTS], istride = 0;
  const t3_attribute *inamed[T3_WGPU_INTER_SLOTS - T3_ATTR_COUNT];
  uint32_t ibase = 0;
  WGPUBuffer ib = t3_wgpu_geometry_interleaved(w, g, ioff, &istride, &ibase, inamed);
  bool ib_bound = false;
  int ib_at = -1;          /* (its place among the draw's vertex buffers) */
  bool other_vertex = false;   /* another per-vertex buffer is bound */
  /* an InstancedMesh's instance inputs from its instance record: one bind for all the program reads of it */
  t3_wgpu_irec rec;
  bool use_rec = o->type == T3_INSTANCED_MESH && !batched && t3_wgpu_instance_record(w, (t3_instanced_mesh *)o, g, &rec) &&
                 ((t3_instanced_mesh *)o)->count <= rec.n;
  P->rec_n = use_rec ? rec.n : -1;
  int rec_at = -1;
#define REC_INPUT(a, off) do { if (rec_at < 0) { rec_at = nvb; vbs[nvb] = rec.buf; voffs[nvb++] = 0; } \
                               st.irec_mask |= (uint16_t)(1u << (a)); st.inter_off[a] = (uint8_t)(off); } while (0)
  for (int a = 0; a < gl->src->n_attributes && a < 16; a++) {
    const t3_gen_attribute *A = &gl->src->attributes[a];
    int slot = gl->attr_slot[a];
    if (ib && slot >= 0 && slot < T3_ATTR_COUNT && ioff[slot] != 255 && A->type[0] != 'u' &&
        (A->type[0] == 'v' ? A->type[3] - '0' : 1) == g->attributes[slot]->item_size) {
      if (!ib_bound) {
        if (ns < 12) st.strides[ns++] = istride;
        ib_at = nvb;
        vbs[nvb] = ib; voffs[nvb++] = 0;
        ib_bound = true;
      }
      st.inter_mask |= (uint16_t)(1u << a);
      st.inter_off[a] = ioff[slot];
      continue;
    }
    if (use_rec && (slot == T3_ATTR_IN_INSTANCE || slot == T3_ATTR_IN_INSTANCE_DONE) && !strncmp(A->name, "nodeAttribute", 13)) {
      REC_INPUT(a, (A->name[13] - '0') * 4);   /* (the matrix columns, nodeAttribute0..3) */
      continue;
    }
    if (use_rec && slot == T3_ATTR_IN_INSTANCE_COLOR && rec.off_color != 255) { REC_INPUT(a, rec.off_color); continue; }
    if (slot == T3_ATTR_IN_INSTANCE_DONE) continue;
    if (slot == T3_ATTR_IN_INSTANCE) {
      if (batched) {
        /* the batch's matrices: the instance stream bound whole for every batch of the pass, each draw starting at its
         * batch with firstInstance (one setVertexBuffer a pass, not one a batch); a program that reads instance_index
         * would see the batch's offset in it (WebGPU counts firstInstance in it), so its draws bind the stream at the
         * batch instead and start at instance 0, as r187's instanced draw sees its instances */
        /* (T3_TEST_WGPU_BATCH_OFFSETS=1: every program as one that reads instance_index, a test's reference; =2: the
         * firstInstance left out, a test's control that must draw a different picture) */
        static int mode = -1;
        if (mode < 0) { const char *e = getenv("T3_TEST_WGPU_BATCH_OFFSETS"); mode = e ? atoi(e) : 0; }
        vbs[nvb] = t3_wgpu_floats(w, r->wg_inst_slot ? r->wg_inst_slot : &r->wg_inst, NULL, 0);
        if (mode == 1 || t3_wgpu_reads_instance_index(gl)) voffs[nvb++] = (uint64_t)it->batch_offset * INST_FLOATS * 4;
        else { voffs[nvb++] = 0; first_instance = mode == 2 ? 0 : (uint32_t)it->batch_offset; }
      }
      else if (o->type == T3_INSTANCED_MESH) { vbs[nvb] = t3_wgpu_attribute(w, ((t3_instanced_mesh *)o)->instance_matrix, false, NULL); voffs[nvb++] = 0; }
      else return false;
      continue;
    }
    if (slot == T3_ATTR_IN_INSTANCE_COLOR) {
      if (o->type != T3_INSTANCED_MESH || !((t3_instanced_mesh *)o)->instance_color) return false;
      vbs[nvb] = t3_wgpu_attribute(w, ((t3_instanced_mesh *)o)->instance_color, false, NULL);
      voffs[nvb++] = 0;
      continue;
    }
    t3_attribute *ga = slot >= 0 ? g->attributes[slot] : slot == T3_ATTR_IN_NAMED ? t3_geometry_get_named_attribute(g, A->name) : NULL;
    /* an attribute read by name that the geometry lacks (or holds in a form this draw cannot step) is skipped and
     * reported, as on GLES (a silent drop left nothing to say why a mesh was missing) */
#define NAMED_SKIP() do { \
      gen_note(r, "a program reads a geometry attribute by name the geometry does not have (or not per vertex / per instance as drawn)"); \
      r->info.skipped++; \
      return false; \
    } while (0)
    if (!ga) {   /* r187 would warn and draw garbage; three.c skips */
      if (slot == T3_ATTR_IN_NAMED) NAMED_SKIP();
      return false;
    }
    if (slot == T3_ATTR_IN_NAMED) {
      /* an InstancedBufferAttribute steps per instance: only on an InstancedMesh, one item an instance (WebGPU has no
       * divisor), and never in a batch of meshes */
      if (ga->type != T3_FLOAT32 || (ga->mesh_per_attribute && (o->type != T3_INSTANCED_MESH || ga->mesh_per_attribute != 1 || batched))) NAMED_SKIP();
#undef NAMED_SKIP
      if (ga->mesh_per_attribute && use_rec) {
        int k = 0;
        while (k < rec.nn && rec.named[k] != ga) k++;
        if (k < rec.nn && (A->type[0] == 'v' ? A->type[3] - '0' : 1) == ga->item_size) { REC_INPUT(a, rec.off_named[k]); continue; }
      }
      if (ga->mesh_per_attribute) st.named_instanced |= (uint16_t)(1u << a);
    }
    if (slot == T3_ATTR_IN_NAMED && !ga->mesh_per_attribute && ib && A->type[0] != 'u' &&
        (A->type[0] == 'v' ? A->type[3] - '0' : 1) == ga->item_size) {
      /* a per-vertex attribute by name in the geometry's interleaved buffer */
      int k = 0;
      while (k < T3_WGPU_INTER_SLOTS - T3_ATTR_COUNT && inamed[k] != ga) k++;
      if (k < T3_WGPU_INTER_SLOTS - T3_ATTR_COUNT && ioff[T3_ATTR_COUNT + k] != 255) {
        if (!ib_bound) {
          if (ns < 12) st.strides[ns++] = istride;
          ib_at = nvb;
          vbs[nvb] = ib; voffs[nvb++] = 0;
          ib_bound = true;
        }
        st.inter_mask |= (uint16_t)(1u << a);
        st.inter_off[a] = ioff[T3_ATTR_COUNT + k];
        continue;
      }
    }
    if (!ga->mesh_per_attribute) other_vertex = true;
    if (ns < 12) st.strides[ns++] = (uint8_t)ga->item_size;
    vbs[nvb] = A->type[0] == 'u' ? t3_wgpu_attribute_uint(w, ga) : t3_wgpu_attribute(w, ga, false, NULL);
    voffs[nvb++] = 0;
  }
#undef REC_INPUT
  if (rec_at >= 0) {
    st.irec_stride = rec.stride;
    /* firstInstance offsets every instance stream. A named attribute that
     * did not fit in the record starts at row zero in its own buffer. */
    if (st.named_instanced || t3_wgpu_reads_instance_index(gl))
      voffs[rec_at] = (uint64_t)rec.base * rec.stride * 4;
    else first_instance = rec.base;
  }
  /* the geometry's interleaved vertices sit in an arena at ibase: the arena bound whole and the draw's vertices counted
   * from there (baseVertex), unless another per-vertex buffer is bound (it would be read from there too) or the
   * program reads vertex_index (which counts baseVertex): then bound at the geometry's vertices */
  uint32_t base_vertex = 0;
  if (ib_at >= 0 && ibase) {
    if (!other_vertex && !t3_wgpu_reads_vertex_index(gl)) base_vertex = ibase;
    else voffs[ib_at] = (uint64_t)ibase * istride * 4;
  }
  st.flip_y = r->wg_flip;
  /* (the bind groups, set first, decide the pipeline's layout: the float textures bound unfilterable) */
  memcpy(st.ufloat, ufloat, sizeof st.ufloat);
  memcpy(P->ufloat, ufloat, sizeof P->ufloat);
  bool pending = false;
  WGPURenderPipeline p = t3_wgpu_pipeline(w, gl, &st, r->async_pipelines ? &pending : NULL);
  if (pending) { r->programs_pending++; return false; }   /* (its plan isn't made: asked for again at the next draw) */
  if (!p) { gen_note(r, "flip_y: a vertex program without the r187 clip-position epilogue"); return false; }
  P->pipe = p;
  P->nvb = nvb;
  P->base_vertex = base_vertex;
  P->first_instance = first_instance;
  P->topology = st.topology;
  P->ib = NULL; P->ifmt = P->ifirst = 0;
  t3_attribute *ix = wgpu_wire(state, o) ? t3__wireframe_index(g) : g->index;
  if (ix) P->ib = t3_wgpu_index(w, ix, &P->ifmt, &P->ifirst);
  return true;
}

/* the render object's plan holds: made, no buffer moved since, an instance count the instance record still covers */
static bool ro_reusable(const struct wgpu_ro *ro, const t3_object *o) {
  return ro->planned && ro->dsig == ro->dsig_now && ro->moves == t3_wgpu_buf_moves() &&
         (o->type != T3_INSTANCED_MESH || ro->plan.rec_n < 0 || ((const t3_instanced_mesh *)o)->count <= ro->plan.rec_n);
}
/* caster_of: a shadow caster's state, the material under r187's shadow overrides: overrideMaterial.side =
 * material.shadowSide ?? shadowSide[material.side], opaque, depth tested and written */
static void caster_of(t3_material *state, const t3_material *src) {
  static const t3_side flip[3] = { T3_BACK_SIDE, T3_FRONT_SIDE, T3_DOUBLE_SIDE };
  *state = *src;
  state->side = src->shadow_side >= 0 ? (t3_side)src->shadow_side : flip[src->side];
  state->transparent = false;
  state->blending = T3_NO_BLENDING;
  state->depth_test = state->depth_write = true;
  state->color_write = true;
  state->wireframe = false;
}
/* ── triangle culling (t3_renderer_set_triangle_culling; gen_wgpu_cull.inc) ── */
#ifndef T3_TRIANGLE_CULL_DEFAULT
#define T3_TRIANGLE_CULL_DEFAULT 2048
#endif
/* the default's second rule: a render culls only when its draws that could be culled hold this many triangles in
 * all (the compute pass, its job table and the indirect draws are a cost of their own that a few hundred thousand
 * triangles do not repay: Erosion's 300,000 cost a 780M 0.14 to 0.28 ms at fixed clocks and gained an RX 7600M XT
 * 0.04; Slop New York's million gained the 7600M XT 0.40). A threshold the embedder or T3_TRIANGLE_CULL sets is
 * taken alone; T3_TRIANGLE_CULL_RENDER sets this one. */
#ifndef T3_TRIANGLE_CULL_RENDER_DEFAULT
#define T3_TRIANGLE_CULL_RENDER_DEFAULT 524288
#endif
extern int t3__tricull_mode;   /* (renderer.c t3__triangle_cull_mode: 6 is the same control at run time) */
static int tc_env = -2, tc_env_render = -1;
static int tc_render_min(const t3_renderer *r) {
  if (tc_env >= 0 || r->tc_min >= 0) return 0;
  return tc_env_render >= 0 ? tc_env_render : T3_TRIANGLE_CULL_RENDER_DEFAULT;
}
static int tc_min(const t3_renderer *r) {
  static int env = -2;
  if (env == -2) {
    const char *e = getenv("T3_TRIANGLE_CULL"); env = e && *e ? atoi(e) : -1;
    tc_env = env;
    const char *rm = getenv("T3_TRIANGLE_CULL_RENDER"); tc_env_render = rm && *rm ? atoi(rm) : -1;
    const char *m = getenv("T3_TEST_TRICULL_MODE");   /* (timing experiments: t3__triangle_cull_mode) */
    if (m && *m) t3__tricull_mode = atoi(m);
  }
  if (env >= 0) return env;
  return r->tc_min >= 0 ? r->tc_min : T3_TRIANGLE_CULL_DEFAULT;
}
/* T3_TEST_TRICULL_WRONG=1 (test_triangle_cull's control, must fail): the compute culls the faces the pipeline keeps */
static bool tc_wrong(void) { static int v = -1; if (v < 0) { const char *e = getenv("T3_TEST_TRICULL_WRONG"); v = e && atoi(e) == 1; } return v || t3__tricull_mode == 6; }
static int text_count(const char *s, const char *what) {
  int n = 0;
  for (const char *p = s; (p = strstr(p, what)); p += strlen(what)) n++;
  return n;
}
/* the vertex program places the vertex as r187's standard transform does: the clip position is
 * cameraProjectionMatrix * ( ( cameraViewMatrix * modelWorldMatrix ) * vec4( position, 1 ) ), each step assigned once
 * from the one before (no displacement, skinning, morphing or extension node between them) */
static bool wgsl_plain_position(const char *v) {
  if (text_count(v, "positionLocal = ") != 1 || !strstr(v, "\tpositionLocal = position;\n")) return false;
  if (text_count(v, "modelViewMatrix = ") != 1 || !strstr(v, "\tmodelViewMatrix = ( render.cameraViewMatrix * object.nodeUniform")) return false;
  if (text_count(v, "v_positionView = ") != 1 || !strstr(v, "v_positionView = ( modelViewMatrix * vec4<f32>( positionLocal, 1.0 ) ).xyz;\n")) return false;
  static const char proj[] = " = ( render.cameraProjectionMatrix * vec4<f32>( ";
  const char *c = strstr(v, proj);
  if (!c || text_count(v, proj) != 1) return false;
  const char *arg = c + sizeof proj - 1;
  if (strncmp(arg, "varyings.v_positionView, 1.0 ) );\n", 34) && strncmp(arg, "v_positionView, 1.0 ) );\n", 25)) return false;
  /* "\tlet VERTEX_nodeConstN = ( ... );" then "VERTEX_v_modelViewProjection = VERTEX_nodeConstN;" then the clip position */
  const char *l = c;
  while (l > v && l[-1] != '\n') l--;
  char name[64];
  if (sscanf(l, " let %63[A-Za-z0-9_]", name) != 1) return false;
  char want[128];
  snprintf(want, sizeof want, "\tVERTEX_v_modelViewProjection = %s;\n", name);
  if (text_count(v, "VERTEX_v_modelViewProjection = ") != 1 || !strstr(v, want)) return false;
  return text_count(v, "builtinClipSpace = ") == 1 && strstr(v, "\tvaryings.builtinClipSpace = VERTEX_v_modelViewProjection;\n");
}
static bool gl_plain_position(t3_gen_gl *gl) {
  if (!gl->pos_plain) {
    char err[160];
    char *v = t3_gen_source(gl->src, false, err, sizeof err);
    gl->pos_plain = v && wgsl_plain_position(v) ? 1 : -1;
    free(v);
  }
  return gl->pos_plain > 0;
}
static void m4d_mul(double *o, const double *a, const double *b) {   /* column-major a x b */
  for (int c = 0; c < 4; c++)
    for (int rr = 0; rr < 4; rr++)
      o[c * 4 + rr] = a[rr] * b[c * 4] + a[4 + rr] * b[c * 4 + 1] + a[8 + rr] * b[c * 4 + 2] + a[12 + rr] * b[c * 4 + 3];
}
/* the render's opaque plain meshes over the threshold culled for this camera and viewport, before its pass begins */
static void tc_prepare(t3_renderer *r, const t3_camera *cam, int vx, int vy, int vw, int vh) {
  r->tc_live = false;
  int min = tc_min(r);
  if (min <= 0 || !cam || r->mv_n || r->transparent_only || r->rendering_shadows || !r->opaque.n || vw <= 0 || vh <= 0) return;
  if (r->tc_cap < r->opaque.n) {
    r->tc_cap = r->opaque.n * 2;
    r->tc_job = realloc(r->tc_job, sizeof *r->tc_job * (size_t)r->tc_cap);
    r->tc_cull = realloc(r->tc_cull, (size_t)r->tc_cap);
    T3_CHECK_ALLOC(r->tc_job); T3_CHECK_ALLOC(r->tc_cull);
  }
  /* the render's triangles that could be culled (the cheap tests of the loop below), against the render minimum */
  int rmin = tc_render_min(r);
  if (rmin > 0) {
    int64_t sum = 0;
    for (int i = 0; i < r->opaque.n && sum < rmin; i++) {
      const render_item *it = &r->opaque.items[i];
      const t3_geometry *g = it->geometry;
      if (it->batch_count || it->object->type != T3_MESH || g->morph_count || it->material->wireframe) continue;
      const t3_attribute *pos = g->attributes[T3_ATTR_POSITION];
      if (!pos || pos->item_size != 3) continue;
      int total = g->index ? g->index->count : pos->count;
      int start = g->draw_start, end = g->draw_count < 0 ? total : g->draw_start + g->draw_count;
      if (it->group) {
        if (it->group->start > start) start = it->group->start;
        if (it->group->start + it->group->count < end) end = it->group->start + it->group->count;
      }
      if (start < 0) start = 0;
      if (end > total) end = total;
      if ((end - start) / 3 >= min) sum += (end - start) / 3;
    }
    if (sum < rmin) return;
  }
  t3_wgpu *w = r->wgpu;
  bool any = false;
  int budget = 400000;
  unsigned meshes0 = r->info.meshlets_tested;
  unsigned tested0 = r->info.triangle_cull_tested;
  double P[16], V[16], PV[16];
  float pf[16];
  wgpu_projection(r, cam, pf);
  for (int k = 0; k < 16; k++) { P[k] = pf[k]; V[k] = cam->matrix_world_inverse.e[k]; }
  m4d_mul(PV, P, V);
  /* the projection's largest row (its 3 x 3 part's, on view positions) and the view's translation */
  double pn = 0;
  for (int rr = 0; rr < 4; rr++) { double s = fabs(P[rr]) + fabs(P[4 + rr]) + fabs(P[8 + rr]); if (s > pn) pn = s; }
  double tv = fabs(V[12]) + fabs(V[13]) + fabs(V[14]);
  t3_wgpu_hiz hz = {0};
  const t3_occlusion *oc = r->occl;
  if (r->tc_hiz && r->tc_meshlets && oc && oc->camera == cam && oc->depth &&
      oc->w <= 32768 && oc->h <= 32768 && oc->grow >= 0 && oc->margin >= 0 &&
      oc->sweep >= 0 && oc->dilate >= 0 && occl_pyramid(oc)) {
    hz.w = oc->w; hz.h = oc->h; hz.levels = occl_pyr.levels;
    hz.dilation = (float)oc->dilate;
    /* The static margin already covers small moves. Otherwise supply the
     * local nearest depth so one foreground object cannot widen every test. */
    float nearest = fmaxf(0.5f, occl_pyr.mn[hz.levels][0]);
    if (oc->sweep > hz.dilation * nearest) hz.sweep = oc->sweep;
    for (int l = 1; l <= hz.levels; l++) {
      hz.max_depth[l] = occl_pyr.mx[l];
      hz.min_depth[l] = occl_pyr.mn[l];
    }
  }
  /* again when a buffer moved while the jobs were made (an arena grown for a later job: an earlier one holds the old
   * buffer); the second time every buffer is made and none moves */
  for (int pass = 0; pass < 2; pass++) {
  uint32_t moves = t3_wgpu_buf_moves();
  t3_wgpu_cull_begin(w);
  any = false;
  r->info.triangle_cull_tested = tested0;
  r->info.meshlets_tested = meshes0;
  for (int i = 0; i < r->opaque.n; i++) {
    r->tc_job[i] = -1;
    const render_item *it = &r->opaque.items[i];
    t3_object *o = it->object;
    t3_geometry *g = it->geometry;
    const t3_material *m = it->material;
    if (it->batch_count || o->type != T3_MESH || g->morph_count || m->wireframe) continue;
    t3_attribute *pos = g->attributes[T3_ATTR_POSITION];
    if (!pos || pos->item_size != 3) continue;
    int total = g->index ? g->index->count : pos->count;
    int start = g->draw_start, end = g->draw_count < 0 ? total : g->draw_start + g->draw_count;
    if (it->group) {
      if (it->group->start > start) start = it->group->start;
      if (it->group->start + it->group->count < end) end = it->group->start + it->group->count;
    }
    if (start < 0) start = 0;
    if (end > total) end = total;
    int ntri = (end - start) / 3;
    if (ntri < min) continue;
    uint8_t ioff[T3_WGPU_INTER_SLOTS], istride = 0;
    const t3_attribute *inamed[T3_WGPU_INTER_SLOTS - T3_ATTR_COUNT];
    uint32_t ibase = 0;
    WGPUBuffer vb = t3_wgpu_geometry_interleaved(w, g, ioff, &istride, &ibase, inamed);
    if (!vb || ioff[T3_ATTR_POSITION] == 255) continue;
    t3_wgpu_cull_job J;
    memset(&J, 0, sizeof J);
    if (g->index) {
      uint32_t fmt = 0, first = 0;
      J.ibuf = t3_wgpu_index(w, g->index, &fmt, &first);
      if (!J.ibuf || !t3_wgpu_index_in_arena(w, g->index)) continue;
      J.u16 = fmt == WGPUIndexFormat_Uint16;
      J.first = first + (uint32_t)start;
    } else J.first = (uint32_t)start;
    uint32_t cbase = 0;
    J.vbuf = t3_wgpu_cull_positions(w, pos, &cbase);
    if (!J.vbuf) continue;
    J.vbase = cbase; J.nverts = (uint32_t)pos->count;
    /* the tiles' spheres (made on the CPU, at most TC_TILE_BUDGET triangles' worth a render) */
    WGPUBuffer tb = NULL;
    bool full = !start && ntri * 3 == (g->index ? g->index->count : pos->count);
    J.tbase = start % 3 ? UINT32_MAX : t3_wgpu_cull_tiles(w, g->index, pos, &budget, &tb, r->tc_meshlets && full ? &J.meshlets : NULL);
    if (J.tbase != UINT32_MAX && tb != J.vbuf) { J.tbase = UINT32_MAX; J.meshlets = 0; }
    J.ttile0 = (uint32_t)(start / 3);
    double M[16], MVP[16];
    for (int k = 0; k < 16; k++) M[k] = o->matrix_world.e[k];
    m4d_mul(MVP, PV, M);
    for (int k = 0; k < 16; k++) J.mvp[k] = (float)MVP[k];
    J.ntri = (uint32_t)ntri;
    uint8_t cm = m->side == T3_DOUBLE_SIDE ? 0 : m->side == T3_BACK_SIDE ? 2 : 1;
    J.cull = tc_wrong() ? (cm ? (uint8_t)(3 - cm) : 1) : cm;   /* (the test's control: the faces the pipeline keeps) */
    J.base_vertex = (int32_t)ibase;
    /* the bound on the clip position's difference (clip units): the vertex program rounds the model-view matrix's
     * translation (the model's and the view's, which cancel), the view position and the projection in float, this
     * compute a model-view-projection rounded once; 1.5e-6 is some 25 float roundings of the largest term */
    if (!g->has_bounding_sphere) t3_geometry_compute_bounding_sphere(g);
    double sc = 0;
    for (int c = 0; c < 3; c++) { double s = fabs(M[c * 4]) + fabs(M[c * 4 + 1]) + fabs(M[c * 4 + 2]); if (s > sc) sc = s; }
    double ext = fabs(g->bounding_sphere.center.x) + fabs(g->bounding_sphere.center.y) + fabs(g->bounding_sphere.center.z) + 2 * g->bounding_sphere.radius;
    double K = fabs(M[12]) + fabs(M[13]) + fabs(M[14]) + tv + sc * ext;
    J.u = (float)(1.5e-6 * (pn + 1) * K);
    if (hz.levels && J.meshlets && o->frustum_culled) {
      double old[16];
      for (int k = 0; k < 16; k++) old[k] = oc->view_proj.e[k];
      m4d_mul(MVP, old, M);
      for (int k = 0; k < 16; k++) J.hiz[k] = (float)MVP[k];
      for (int a = 0; a < 3; a++) {
        int row = a == 2 ? 3 : a;
        double x = old[row], y = old[4+row], z = old[8+row];
        double norm = sqrt(x*x + y*y + z*z);
        J.hiz[16+a] = (float)(oc->grow * norm + 4e-6 * (norm * K + fabs(old[12+row]) + 1));
      }
      J.hiz[19] = 1.00001f + oc->margin;
    }
    int id = t3_wgpu_cull_add(w, &J);
    if (id < 0) continue;
    r->tc_job[i] = id;
    r->tc_cull[i] = cm;
    r->info.meshlets_tested += J.meshlets;
    r->info.triangle_cull_tested += (unsigned)ntri;
    any = true;
  }
  if (t3_wgpu_buf_moves() == moves) break;
  }
  if (any) r->tc_live = t3_wgpu_cull_run(w, (float)vx, (float)vy, (float)vw, (float)vh, r->wg_samples, &hz);
  if (r->tc_live) r->info.meshlets_hiz += hz.submitted;
}
/* draw item it from its culled list when it has one and this draw is the one culled for (its cull mode, base vertex,
 * a program that places vertices as the compute did) */
static bool tc_draw(t3_renderer *r, const render_item *it, t3_gen_gl *gl, const t3_material *state, const struct wgpu_plan *P,
                    int instances, uint32_t first_instance, int count) {
  if (!r->tc_live || r->rendering_shadows || P->topology != 0 || instances != 1 || first_instance) return false;
  /* (it may be an item of another list, the transparent one say: t3__item_index, not a pointer subtraction) */
  int i = t3__item_index(r->opaque.items, r->opaque.n, sizeof *it, it);
  if (i < 0 || r->tc_job[i] < 0) return false;
  uint8_t cull = state->side == T3_DOUBLE_SIDE ? 0 : state->side == T3_BACK_SIDE ? 2 : 1;
  if (cull != r->tc_cull[i] || (int32_t)P->base_vertex != t3_wgpu_cull_base_vertex(r->wgpu, r->tc_job[i]) || !gl_plain_position(gl)) return false;
  if (!t3_wgpu_cull_draw(r->wgpu, r->tc_job[i])) return false;
  r->info.calls++;
  r->info.triangles += (unsigned)(count / 3);
  r->info.triangle_cull_draws++;
  return true;
}
/* one draw with program gl; state: the material whose render state (side, depth, blending) applies, or NULL for a
 * shadow caster's (caster_of the item's material, copied only when the draw plans) */
static void wgpu_draw_prog(t3_renderer *r, const render_item *it, const t3_camera *cam, t3_gen_gl *gl, const t3_material *state,
                           struct wgpu_ro *ro) {
  t3_material cstate;
  bool caster = !state;
  if (caster) state = it->material;   /* (its side, for a transmission copy: no caster program has one) */
  if (gl->src->features & T3_GEN_TRANSM) wgpu_viewport_copy(r, state->side == T3_BACK_SIDE);
  t3_object *o = it->object;
  const t3_material *m = it->material;
  t3_geometry *g = it->geometry;
  bool batched = it->batch_count > 0;
  if (gl->render_stamp != r->stamp) { gen_fill_frame(r, gl, cam); gl->render_stamp = r->stamp; }
  gen_set_aux(r, m);
  gen_fill_draw(r, gl, m, o, batched);
  r->ext_cam = cam;
  if (!gen_fill_ext(r, gl, m, o)) { r->info.skipped++; return; }
  t3_wgpu *w = r->wgpu;
  WGPURenderPassEncoder pass = t3_wgpu_pass_encoder(w);
  /* the bind groups first: the textures they bind decide the pipeline's layout (the plan's ufloat) */
  uint32_t ufloat[T3_GEN_MAX_GROUPS] = { 0 };
  if (!wgpu_bind_groups(r, gl, m, o, g, NULL, ufloat)) return;
  /* the plan: the render object's when its inputs are what they were and no buffer moved, else made (and kept) */
  struct wgpu_plan local, *P = &local;
  WGPUBuffer lvbs[16]; uint64_t lvoffs[16];
  const WGPUBuffer *vbs = lvbs;
  const uint64_t *voffs = lvoffs;
  if (ro && ro_reusable(ro, o) && !memcmp(ufloat, ro->plan.ufloat, sizeof ufloat)) {
    P = &ro->plan;
    vbs = P->vbs; voffs = P->voffs;
    if (ro_test_verify() == 1) {
      if (caster) caster_of(&cstate, it->material);
      if (!wgpu_plan_draw(r, it, gl, caster ? &cstate : state, ufloat, &local, lvbs, lvoffs)) { fprintf(stderr, "three.c render object check: %s: the plan kept, the draw now skipped\n", gl->src->state); abort(); }
      bool same = local.pipe == P->pipe && local.nvb == P->nvb && local.base_vertex == P->base_vertex && local.first_instance == P->first_instance &&
                  local.ib == P->ib && local.ifmt == P->ifmt && local.ifirst == P->ifirst;
      for (int k = 0; same && k < P->nvb; k++) same = lvbs[k] == P->vbs[k] && lvoffs[k] == P->voffs[k];
      if (!same) { fprintf(stderr, "three.c render object check: %s: the kept plan differs from the plan made now\n", gl->src->state); abort(); }
    }
  } else {
    if (caster) caster_of(&cstate, it->material);
    if (!wgpu_plan_draw(r, it, gl, caster ? &cstate : state, ufloat, &local, lvbs, lvoffs)) { if (ro) ro->planned = false; return; }
    if (ro && local.nvb <= RO_VB) {
      ro->plan = local;
      memcpy(ro->plan.vbs, lvbs, sizeof(WGPUBuffer) * (size_t)local.nvb);
      memcpy(ro->plan.voffs, lvoffs, sizeof(uint64_t) * (size_t)local.nvb);
      ro->moves = t3_wgpu_buf_moves();
      ro->dsig = ro->dsig_now;
      ro->planned = true;
    } else if (ro) ro->planned = false;
  }
  if (r->depth_prepass && !r->rendering_shadows) pp_add(r, it);
  t3_wgpu_set_pipeline(w, P->pipe);
  for (int k = 0; k < P->nvb; k++) t3_wgpu_set_vertex_buffer(w, k, vbs[k], voffs[k]);
  uint32_t base_vertex = P->base_vertex, first_instance = P->first_instance;
  /* draw range x group range, as issue_draw (a wireframe's twice over its own index, as r187's rangeFactor) */
  bool wire = !caster && wgpu_wire(state, o);
  const t3_attribute *index = wire ? t3__wireframe_index(g) : g->index;
  int f = wire ? 2 : 1;
  int total = index ? index->count : g->attributes[T3_ATTR_POSITION]->count;
  int start = g->draw_start * f, end = g->draw_count < 0 ? total : (g->draw_start + g->draw_count) * f;
  if (it->group) {
    if (it->group->start * f > start) start = it->group->start * f;
    if ((it->group->start + it->group->count) * f < end) end = (it->group->start + it->group->count) * f;
  }
  if (start < 0) start = 0;
  if (end > total) end = total;
  int count = end - start;
  if (count <= 0) return;
  int instances = batched ? it->batch_count : o->type == T3_INSTANCED_MESH ? ((t3_instanced_mesh *)o)->count : 1;
  if (o->type == T3_BATCHED_MESH && index) {
    /* the runs of visible instances (t3__batched_runs), each one draw */
    t3_wgpu_set_index_buffer(w, P->ib, P->ifmt);
    const int *runs;
    bool tr = state->transparent && !r->rendering_shadows;
    int nr = t3__batched_runs((t3_batched_mesh *)o, r->rendering_shadows ? &r->shadow_frustum : &r->frustum, tr ? &cam->matrix_world_inverse : NULL, &runs);
    for (int k = 0; k < nr; k++) {
      wgpuRenderPassEncoderDrawIndexed(pass, (uint32_t)runs[k * 2 + 1], 1, P->ifirst + (uint32_t)runs[k * 2], (int32_t)base_vertex, 0);
      r->info.calls++;
      r->info.triangles += (unsigned)(runs[k * 2 + 1] / 3);
    }
    return;
  }
  /* an InstancedMesh partly in view: the runs of its instances in view, each a draw (the same instances, in the
   * same order, with the instance index each had: firstInstance carries the run's start) */
  if (o->type == T3_INSTANCED_MESH && !batched) {
    const int *runs;
    bool occl = !r->rendering_shadows && r->occl && r->occl->depth && r->occl->camera == r->camera;
    /* (a view's runs are kept by the renderer and its render's stamp: its prepass and colour pass test once; a point
     * light's faces share a stamp, so shadow passes are not kept) */
    int nr = t3__instance_runs((t3_instanced_mesh *)o, g, r->rendering_shadows ? &r->shadow_frustum : &r->frustum,
                               occl ? t3__occl_block_hidden : NULL, r, r->rendering_shadows ? 0 : iruns_key(r),
                               P->topology == 0 ? count / 3 : count, &runs);
    if (nr >= 0) {
      if (index) t3_wgpu_set_index_buffer(w, P->ib, P->ifmt);
      int drawn = 0;
      for (int k = 0; k < nr; k++) {
        drawn += runs[k * 2 + 1];
        if (index)
          wgpuRenderPassEncoderDrawIndexed(pass, (uint32_t)count, (uint32_t)runs[k * 2 + 1], P->ifirst + (uint32_t)start, (int32_t)base_vertex,
                                           first_instance + (uint32_t)runs[k * 2]);
        else
          wgpuRenderPassEncoderDraw(pass, (uint32_t)count, (uint32_t)runs[k * 2 + 1], (uint32_t)start + base_vertex, first_instance + (uint32_t)runs[k * 2]);
        r->info.calls++;
        if (P->topology == 0) r->info.triangles += (unsigned)(count / 3 * runs[k * 2 + 1]);
      }
      r->info.instances_culled += (unsigned)(instances - drawn);
      return;
    }
  }
  if (tc_draw(r, it, gl, state, P, instances, first_instance, count)) return;
  if (index) {
    t3_wgpu_set_index_buffer(w, P->ib, P->ifmt);
    wgpuRenderPassEncoderDrawIndexed(pass, (uint32_t)count, (uint32_t)instances, P->ifirst + (uint32_t)start, (int32_t)base_vertex, first_instance);
  } else {
    wgpuRenderPassEncoderDraw(pass, (uint32_t)count, (uint32_t)instances, (uint32_t)start + base_vertex, first_instance);
  }
  r->info.calls++;
  if (P->topology == 0) r->info.triangles += (unsigned)(count / 3 * instances);
}
/* a depth prepass's program (pass 2): the depth program where it draws the colour program's depth, else the colour one */
static t3_gen_gl *prepass_pick(t3_renderer *r, const render_item *it) {
  t3_gen_gl *gl = gen_prepass_program(r, it->object, it->geometry, it->material, it->batch_count > 0);
  return gl ? gl : gen_pick(r, it->material, it->object, it->geometry, it->batch_count > 0);
}
/* a colour draw's program (pass 0), or over the prepass's depth of a mesh it drew (pass 3): the one pp_equal_pick
 * draws with (the same program, or with T3_TEST_PREPASS_EQUAL=2 or 3 its twin without discards) */
static t3_gen_gl *colour_pick(t3_renderer *r, const render_item *it, uint8_t pass) {
  t3_gen_gl *gl = gen_pick(r, it->material, it->object, it->geometry, it->batch_count > 0);
  t3_material eq;
  t3_gen_gl *t = gl && pass == 3 ? pp_equal_pick(r, it, gl, &eq) : NULL;
  return t ? t : gl;
}
/* the program a draw takes: its render object's while its signature holds, else chosen (and kept) */
static t3_gen_gl *ro_program(t3_renderer *r, const render_item *it, struct wgpu_ro *ro, uint8_t pass, uint64_t sig) {
  t3_gen_gl *gl = ro && ro->sig == sig ? ro->gl : NULL;
  if (gl && ro_test_verify() == 1) {
    t3_gen_gl *now = pass == 1 ? gen_caster_program_b(r, it->object, it->geometry, it->material, false) : pass == 2 ? prepass_pick(r, it) : colour_pick(r, it, pass);
    if (now != gl) { fprintf(stderr, "three.c render object check: the kept program %s differs from the one chosen now (%s)\n", gl->src->state, now ? now->src->state : "none"); abort(); }
  }
  if (gl) return gl;
  gl = pass == 1 ? gen_caster_program_b(r, it->object, it->geometry, it->material, it->batch_count > 0)
     : pass == 2 ? prepass_pick(r, it) : colour_pick(r, it, pass);
  if (ro) {
    if (ro->sig != sig || ro->gl != gl) ro->planned = false;
    ro->sig = gl ? sig : 0;   /* (no program: chosen again next time, noted and counted again as now) */
    ro->gl = gl;
  }
  return gl;
}
/* a shadow caster's draw (count > 0: an auto-instanced group, its matrices at offset in the pass's instance stream), with
 * the material's state under r187's shadow overrides: overrideMaterial.side = material.shadowSide ??
 * shadowSide[material.side], opaque, depth tested and written; the state is copied only when the draw plans */
static void wgpu_cast_one(t3_renderer *r, t3_object *o, t3_geometry *g, const t3_material *src, const t3_group *grp,
                          const t3_camera *sc, int count, int offset) {
  render_item it = { o, g, (t3_material *)src, grp, 0, 0, count, offset };
  it.gen_off = -1;
  uint64_t dsig = 0, ctx = 0, sig = ro_test_off() ? 0 : ro_signature(r, &it, 1, &dsig, &ctx);
  struct wgpu_ro *ro = sig ? ro_of(r, &it, 1, ctx) : NULL;
  if (ro) ro->dsig_now = dsig;
  t3_gen_gl *gl = ro_program(r, &it, ro, 1, sig);
  if (gl) wgpu_draw_prog(r, &it, sc, gl, NULL, ro);
}
static void wgpu_draw_item(t3_renderer *r, const render_item *it, const t3_camera *cam) {
  /* a depth prepass draws with the depth programs where they draw the same depth (pass 2: gen_prepass_program) */
  uint8_t pass = r->depth_prepass ? 2 : 0;
  /* pass 3: a colour draw over the prepass's depth of a mesh the prepass drew, with no depth written (pp_drawn) */
  t3_material nowrite;
  const t3_material *state = it->material;
  if (!pass && pp_drawn(r, it)) {
    pass = 3;
    nowrite = *it->material;
    nowrite.depth_write = false;
    state = &nowrite;
  }
  uint64_t dsig = 0, ctx = 0, sig = ro_test_off() ? 0 : ro_signature(r, it, pass, &dsig, &ctx);
  struct wgpu_ro *ro = sig ? ro_of(r, it, pass, ctx) : NULL;
  if (ro) ro->dsig_now = dsig;
  t3_gen_gl *gl = ro_program(r, it, ro, pass, sig);
  if (!gl) return;
  if (pass == 2 && gl->src->kind == T3_GEN_DEPTH) r->info.prepass_depth++;
  if (pass == 3) {   /* (a program that discards over the prepass's depth: tested EQUAL, pp_equal_pick) */
    t3_material eq;
    if (pp_equal_pick(r, it, gl, &eq)) { nowrite = eq; r->info.prepass_equal++; }
  }
  wgpu_draw_prog(r, it, cam, gl, state, ro);
}
static void wgpu_draw_transparent(t3_renderer *r, render_item *it, const t3_camera *cam) {
  if (!two_passes(it->material)) { wgpu_draw_item(r, it, cam); return; }
  t3_material *m = (t3_material *)it->material;
  static const t3_side order[3] = { T3_BACK_SIDE, T3_FRONT_SIDE, T3_DOUBLE_SIDE };
  for (int k = 0; k < 3; k++) {
    m->side = order[k];
    it->ro_stamp = 0;   /* (its signature has the side) */
    if (k < 2) wgpu_draw_item(r, it, cam);
  }
}
/* t3_renderer_set_prepass_layers: the opaque meshes of [o0, o1) on those layers drawn depth-only first, in the colour
 * render's own pass and from its own sorted list (no second walk, sort or pass): the colour draws after them shade each
 * of their pixels once */
static void wgpu_inline_prepass(t3_renderer *r, const t3_camera *cam, int o0, int o1) {
  if (!(r->prepass_layers || pp_enclosing_on(r)) || r->depth_prepass || r->transparent_only || !r->wg_depth_format) return;
  r->depth_prepass = true;
  pp_reset(r);
  for (int i = o0; i < o1; i++) {
    const render_item *it = &r->opaque.items[i];
    if (!pp_inline_takes(r, it, cam)) continue;
    wgpu_draw_item(r, it, cam);
  }
  r->depth_prepass = false;
  r->pp_inline = true;
}

/* r187's shadow pass on WebGPU (ShadowNode / PointShadowNode with the
 * WebGPU coordinate system): a Depth24Plus map per casting light, cleared
 * and drawn with the caster programs from the light's camera; a point
 * light's six faces use WebGPU's cube directions */
static void wgpu_shadow_maps(t3_renderer *r, t3_scene *scene) {
  if (!r->shadow_map_enabled || !r->caster_count) return;
  t3_wgpu *w = r->wgpu;
  r->rendering_shadows = true;
  int pf = r->wg_pass_format, df = r->wg_depth_format, ns = r->wg_samples;
  bool flip = r->wg_flip;
  /* forward_shadows: the caster passes are forward whatever the view's depth is */
  bool rev = r->reversed_depth;
  if (rev && r->forward_shadows) { r->reversed_depth = false; t3_wgpu_set_reversed_depth(w, false); }
  r->wg_pass_format = 0; r->wg_depth_format = r->reversed_depth ? WGPUTextureFormat_Depth32Float : WGPUTextureFormat_Depth24Plus; r->wg_samples = 1; r->wg_flip = false;
  for (int i = 0; i < r->caster_count; i++) {
    t3_light *l = r->casters[i];
    t3_light_shadow *sh = l->shadow;
    struct gen_shadow *s = gen_shadow_of(r, l, true);
    if (!s) continue;
    bool point = l->base.type == T3_POINT_LIGHT;
    int mw = sh->map_width, mh = point ? sh->map_width : sh->map_height;
    if (shadow_keep(r, s, mw, mh, point)) continue;
    s->rendered = true;
    WGPUTextureView faces[6];
    t3_wgpu_depth_map(w, &s->wg, mw, mh, point, faces);
    s->w = mw; s->h = mh; s->cube = point;
    for (int face = 0; face < (point ? 6 : 1); face++) {
      if (point) {
        static const float dirs[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
        static const float ups[6][3] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };
        t3_camera *c = sh->camera;
        float far = l->distance ? l->distance : c->far;
        if (far != c->far) { c->far = far; t3_camera_update_projection_matrix(c); }
        t3_vec3 lp = t3_mat4_get_position(&l->base.matrix_world);
        c->base.position = lp;
        c->base.up = t3_v3(ups[face][0], ups[face][1], ups[face][2]);
        t3_object_look_at(c, lp.x + dirs[face][0], lp.y + dirs[face][1], lp.z + dirs[face][2]);
        t3_object_update_matrix_world(c, false);
        t3_mat4_identity(&sh->matrix);
        sh->matrix.e[12] = -lp.x; sh->matrix.e[13] = -lp.y; sh->matrix.e[14] = -lp.z;
        t3_mat4_multiply(&r->shadow_proj_screen, &c->projection_matrix, &c->matrix_world_inverse);
        t3_frustum_from_matrix(&r->shadow_frustum, &r->shadow_proj_screen);
      } else {
        /* (WebGPU's shadow matrix keeps z from a [0,1] projection; with the
         * GL projection and GL bias the product is the same matrix) */
        shadow_update_matrices(r, l);
      }
      t3_wgpu_pass P = { .depth = faces[face], .vw = mw, .vh = mh };
      t3_wgpu_begin_pass(w, &P);
      for (int k = 0; k < r->gen_n; k++) if (r->gen[k].gl) r->gen[k].gl->render_stamp = r->gen[k].gl->ext_stamp = 0;   /* frame data = this light's camera */
      gen_casters(r, &scene->base, l->shadow->camera);
      t3_wgpu_end_pass(w);
    }
  }
  for (int k = 0; k < r->gen_n; k++) if (r->gen[k].gl) r->gen[k].gl->render_stamp = r->gen[k].gl->ext_stamp = 0;   /* the main camera next */
  if (rev && r->forward_shadows) { r->reversed_depth = true; t3_wgpu_set_reversed_depth(w, true); }
  r->wg_pass_format = pf; r->wg_depth_format = df; r->wg_samples = ns; r->wg_flip = flip;
  r->rendering_shadows = false;
}

/* r187's output pass on WebGPU: its generated output program over the
 * linear target, into the output texture */
static void wgpu_output_pass(t3_renderer *r, WGPUTextureView scene_view, WGPUTextureView out_view) {
  static const char *const tm[] = { NULL, "tmlinear", "tmreinhard", "tmcineon", "tmaces", NULL, "tmagx", "tmneutral" };
  char name[64] = "output";
  if (r->tone_mapping > 0 && r->tone_mapping < 8 && tm[r->tone_mapping]) {
    strcat(name, "+"); strcat(name, tm[r->tone_mapping]);
    if (r->output_color_space != T3_SRGB_COLOR_SPACE) strcat(name, "+lin");
  }
  const t3_gen_program *src = gen_by_name(r, name);
  t3_gen_gl *gl = src ? gen_program_enc(r, src, false) : NULL;
  if (!gl || !gl->complete) { gen_note(r, "no output pass program"); return; }
  t3_wgpu *w = r->wgpu;
  t3_wgpu_pass P = { .color = out_view, .load_color = true, .vx = r->view_x, .vy = r->view_y, .vw = r->view_w, .vh = r->view_h,
                     .scissor = r->scissor_test, .sx = r->sc_x, .sy = r->sc_y, .sw = r->sc_w, .sh = r->sc_h };
  t3_wgpu_begin_pass(w, &P);
  gen_fill_frame(r, gl, NULL);
  for (int k = gl->n_frame_ops; k < gl->n_ops; k++)
    if (gl->ops[k].op == GOP_TEX_FLIPY) { uint32_t zero = 0; memcpy(t3_gen_gl_op(gl, &gl->ops[k]), &zero, 4); }   /* WebGPU: no flip */
  t3_wgpu_state st;
  memset(&st, 0, sizeof st);
  st.color = r->wg_ext_out ? r->wg_ext_out_format : r->wg_out_format;
  st.color_write = 1;
  st.strides[0] = 3;
  wgpu_bind_groups(r, gl, NULL, NULL, NULL, scene_view, st.ufloat);
  WGPURenderPipeline p = t3_wgpu_pipeline(w, gl, &st, NULL);
  t3_wgpu_set_pipeline(w, p);
  static const float tri[9] = { -1, 3, 0, -1, -1, 0, 3, -1, 0 };   /* QuadMesh's triangle */
  WGPUBuffer vb = t3_wgpu_floats(w, &r->wg_quad, NULL, 0);
  if (!vb) vb = t3_wgpu_floats(w, &r->wg_quad, tri, 9);
  t3_wgpu_set_vertex_buffer(w, 0, vb, 0);
  wgpuRenderPassEncoderDraw(t3_wgpu_pass_encoder(w), 3, 1, 0, 0);
  t3_wgpu_end_pass(w);
}

/* the attachments a render (or clear) draws into: the render target's, or
 * the canvas side's (r187's linear RGBA16F target, or the output texture
 * itself when the output needs no conversion) */
/* Whether this render's programs encode their own colour into the output texture (t3_renderer_set_encoded_blending): not
 * into a target of the application's, and not in fog, by several cameras or in two halves, which stay r187's */
static bool wgpu_encodes(const t3_renderer *r) {
  return r->encoded_blending && !r->target && !r->has_ext_target && r->output_color_space == T3_SRGB_COLOR_SPACE &&
         r->tone_mapping != T3_CUSTOM_TONE_MAPPING && !r->fog && !r->mv_n && !r->opaque_only && !r->transparent_only;
}
/* the clear colour as the attachment holds it: WebGLRenderer's is encoded and multiplied by its alpha, never tone mapped */
static void wgpu_clear_colour(const t3_renderer *r, t3_color c, float alpha, float out[4]) {
  if (r->wg_encoded) { c.r = t3_linear_to_srgb(c.r) * alpha; c.g = t3_linear_to_srgb(c.g) * alpha; c.b = t3_linear_to_srgb(c.b) * alpha; }
  out[0] = c.r; out[1] = c.g; out[2] = c.b; out[3] = alpha;
}
typedef struct { WGPUTextureView color, resolve, later, depth, out; bool direct, ext; int mrt_n; WGPUTextureView mrt[3], mrt_resolve[3]; } wgpu_dest;
static bool depth_has_stencil(int f) { return f == WGPUTextureFormat_Depth24PlusStencil8 || f == WGPUTextureFormat_Depth32FloatStencil8 || f == WGPUTextureFormat_Stencil8; }
static void wgpu_destination(t3_renderer *r, wgpu_dest *d) {
  t3_wgpu *w = r->wgpu;
  memset(d, 0, sizeof *d);
  r->wg_flip = false;
  r->wg_mrt_n = 0;
  if (!r->target && r->has_ext_target) {
    /* the embedder's attachments, drawn into directly: the output conversion
     * (sRGB encode, tone mapping) is the embedder's own pass */
    const t3_external_target *et = &r->ext_target;
    if (r->output_color_space == T3_SRGB_COLOR_SPACE || r->tone_mapping)
      gen_note(r, "an external WebGPU target is drawn directly: set the output colour space linear and tone mapping off, and convert in your own pass");
    d->color = (WGPUTextureView)et->color;
    d->resolve = et->samples > 1 && !et->keep_multisampled ? (WGPUTextureView)et->color_resolve : NULL;
    d->later = et->samples > 1 && et->keep_multisampled ? (WGPUTextureView)et->color_resolve : NULL;
    d->depth = (WGPUTextureView)et->depth;
    d->direct = d->ext = true;
    r->wg_pass_format = et->color ? et->color_format : 0;
    r->wg_depth_format = et->depth ? et->depth_format : 0;
    r->wg_samples = et->samples > 1 ? et->samples : 1;
    r->wg_flip = et->flip_y;
    /* MRT: the embedder's extra attachments, resolved as the colour is */
    if (et->color && et->mrt_count > 0 && t3_wgpu_compat(r->wgpu))
      gen_note(r, "MRT attachments need a core WebGPU device (compatibility mode): the colour alone is drawn (t3_renderer_mrt_supported)");
    else if (et->color && et->mrt_count > 0) {
      d->mrt_n = r->wg_mrt_n = et->mrt_count < 3 ? et->mrt_count : 3;
      for (int k = 0; k < d->mrt_n; k++) {
        d->mrt[k] = (WGPUTextureView)et->mrt[k];
        /* (resolved at the pass's end with keep_multisampled too: the passes after draw only into the colour) */
        d->mrt_resolve[k] = et->samples > 1 ? (WGPUTextureView)et->mrt_resolve[k] : NULL;
        r->wg_mrt_fmt[k] = et->mrt_format[k];
      }
      r->wg_mrt_blended = et->mrt_blended;
    }
    return;
  }
  if (r->target) {
    t3_wgpu_rt T;
    t3_wgpu_render_target(w, r->target, &T);
    d->color = T.color; d->resolve = T.resolve; d->depth = T.depth;
    d->direct = true;
    r->wg_pass_format = T.color_format;
    r->wg_depth_format = T.depth_format;
    r->wg_samples = T.samples;
    return;
  }
  d->out = r->wg_ext_out ? (WGPUTextureView)r->wg_ext_out : t3_wgpu_target(w, &r->wg_out, r->width, r->height, r->wg_out_format, true);
  /* r187 draws straight into the canvas when the output needs no conversion
   * (no tone mapping, linear output colour space): no target, no output pass */
  d->direct = (r->output_color_space != T3_SRGB_COLOR_SPACE && !r->tone_mapping) || r->wg_encoded;
  WGPUTextureView single = d->direct ? d->out : t3_wgpu_target(w, &r->wg_color, r->width, r->height, WGPUTextureFormat_RGBA16Float, true);
  r->wg_pass_format = d->direct ? (r->wg_ext_out ? r->wg_ext_out_format : r->wg_out_format) : WGPUTextureFormat_RGBA16Float;
  r->wg_depth_format = t3_wgpu_depth_format(w);
  /* new WebGPURenderer({ antialias: true }): r187 draws the scene multisampled (WebGPU's 4) and resolves it into what
   * a pass of one sample draws into, before the output pass reads it. A compatibility mode device multisamples no half
   * floats: there only linear output, which goes straight to the output, is (an encoded render's transmission pass draws
   * half floats with the same samples) */
  r->wg_samples = r->msaa_samples > 1 && ((d->direct && !r->wg_encoded) || !t3_wgpu_compat(w)) ? 4 : 1;
  if (r->wg_samples > 1) {
    d->color = t3_wgpu_target_ms(w, &r->wg_color_ms, r->width, r->height, (WGPUTextureFormat)r->wg_pass_format, false, 4);
    d->resolve = single;
    d->depth = t3_wgpu_target_ms(w, &r->wg_depth_ms, r->width, r->height, (WGPUTextureFormat)r->wg_depth_format, false, 4);
  } else {
    d->color = single;
    d->depth = t3_wgpu_target(w, &r->wg_depth, r->width, r->height, (WGPUTextureFormat)r->wg_depth_format, false);
  }
}

/* WebGLRenderer.renderTransmissionPass, before a render whose programs encode their colour: what a transmissive material
 * lets through (the opaque objects, then the back faces of the two-sided transmissive ones) drawn as linear light, not
 * tone mapped, and copied with its mips for the render to read. With nothing opaque behind it that is half-transparent
 * white, as there. main: the render's own pass, for its viewport and scissor */
static void wgpu_transmission_pass(t3_renderer *r, t3_scene *scene, const t3_camera *cam, const t3_wgpu_pass *main) {
  t3_wgpu *w = r->wgpu;
  const int fmt = r->wg_pass_format;
  r->wg_encoded = false;
  r->wg_pass_format = WGPUTextureFormat_RGBA16Float;
  t3_wgpu_pass P = *main;
  WGPUTextureView light = t3_wgpu_target(w, &r->wg_color, r->width, r->height, WGPUTextureFormat_RGBA16Float, true);
  P.color = r->wg_samples > 1 ? t3_wgpu_target_ms(w, &r->wg_light_ms, r->width, r->height, WGPUTextureFormat_RGBA16Float, false, r->wg_samples) : light;
  P.resolve = r->wg_samples > 1 ? light : NULL;
  P.load_color = P.load_depth = false;
  if (scene->has_background && !scene->background_texture) wgpu_clear_colour(r, scene->background, 1, P.clear);
  else if (r->clear_alpha < 1) for (int k = 0; k < 4; k++) P.clear[k] = 0.5f;
  else wgpu_clear_colour(r, r->clear_color, 1, P.clear);
  t3_wgpu_begin_pass(w, &P);
  r->wg_cur_pass = P;
  r->wg_cur_src = (void *)light, r->wg_cur_later = NULL;
  r->wg_cur_src_format = WGPUTextureFormat_RGBA16Float;
  r->wg_cur_w = r->width, r->wg_cur_h = r->height;
  gen_background(r, scene, cam);
  for (int i = 0; i < r->opaque.n; i++) wgpu_draw_item(r, &r->opaque.items[i], cam);
  /* (each sees what is drawn so far: the copy its first draw makes) */
  backpass_side(r, T3_BACK_SIDE);
  for (int i = 0; i < r->backpass.n; i++) wgpu_draw_item(r, &r->backpass.items[i], cam);
  backpass_side(r, T3_FRONT_SIDE);
  t3_wgpu_end_pass(w);
  r->wg_vp_view[0] = r->wg_vp_view[1] =
    t3_wgpu_viewport_copy(w, &r->wg_vp[0], light, WGPUTextureFormat_RGBA16Float, r->width, r->height, false);
  r->vp_done[0] = r->vp_done[1] = true;
  r->wg_encoded = true;
  r->wg_pass_format = fmt;
}
static bool transmits(const t3_material *m) { return m && m->type == T3_MESH_PHYSICAL_MATERIAL && m->transmission > 0; }

static void wgpu_render(t3_renderer *r, t3_scene *scene, const t3_camera *cam) {
  t3_wgpu *w = r->wgpu;
  if (!++r->ro_frame) r->ro_frame = 1;   /* (render objects: the renders drawn) */
  int items = r->opaque.n + r->transparent.n + 4;
  /* each shadow pass (a light, or a point light's face) draws its casters
   * too, from the same stream */
  int passes = 1;
  if (r->shadow_map_enabled)
    for (int i = 0; i < r->caster_count; i++) passes += r->casters[i]->base.type == T3_POINT_LIGHT ? 6 : 1;
  const bool encodes = wgpu_encodes(r), light_pass = encodes && wgpu_lists_transmit(r);
  passes += light_pass;
  r->wg_encoded = false;   /* (what comes before the colour pass encodes nothing) */
  t3_wgpu_begin_frame(w, (size_t)items * passes * 2048);
  int timer = r->gpu_timing ? t3_wgpu_timer_begin(w, &r->info) : -1;
  if (r->inst_n) t3_wgpu_floats(w, &r->wg_inst, r->inst, (size_t)r->inst_n * INST_FLOATS);
  wgpu_shadow_maps(r, scene);
  material_hook_colour_again(r);
  r->wg_encoded = encodes;
  wgpu_dest D;
  wgpu_destination(r, &D);
  bool bg_color = scene->has_background && !scene->background_texture;
  t3_color cc = bg_color ? scene->background : r->clear_color;
  bool clear = bg_color || r->auto_clear;
  t3_wgpu_pass P = { .color = D.color, .resolve = D.resolve, .depth = D.depth, .load_color = !clear, .load_depth = !r->auto_clear,
                     .mrt_n = D.mrt_n };
  wgpu_clear_colour(r, cc, bg_color ? 1 : r->clear_alpha, P.clear);
  for (int k = 0; k < D.mrt_n; k++) P.mrt[k] = D.mrt[k], P.mrt_resolve[k] = D.mrt_resolve[k];
  if (D.ext) {
    /* the embedder's load ops and clear values (a scene background colour still wins for the colour) */
    const t3_external_target *et = &r->ext_target;
    P.load_color = et->load_color && !bg_color;
    P.load_depth = et->load_depth;
    if (!bg_color) memcpy(P.clear, et->clear_rgba, sizeof P.clear);
    P.depth_clear_set = true; P.clear_depth = et->clear_depth;
    P.stencil = depth_has_stencil(et->depth_format); P.clear_stencil = (uint32_t)et->clear_stencil;
    P.dmin = et->depth_min; P.dmax = et->depth_max;
  }
  /* t3_renderer_render_transparent: over what the opaque render (and the embedder) drew, nothing cleared */
  if (r->transparent_only) P.load_color = P.load_depth = true;
  /* the samples not stored, unless a transmissive draw copies the colour mid-pass (the pass then goes on loading them) */
  if (D.ext && r->ext_target.discard_multisampled && D.resolve && !wgpu_lists_transmit(r)) P.discard_msaa = true;
  const t3_render_target *rt = r->target;
  if (rt) {
    /* the target's own viewport and scissor (top-left origin, as r187) */
    P.vx = rt->viewport[0]; P.vy = rt->viewport[1]; P.vw = rt->viewport[2]; P.vh = rt->viewport[3];
    P.scissor = rt->scissor_test; P.sx = rt->scissor[0]; P.sy = rt->scissor[1]; P.sw = rt->scissor[2]; P.sh = rt->scissor[3];
  } else {
    P.vx = r->view_x; P.vy = r->view_y; P.vw = r->view_w; P.vh = r->view_h;
    P.scissor = r->scissor_test; P.sx = r->sc_x; P.sy = r->sc_y; P.sw = r->sc_w; P.sh = r->sc_h;
  }
  if (light_pass) wgpu_transmission_pass(r, scene, cam, &P);
  {
    /* triangle culling for this pass's camera and viewport (a compute pass, recorded before the render pass) */
    int tw = rt ? rt->width : D.ext ? r->width : r->width, th = rt ? rt->height : r->height;
    if (P.vw > 0) tc_prepare(r, cam, P.vx, P.vy, P.vw, P.vh);
    else tc_prepare(r, cam, 0, 0, tw, th);
  }
  t3_wgpu_begin_pass(w, &P);
  backpass_side(r, T3_FRONT_SIDE);   /* (after the shadow maps, which see DoubleSide as r187's do) */
  /* what transmission copies: the colour drawn into (the resolve target when multisampled) */
  r->wg_cur_pass = P;
  /* (an external target's colour view, or its resolve view, must have TextureBinding usage;
   * with flip_y its rows are bottom-up and the copy flips them back) */
  r->wg_cur_src = (void *)(D.resolve ? D.resolve : D.later ? D.later : D.color);
  r->wg_cur_later = (void *)D.later;
  r->wg_cur_src_format = r->wg_pass_format;
  r->wg_cur_w = rt ? rt->width : r->width;
  r->wg_cur_h = rt ? rt->height : r->height;
  if (r->mv_n) {
    /* an ArrayCamera: each view's part of the lists into its viewport, inside this one pass */
    WGPURenderPassEncoder pe = t3_wgpu_pass_encoder(w);
    for (int k = 0; k < r->mv_n; k++) {
      const t3_camera *vc = mv_enter(r, k);
      const int *vp = r->mv[k].vp;
      wgpuRenderPassEncoderSetViewport(pe, (float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3], P.dmax > 0 ? P.dmin : 0, P.dmax > 0 ? P.dmax : 1);
      wgpuRenderPassEncoderSetScissorRect(pe, (uint32_t)vp[0], (uint32_t)vp[1], (uint32_t)vp[2], (uint32_t)vp[3]);
      if (!r->depth_prepass && !r->transparent_only) gen_background(r, scene, vc);
      wgpu_inline_prepass(r, vc, r->mv[k].o0, r->mv[k].o1);
      for (int i = r->mv[k].o0; i < r->mv[k].o1; i++) wgpu_draw_item(r, &r->opaque.items[i], vc);
      for (int i = r->mv[k].t0; i < r->mv[k].t1; i++) wgpu_draw_transparent(r, &r->transparent.items[i], vc);
    }
  } else {
  if (!r->depth_prepass && !r->transparent_only) gen_background(r, scene, cam);
  wgpu_inline_prepass(r, cam, 0, r->opaque.n);
  for (int i = 0; i < r->opaque.n; i++) wgpu_draw_item(r, &r->opaque.items[i], cam);
  if (r->backpass.n) {
    backpass_side(r, T3_BACK_SIDE);
    for (int i = 0; i < r->backpass.n; i++) wgpu_draw_item(r, &r->backpass.items[i], cam);
    backpass_side(r, T3_FRONT_SIDE);
  }
  /* (WebGLRenderer draws what transmits light before what is blended, whichever is further) */
  if (r->wg_encoded)
    for (int i = 0; i < r->transparent.n; i++)
      if (transmits(r->transparent.items[i].material)) wgpu_draw_transparent(r, &r->transparent.items[i], cam);
  for (int i = 0; i < r->transparent.n; i++)
    if (!r->wg_encoded || !transmits(r->transparent.items[i].material)) wgpu_draw_transparent(r, &r->transparent.items[i], cam);
  }
  backpass_side(r, T3_DOUBLE_SIDE);
  t3_wgpu_end_pass(w);
  if (r->tc_live) { r->tc_live = false; t3_wgpu_cull_end(w); }
  if (!D.direct && !r->depth_prepass) wgpu_output_pass(r, D.resolve ? D.resolve : D.color, D.out);
  if (!rt && !r->depth_prepass && !r->wg_encoded) count_output_pass(r);
  if (timer >= 0) t3_wgpu_timer_end(w, timer);
  t3_wgpu_end_frame(w);
  if (rt) t3_wgpu_render_target_done(w, r->target);
}

/* renderer.clear() on WebGPU: a pass whose load ops clear the linear target
 * (and the depth), whole attachments as r187's WebGPUBackend.clear; the
 * output texture is cleared to the encoded colour too, as the GLES path
 * clears the screen, so a later render with autoClear off finds it either way */
static bool wgpu_clear(t3_renderer *r, bool color, bool depth) {
  if (!r->wgpu) return false;
  t3_wgpu *w = r->wgpu;
  t3_wgpu_begin_frame(w, 0);
  r->wg_encoded = wgpu_encodes(r);
  wgpu_dest D;
  wgpu_destination(r, &D);
  t3_color cc = r->clear_color;
  t3_wgpu_pass P = { .color = D.color, .resolve = D.resolve, .depth = D.depth, .load_color = !color, .load_depth = !depth };
  wgpu_clear_colour(r, cc, r->clear_alpha, P.clear);
  if (D.ext) {
    const t3_external_target *et = &r->ext_target;
    P.depth_clear_set = true; P.clear_depth = et->clear_depth;
    P.stencil = depth_has_stencil(et->depth_format); P.clear_stencil = (uint32_t)et->clear_stencil;
  }
  t3_wgpu_begin_pass(w, &P);
  t3_wgpu_end_pass(w);
  if (color && !r->target && !D.direct) {
    t3_wgpu_pass O = { .color = D.out, .clear = { t3_linear_to_srgb(cc.r), t3_linear_to_srgb(cc.g), t3_linear_to_srgb(cc.b), r->clear_alpha } };
    if (r->output_color_space != T3_SRGB_COLOR_SPACE) { O.clear[0] = cc.r; O.clear[1] = cc.g; O.clear[2] = cc.b; }
    t3_wgpu_begin_pass(w, &O);
    t3_wgpu_end_pass(w);
  }
  t3_wgpu_end_frame(w);
  return true;
}

void t3_texture_adopt_wgpu(t3_texture *t, void *texture, void *view, int w, int h, int levels, bool owns) {
  t3__wgpu_release = t3_wgpu_release;   /* (an adopted texture may come before any renderer) */
  free(t->pixels);
  t->pixels = NULL;   /* never uploaded */
  t->width = w;
  t->height = h;
  t->flip_y = false;
  t->generate_mipmaps = false;
  t3_wgpu_adopt(t, (WGPUTexture)texture, (WGPUTextureView)view, levels, owns);
}
t3_texture *t3_texture_from_wgpu(void *texture, void *view, int w, int h, int levels, bool is_cube, bool owns) {
  t3_texture *t = t3_texture_new(1, 1, NULL);
  if (is_cube) {
    t->is_cube = t->needs_flip_env_map = true;
    t->mapping = T3_CUBE_REFLECTION_MAPPING;
  }
  if (levels <= 1) t->min_filter = T3_LINEAR;
  t3_texture_adopt_wgpu(t, texture, view, w, h, levels, owns);
  return t;
}
void t3_renderer_use_wgpu(t3_renderer *r, void *device, void *queue, int out_format) {
  t3__wgpu_release = t3_wgpu_release;
  r->wgpu = t3_wgpu_new((WGPUDevice)device, (WGPUQueue)queue, (WGPUTextureFormat)out_format);
  r->wg_out_format = out_format;
  r->auto_instancing = true;
}
bool t3_renderer_wgpu_read(t3_renderer *r, uint8_t *rgba) {
  return r->wgpu && !r->wg_ext_out && t3_wgpu_read_rgba8(r->wgpu, r->wg_out, r->width, r->height, rgba);
}
void t3_renderer_wgpu_defer(t3_renderer *r, bool on) { if (r->wgpu) t3_wgpu_set_defer(r->wgpu, on); }
/* (tests) the WebGPU work counters: bind groups made, pass state set, sets skipped */
unsigned t3__wgpu_vertex_buffer_creates(t3_renderer *r);
unsigned t3__wgpu_vertex_buffer_creates(t3_renderer *r) { return r->wgpu ? t3_wgpu_vertex_buffer_creates(r->wgpu) : 0; }
unsigned t3__wgpu_msaa_discards(t3_renderer *r);
unsigned t3__wgpu_msaa_discards(t3_renderer *r) { return r->wgpu ? t3_wgpu_msaa_discards(r->wgpu) : 0; }
void t3__wgpu_counters(t3_renderer *r, unsigned out[3]);
void t3__wgpu_counters(t3_renderer *r, unsigned out[3]) { if (r->wgpu) t3_wgpu_counters(r->wgpu, out); else out[0] = out[1] = out[2] = 0; }
void t3_renderer_wgpu_submit(t3_renderer *r) { if (r->wgpu) t3_wgpu_submitted(r->wgpu); }
/* (tests: the triangles the last culling pass kept of those it tested, read back; false: none ran) */
bool t3__triangle_cull_kept(t3_renderer *r, uint64_t *kept, uint64_t *tested, uint32_t tiles[2]);
bool t3__triangle_cull_kept(t3_renderer *r, uint64_t *kept, uint64_t *tested, uint32_t tiles[2]) { return r->wgpu && t3_wgpu_cull_kept(r->wgpu, kept, tested, tiles); }
void t3_renderer_wgpu_set_encoder(t3_renderer *r, void *encoder) { if (r->wgpu) t3_wgpu_set_encoder(r->wgpu, (WGPUCommandEncoder)encoder); }
void t3_renderer_wgpu_set_output(t3_renderer *r, void *view, int format) {
  r->wg_ext_out = view;
  r->wg_ext_out_format = format;
}
#else
void t3_renderer_use_wgpu(t3_renderer *r, void *device, void *queue, int out_format) {
  (void)device; (void)queue; (void)out_format;
  gen_note(r, "this three.c was built without T3_WGPU");
}
bool t3_renderer_wgpu_read(t3_renderer *r, uint8_t *rgba) { (void)r; (void)rgba; return false; }
void t3_renderer_wgpu_defer(t3_renderer *r, bool on) { (void)r; (void)on; }
void t3_renderer_wgpu_submit(t3_renderer *r) { (void)r; }
void t3_renderer_wgpu_set_encoder(t3_renderer *r, void *encoder) { (void)r; (void)encoder; }
void t3_renderer_wgpu_set_output(t3_renderer *r, void *view, int format) { (void)r; (void)view; (void)format; }
void t3_texture_adopt_wgpu(t3_texture *t, void *texture, void *view, int w, int h, int levels, bool owns) {
  (void)t; (void)texture; (void)view; (void)w; (void)h; (void)levels; (void)owns;
}
t3_texture *t3_texture_from_wgpu(void *texture, void *view, int w, int h, int levels, bool is_cube, bool owns) {
  (void)texture; (void)view; (void)w; (void)h; (void)levels; (void)is_cube; (void)owns;
  return NULL;   /* (this three.c was built without T3_WGPU) */
}
static bool wgpu_clear(t3_renderer *r, bool color, bool depth) { (void)r; (void)color; (void)depth; return false; }
#endif
