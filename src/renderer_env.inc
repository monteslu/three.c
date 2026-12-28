/* r187's environments for the generated renderer (included by renderer.c
 * after renderer_wgpu.inc): its PMREM generator (PMREMGenerator.js: a cube
 * map, an equirect or a scene into a mipmapped source cube, the blur, then a
 * cube render target's GGX-filtered levels), PMREMNode's per-texture cache, and the scene
 * background (Background.js: a sphere drawn first, BackSide, at the far
 * plane). Every pass is r187's own generated program (tools/gen-programs.mjs
 * kinds pmrem*, bg*), drawn through the same paths as a mesh on either
 * backend. */

/* PMREMGenerator's constants */
#define PM_MIN_SIZE 256
#define PM_LOD_MIN 3
#define PM_GGX_SAMPLES 256
#define PM_INTEGRATION_SIZE 16
#define PM_INTEGRATION_LEVELS 3

struct pm187 {
  int cube_size;
  t3_render_target *source;     /* _sourceTarget: the cube the levels are filtered from, mipmapped */
  t3_render_target *atlas;      /* the filtered levels side by side (pm_apply) */
  t3_mesh *box;                 /* _boxMesh */
  t3_camera *faces[6];          /* _cubeCamera's cameras, this backend's */
  struct { const t3_texture *src; uint32_t version; t3_render_target *rt; } cache[16];
  int cache_n;
};

static void pm187_free(t3_renderer *r) {
  struct pm187 *p = r->pm187;
  if (!p) return;
  t3_release(p->source);
  t3_release(p->atlas);
  t3_release(p->box);
  for (int i = 0; i < 6; i++) t3_release(p->faces[i]);
  for (int i = 0; i < p->cache_n; i++) t3_release(p->cache[i].rt);
  free(p);
  r->pm187 = NULL;
}
/* CubeCamera.updateCoordinateSystem: what each face looks at, its up */
static void pm_look(t3_camera *c, bool webgpu, int face, t3_vec3 at) {
  static const float gl_dir[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
  static const float gl_up[6][3] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };
  static const float wg_dir[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
  static const float wg_up[6][3] = { { 0, -1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 }, { 0, -1, 0 } };
  const float *d = webgpu ? wg_dir[face] : gl_dir[face], *u = webgpu ? wg_up[face] : gl_up[face];
  c->base.position = at;
  c->base.up = t3_v3(u[0], u[1], u[2]);
  t3_object_look_at(c, at.x + d[0], at.y + d[1], at.z + d[2]);
  t3_object_update_matrix_world(c, false);
}
static struct pm187 *pm_get(t3_renderer *r) {
  struct pm187 *p = r->pm187;
  if (p) return p;
  p = calloc(1, sizeof *p);
  T3_CHECK_ALLOC(p);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  m->depth_test = m->depth_write = false;
  m->blending = T3_NO_BLENDING;
  m->side = T3_BACK_SIDE;
  t3_geometry *g = t3_box_geometry_new(5, 5, 5, 1, 1, 1);
  p->box = t3_mesh_new(g, m);
  t3_release(g); t3_release(m);
  t3_object_update_matrix_world(p->box, false);
  for (int i = 0; i < 6; i++) {
    p->faces[i] = t3_perspective_camera_new(-90, 1, 1, 10);
    pm_look(p->faces[i], r->wgpu != NULL, i, t3_v3(0, 0, 0));
  }
  r->pm187 = p;
  return p;
}

/* _createRenderTarget: a half-float cube, linear; the PMREM's levels allocated
 * by hand (no mipmap generation), the source's generated */
static t3_render_target *pm_target(int size, bool generate_mipmaps, bool depth) {
  t3_render_target_options o = t3_render_target_options_default();
  o.type = T3_HALF_FLOAT_TYPE;
  o.mag_filter = T3_LINEAR;
  o.min_filter = T3_LINEAR_MIPMAP_LINEAR;
  o.generate_mipmaps = generate_mipmaps;
  o.depth_buffer = depth;
  return t3_cube_render_target_new(size, &o);
}
/* _setSize: a power of two, at least min (r187's MIN_SIZE, 256, unless a scene capture asks for less:
 * t3_pmrem_scene_options.min_size; never under the integration's 16 source texels) */
static int pm_size_of(int cube_size, int min) {
  int s = 1;
  while (s * 2 <= cube_size) s *= 2;
  if (min < PM_INTEGRATION_SIZE) min = PM_INTEGRATION_SIZE;
  return s > min ? s : min;
}
static void pm_set_size(struct pm187 *p, int cube_size) { p->cube_size = pm_size_of(cube_size, PM_MIN_SIZE); }
/* log2(size) - LOD_MIN + 1 levels */
static int pm_levels(int size) {
  int n = 1;
  for (int s = size; s > 1 << PM_LOD_MIN; s >>= 1) n++;
  return n;
}
/* the target to draw into: reuse when it is this size's PMREM, else a new one (a new reference either way) */
static t3_render_target *pm_allocate(struct pm187 *p, t3_render_target *reuse) {
  if (reuse && reuse->is_cube && reuse->width == p->cube_size && reuse->texture->mip_levels == pm_levels(p->cube_size)) return t3_retain(reuse);
  t3_render_target *rt = pm_target(p->cube_size, false, false);
  rt->texture->mip_levels = pm_levels(p->cube_size);
  return rt;
}
static t3_render_target *pm_source(struct pm187 *p, bool depth) {
  t3_render_target *s = p->source;
  if (!s || s->width != p->cube_size || (depth && !s->depth_buffer)) {
    t3_release(s);
    p->source = pm_target(p->cube_size, true, depth);
  }
  return p->source;
}

static void bind_target(t3_renderer *r);
/* one box drawn with program name into face and level of rt, with a face's
 * camera (_renderCube) */
static void pm_pass(t3_renderer *r, struct pm187 *p, t3_render_target *rt, int face, int lod, const char *name) {
  const t3_gen_program *src = gen_by_name(r, name);
  if (!src) { char b[96]; snprintf(b, sizeof b, "PMREM: no program %s in the table", name); gen_note(r, b); return; }
  t3_gen_gl *gl = gen_program_p(r, src, false, (t3_gen_params){ 0, 0, 0 });
  if (!gl || !gl->complete) return;
  t3_render_target *saved = r->target;
  t3_renderer_set_render_target_ex(r, rt, face, lod);
  t3_mesh *mesh = p->box;
  t3_material *mat = mesh->materials[0];
  t3_camera *cam = p->faces[face];
  render_item it;
  memset(&it, 0, sizeof it);
  it.object = &mesh->base;
  it.geometry = mesh->geometry;
  it.material = mat;
  it.gen_off = -1;
  /* a stamp of its own: before the renderer's first render the stamp is 0,
   * every program's too, and the box would draw with no camera */
  r->stamp++;
#ifdef T3_WGPU
  if (r->wgpu) {
    t3_wgpu *wg = r->wgpu;
    t3_wgpu_begin_frame(wg, 4096);
    wgpu_dest D;
    wgpu_destination(r, &D);
    int s = rt->width >> lod;
    t3_color cc = r->clear_color;
    t3_wgpu_pass P = { .color = D.color, .resolve = D.resolve, .depth = D.depth, .load_color = false, .load_depth = false,
                       .clear = { cc.r, cc.g, cc.b, r->clear_alpha }, .vw = s, .vh = s };
    t3_wgpu_begin_pass(wg, &P);
    wgpu_draw_prog(r, &it, cam, gl, mat, NULL);
    t3_wgpu_end_pass(wg);
    t3_wgpu_end_frame(wg);
    r->target = saved;
    return;
  }
#endif
  bind_target(r);
  gen_draw_gl(r, &it, cam, gl, mat);
  r->target = saved;
}
/* all six faces of a level */
static void pm_cube(t3_renderer *r, struct pm187 *p, t3_render_target *rt, int lod, const char *name) {
  for (int f = 0; f < 6; f++) pm_pass(r, p, rt, f, lod, name);
}
/* the source's mip chain, as the last face of a render into it builds it */
static void pm_source_mips(t3_renderer *r, t3_render_target *s) {
  s->active_face = 5; s->active_mip = 0;
#ifdef T3_WGPU
  if (r->wgpu) { t3_wgpu_render_target_done(r->wgpu, s); return; }
#endif
  t3_render_target *saved = r->target;
  r->target = s;
  bind_target(r);
  rt_finish(r, s);
  r->target = saved;
}

/* The filtered levels (1 and down) are drawn side by side into one 2D target,
 * the atlas: a level a row, its six faces along it (level l, face f at
 * x = f * (size >> l), y = size - 2 * (size >> l), from the top), all in one
 * binding of one target, then copied into the cube's faces. Drawn face by face
 * into the cube (r187's _renderCube), every one of the 30-odd passes waits for
 * the one before it on the GPU (a new attachment each, and on WebGPU a submit
 * each): the rough levels' 768-tap loops over a few dozen texels ran one after
 * another, most of a capture's GPU time, where in one target they overlap. The
 * same programs, cameras and values draw every texel, so the levels are the ones
 * r187 makes. */
static int pm_atlas_y(int size, int lod) { return size - 2 * (size >> lod); }
static t3_render_target *pm_atlas(struct pm187 *p, int size) {
  int w = 3 * size, h = size;
  t3_render_target *a = p->atlas;
  if (a && a->width == w && a->height == h) return a;
  t3_release(a);
  t3_render_target_options o = t3_render_target_options_default();
  o.type = T3_HALF_FLOAT_TYPE;
  o.mag_filter = o.min_filter = T3_NEAREST;
  o.generate_mipmaps = false;
  o.depth_buffer = false;
  p->atlas = t3_render_target_new(w, h, &o);
  return p->atlas;
}
/* how a PMREM's levels are made (t3_pmrem_scene_options.filter, ggx_samples, integration_size): r187's is
 * { T3_PMREM_FILTER_GGX, 256, 16 } */
typedef struct pm_filter { int mode, samples, isrc; } pm_filter;
static const pm_filter PM_R187 = { T3_PMREM_FILTER_GGX, PM_GGX_SAMPLES, PM_INTEGRATION_SIZE };
static bool pm_is_r187(const pm_filter *F) { return F->mode == PM_R187.mode && F->samples == PM_R187.samples && F->isrc == PM_R187.isrc; }
/* level lod's values for its program: roughness, and the GGX levels' source mip bias */
static const char *pm_level(t3_renderer *r, int size, int lod, int max_lod, int samples) {
  double rough = max_lod > 0 ? 1 - sqrt(1 - (double)lod / max_lod) : 0;   /* lodToRoughness */
  r->aux.pm_rough = (float)rough;
  if (lod > max_lod - PM_INTEGRATION_LEVELS) return "pmremintegration";
  /* for V = N, pdf( L ) = D( H ) / 4: the source texel's solid angle matched to 1 / ( GGX_SAMPLES * pdf ), a half-mip bias */
  r->aux.pm_lod_bias = rough > 0 ? (float)(log2((double)size) + 0.5 * log2(6 / (samples * pow(rough, 4))) + 0.5) : 0;
  return "pmremggx";
}
static bool pm_box_item(t3_renderer *r, struct pm187 *p, const char *name, render_item *it, t3_gen_gl **gl, t3_gen_params prm) {
  const t3_gen_program *src = gen_by_name(r, name);
  if (!src) { char b[96]; snprintf(b, sizeof b, "PMREM: no program %s in the table", name); gen_note(r, b); return false; }
  *gl = gen_program_p(r, src, false, prm);
  if (!*gl || !(*gl)->complete) return false;
  memset(it, 0, sizeof *it);
  it->object = &p->box->base;
  it->geometry = p->box->geometry;
  it->material = p->box->materials[0];
  it->gen_off = -1;
  return true;
}
/* GL: a size x size square of src (face sface, level smip; origin x, y from the top of that level) into dst's face
 * dface, level dmip (glBlitFramebuffer, nearest, the same size: an exact copy). Leaves no framebuffer bound that the
 * renderer's cache believes in. */
static void pm_gl_copy(t3_renderer *r, t3_render_target *src, int sface, int smip, int x, int y, t3_render_target *dst, int dface, int dmip, int size) {
  t3_render_target *saved = r->target;
  src->active_face = sface, src->active_mip = smip;
  r->target = src;
  GLuint from = target_fbo(r);
  dst->active_face = dface, dst->active_mip = dmip;
  r->target = dst;
  GLuint to = target_fbo(r);
  int h = src->height >> smip, gy = h - y - size;
  if (r->cur_scissor) { glDisable(GL_SCISSOR_TEST); r->cur_scissor = 0; }
  glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
  glBlitFramebuffer(x, gy, x + size, gy + size, 0, 0, size, size, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, to);
  r->fb_known = true, r->cur_fbo = to;
  r->target = saved;
}

/* The filter's work in units: unit u is level lod = 1 + u / 6, face u % 6 (level 0, the source copied, goes with the
 * first unit). r187's filter (PM_R187) draws each unit as r187 does: GGX sampled on the sharp levels, integrated over
 * a small source mip (PM_INTEGRATION_SIZE texels a face, 768 taps a texel) on the three roughest; a pm_filter changes
 * the samples and the source size, and T3_PMREM_FILTER_MIRROR copies the source's own mip chain (made when its last
 * face was drawn, a box filter) into the sharp levels. */
static int pm_units(int max_lod) { return 6 * max_lod; }
static bool pm_unit_copied(const pm_filter *F, int lod, int max_lod) { return F->mode == T3_PMREM_FILTER_MIRROR && lod <= max_lod - PM_INTEGRATION_LEVELS; }
/* a unit's GPU work in texel reads: what a filter split over steps balances */
static double pm_unit_cost(int size, int lod, int max_lod, const pm_filter *F) {
  double texels = (double)(size >> lod) * (size >> lod);
  if (pm_unit_copied(F, lod, max_lod)) return texels;
  if (lod > max_lod - PM_INTEGRATION_LEVELS) return texels * 3 * F->isrc * F->isrc;
  return texels * F->samples;
}
/* the integration program's source size: a uniform r187 sets once (sourceSize, an int, "so the loops aren't
 * unrolled"), one of the program's constants; written into its block for a smaller source and put back after. False
 * when the program has no such constant (then those levels are not drawn, and a note says so). */
static bool pm_set_integration_size(t3_gen_gl *gl, int n) {
  static const int32_t r187 = PM_INTEGRATION_SIZE;
  const t3_gen_program *src = gl->src;
  for (int k = 0; k < src->n_constants; k++) {
    const t3_gen_constant *c = &src->constants[k];
    if (c->length != 4 || !gl->mirror[c->group] || memcmp(c->bytes, &r187, 4)) continue;
    int32_t v = n;
    if (memcmp(gl->mirror[c->group] + c->offset, &v, 4)) memcpy(gl->mirror[c->group] + c->offset, &v, 4), gl->dirty[c->group] = true;
    return true;
  }
  return false;
}

/* _applyPMREM over units u0 .. u1 - 1 (all of them: r187's whole filter): every drawn level from the source, GGX
 * sampled on the sharp ones and integrated over a small source mip on the rough ones (see pm_unit_cost for the mirror
 * filter). Level 0 (roughness 0) is the source itself: r187's GGX pass reads it once a texel there (its
 * roughness < 0.001 branch), so it is copied, with the first unit. */
static void pm_apply_units(t3_renderer *r, struct pm187 *p, t3_render_target *rt, t3_render_target *source, const pm_filter *F, int u0, int u1) {
  int size = rt->width, max_lod = rt->texture->mip_levels - 1;
  int isrc = F->isrc;
  /* a GGX program of fewer samples is a program of its own (t3_gen_params.bones there) */
  t3_gen_params ggx = { (uint16_t)(F->samples == PM_GGX_SAMPLES ? 0 : F->samples), 0, 0, 0 };
  bool draws = false;
  for (int u = u0; u < u1; u++) if (!pm_unit_copied(F, 1 + u / 6, max_lod)) draws = true;
  t3_render_target *atlas = max_lod > 0 && draws ? pm_atlas(p, size) : NULL;
  r->aux.pm_src = source->texture;
  r->aux.pm_source_lod = log2f((float)size / isrc);
  t3_material *mat = p->box->materials[0];
  t3_render_target *saved = r->target;
  t3_gen_gl *integration = NULL;   /* the integration program, its source size changed (put back below) */
#define PM_UNIT_PROGRAM(lod, it, gl) \
  (pm_box_item(r, p, pm_level(r, size, lod, max_lod, F->samples), &(it), &(gl), lod > max_lod - PM_INTEGRATION_LEVELS ? (t3_gen_params){ 0, 0, 0, 0 } : ggx) && \
   (isrc == PM_INTEGRATION_SIZE || (gl)->src->kind != T3_GEN_PMREMINTEGRATION || (pm_set_integration_size(gl, isrc) ? ((integration = (gl)), true) : (gen_note(r, "PMREM: the integration program has no source size to change"), false))))
#ifdef T3_WGPU
  if (r->wgpu) {
    t3_wgpu *wg = r->wgpu;
    t3_wgpu_begin_frame(wg, 4096 + 1024 * (size_t)(u1 - u0));
    if (atlas) {
      r->target = atlas;
      wgpu_dest D;
      wgpu_destination(r, &D);
      t3_color cc = r->clear_color;
      t3_wgpu_pass P = { .color = D.color, .resolve = D.resolve, .depth = D.depth, .load_color = false, .load_depth = false,
                         .clear = { cc.r, cc.g, cc.b, r->clear_alpha } };
      t3_wgpu_begin_pass(wg, &P);
      render_item it;
      t3_gen_gl *gl = NULL;
      int at = -1;
      for (int u = u0; u < u1; u++) {
        int lod = 1 + u / 6, f = u % 6;
        if (pm_unit_copied(F, lod, max_lod)) continue;
        if (lod != at && !(at = lod, PM_UNIT_PROGRAM(lod, it, gl))) gl = NULL;
        if (!gl) continue;
        int s = size >> lod, y = pm_atlas_y(size, lod);
        wgpuRenderPassEncoderSetViewport(t3_wgpu_pass_encoder(wg), (float)(f * s), (float)y, (float)s, (float)s, 0, 1);
        r->stamp++; /* a stamp of its own a draw: before the renderer's first render every stamp is 0 */
        wgpu_draw_prog(r, &it, p->faces[f], gl, mat, NULL);
      }
      t3_wgpu_end_pass(wg);
    }
    if (u0 == 0) for (int f = 0; f < 6; f++) t3_wgpu_copy_target(wg, source, 0, 0, f, 0, rt, f, 0, size);
    for (int u = u0; u < u1; u++) {
      int lod = 1 + u / 6, f = u % 6, s = size >> lod;
      if (pm_unit_copied(F, lod, max_lod)) t3_wgpu_copy_target(wg, source, 0, 0, f, lod, rt, f, lod, s);
      else t3_wgpu_copy_target(wg, atlas, f * s, pm_atlas_y(size, lod), 0, 0, rt, f, lod, s);
    }
    t3_wgpu_end_frame(wg);
  } else
#endif
  {
    if (atlas) {
      t3_renderer_set_render_target_ex(r, atlas, 0, 0);
      render_item it;
      t3_gen_gl *gl = NULL;
      int at = -1;
      for (int u = u0; u < u1; u++) {
        int lod = 1 + u / 6, f = u % 6;
        if (pm_unit_copied(F, lod, max_lod)) continue;
        if (lod != at && !(at = lod, PM_UNIT_PROGRAM(lod, it, gl))) gl = NULL;
        if (!gl) continue;
        int s = size >> lod, y = pm_atlas_y(size, lod);
        atlas->viewport[0] = atlas->scissor[0] = f * s;
        atlas->viewport[1] = atlas->scissor[1] = y;
        atlas->viewport[2] = atlas->viewport[3] = atlas->scissor[2] = atlas->scissor[3] = s;
        bind_target(r);
        r->stamp++; /* a stamp of its own a draw: before the renderer's first render every stamp is 0 */
        gen_draw_gl(r, &it, p->faces[f], gl, mat);
      }
    }
    if (u0 == 0) for (int f = 0; f < 6; f++) pm_gl_copy(r, source, f, 0, 0, 0, rt, f, 0, size);
    for (int u = u0; u < u1; u++) {
      int lod = 1 + u / 6, f = u % 6, s = size >> lod;
      if (pm_unit_copied(F, lod, max_lod)) pm_gl_copy(r, source, f, lod, 0, 0, rt, f, lod, s);
      else pm_gl_copy(r, atlas, 0, 0, f * s, pm_atlas_y(size, lod), rt, f, lod, s);
    }
  }
#undef PM_UNIT_PROGRAM
  if (integration) pm_set_integration_size(integration, PM_INTEGRATION_SIZE);
  r->target = saved;
  r->aux.pm_src = NULL;
  rt->active_face = rt->active_mip = 0;
  rt->viewport[0] = rt->viewport[1] = rt->scissor[0] = rt->scissor[1] = 0;
  rt->viewport[2] = rt->viewport[3] = rt->scissor[2] = rt->scissor[3] = rt->width;
}
static void pm_apply(t3_renderer *r, struct pm187 *p, t3_render_target *rt, t3_render_target *source) {
  pm_apply_units(r, p, rt, source, &PM_R187, 0, pm_units(rt->texture->mip_levels - 1));
}

/* fromCubemap / fromEquirectangular (into reuse when it is the right size) */
static t3_render_target *pm187_from_texture(t3_renderer *r, t3_texture *t, t3_render_target *reuse) {
  struct pm187 *p = pm_get(r);
  bool cube = t->is_cube;
  pm_set_size(p, cube ? t->width : t->width / 4);
  t3_render_target *rt = pm_allocate(p, reuse);
  t3_render_target *s = pm_source(p, false);
  r->aux.pm_src = t;
  pm_cube(r, p, s, 0, cube ? "pmremcube" : "pmremequi");
  r->aux.pm_src = NULL;
  pm_source_mips(r, s);
  pm_apply(r, p, rt, p->source);
  return rt;
}

/* fromScene: the scene drawn into the source's six faces (a -90 degree camera
 * per face, at position), an optional blur, then the levels. reuse: r187's
 * options.renderTarget */
/* faces f0 .. f1 - 1 of the scene into the source s (the last face, 5, builds its mip chain) */
static void pm_scene_faces(t3_renderer *r, t3_scene *scene, t3_render_target *s, float near, float far, t3_vec3 at, int f0, int f1) {
  t3_camera *cc = t3_perspective_camera_new(-90, 1, near, far);
  t3_render_target *saved = r->target;
  bool auto_clear = r->auto_clear, had_bg = scene->has_background;
  t3_color bg = scene->background;
  /* every face cleared, to the scene's background or the clear colour */
  r->auto_clear = true;
  if (!had_bg && !scene->background_texture) { scene->has_background = true; scene->background = r->clear_color; }
  for (int i = f0; i < f1; i++) {
    pm_look(cc, r->wgpu != NULL, i, at);
    t3_renderer_set_render_target_ex(r, s, i, 0);
    t3_renderer_render(r, scene, cc);
  }
  scene->has_background = had_bg;
  scene->background = bg;
  r->auto_clear = auto_clear;
  r->target = saved;
  t3_release(cc);
}
static void pm_scene_blur(t3_renderer *r, struct pm187 *p, t3_render_target *rt, t3_render_target *s, float sigma) {
  /* the variance split between two passes, sigma clamped to the sphere's largest angle (_blur); level 0 of the
   * PMREM is the intermediate target, as r187's */
  r->aux.pm_sigma = (sigma < 3.14159265f ? sigma : 3.14159265f) / 1.41421356f;
  r->aux.pm_src = s->texture;
  pm_cube(r, p, rt, 0, "pmremblur");
  r->aux.pm_src = rt->texture;
  pm_cube(r, p, s, 0, "pmremblur");
  r->aux.pm_src = NULL;
  pm_source_mips(r, s);
}

/* a scene capture made over several calls (t3_pmrem_scene_job_*): its own source cube, so other PMREMs made between
 * the calls (the sky's) leave its faces alone */
#define PM_MAX_PIECES 64
/* the options' filter, r187's when they say nothing */
static pm_filter pm_filter_of(const t3_pmrem_scene_options *o) {
  pm_filter F = PM_R187;
  if (!o || getenv("T3_TEST_PMREM_R187_ONLY")) return F; /* (that: the second control of test/test_pmrem_filter.c) */
  if (o->filter == T3_PMREM_FILTER_MIRROR) F.mode = T3_PMREM_FILTER_MIRROR;
  if (o->ggx_samples > 0) F.samples = o->ggx_samples < 4 ? 4 : o->ggx_samples > 4096 ? 4096 : o->ggx_samples;
  if (o->integration_size > 0) F.isrc = o->integration_size < 2 ? 2 : o->integration_size > 64 ? 64 : o->integration_size;
  return F;
}
struct t3_pmrem_scene_job {
  t3_renderer *r;
  t3_render_target *source, *rt;
  int size, next, steps; /* next step: 0..5 the faces, then the blur (sigma > 0), then the filter's pieces; steps: their count */
  pm_filter filter;      /* t3_pmrem_scene_options.filter, ggx_samples, integration_size */
  int pieces;            /* the filter's steps (1: one, r187's whole filter) */
  int piece_at[PM_MAX_PIECES + 1]; /* piece k: the filter's units piece_at[k] .. piece_at[k + 1] - 1 */
  float sigma, near, far;
  t3_vec3 at;
};
/* the filter split into pieces of about equal work (pm_unit_cost), in unit order */
static void pm_job_pieces(struct t3_pmrem_scene_job *j, int want) {
  int max_lod = j->rt->texture->mip_levels - 1, units = pm_units(max_lod);
  if (want < 1) want = 1;
  if (want > PM_MAX_PIECES) want = PM_MAX_PIECES;
  if (want > units) want = units > 0 ? units : 1;
  double total = 0;
  for (int u = 0; u < units; u++) total += pm_unit_cost(j->size, 1 + u / 6, max_lod, &j->filter);
  j->pieces = want;
  j->piece_at[0] = 0;
  double sum = 0;
  int k = 1;
  for (int u = 0; u < units && k < want; u++) {
    sum += pm_unit_cost(j->size, 1 + u / 6, max_lod, &j->filter);
    /* a piece ends where the work so far reaches its share, keeping a unit for every piece after it */
    if (sum >= total * k / want || units - (u + 1) == want - k) j->piece_at[k++] = u + 1;
  }
  while (k < want) j->piece_at[k] = j->piece_at[k - 1], k++;
  j->piece_at[want] = units;
  /* (the control of test/test_pmrem_filter.c: a filter in steps leaves its last unit undone) */
  if (want > 1 && getenv("T3_TEST_PMREM_DROP_UNIT")) j->piece_at[want] = units - 1;
}
/* one step of a capture: a face, the blur or a piece of the filter; true after the last piece */
static bool pm_job_step(struct t3_pmrem_scene_job *j, t3_scene *scene) {
  t3_renderer *r = j->r;
  struct pm187 *p = pm_get(r);
  int first = 6 + (j->sigma > 0); /* the filter's first step */
  if (j->next < 6) pm_scene_faces(r, scene, j->source, j->near, j->far, j->at, j->next, j->next + 1);
  else if (j->next == 6 && j->sigma > 0) pm_scene_blur(r, p, j->rt, j->source, j->sigma);
  else if (j->pieces <= 1 && pm_is_r187(&j->filter)) pm_apply(r, p, j->rt, j->source);
  else {
    int k = j->next - first;
    pm_apply_units(r, p, j->rt, j->source, &j->filter, j->piece_at[k], j->piece_at[k + 1]);
  }
  return ++j->next == j->steps;
}
static void pm_job_begin(struct t3_pmrem_scene_job *j, float sigma, float near, float far, int size, int min_size, t3_vec3 at, t3_render_target *reuse,
                         const t3_pmrem_scene_options *o) {
  struct pm187 *p = pm_get(j->r);
  j->size = pm_size_of(size, min_size > 0 ? min_size : PM_MIN_SIZE);
  int saved = p->cube_size;
  p->cube_size = j->size;
  t3_render_target *rt = pm_allocate(p, reuse);
  p->cube_size = saved;
  t3_release(j->rt);
  j->rt = rt;
  if (!j->source || j->source->width != j->size) {
    t3_release(j->source);
    j->source = pm_target(j->size, true, true);
  }
  j->sigma = sigma, j->near = near, j->far = far, j->at = at;
  j->filter = pm_filter_of(o);
  pm_job_pieces(j, o ? o->filter_steps : 0);
  j->next = 0;
  j->steps = 6 + (sigma > 0) + j->pieces;
}
static t3_render_target *pm187_from_scene(t3_renderer *r, t3_scene *scene, float sigma, float near, float far, int size, int min_size,
                                          t3_vec3 at, t3_render_target *reuse, const t3_pmrem_scene_options *o) {
  struct pm187 *p = pm_get(r);
  /* the generator's own source, as r187's (a job of its own would keep a second cube) */
  pm_set_size(p, size);
  if (min_size > 0) p->cube_size = pm_size_of(size, min_size);
  struct t3_pmrem_scene_job j = { .r = r, .source = pm_source(p, true) };
  t3_retain(j.source);
  t3_pmrem_scene_options whole = o ? *o : (t3_pmrem_scene_options){ 0 };
  whole.filter_steps = 1;
  pm_job_begin(&j, sigma, near, far, size, min_size, at, reuse, &whole);
  while (!pm_job_step(&j, scene)) {}
  t3_release(j.source);
  return j.rt;
}

/* PMREMNode: a cube or equirect texture's PMREM, made once per version */
static const t3_texture *pm187_for(t3_renderer *r, const t3_texture *t) {
  if (!t) return NULL;
  if (t->mip_levels > 0) return t;
  struct pm187 *p = pm_get(r);
  for (int i = 0; i < p->cache_n; i++)
    if (p->cache[i].src == t) {
      if (p->cache[i].version != t->version) {
        t3_render_target *n = pm187_from_texture(r, (t3_texture *)t, p->cache[i].rt);
        t3_release(p->cache[i].rt);
        p->cache[i].rt = n;
        p->cache[i].version = t->version;
      }
      return p->cache[i].rt->texture;
    }
  if (p->cache_n == (int)(sizeof p->cache / sizeof p->cache[0])) { t3_release(p->cache[0].rt); memmove(p->cache, p->cache + 1, sizeof p->cache[0] * (size_t)--p->cache_n); }
  t3_render_target *rt = pm187_from_texture(r, (t3_texture *)t, NULL);
  p->cache[p->cache_n].src = t;
  p->cache[p->cache_n].version = t->version;
  p->cache[p->cache_n++].rt = rt;
  return rt->texture;
}
/* (only looks: NULL when the PMREM has not been made) */
static const t3_texture *pm187_cached(t3_renderer *r, const t3_texture *t) {
  if (!t) return NULL;
  if (t->mip_levels > 0) return t;
  struct pm187 *p = r->pm187;
  if (p) for (int i = 0; i < p->cache_n; i++) if (p->cache[i].src == t) return p->cache[i].rt->texture;
  return NULL;
}

/* the env values of a draw (its material, else the scene's environment) */
static void gen_set_aux(t3_renderer *r, const t3_material *m) {
  r->aux.env = NULL;
  r->aux.env_intensity = 1;
  memset(&r->aux.env_rotation, 0, sizeof r->aux.env_rotation);
  if (!m) return;
  bool pbr = m->type == T3_MESH_STANDARD_MATERIAL || m->type == T3_MESH_PHYSICAL_MATERIAL;
  if (m->env_map) {
    r->aux.env = pbr ? pm187_cached(r, m->env_map) : m->env_map;
    r->aux.env_intensity = m->env_map_intensity;
    r->aux.env_rotation = m->env_map_rotation;
  } else if (pbr && r->environment) {
    r->aux.env = pm187_cached(r, r->environment);
    r->aux.env_intensity = r->env_scene ? r->env_scene->environment_intensity : 1;
    if (r->env_scene) r->aux.env_rotation = r->env_scene->environment_rotation;
  }
}

/* before a render's draws: every PMREM the frame samples, made now (a PMREM
 * pass in the middle of a frame would interrupt it) */
static void gen_env_prepare(t3_renderer *r, t3_scene *scene) {
  r->env_scene = scene;
  render_list *ls[2] = { &r->opaque, &r->transparent };
  for (int l = 0; l < 2; l++)
    for (int i = 0; i < ls[l]->n; i++) {
      const t3_material *m = ls[l]->items[i].material;
      if (m->env_map && (m->type == T3_MESH_STANDARD_MATERIAL || m->type == T3_MESH_PHYSICAL_MATERIAL)) pm187_for(r, m->env_map);
    }
  if (r->environment) pm187_for(r, r->environment);
  const t3_texture *bg = scene->background_texture;
  if (bg && (bg->mip_levels > 0 || ((bg->is_cube || bg->mapping == T3_EQUIRECTANGULAR_REFLECTION_MAPPING) && scene->background_blurriness > 0)))
    pm187_for(r, bg);
}

/* Background.js: the scene's background texture on a sphere, drawn first */
static void gen_background(t3_renderer *r, t3_scene *scene, const t3_camera *cam) {
  const t3_texture *bg = scene->background_texture;
  if (!bg) return;
  const char *name;
  const t3_texture *use = bg;
  if (bg->mip_levels > 0 || ((bg->is_cube || bg->mapping == T3_EQUIRECTANGULAR_REFLECTION_MAPPING) && scene->background_blurriness > 0)) {
    name = "bgpmrem";
    use = pm187_cached(r, bg);
  } else if (bg->is_cube) name = "bgcube";
  else if (bg->mapping == T3_EQUIRECTANGULAR_REFLECTION_MAPPING) { gen_note(r, "background: an equirect texture without blurriness (r187 converts it to a cube target)"); return; }
  else name = "bg2d";
  if (!use) return;
  const t3_gen_program *src = gen_by_name(r, name);
  /* (WebGLBackground: an sRGB picture is shown as it is, not tone mapped; a light probe is) */
  uint8_t enc = r->wgpu ? gen_encoding(r, bg->color_space != T3_SRGB_COLOR_SPACE) : 0;
  t3_gen_gl *gl = src ? gen_program_p(r, src, enc, (t3_gen_params){ 0, 0, 0 }) : NULL;
  if (!gl || !gl->complete) { gen_note(r, "background: no program"); return; }
  if (!r->bg_sphere) {
    t3_geometry *g = t3_sphere_geometry_new(1, 32, 32);
    t3_material *m = t3_mesh_basic_material_new(0xffffff);
    m->side = T3_BACK_SIDE;
    m->depth_test = m->depth_write = false;
    m->blending = T3_NO_BLENDING;
    r->bg_sphere = t3_mesh_new(g, m);
    t3_release(g); t3_release(m);
  }
  t3_mesh *mesh = r->bg_sphere;
  r->aux.bg = use;
  r->aux.bg_intensity = scene->background_intensity;
  r->aux.bg_blur = scene->background_blurriness;
  r->aux.bg_rotation = scene->background_rotation;
  render_item it;
  memset(&it, 0, sizeof it);
  it.object = &mesh->base;
  it.geometry = mesh->geometry;
  it.material = mesh->materials[0];
  /* over a depth prepass of this scene (t3_renderer_set_prepass_loaded): the background is drawn only where the prepass
   * drew nothing (its depth, the far plane, equals the clear there), not under what the prepass drew, which the colour
   * draws of the same meshes then cover: the same picture without shading the background behind the whole scene. Not
   * when the prepass drew a mesh whose colour draw writes no colour (the background shows through it). Not with
   * reversed depth (the background's depth is the near plane there). T3_TEST_BG_DEPTH_OFF=1: drawn over every pixel
   * as before (the control) */
  static int bg_all = -1;
  if (bg_all < 0) { const char *e = getenv("T3_TEST_BG_DEPTH_OFF"); bg_all = e && atoi(e); }
  if (r->pp_loaded && r->pp_n > 0 && !r->pp_nocolor && !r->reversed_depth && !bg_all) {
    if (!r->bg_tested) {
      r->bg_tested = t3_material_clone(it.material);
      r->bg_tested->depth_test = true;
      r->bg_tested->depth_write = false;
    }
    it.material = r->bg_tested;
    r->info.background_tested = 1;
  }
  it.gen_off = -1;
#ifdef T3_WGPU
  if (r->wgpu) { wgpu_draw_prog(r, &it, cam, gl, it.material, NULL); r->aux.bg = NULL; return; }
#endif
  gen_draw_gl(r, &it, cam, gl, it.material);
  r->aux.bg = NULL;
}

/* ── PMREMGenerator (three.h) ── */
struct t3_pmrem_generator { t3_renderer *r; };
t3_pmrem_generator *t3_pmrem_generator_new(t3_renderer *r) {
  t3_pmrem_generator *g = calloc(1, sizeof *g);
  T3_CHECK_ALLOC(g);
  g->r = r;
  return g;
}
void t3_pmrem_generator_destroy(t3_pmrem_generator *g) { free(g); }
t3_render_target *t3_pmrem_from_cubemap(t3_pmrem_generator *g, t3_texture *cube) { return pm187_from_texture(g->r, cube, NULL); }
t3_render_target *t3_pmrem_from_equirectangular(t3_pmrem_generator *g, t3_texture *e) { return pm187_from_texture(g->r, e, NULL); }
t3_render_target *t3_pmrem_from_cubemap_into(t3_pmrem_generator *g, t3_texture *cube, t3_render_target *rt) {
  return pm187_from_texture(g->r, cube, rt);
}
t3_render_target *t3_pmrem_from_equirectangular_into(t3_pmrem_generator *g, t3_texture *e, t3_render_target *rt) {
  return pm187_from_texture(g->r, e, rt);
}
t3_render_target *t3_pmrem_from_scene(t3_pmrem_generator *g, t3_scene *scene, float sigma, float near, float far) {
  return pm187_from_scene(g->r, scene, sigma, near, far, 256, 0, t3_v3(0, 0, 0), NULL, NULL);
}
t3_render_target *t3_pmrem_from_scene_ex(t3_pmrem_generator *g, t3_scene *scene, float sigma, float near, float far,
                                         const t3_pmrem_scene_options *o) {
  if (!o) return t3_pmrem_from_scene(g, scene, sigma, near, far);
  return pm187_from_scene(g->r, scene, sigma, near, far, o->size > 0 ? o->size : 256, o->min_size, o->position, o->render_target, o);
}
t3_pmrem_scene_job *t3_pmrem_scene_job_new(t3_pmrem_generator *g) {
  t3_pmrem_scene_job *j = calloc(1, sizeof *j);
  T3_CHECK_ALLOC(j);
  j->r = g->r;
  return j;
}
void t3_pmrem_scene_job_free(t3_pmrem_scene_job *j) {
  if (!j) return;
  t3_release(j->source);
  t3_release(j->rt);
  free(j);
}
void t3_pmrem_scene_job_start(t3_pmrem_scene_job *j, float sigma, float near, float far, const t3_pmrem_scene_options *o) {
  t3_pmrem_scene_options d = { .size = 256 };
  if (!o) o = &d;
  pm_job_begin(j, sigma, near, far, o->size > 0 ? o->size : 256, o->min_size, o->position, o->render_target, o);
}
int t3_pmrem_scene_job_steps_left(const t3_pmrem_scene_job *j) { return j && j->rt ? j->steps - j->next : 0; }
t3_render_target *t3_pmrem_scene_job_step(t3_pmrem_scene_job *j, t3_scene *scene, int steps) {
  if (!j || !j->rt) return NULL;
  for (int i = 0; i < (steps < 1 ? 1 : steps); i++)
    if (pm_job_step(j, scene)) {
      t3_render_target *rt = j->rt;
      j->rt = NULL;
      return rt;
    }
  return NULL;
}

/* ── depth passes for embedders (three.h): the shadow pass's caster programs
 * from any camera into the bound framebuffer / an embedder's target ── */
static void depth_skeleton(t3_renderer *r, t3_object *o) {
  if (!o->visible) return;
  t3_skeleton *sk = ((t3_skinned_mesh *)o)->skeleton;
  if (sk && sk->frame != r->info.frame + 1 && sk->frame != r->info.frame) {
    t3__skeleton_refresh(sk);
    sk->frame = r->info.frame + 1;
  }
}
/* every skinned mesh of the scene (hidden parents too, as a traversal), in traversal order, from the flattened
 * scene's list of them: not a walk of every object a depth pass */
static void depth_skeletons(t3_renderer *r, t3_scene *scene) {
  /* (the list alone: the flattened scene of this graph as it stands, without refreshing its spheres) */
  scene_flat *f = g_flat.root == &scene->base && g_flat.graph_epoch == t3__graph_epoch && g_flat.obj ? &g_flat : flatten_scene(&scene->base);
  for (int q = 0; q < f->nskin; q++) depth_skeleton(r, f->obj[f->skin[q]]);
}
/* the depth render's culling frustum: the camera's, or the caller's smaller box (cull_projection) with its view */
static void depth_cull_frustum(t3_renderer *r, const t3_camera *cam) {
  if (r->depth_cull_proj) {
    t3_mat4 p, m;
    memcpy(p.e, r->depth_cull_proj, sizeof p.e);
    t3_mat4_multiply(&m, &p, &cam->matrix_world_inverse);
    t3_frustum_from_matrix(&r->shadow_frustum, &m);
  } else
    t3_frustum_from_matrix(&r->shadow_frustum, &r->shadow_proj_screen);
}
void t3_renderer_render_depth(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  draw_epoch++;
  if (r->wgpu) { gen_note(r, "render_depth: on WebGPU use t3_renderer_render_depth_to (a pass needs its depth view)"); return; }
  if (scene->auto_update) t3_object_update_matrix_world(scene, false);
  if (!cam->base.parent) t3_object_update_matrix_world(cam, false);
  depth_skeletons(r, scene);
  r->rendering_shadows = true;
  if (r->cur_blend != 0) { glDisable(GL_BLEND); r->cur_blend = 0; }
  if (r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
  t3_mat4_multiply(&r->shadow_proj_screen, &cam->projection_matrix, &cam->matrix_world_inverse);
  depth_cull_frustum(r, cam);
  /* a stamp of its own, as the WebGPU path: before the renderer's first render the
   * stamp is 0, every program's too, and the casters drew with no camera */
  r->stamp++;
  for (int k = 0; k < r->gen_n; k++) if (r->gen[k].gl) r->gen[k].gl->render_stamp = r->gen[k].gl->ext_stamp = 0;   /* frame data = this camera */
  r->depth_render = true;
  gen_casters(r, &scene->base, cam);
  r->depth_render = false;
  for (int k = 0; k < r->gen_n; k++) if (r->gen[k].gl) r->gen[k].gl->render_stamp = r->gen[k].gl->ext_stamp = 0;
  r->rendering_shadows = false;
}
static void render_depth_to(t3_renderer *r, t3_scene *scene, t3_camera *cam, const t3_external_target *t);
void t3_renderer_render_depth_to(t3_renderer *r, t3_scene *scene, t3_camera *cam, const t3_external_target *t) {
  bool was = r->depth_shadow;
  r->depth_shadow = t->shadow_map;
  render_depth_to(r, scene, cam, t);
  r->depth_shadow = was;
}
static void render_depth_to(t3_renderer *r, t3_scene *scene, t3_camera *cam, const t3_external_target *t) {
#ifdef T3_WGPU
  if (r->wgpu) {
    /* one depth-only pass on the caller's depth view (and its encoder, when
     * set), the rect as viewport and scissor */
    t3_wgpu *w = r->wgpu;
    if (scene->auto_update) t3_object_update_matrix_world(scene, false);
    if (!cam->base.parent) t3_object_update_matrix_world(cam, false);
    depth_skeletons(r, scene);
    int pf = r->wg_pass_format, df = r->wg_depth_format, ns = r->wg_samples;
    bool flip = r->wg_flip;
    r->wg_pass_format = 0; r->wg_depth_format = t->depth_format; r->wg_samples = t->samples > 1 ? t->samples : 1; r->wg_flip = t->flip_y;
    r->rendering_shadows = true;
    t3_mat4_multiply(&r->shadow_proj_screen, &cam->projection_matrix, &cam->matrix_world_inverse);
    r->depth_cull_proj = t->cull_projection;
    depth_cull_frustum(r, cam);
    r->depth_cull_proj = NULL;
    r->stamp++;
    t3_wgpu_begin_frame(w, 64 * 1024);
    t3_wgpu_pass P = { .depth = (WGPUTextureView)t->depth, .load_depth = t->load_depth, .depth_clear_set = true, .clear_depth = t->clear_depth,
                       .stencil = depth_has_stencil(t->depth_format), .clear_stencil = (uint32_t)t->clear_stencil,
                       .vx = t->x, .vy = t->y, .vw = t->w, .vh = t->h, .scissor = true, .sx = t->x, .sy = t->y, .sw = t->w, .sh = t->h };
    t3_wgpu_begin_pass(w, &P);
    for (int k = 0; k < r->gen_n; k++) if (r->gen[k].gl) r->gen[k].gl->render_stamp = r->gen[k].gl->ext_stamp = 0;   /* frame data = this camera */
    r->depth_render = true;
    gen_casters(r, &scene->base, cam);
    r->depth_render = false;
    t3_wgpu_end_pass(w);
    if (!r->views_frame) t3_wgpu_end_frame(w);   /* (t3_renderer_render_depth_views: once, after its last view) */
    for (int k = 0; k < r->gen_n; k++) if (r->gen[k].gl) r->gen[k].gl->render_stamp = r->gen[k].gl->ext_stamp = 0;
    r->rendering_shadows = false;
    r->wg_pass_format = pf; r->wg_depth_format = df; r->wg_samples = ns; r->wg_flip = flip;
    return;
  }
#endif
  gl_fbo(r, (GLuint)t->color);
  gl_viewport(r, t->x, t->y, t->w, t->h);
  gl_scissor_box(r, true, t->x, t->y, t->w, t->h);
  if (!t->load_depth) {
    if (r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
    glClearDepthf(t->clear_depth);
    glClear(GL_DEPTH_BUFFER_BIT);
    glClearDepthf(r->reversed_depth ? 0 : 1);
  }
  r->depth_cull_proj = t->cull_projection;
  t3_renderer_render_depth(r, scene, cam);
  r->depth_cull_proj = NULL;
}
static bool depth_views_off(void) {
  static int off = -1;   /* T3_TEST_DEPTH_VIEWS_OFF=1: each view a render_depth_to of its own (a test's reference) */
  if (off < 0) off = getenv("T3_TEST_DEPTH_VIEWS_OFF") != NULL;
  return off;
}
static bool views_one_write_off(void) {
  static int off = -1;   /* T3_TEST_DEPTH_VIEWS_WRITES=1: each view writes its data on its own (a test's reference) */
  if (off < 0) off = getenv("T3_TEST_DEPTH_VIEWS_WRITES") != NULL;
  return off;
}
void t3_renderer_render_depth_views(t3_renderer *r, t3_scene *scene, t3_camera *const *cams, const t3_external_target *targets, int count) {
  if (count <= 0) return;
  if (count == 1 || depth_views_off()) {
    for (int v = 0; v < count; v++) t3_renderer_render_depth_to(r, scene, cams[v], &targets[v]);
    return;
  }
  /* the first view walks the scene (its world brought up to date, as render_depth_to does) and records where its
   * casters may be; the others draw from that list over the same flattened scene, the world left as it is */
  bool au = scene->auto_update;
  r->cast_record = true;
  r->views_frame = r->wgpu != NULL && !views_one_write_off();
  t3_renderer_render_depth_to(r, scene, cams[0], &targets[0]);
  r->cast_record = false;
  r->cast_replay = r->cast_flat != NULL;
  scene->auto_update = false;
  /* (WebGPU: the views' per-draw data goes to the GPU in one write, after the last) */
  r->views_frame = r->wgpu != NULL && !views_one_write_off();
  for (int v = 1; v < count; v++) {
    if (v == count - 1) r->views_frame = false;
    t3_renderer_render_depth_to(r, scene, cams[v], &targets[v]);
  }
  scene->auto_update = au;
  r->cast_replay = false;
  r->cast_flat = NULL;
}
