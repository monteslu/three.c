/* The renderer: three.js r187's frame on OpenGL ES 3.0 (and, through
 * renderer_wgpu.inc, on WebGPU), drawing with r187's generated programs
 * (renderer_gen.inc).
 *
 * The frame follows three.js: update world matrices, build the render list
 * with frustum culling, sort opaque front-to-back and transparent
 * back-to-front (painterSortStable / reversePainterSortStable), set up the
 * lights in view space, draw.
 *
 * Where three.c departs from three.js it is to do less GL work for the same
 * pixels:
 *   - attribute locations are bound before link, so one VAO per geometry
 *     serves every program (three.js keys VAOs on geometry + program);
 *   - per-program uniform caches skip camera, light and material uploads
 *     that would write the value the program already holds. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "backend.h"
#include "gen_program.h"
#include "gen_wgpu.h"
#include "simd.h"

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT /* EXT_texture_filter_anisotropic */
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

/* the per-object scene walk's helpers stay inlined into it (a bigger
 * renderer.c made the compiler outline them: 7% of a 2000-mesh frame in wasm) */
#define T3_HOT inline __attribute__((always_inline))

typedef struct {
  t3_object *object;
  t3_geometry *geometry;
  t3_material *material;
  const t3_group *group;
  float z;
  int render_order;
  int batch_count;   /* > 0: an auto-instanced batch of this many meshes */
  int batch_offset;  /* its first matrix in the renderer's instance staging */
  /* the generated path: the program, and the byte offset of this draw's
   * per-draw uniform block in the frame's streamed buffer (-1: none) */
  struct t3_gen_gl *gen_gl;
  int gen_off;
  /* GLES: the byte offset + 1 of the draw's bone matrices and morph influences in the same stream, packed after
   * the per-draw blocks (0: not staged; the draw writes its own to the draw ring) */
  int buf_at;
  /* WebGPU: the draw's object and buffer signature halves (renderer_wgpu.inc ro_signature) and the render stamp they were
   * taken in + 1 (0: none): a depth prepass and the colour pass of one render draw the same item */
  uint64_t ro_h, ro_v;
  unsigned ro_stamp;
} render_item;

int t3__item_index(const void *items, int n, size_t size, const void *it) {
  static int sub = -1;
  if (sub < 0) { const char *e = getenv("T3_TEST_ITEM_INDEX_SUB"); sub = e && *e == '1'; }
  if (!items || !it || !size || n <= 0) return -1;
  uintptr_t b = (uintptr_t)items, p = (uintptr_t)it;
  if (sub) {
    /* (the control: what clang made of `it - items` with a bounds check: the byte difference's sign, then an exact
     * division (a multiply by the size's inverse), then index < n; an item of another list passed with any index) */
    intptr_t d = (intptr_t)(p - b);
    if (d < 0) return -1;
    size_t s = size;
    unsigned tz = 0;
    while (!(s & 1)) s >>= 1, tz++;
    uintptr_t inv = s;   /* (Newton: the inverse of the odd part, modulo 2^bits) */
    for (int k = 0; k < 6; k++) inv *= 2 - s * inv;
    intptr_t q = (intptr_t)(((uintptr_t)d >> tz) * inv);
    return q >= n ? -1 : (int)q;
  }
  if (p < b) return -1;
  uintptr_t d = p - b;
  if (d % size || d / size >= (uintptr_t)n) return -1;
  return (int)(d / size);
}

typedef struct {
  render_item *items;
  int n, cap;
} render_list;

struct batch_entry {
  t3_material *material; /* the first member's; the rest differ at most in color */
  t3_geometry *geometry;
  const t3_group *group;
  int render_order;
  bool receive_shadow;   /* one receiveShadow uniform per draw */
  int head, tail, count; /* member chain in mobj / mnext */
};

typedef struct geometry_gl {
  GLuint vao;
  GLuint batch_vao;  /* geometry + the renderer's batch instance buffer */
  int batch_off; /* instance offset its pointers were last set to */
  /* ... and the instance buffer they point into: renderers sharing a GL
   * context share geometries, and each has its own instance buffer, so a
   * batch VAO set up by one renderer must be re-pointed before another draws
   * through it (else that draw reads the first renderer's, smaller, buffer:
   * out of bounds on the GPU) */
  uint64_t batch_buf; /* renderer serial << 32 | buffer name */
  uint32_t geometry_version;
  /* an InstancedMesh's VAO: the geometry, the instance matrices and the instance colours (0: none) it was built with,
   * by their ids, and the mesh's VAO for another geometry (instanced_gl) */
  uint32_t geometry_id, matrix_id, color_id;
  struct geometry_gl *next;
  /* what each morph attribute slot of the plain VAO points at: 0 unknown,
   * -1 disabled, else morph target index + 1 (bind_morphs skips no-ops) */
  int16_t morph_slot[16];
  /* VAOs for programs with attributes of their own (TSL attribute( name ):
   * use_named_geometry), by program (and its GL name), most recent first */
  struct { const void *program; GLuint name; GLuint vao; } pv[6];
  /* r187's morph texture (the generated path): a 2D array, one layer per target */
  GLuint morph_tex;
  uint32_t morph_version;
  int pv_n;
  uint32_t refreshed;   /* the draw_epoch its attributes were last checked in */
  uint32_t program_epoch;   /* program_epoch when its VAOs were made (vaos_stale) */
} geometry_gl;
/* Bumped by each public call that draws (render, render_depth): attribute
 * versions only change between such calls, so a geometry drawn again in the
 * same call (a shadow pass, the main pass, a second view) skips checking its
 * attributes for new data. */
static uint32_t draw_epoch = 1;

static void delete_program_vaos(t3_renderer *r, geometry_gl *gg);

typedef struct {
  GLuint buffer;
  uint32_t version;
  GLsizeiptr size;
  int items_valid; /* an instance attribute: the leading items uploaded at this version */
} attribute_gl;

typedef struct {
  GLuint tex;
  uint32_t version;
  float max_mip;      /* __maxMipLevel: log2(size) when mipmaps were generated */
  bool borrowed;      /* t3_texture_from_gl with owns_gl false: the embedder deletes it */
  uint32_t sampler;   /* the sampler fields (sampler_key) its parameters were last set from */
  /* the level-0 storage bind_texture last specified (0: none): a new version of
   * the same size and format is uploaded into it (texSubImage2D, as r187
   * WebGLTextures re-uploads into texStorage2D), not specified again */
  int up_w, up_h, up_d;   /* (up_d: a Data3DTexture's depth) */
  GLenum up_ifmt, up_fmt, up_type;
} texture_gl;
static uint32_t sampler_key(const t3_texture *t);

#define T3_MAX_LIGHTS 8 /* per type; more are ignored */
typedef struct {
  t3_color ambient;
  int num_dir, num_point, num_spot, num_hemi, num_dir_shadows, num_spot_shadows, num_point_shadows;
  t3_light *dir[T3_MAX_LIGHTS], *point[T3_MAX_LIGHTS], *spot[T3_MAX_LIGHTS], *hemi[T3_MAX_LIGHTS];
  /* view-space values for the current camera */
  t3_vec3 dir_direction[T3_MAX_LIGHTS];
  t3_vec3 point_position[T3_MAX_LIGHTS];
  t3_vec3 spot_position[T3_MAX_LIGHTS], spot_direction[T3_MAX_LIGHTS];
  t3_vec3 hemi_direction[T3_MAX_LIGHTS];
} light_state;

struct t3_renderer {
  t3_gl_program_cache gl_cache;
  uint32_t serial;         /* unique for the process: which renderer set a shared geometry's batch VAO */
  int width, height;
  t3_color clear_color;
  float clear_alpha;
  bool shadow_map_enabled;
  /* r187 shadowMap.autoUpdate (false: shadow_manual) */
  bool shadow_manual;
  bool shadow_hold;       /* t3_renderer_set_shadow_hold */
  t3_object *const *only; int only_n;   /* t3_renderer_render_objects: the objects drawn instead of the scene's */
  bool only_lit;                        /* t3_renderer_render_objects_lit: with the scene's lights and fog */
  t3_shadow_map_type shadow_map_type;
  t3_color_space output_color_space;
  t3_tone_mapping tone_mapping;
  float tone_mapping_exposure;
  /* renderer.setRenderTarget (not retained): NULL draws to the screen */
  t3_render_target *target;
  const t3_texture *environment; /* the scene being rendered's environment */
  bool rendering_shadows;
  const t3_object *gen_draw_obj;   /* the object whose textures a GLES draw binds (a BatchedMesh's) */
  /* an ArrayCamera render: each view's part of the lists and what its draws read of its camera */
  struct mv_view { const t3_camera *cam; int o0, o1, t0, t1; int vp[4]; t3_frustum frustum; t3_mat4 proj_screen; t3_mat3 view_normal; } mv[T3_ARRAY_CAMERA_MAX];
  int mv_n;        /* 0: an ordinary render */
  bool inst_keep;  /* finish_batches appends to the instance stream (the views share one upload) */
  /* GPU timing: a ring of GL_TIME_ELAPSED_EXT queries in flight */
  bool gpu_timing, gq_active;
  GLuint gq[4];
  unsigned gq_frame[4];
  int gq_head, gq_count;
  t3_mesh *bg_sphere;     /* r187 Background.js's sphere */
  t3_material *bg_tested; /* its material depth tested, over a depth prepass (gen_background) */
  void *pm187;            /* r187's PMREM generator state (renderer_env.inc) */
  t3_scene *env_scene;    /* the scene being rendered (its environment intensity / rotation) */

  bool opaque_only; /* scoped by t3_renderer_render_opaque */
  bool transparent_only; /* scoped by t3_renderer_render_transparent */
  bool depth_prepass; /* suppress colour output and background for GLES prepass */
  render_list opaque, transparent, scratch;
  /* transmission (r187): double-sided transmissive items, drawn back faces
   * first; and per render, the framebuffer copied once for each side at its
   * first transmissive draw ([0] front, [1] back: r187's two ViewportTextureNodes) */
  render_list backpass;
  bool vp_done[2];
  t3_render_target *vp_rt[2];   /* GL copies */
  void *wg_vp[2], *wg_vp_view[2];   /* WebGPU copies */
  t3_texture *vp_sampler;       /* the copies' filtering (FramebufferTexture: nearest, mipmapped minification) */
  /* per-frame batch table, filled while the scene is walked */
  struct batch_entry *batches;
  int batch_n, batch_cap;
  int *htab;               /* open addressing over batches, -1 = empty */
  int hcap;
  t3_object **mobj;        /* batch members, chained through mnext */
  /* last frame's uploads: an identical frame re-uses the buffers as they are */
  float *prev_inst;
  int prev_inst_n, prev_cap;

  int *mnext;
  int m_n, m_cap;

  /* Auto-instancing: opaque plain meshes that share geometry, material and
   * group are drawn as one instanced draw, with their world matrices as the
   * instance attribute. Same pixels as drawing them one by one (r187's
   * instanced program), a fraction of the draw calls. */
  bool auto_instancing;
  bool cast_batch_off;   /* T3_TEST_CAST_ONE_BY_ONE: casters one by one, as before (a test's control) */
  bool sort_bounds;
  /* antialias: the canvas is multisampled; here a
   * multisampled framebuffer resolved into the default one after a render */
  int msaa_samples, msaa_w, msaa_h;
  GLuint msaa_fbo, msaa_rb[2];
  /* 0 untried, 1 the resolve blits straight to the default framebuffer, 2
   * it goes through a single-sample RGBA8 one (the default framebuffer's
   * format differs, e.g. BGRA, which a multisample blit refuses) */
  int msaa_path;
  /* GL_SAMPLES of the default framebuffer, -1 until asked: a canvas made with
   * antialias: true (or a multisampled EGL surface) already is what
   * antialias asks for, so it is drawn into directly */
  int fb0_samples;
  /* the framebuffer "the screen" means (t3_renderer_set_framebuffer): 0, or
   * an embedder's own target such as a 2D engine's canvas */
  GLuint screen_fbo;
  /* the colour type of screen_fbo's attachment as transmission's copy reads it
   * (two glGetFramebufferAttachmentParameteriv: in a browser each is a round
   * trip to the GPU process that waits for every queued command): asked once
   * per framebuffer; 0 = not asked */
  int screen_fbo_type;
  GLuint resolve_fbo, resolve_rb;
  t3_mat3 view_normal;
  float *inst;
  int inst_n, inst_cap;
  GLuint inst_vbo;
  GLsizeiptr inst_vbo_size;
  t3_light **lights;
  int light_count, light_cap;

  light_state ls;
  t3_mat4 proj_screen;
  t3_frustum frustum;
  const t3_camera *camera;
  const t3_camera *ext_cam;   /* the camera of the draw an extension hook fills (t3_extension_camera) */

  /* renderer.setViewport / setScissor / autoClear */
  int view_x, view_y, view_w, view_h, lod_height;
  int sc_x, sc_y, sc_w, sc_h;
  bool scissor_test, auto_clear;
  const t3_fog *fog;           /* the scene being rendered's fog, or NULL */
  t3_light **casters;          /* lights with castShadow, scene order (shadowsArray) */
  int caster_count, caster_cap;
  t3_mat4 shadow_proj_screen;
  const t3_occlusion *occl;       /* t3_renderer_set_occlusion */
  unsigned occl_tested, occl_culled;
  const float *depth_cull_proj;   /* t3_external_target.cull_projection of the depth render under way */
  t3_frustum shadow_frustum;

  /* GL state cache, kept across frames */
  bool fb_known, vp_known, clear_known;
  bool reversed_depth, forward_shadows;
  GLuint cur_fbo;
  int vp_x, vp_y, vp_w, vp_h;
  int cur_scissor; /* -1 unknown */
  int csc_x, csc_y, csc_w, csc_h;
  bool shadow_units_bound;
  float clear_v[4];
  GLuint cur_program, cur_vao;
  int cur_cull, cur_depth_test, cur_depth_write, cur_blend, cur_a2c; /* -1 = unknown */
  GLenum cur_cull_face;   /* the glCullFace mode set (it stays while culling is off), 0 = unknown */
  uint32_t vao_epoch;    /* vao_epoch when cur_vao was bound */
  bool blend_func_set;   /* glBlendFunc / glBlendEquation issued since the last reset */
  int cur_color_mask;     /* glColorMask, all four the same (1 until a material writes no colour) */
  /* t3_renderer_set_mrt (GLES): the bound framebuffer's extra colour attachments, whether blended draws write them,
   * and the draw buffers set now (attachments written beyond the colour + 1; 0 unknown) */
  int mrt_count; bool mrt_blended; int cur_mrt;

  unsigned stamp;        /* bumps per render() for camera + lights caches */
  t3_render_info info;
  char error[2048];
  bool has_error;

  /* the backend seam (backend.h): its GLES unit's lifetime and embedder slots */
  t3_backend *bk;
  /* t3_renderer_set_external_target: the embedder's target as described,
   * when one is set (its fbo is screen_fbo, its rect the viewport + scissor;
   * the clear of the next render follows load_color / load_depth) */
  t3_external_target ext_target;
  bool has_ext_target;
  t3_mat4 last_proj;     /* the projection matrix of the last render */
  /* the programs r187's node renderer generates (gen_program.h), built on
   * first use per table entry */
  struct gen_entry { const t3_gen_program *src; t3_gen_gl *gl; uint8_t encode; t3_gen_params params; } *gen;
  /* this frame draws straight to the screen, its programs encoding sRGB
   * themselves (no transparency to blend in linear, no tone mapping) */
  bool gen_direct;
  /* t3_renderer_set_encoded_blending, and whether the WebGPU render under way does it: its programs tone map and encode
   * their own colour (gen_encoding) into the output texture, with no linear target and no output pass */
  bool encoded_blending, wg_encoded;
  /* WebGPU (T3_WGPU): the backend context and the frame's targets */
#ifdef T3_WGPU
  t3_wgpu *wgpu;
#else
  void *wgpu;
#endif
  void *wg_cast_inst;
  void **wg_inst_slot;   /* the instance stream batched draws read: &wg_inst, or &wg_cast_inst while casters draw */
  void *wg_dfg, *wg_inst, *wg_quad, *wg_color, *wg_depth, *wg_out;
  /* antialias (t3_renderer_set_antialias): the multisampled colour and depth the screen's pass draws into, its colour
   * resolved into wg_color (or the output itself when the output needs no conversion) */
  void *wg_color_ms, *wg_depth_ms;
  void *wg_light_ms;   /* wgpu_transmission_pass's multisampled colour, resolved into wg_color */
  /* WebGPU render objects (renderer_wgpu.inc): an open-addressed table of what each (object, material, group, pass)
   * drew with, ro_frame the renders drawn, ro_ctx the renderer's program inputs (taken at ro_ctx_stamp) */
  struct wgpu_ro *ro; uint32_t ro_n, ro_ecap;   /* (the render objects, dense) */
  uint32_t *ro_slots, ro_cap;                    /* (the table: pairs of a hash tag and an index + 1, ro_cap pairs) */
  uint32_t ro_frame, ro_swept, ro_ctx_stamp; uint64_t ro_ctx;
  int wg_out_format;
  bool exact_output;   /* t3_renderer_set_exact_output: always r187's output pass */
  int wg_pass_format, wg_depth_format, wg_samples;
  int wg_mrt_n, wg_mrt_fmt[3];   /* the scene pass's MRT targets (t3_external_target.mrt_count), 0 none */
  bool wg_mrt_blended;
  bool wg_flip;   /* the pass's target is stored bottom-up (t3_external_target.flip_y) */
#ifdef T3_WGPU
  t3_wgpu_pass wg_cur_pass;     /* the scene pass, restarted after a transmission copy */
#endif
  void *wg_cur_src; int wg_cur_src_format, wg_cur_w, wg_cur_h;
  void *wg_cur_later;           /* keep_multisampled: the resolve view the pass leaves for later (a transmission copy resolves into it) */
  void *wg_ext_out; int wg_ext_out_format;   /* an embedder's output view (t3_renderer_wgpu_set_output) */   /* the attachments of the pass being recorded */
  /* the generated programs' environment / background / PMREM values for the
   * draw being filled (renderer_gen.inc, renderer_env.inc) */
  struct gen_aux {
    const struct t3_texture *env;      /* the cube texture (classic) or PMREM cube the draw samples */
    float env_intensity; t3_euler env_rotation;
    const struct t3_texture *bg;       /* the background texture (bg programs) */
    float bg_intensity, bg_blur; t3_euler bg_rotation;
    const struct t3_texture *pm_src;   /* a PMREM pass's source */
    float pm_rough, pm_lod_bias, pm_source_lod, pm_sigma;
  } aux;
  struct gen_shadow { const t3_light *l; uint32_t light_id; GLuint fbo, tex; int w, h; bool cube; bool rendered; void *wg; } gen_sh[16];
  int gen_sh_n;
  char *gen_missing;      /* table states the scenes asked for and the table lacks, one per line */
  /* t3_renderer_set_missing_hook, and the item whose program is being looked up (for it) */
  t3_missing_hook missing_hook; void *missing_user;
  /* t3_renderer_set_program_source, and the draws it left out (t3_renderer_take_pending) */
  t3_program_source_fn program_source; void *program_source_user;
  int programs_pending;
  bool async_pipelines;   /* t3_renderer_set_async_pipelines */
  /* t3_renderer_set_cover: draw a state no table has with the nearest program that covers it */
  bool cover_on;
  /* t3_renderer_set_material_hook; depth_render: a depth render's casters are collected (T3_MATERIAL_PASS_DEPTH);
   * hook_casts: the hook was called by this render's shadow passes (its colour draws are called again) */
  t3_material_hook mat_hook; void *mat_hook_user;
  bool depth_render;
  bool depth_shadow;   /* the depth render is a shadow map (t3_external_target.shadow_map): meshes cast their shadow_geometry */
  unsigned hook_casts;
  t3_cover_extension_fn cover_ext; t3_cover_hook cover_hook; void *cover_user;
  char *gen_covered;      /* "<state> <program state>" a line, each state the tables lacked and a cover drew */
  struct gen_cover_memo { char name[96]; const void *src; } *cover_memo;   /* (a t3_gen_program) */   /* casters: by name */
  int cover_memo_n, cover_memo_cap;
  /* t3_renderer_set_extension_miss_hook */
  t3_extension_miss_hook ext_miss_hook; void *ext_miss_user;
  const t3_object *gen_cur_obj; const t3_material *gen_cur_mat;
  /* every draw's per-draw block of the frame, packed at the uniform-buffer
   * offset alignment, uploaded once per frame (glBindBufferRange per draw) */
  uint8_t *gen_stage; size_t gen_stage_n, gen_stage_cap;
  /* the ring every render call's and caster pass's per-draw blocks are
   * suballocated from (renderer_gen.inc gl_ring): no buffer is orphaned or
   * reallocated per call; a slice is written again only once the fence put
   * after the draws that read it has signalled */
  struct gl_ring {
    GLuint buf; size_t size, head;
    struct gl_ring_reg { size_t lo, hi; void *fence; } reg[64]; int r0, nr;   /* a FIFO of fenced slices (GLsync; none in a cart) */
    size_t pend_lo, pend_hi; bool pend;   /* written since the last fence */
    unsigned grows;                       /* (new stores: the ring outgrew its size or met a slice still in use) */
  } ubo_ring, draw_ring;   /* draw_ring: each draw's bone matrices and morph influences */
  /* the buffer streamed draws bind their block from (the ring) and the
   * offset of the current slice in it: an item's gen_off is relative to it */
  GLuint gen_stream_ubo; size_t gen_stream_base;
  /* a caster pass (gen_casters) collects its draws, then uploads their
   * per-draw blocks with one call, as gen_prepare does for render's lists */
  struct cast_item { render_item it; struct t3_gen_gl *gl; } *cast; int cast_n, cast_cap;
  /* a caster pass's meshes that may be auto-instanced, as render's lists batch them: grouped after the walk, a group
   * of two or more drawn as one instanced caster (depth+instbig), its world matrices in the pass's own instance
   * stream (cinst; GLES cast_inst_vbo, WebGPU wg_cast_inst) */
  struct cast_cand { t3_object *o; t3_geometry *g; t3_material *m; const t3_group *grp; int i; } *ccand; int ccand_n, ccand_cap;
  float *cinst; int cinst_n, cinst_cap;
  /* t3_renderer_render_depth_views: the first view walks the scene and records the entries it found casters at
   * (cast_record), the others draw from that list (cast_replay) over the same flattened scene (cast_flat) */
  bool cast_record, cast_replay;
  bool views_frame;   /* (WebGPU: a view whose stream data waits for the last view's write) */
  void *cast_flat;
  int *cast_list; int cast_list_n, cast_list_cap;
  uint8_t *cast_ok;   /* each listed caster left out by its sphere alone when outside a view (gen_collect_casters) */
  GLuint cast_inst_vbo;
  GLuint batch_vbo;   /* the instance buffer batched draws read: inst_vbo, or cast_inst_vbo while casters draw */
  uint8_t *cast_stage; size_t cast_stage_n, cast_stage_cap;
  GLint gen_align;
  GLuint gen_bound_buf[T3_GEN_MAX_GROUPS]; int gen_bound_off[T3_GEN_MAX_GROUPS];
  /* GLES: the group blocks in buffers this render (gen_group_share), by binding index, size and a hash of their bytes */
  struct gen_frame_blk { const t3_gen_gl *gl; GLuint ubo; uint32_t hash, bytes; uint8_t group; } *fblk;
  int fblk_n, fblk_cap;
  unsigned fblk_stamp;
  int gen_n, gen_cap;
  /* program lookups by key (renderer_gen.inc gen_pick), open addressing;
   * cleared when the program tables change (t3_gen_tables_serial) */
  struct gen_slot *gen_slots; size_t gen_slot_cap, gen_slot_n; unsigned gen_slot_serial;
  /* the caster program of a material extension and caster kind (plain or instanced, BatchedMesh), as
   * gen_caster_program_b found it (by name, then cover, then the plain caster), for the tables serial cast_memo_serial
   * (0: none kept); skinned and morphed casters are looked up each time */
  struct cast_memo { uint32_t key; t3_gen_gl *gl; } cast_memo[256];
  unsigned cast_memo_serial;
  /* the depth prepass's depth programs by extension and instancing (the exact caster state; gl NULL: none, the colour
   * program draws), and the layers drawn depth-only inside the colour render (t3_renderer_set_prepass_layers) */
  struct cast_memo prepass_memo[256];
  unsigned prepass_memo_serial;
  uint32_t prepass_layers;
  int prepass_enclosing;    /* t3_renderer_set_prepass_enclosing: the most triangles such a mesh draws (0: none) */
  /* the draws the last depth prepass made (object, material, group hashed; open addressing, 0 empty), and whether the
   * colour draws now load its depth (t3_renderer_set_prepass_loaded, or the prepass inside the colour render) */
  uint64_t *pp_keys;
  uint32_t pp_cap, pp_n;
  bool pp_nocolor;   /* the last prepass drew a mesh whose colour draw writes no colour (gen_background keeps its background) */
  bool pp_loaded, pp_inline, pp_nowrite;   /* pp_nowrite: the draw being made writes no depth (GLES) */
  /* triangle culling (WebGPU, renderer_wgpu.inc tc_prepare): the least triangles a culled draw has (0 off, -1 the
   * default), and each opaque item's culling job in the render being drawn (-1: none) with its cull mode */
  int tc_min;
  int *tc_job; uint8_t *tc_cull; int tc_cap;
  bool tc_live, tc_meshlets, tc_hiz;
  /* the hooks that fill extension programs (t3_renderer_set_extension), by extension id */
  /* (and whether its meshes may be auto-instanced, t3_renderer_set_extension_batching); the list grows with the ids */
  struct ext_hook { t3_extension_fill fill; void *user; bool batch; t3_extension_fill render_fill; void *render_user; } *ext_hooks;
  int ext_hook_cap;
  /* r187 renders the scene into a linear (half float) target and a final pass
   * applies the output colour space (and tone mapping); on when the output
   * encoding is sRGB or a tone mapping is set, for the screen target only */
  GLuint out_fbo, out_tex, out_depth, out_vao, out_vbo;
  int out_w, out_h;
  bool out_on;
  GLuint dfg_tex;          /* r187's DFG LUT, made on first use */
};



static void rt_free(t3_render_target *rt);
static void pm187_free(t3_renderer *r);
static void tu_forget(GLuint tex);
static void tu_forget_all(void);
static int tu_active_unit(void);
static void tu_forget_active(void);

/* ── GL object lifetime ──────────────────────────────────────────── */
/* bumped when a release deletes VAOs (no renderer at hand): GL may hand the
 * name out again, so a renderer's remembered binding (bind_vao) is stale */
static uint32_t vao_epoch;
/* Bumped when a GLES renderer is destroyed (its programs deleted). The VAOs on geometries and InstancedMeshes are
 * shared by every renderer of the context and outlive it; NVIDIA's driver (580 and 595) draws nothing from such a VAO
 * at the next renderer's first frame (an InstancedMesh caster drawn after a plain one lost its shadow), though GL
 * leaves nothing undefined there and Mesa and AMD draw it. A VAO made before the bump is made again at its next use
 * (vaos_stale), as a new geometry version would. T3_TEST_KEEP_VAOS=1 keeps them (a test's control). */
static uint32_t program_epoch = 1;
static bool keep_vaos(void) {
  static int on = -1;
  if (on < 0) on = getenv("T3_TEST_KEEP_VAOS") != NULL;
  return on;
}
static bool vaos_stale(const geometry_gl *gg) { return gg->program_epoch != program_epoch && !keep_vaos(); }
static void gl_release(uint32_t kind, void *thing) {
  switch (kind) {
  case T3_KIND_GEOMETRY: {
    t3_geometry *g = thing;
    geometry_gl *gg = g->_gl;
    delete_program_vaos(NULL, gg);
    glDeleteVertexArrays(1, &gg->vao);
    if (gg->batch_vao) glDeleteVertexArrays(1, &gg->batch_vao);
    if (gg->morph_tex) glDeleteTextures(1, &gg->morph_tex);
    free(gg);
    g->_gl = NULL;
    vao_epoch++;
    break;
  }
  case T3_KIND_OBJECT: {   /* an InstancedMesh: its own VAOs (use_geometry_bind) */
    t3_instanced_mesh *im = thing;
    for (geometry_gl *gg = im->_gl, *next; gg; gg = next) {
      next = gg->next;
      delete_program_vaos(NULL, gg);
      glDeleteVertexArrays(1, &gg->vao);
      free(gg);
      vao_epoch++;
    }
    im->_gl = NULL;
    break;
  }
  case T3_KIND_ATTRIBUTE: {
    t3_attribute *a = thing;
    attribute_gl *ag = a->_gl;
    glDeleteBuffers(1, &ag->buffer);
    free(ag);
    a->_gl = NULL;
    break;
  }
  case T3_KIND_TEXTURE: {
    t3_texture *t = thing;
    texture_gl *tg = t->_gl;
    tu_forget(tg->tex);
    if (!tg->borrowed) glDeleteTextures(1, &tg->tex);
    free(tg);
    t->_gl = NULL;
    break;
  }
  case T3_KIND_RENDER_TARGET:
    rt_free(thing);
    break;
  default: break;
  }
}

void t3_renderer_set_gl_program_cache(t3_renderer *r, const t3_gl_program_cache *cache) {
  r->gl_cache = cache ? *cache : (t3_gl_program_cache){ 0 };
}

t3_renderer *t3_renderer_new(int width, int height) {
  t3_renderer *r = calloc(1, sizeof *r);
  T3_CHECK_ALLOC(r);
  r->tc_min = -1;
  /* what the texture units hold is tracked per process: a renderer before this one may have deleted textures whose
   * names the driver hands out again (its shadow maps, its DFG table), and a unit believed to hold such a name
   * was then never bound again: a second renderer in one process drew its lit materials white */
  tu_forget_all();
  static uint32_t serials;
  r->serial = ++serials;
  r->clear_alpha = 1;
  r->output_color_space = T3_SRGB_COLOR_SPACE;   /* r187: outputColorSpace = SRGBColorSpace */
  r->tone_mapping_exposure = 1;
  r->shadow_map_type = T3_PCF_SHADOW_MAP;
  t3__gl_release = gl_release;
  r->cur_cull = r->cur_depth_test = r->cur_depth_write = r->cur_blend = r->cur_a2c = -1;
  r->cur_cull_face = 0;
  r->cur_color_mask = 1;
  r->auto_instancing = true;
  r->cast_batch_off = getenv("T3_TEST_CAST_ONE_BY_ONE") != NULL;
  r->auto_clear = true;
  r->fb0_samples = -1;
  r->cur_scissor = -1;
  r->info.gpu_timer_supported = -1;
  r->info.gpu_ms = -1;
  r->bk = t3_backend_gles_new();
  T3_CHECK_ALLOC(r->bk);
  t3_mat4_identity(&r->last_proj);
  t3_renderer_set_size(r, width, height);
  return r;
}

static void gl_ring_free(struct gl_ring *g);   /* (renderer_gen.inc) */
void t3_renderer_destroy(t3_renderer *r) {
  if (!r) return;
  free(r->pp_keys);
  tu_forget_all();
  if (!r->wgpu && r->info.gpu_timer_supported == 1) glDeleteQueries(4, r->gq);
  t3_release(r->bg_sphere);
  t3_release(r->bg_tested);
  for (int i = 0; i < 2; i++) t3_release(r->vp_rt[i]);
  t3_release(r->vp_sampler);
  free(r->backpass.items);
  free(r->ext_hooks);
  pm187_free(r);
#ifdef T3_WGPU
  for (int i = 0; i < r->gen_n; i++) if (r->wgpu) t3_gen_wgpu_free(r->gen[i].gl); else t3_gen_gl_free(r->gen[i].gl);
  t3_wgpu_floats_free(&r->wg_inst);
  t3_wgpu_floats_free(&r->wg_cast_inst);
  t3_wgpu_floats_free(&r->wg_quad);
  free(r->ro);
  free(r->tc_job); free(r->tc_cull);
  free(r->ro_slots);
  t3_wgpu_target_free(&r->wg_color);
  t3_wgpu_target_free(&r->wg_depth);
  t3_wgpu_target_free(&r->wg_out);
  t3_wgpu_target_free(&r->wg_color_ms);
  t3_wgpu_target_free(&r->wg_light_ms);
  t3_wgpu_target_free(&r->wg_depth_ms);
  t3_wgpu_destroy(r->wgpu);
#else
  for (int i = 0; i < r->gen_n; i++) t3_gen_gl_free(r->gen[i].gl);
#endif
  free(r->gen_slots);
  free(r->gen);
  free(r->fblk);
  /* a WebGPU renderer holds no GL objects: no GL call on destroy (an embedder
   * importing both APIs must not touch GL once WebGPU is selected) */
#ifdef T3_WGPU
  bool gl = r->wgpu == NULL;
#else
  bool gl = true;
#endif
  if (gl) program_epoch++;   /* (the shared VAOs it drew from are made again: vaos_stale) */
  if (gl && r->out_fbo) { glDeleteFramebuffers(1, &r->out_fbo); glDeleteTextures(1, &r->out_tex); glDeleteRenderbuffers(1, &r->out_depth); }
  if (gl && r->out_vao) { glDeleteVertexArrays(1, &r->out_vao); glDeleteBuffers(1, &r->out_vbo); }
  if (gl && r->dfg_tex) glDeleteTextures(1, &r->dfg_tex);
  if (gl) gl_ring_free(&r->ubo_ring), gl_ring_free(&r->draw_ring);
  free(r->cast);
  free(r->cast_stage);
  for (int i = 0; gl && i < r->gen_sh_n; i++) {
    if (r->gen_sh[i].tex) glDeleteTextures(1, &r->gen_sh[i].tex);
    if (r->gen_sh[i].fbo) glDeleteFramebuffers(1, &r->gen_sh[i].fbo);
  }
  free(r->gen_missing);
  free(r->gen_covered);
  free(r->cover_memo);
  free(r->gen_stage);
  free(r->opaque.items);
  free(r->transparent.items);
  free(r->casters);
  free(r->scratch.items);
  free(r->batches); free(r->htab); free(r->mobj); free(r->mnext);
  free(r->prev_inst);
  free(r->inst);
  free(r->ccand);
  free(r->cast_list);
  free(r->cast_ok);
  free(r->cinst);
  if (gl && r->inst_vbo) glDeleteBuffers(1, &r->inst_vbo);
  if (gl && r->cast_inst_vbo) glDeleteBuffers(1, &r->cast_inst_vbo);
  free(r->lights);
  if (gl && r->msaa_fbo) { glDeleteFramebuffers(1, &r->msaa_fbo); glDeleteRenderbuffers(2, r->msaa_rb); }
  if (gl && r->resolve_fbo) { glDeleteFramebuffers(1, &r->resolve_fbo); glDeleteRenderbuffers(1, &r->resolve_rb); }
  if (r->bk) r->bk->destroy(r->bk);
  free(r);
}

void t3_renderer_set_size(t3_renderer *r, int w, int h) {
  r->width = w;
  r->height = h;
  /* renderer.setSize resets the viewport to the whole surface */
  r->view_x = r->view_y = 0; r->view_w = w; r->view_h = h;
  r->sc_x = r->sc_y = 0; r->sc_w = w; r->sc_h = h;
}

void t3_renderer_set_viewport(t3_renderer *r, int x, int y, int w, int h) {
  r->view_x = x; r->view_y = y; r->view_w = w; r->view_h = h;
}
void t3_renderer_set_scissor(t3_renderer *r, int x, int y, int w, int h) {
  r->sc_x = x; r->sc_y = y; r->sc_w = w; r->sc_h = h;
}
void t3_renderer_set_scissor_test(t3_renderer *r, bool on) { r->scissor_test = on; }
void t3_renderer_get_viewport(const t3_renderer *r, int *x, int *y, int *w, int *h) {
  *x = r->view_x; *y = r->view_y; *w = r->view_w; *h = r->view_h;
}
bool t3_renderer_get_scissor(const t3_renderer *r, int *x, int *y, int *w, int *h) {
  *x = r->sc_x; *y = r->sc_y; *w = r->sc_w; *h = r->sc_h;
  return r->scissor_test;
}
void t3_renderer_get_size(const t3_renderer *r, int *w, int *h) { *w = r->width; *h = r->height; }
bool t3_renderer_get_shadow_map(const t3_renderer *r, t3_shadow_map_type *type) {
  *type = r->shadow_map_type;
  return r->shadow_map_enabled;
}
int t3_renderer_get_antialias(const t3_renderer *r) { return r->msaa_samples; }
void t3_renderer_set_auto_clear(t3_renderer *r, bool on) { r->auto_clear = on; }
void t3_renderer_set_sort_bounds(t3_renderer *r, bool on) { r->sort_bounds = on; }
void t3_renderer_set_antialias(t3_renderer *r, int samples) { r->msaa_samples = samples; }
void t3_renderer_set_framebuffer(t3_renderer *r, unsigned fbo) {
  r->has_ext_target = false; /* the GL-era call: a plain fbo, the renderer's own clear rules */
  if (fbo == r->screen_fbo) return;
  r->screen_fbo = fbo;
  r->screen_fbo_type = 0;
  r->fb0_samples = -1;
  r->fb_known = false;
}

/* ── the backend-neutral embedder hooks (three.h) ─────────────────── */
const char *t3_renderer_generated_missing(const t3_renderer *r) { return r->gen_missing ? r->gen_missing : ""; }
t3_clip_z t3_renderer_clip_z(const t3_renderer *r) { return r->bk->clip_z(r->bk); }
const float *t3_renderer_last_projection(const t3_renderer *r) { return r->last_proj.e; }
void t3_renderer_set_exact_output(t3_renderer *r, bool on) { r->exact_output = on; }
void t3_renderer_set_encoded_blending(t3_renderer *r, bool on) { r->encoded_blending = on; }
void t3_renderer_set_external_encoder(t3_renderer *r, uintptr_t enc) {
#ifdef T3_WGPU
  if (r->wgpu) { t3_wgpu_set_encoder(r->wgpu, (WGPUCommandEncoder)enc); return; }
#endif
  r->bk->set_external_encoder(r->bk, enc);
}
void t3_renderer_set_missing_hook(t3_renderer *r, t3_missing_hook fn, void *user) { r->missing_hook = fn; r->missing_user = user; }
void t3_renderer_set_program_source(t3_renderer *r, t3_program_source_fn source, void *user) { r->program_source = source; r->program_source_user = user; }
void t3_renderer_set_async_pipelines(t3_renderer *r, bool on) { r->async_pipelines = on; }
int t3_renderer_take_pending(t3_renderer *r) { int n = r->programs_pending; r->programs_pending = 0; return n; }
const char *t3_renderer_generated_covered(const t3_renderer *r) { return r->gen_covered ? r->gen_covered : ""; }
void t3_renderer_set_extension_miss_hook(t3_renderer *r, t3_extension_miss_hook fn, void *user) { r->ext_miss_hook = fn; r->ext_miss_user = user; }
void t3_renderer_set_material_hook(t3_renderer *r, t3_material_hook fn, void *user) { r->mat_hook = fn; r->mat_hook_user = fn ? user : NULL; }
/* the hook again for every colour draw, after shadow passes that called it (each pass draws with what it gave for it) */
static void material_hook_colour_again(t3_renderer *r) {
  static int once = -1;   /* T3_TEST_MATERIAL_HOOK_ONCE=1: not called again (a test's control, which must draw otherwise) */
  if (once < 0) once = getenv("T3_TEST_MATERIAL_HOOK_ONCE") != NULL;
  if (!r->mat_hook || !r->hook_casts || once) return;
  r->hook_casts = 0;
  t3_material_pass pass = r->depth_prepass ? T3_MATERIAL_PASS_PREPASS : T3_MATERIAL_PASS_COLOR;
  for (int i = 0; i < r->opaque.n; i++) r->mat_hook(r->opaque.items[i].material, r->opaque.items[i].object, pass, r->mat_hook_user);
  for (int i = 0; i < r->transparent.n; i++) r->mat_hook(r->transparent.items[i].material, r->transparent.items[i].object, pass, r->mat_hook_user);
}
void t3_renderer_set_encoder_hook(t3_renderer *r, t3_encoder_hook fn, void *user) {
#ifdef T3_WGPU
  if (r->wgpu) t3_wgpu_set_encoder_hook(r->wgpu, fn, user);
#endif
  (void)r, (void)fn, (void)user;
}
void t3_renderer_set_external_target(t3_renderer *r, const t3_external_target *t) {
  if (!t) {
    t3_renderer_set_framebuffer(r, 0);
    r->view_x = r->view_y = 0; r->view_w = r->width; r->view_h = r->height;
    r->sc_x = r->sc_y = 0; r->sc_w = r->width; r->sc_h = r->height;
    r->scissor_test = false;
    return;
  }
  t3_renderer_set_framebuffer(r, (unsigned)t->color);
  r->ext_target = *t;
  r->has_ext_target = true;
  r->view_x = t->x; r->view_y = t->y; r->view_w = t->w; r->view_h = t->h;
  r->sc_x = t->x; r->sc_y = t->y; r->sc_w = t->w; r->sc_h = t->h;
  r->scissor_test = true;
}

/* render through the renderer's own multisampled framebuffer? */
static bool own_msaa(t3_renderer *r) {
  if (!r->msaa_samples) return false;
  if (r->fb0_samples < 0) {
    GLint n = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, r->screen_fbo);
    r->fb_known = true;
    r->cur_fbo = r->screen_fbo;
    glGetIntegerv(GL_SAMPLES, &n);
    r->fb0_samples = n;
  }
  return r->fb0_samples == 0;
}

/* the multisampled color + depth/stencil target, (re)made at the drawing size */
static GLuint msaa_target(t3_renderer *r) {
  if (r->msaa_fbo && r->msaa_w == r->width && r->msaa_h == r->height) return r->msaa_fbo;
  if (!r->msaa_fbo) { glGenFramebuffers(1, &r->msaa_fbo); glGenRenderbuffers(2, r->msaa_rb); }
  glBindRenderbuffer(GL_RENDERBUFFER, r->msaa_rb[0]);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, r->msaa_samples, GL_RGBA8, r->width, r->height);
  glBindRenderbuffer(GL_RENDERBUFFER, r->msaa_rb[1]);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, r->msaa_samples, r->reversed_depth ? 0x8CAD /* GL_DEPTH32F_STENCIL8 */ : GL_DEPTH24_STENCIL8, r->width, r->height);
  glBindFramebuffer(GL_FRAMEBUFFER, r->msaa_fbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, r->msaa_rb[0]);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, r->msaa_rb[1]);
  r->fb_known = true;
  r->cur_fbo = r->msaa_fbo;
  if (r->resolve_fbo) {
    glBindRenderbuffer(GL_RENDERBUFFER, r->resolve_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, r->width, r->height);
    glBindFramebuffer(GL_FRAMEBUFFER, r->msaa_fbo);
  }
  r->msaa_w = r->width; r->msaa_h = r->height;
  return r->msaa_fbo;
}

static void msaa_resolve(t3_renderer *r) {
  int x0 = r->view_x, y0 = r->view_y, x1 = r->view_x + r->view_w, y1 = r->view_y + r->view_h;
  if (r->msaa_path != 2) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, r->screen_fbo);
    glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (!r->msaa_path) {
      while (glGetError() != GL_NO_ERROR) r->msaa_path = 2;
      if (!r->msaa_path) r->msaa_path = 1;
    }
  }
  if (r->msaa_path == 2) {
    if (!r->resolve_fbo) {
      glGenFramebuffers(1, &r->resolve_fbo);
      glGenRenderbuffers(1, &r->resolve_rb);
      glBindRenderbuffer(GL_RENDERBUFFER, r->resolve_rb);
      glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, r->width, r->height);
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, r->resolve_fbo);
      glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, r->resolve_rb);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, r->resolve_fbo);
    glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, r->resolve_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, r->screen_fbo);
    glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, r->msaa_fbo);
}

static void gl_viewport(t3_renderer *r, int x, int y, int w, int h) {
  if (r->vp_known && r->vp_x == x && r->vp_y == y && r->vp_w == w && r->vp_h == h) return;
  glViewport(x, y, w, h);
  r->vp_known = true;
  r->vp_x = x; r->vp_y = y; r->vp_w = w; r->vp_h = h;
}
static void gl_fbo(t3_renderer *r, GLuint fbo) {
  if (r->fb_known && r->cur_fbo == fbo) return;
  /* hosts unbind a texture attached to the framebuffer being drawn into
   * (WebGL: no feedback loops), so the output target's texture, which the
   * output pass samples, is forgotten as its framebuffer is bound */
  if (fbo && fbo == r->out_fbo) tu_forget(r->out_tex);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  r->fb_known = true;
  r->cur_fbo = fbo;
}
static void gl_clear_color(t3_renderer *r, float cr, float cg, float cb, float ca) {
  float cv[4] = { cr, cg, cb, ca };
  if (r->clear_known && !memcmp(cv, r->clear_v, sizeof cv)) return;
  glClearColor(cr, cg, cb, ca);
  memcpy(r->clear_v, cv, sizeof cv);
  r->clear_known = true;
}
/* the main pass's scissor: renderer.setScissorTest / setScissor */
/* (the box is set again whenever the test is turned on from off or unknown: the embedder may have moved it while the
 * test was off, as it may turn the test itself, which it says with T3_FORGET_SCISSOR. T3_TEST_SCISSOR_KEEP_BOX=1: the
 * box three.c set last is trusted, as before, test_scissor_forget's control) */
static void gl_scissor_box(t3_renderer *r, bool on, int x, int y, int w, int h) {
  static int keep = -1;
  if (keep < 0) { const char *e = getenv("T3_TEST_SCISSOR_KEEP_BOX"); keep = e && *e == '1'; }
  bool was_on = r->cur_scissor == 1 || keep;
  if (r->cur_scissor != (int)on) {
    if (on) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    r->cur_scissor = on;
  }
  if (on && (!was_on || r->csc_x != x || r->csc_y != y || r->csc_w != w || r->csc_h != h)) {
    glScissor(x, y, w, h);
    r->csc_x = x; r->csc_y = y; r->csc_w = w; r->csc_h = h;
  }
}

static GLuint target_fbo(t3_renderer *r);
/* setViewport / setScissor measure y from the TOP of the drawing buffer (the
 * WebGPU convention, kept by r187's WebGL backend); an embedder's external
 * target from the bottom, as GL */
static GLuint gen_out_target(t3_renderer *r);
static int view_gl_y(const t3_renderer *r, int y, int h) { return !r->has_ext_target ? r->height - y - h : y; }
/* the current target's framebuffer, viewport and scissor: the render
 * target's own (setRenderTarget copies them), else the renderer's */
static void bind_target(t3_renderer *r) {
  gl_fbo(r, target_fbo(r));
  const t3_render_target *rt = r->target;
  if (rt) {
    /* r187's WebGL backend: a target's viewport and scissor are measured from the top too */
    int h = rt->height >> rt->active_mip;
    gl_viewport(r, rt->viewport[0], h - rt->viewport[1] - rt->viewport[3], rt->viewport[2], rt->viewport[3]);
    gl_scissor_box(r, rt->scissor_test, rt->scissor[0], h - rt->scissor[1] - rt->scissor[3], rt->scissor[2], rt->scissor[3]);
  } else if (rt) {
    gl_viewport(r, rt->viewport[0], rt->viewport[1], rt->viewport[2], rt->viewport[3]);
    gl_scissor_box(r, rt->scissor_test, rt->scissor[0], rt->scissor[1], rt->scissor[2], rt->scissor[3]);
  } else {
    gl_viewport(r, r->view_x, view_gl_y(r, r->view_y, r->view_h), r->view_w, r->view_h);
    gl_scissor_box(r, r->scissor_test, r->sc_x, view_gl_y(r, r->sc_y, r->sc_h), r->sc_w, r->sc_h);
  }
}

static bool wgpu_clear(t3_renderer *r, bool color, bool depth);
void t3_renderer_clear(t3_renderer *r, bool color, bool depth, bool stencil) {
  if (wgpu_clear(r, color, depth || stencil)) return;
  if (!r->target && !r->has_ext_target && (r->output_color_space == T3_SRGB_COLOR_SPACE || r->tone_mapping)) {
    /* r187 clears its linear framebuffer target; the next render may draw
     * straight to the screen (sRGB encoded) or through that target: clear both
     * so a render with autoClear off finds the clear either way */
    GLbitfield bits = (color ? GL_COLOR_BUFFER_BIT : 0) | (depth ? GL_DEPTH_BUFFER_BIT : 0) | (stencil ? GL_STENCIL_BUFFER_BIT : 0);
    if (!bits) return;
    if (depth && r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
    gl_fbo(r, r->screen_fbo);
    gl_viewport(r, r->view_x, view_gl_y(r, r->view_y, r->view_h), r->view_w, r->view_h);
    gl_scissor_box(r, r->scissor_test, r->sc_x, view_gl_y(r, r->sc_y, r->sc_h), r->sc_w, r->sc_h);
    gl_clear_color(r, t3_linear_to_srgb(r->clear_color.r), t3_linear_to_srgb(r->clear_color.g), t3_linear_to_srgb(r->clear_color.b), r->clear_alpha);
    glClear(bits);
    gl_fbo(r, gen_out_target(r));
    gl_clear_color(r, r->clear_color.r, r->clear_color.g, r->clear_color.b, r->clear_alpha);
    glClear(bits);
    return;
  }
  bind_target(r);
  gl_clear_color(r, r->clear_color.r, r->clear_color.g, r->clear_color.b, r->clear_alpha);
  if (depth && r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
  GLbitfield bits = (color ? GL_COLOR_BUFFER_BIT : 0) | (depth ? GL_DEPTH_BUFFER_BIT : 0) | (stencil ? GL_STENCIL_BUFFER_BIT : 0);
  if (bits) glClear(bits);
}

/* renderer.resetState: forget every cached GL state, for callers that
 * draw with GL themselves between renders. */
void t3_renderer_gl_state(const t3_renderer *r, t3_gl_state *s) {
  s->fbo = r->fb_known ? (int)r->cur_fbo : -1;
  s->vp_known = r->vp_known;
  s->vp_x = r->vp_x; s->vp_y = r->vp_y; s->vp_w = r->vp_w; s->vp_h = r->vp_h;
  s->active_unit = tu_active_unit();
  s->program = (int)r->cur_program;
  s->vao = (int)r->cur_vao;
  s->blend = r->cur_blend;
  s->blend_func_set = r->blend_func_set;
  s->depth_test = r->cur_depth_test;
  s->depth_write = r->cur_depth_write;
  s->cull = r->cur_cull;
  s->scissor = r->cur_scissor;
  s->clear_set = r->clear_known;
  memcpy(s->clear, r->clear_v, sizeof s->clear);
}

void t3_renderer_forget(t3_renderer *r, unsigned what) {
  if (what & T3_FORGET_FBO) r->fb_known = false;
  if (what & T3_FORGET_VIEWPORT) r->vp_known = false;
  if (what & T3_FORGET_PROGRAM) r->cur_program = 0;
  if (what & T3_FORGET_VAO) r->cur_vao = 0;
  if (what & T3_FORGET_TEXTURES) { tu_forget_all(); r->shadow_units_bound = false; }
  else if (what & T3_FORGET_UNIT) tu_forget_active();
  if (what & T3_FORGET_CAPS) {
    r->cur_cull = r->cur_depth_test = r->cur_depth_write = r->cur_blend = r->cur_a2c = -1;
    r->cur_cull_face = 0;
    r->blend_func_set = false;
  }
  if (what & T3_FORGET_SCISSOR) r->cur_scissor = -1;
  if (what & T3_FORGET_CLEAR_COLOR) r->clear_known = false;
}

bool t3_renderer_clears_target(const t3_renderer *r) {
  return r->auto_clear && !r->scissor_test && r->view_x == 0 && r->view_y == 0 && r->view_w == r->width &&
         r->view_h == r->height;
}

void t3_renderer_reset_bindings(t3_renderer *r) {
  r->blend_func_set = false;
  for (int i = 0; i < T3_GEN_MAX_GROUPS; i++) r->gen_bound_buf[i] = 0;
  r->fb_known = r->vp_known = r->clear_known = false;
  r->cur_scissor = -1;
  r->shadow_units_bound = false;
  tu_forget_all();
  r->cur_program = r->cur_vao = 0;
  r->cur_cull = r->cur_depth_test = r->cur_depth_write = r->cur_blend = r->cur_a2c = -1;
  r->cur_cull_face = 0;
}

void t3_renderer_reset_state(t3_renderer *r) {
  t3_renderer_reset_bindings(r);
  for (int i = 0; i < r->gen_n; i++) if (r->gen[i].gl) r->gen[i].gl->render_stamp = r->gen[i].gl->ext_stamp = 0;
}

t3_color t3_renderer_get_clear_color(const t3_renderer *r, float *alpha) {
  if (alpha) *alpha = r->clear_alpha;
  return r->clear_color;
}
bool t3_renderer_get_auto_clear(const t3_renderer *r) { return r->auto_clear; }
t3_tone_mapping t3_renderer_get_tone_mapping(const t3_renderer *r, float *exposure) {
  if (exposure) *exposure = r->tone_mapping_exposure;
  return r->tone_mapping;
}
t3_color_space t3_renderer_get_output_color_space(const t3_renderer *r) { return r->output_color_space; }

void t3_renderer_set_clear_color(t3_renderer *r, uint32_t hex, float alpha) {
  r->clear_color = t3_color_hex(hex);
  r->clear_alpha = alpha;
}

void t3_renderer_set_shadow_map(t3_renderer *r, bool enabled, t3_shadow_map_type type) {
  r->shadow_map_enabled = enabled;
  r->shadow_map_type = type;
}

void t3_renderer_set_shadow_auto_update(t3_renderer *r, bool auto_update) { r->shadow_manual = !auto_update; }
/* shadowMap.needsUpdate, per light: every map is drawn again by the next render that uses it */
void t3_renderer_shadow_needs_update(t3_renderer *r) {
  for (int i = 0; i < r->gen_sh_n; i++) r->gen_sh[i].rendered = false;
}

/* shadowMap.autoUpdate off: a light keeps the map it drew since the last
 * needsUpdate (one it has not drawn, or drew at another size, is drawn) */
static bool shadow_keep(const t3_renderer *r, const struct gen_shadow *s, int w, int h, bool cube) {
  bool same = s->w == w && s->h == h && s->cube == cube;
  /* held: any map drawn before is used as it stands (and still drawn by the next render after the hold) */
  if (r->shadow_hold && same) return true;
  return r->shadow_manual && s->rendered && same;
}
void t3_renderer_set_shadow_hold(t3_renderer *r, bool hold) { r->shadow_hold = hold; }
bool t3_renderer_get_shadow_hold(const t3_renderer *r) { return r->shadow_hold; }

void t3_renderer_set_output_color_space(t3_renderer *r, t3_color_space e) { r->output_color_space = e; }
void t3_renderer_set_tone_mapping(t3_renderer *r, t3_tone_mapping tm, float exposure) {
  r->tone_mapping = tm;
  r->tone_mapping_exposure = exposure;
}
void t3_renderer_set_render_target(t3_renderer *r, t3_render_target *rt) { t3_renderer_set_render_target_ex(r, rt, 0, 0); }
void t3_renderer_set_render_target_ex(t3_renderer *r, t3_render_target *rt, int face, int mip) {
  r->target = rt;
  if (!rt || !rt->is_cube) return;
  rt->active_face = face;
  rt->active_mip = mip;
  int s = rt->width >> mip;
  rt->viewport[0] = rt->viewport[1] = rt->scissor[0] = rt->scissor[1] = 0;
  rt->viewport[2] = rt->viewport[3] = rt->scissor[2] = rt->scissor[3] = s;
}
t3_render_target *t3_renderer_get_render_target(const t3_renderer *r) { return r->target; }
void t3_renderer_set_auto_instancing(t3_renderer *r, bool on) { r->auto_instancing = on; }
const t3_render_info *t3_renderer_info(t3_renderer *r) { return &r->info; }
void t3_renderer_set_gpu_timing(t3_renderer *r, bool on) { r->gpu_timing = on; }
static bool gen_note(t3_renderer *r, const char *what);
#if !defined(T3_WASMCART) && !defined(_WIN32) && !defined(__APPLE__) /* macOS's linker requires a weak symbol to exist */
extern void (*eglGetProcAddress(const char *))(void) __attribute__((weak));
#endif
void t3_renderer_set_forward_shadows(t3_renderer *r, bool on) {
  r->forward_shadows = on;
#ifdef T3_WGPU
  if (r->wgpu) t3_wgpu_set_forward_shadows(r->wgpu, on);
#endif
}
void t3_renderer_set_reversed_depth(t3_renderer *r, bool on) {
#ifdef T3_WGPU
  if (r->wgpu) { r->reversed_depth = on; t3_wgpu_set_reversed_depth(r->wgpu, on); return; }
#endif
#if !defined(T3_WASMCART) && !defined(_WIN32) && !defined(__APPLE__) /* macOS's linker requires a weak symbol to exist */
  /* WebGLCapabilities: only with EXT_clip_control */
  const char *ext = (const char *)glGetString(GL_EXTENSIONS);
  void (*clip_control)(GLenum, GLenum) = ext && strstr(ext, "GL_EXT_clip_control") && eglGetProcAddress
    ? (void (*)(GLenum, GLenum))eglGetProcAddress("glClipControlEXT") : NULL;
  if (clip_control) {
    clip_control(0x8CA1 /* GL_LOWER_LEFT_EXT */, on ? 0x935F /* GL_ZERO_TO_ONE_EXT */ : 0x935E /* GL_NEGATIVE_ONE_TO_ONE_EXT */);
    glClearDepthf(on ? 0 : 1);
    r->reversed_depth = on;
    r->cur_depth_test = -1;
    return;
  }
#endif
  if (on) gen_note(r, "a reversed depth buffer on GLES needs EXT_clip_control, which this context lacks: left off");
}

/* ── GPU timing (EXT_disjoint_timer_query) ───────────────────────── */
#define T3_TIME_ELAPSED 0x88BF
#define T3_GPU_DISJOINT 0x8FBB

/* results that are in, oldest first, without waiting; then a query for this
 * render if a slot is free */
static void gpu_timer_begin(t3_renderer *r) {
  if (r->info.gpu_timer_supported < 0) {
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    r->info.gpu_timer_supported = ext && strstr(ext, "disjoint_timer_query") ? 1 : 0;
    if (r->info.gpu_timer_supported) {
      while (glGetError() != GL_NO_ERROR) {}
      glGenQueries(4, r->gq);
      glBeginQuery(T3_TIME_ELAPSED, r->gq[0]);
      bool ok = glGetError() == GL_NO_ERROR;
      if (ok) glEndQuery(T3_TIME_ELAPSED);
      while (glGetError() != GL_NO_ERROR) {}
      /* (that first query's result is dropped: it was not queued) */
      if (!ok) {
        /* listed but not enabled (a WebGL host that never called getExtension) */
        glDeleteQueries(4, r->gq);
        r->info.gpu_timer_supported = 0;
      }
    }
  }
  if (r->info.gpu_timer_supported != 1) return;
  while (r->gq_count) {
    GLuint q = r->gq[r->gq_head];
    GLuint avail = 0;
    glGetQueryObjectuiv(q, GL_QUERY_RESULT_AVAILABLE, &avail);
    if (!avail) break;
    GLuint ns = 0;
    glGetQueryObjectuiv(q, GL_QUERY_RESULT, &ns);
    GLint disjoint = 0;
    glGetIntegerv(T3_GPU_DISJOINT, &disjoint);
    if (!disjoint) {
      r->info.gpu_ms = ns / 1e6;
      r->info.gpu_frame = r->gq_frame[r->gq_head];
      _Static_assert(T3_GPU_SAMPLE_CAP >= 4, "timer results must fit the GL query ring");
      r->info.gpu_samples[r->info.gpu_sample_count++] = (t3_gpu_sample){ r->info.gpu_frame, r->info.gpu_ms };
    }
    r->gq_head = (r->gq_head + 1) & 3;
    r->gq_count--;
  }
  if (r->gq_count == 4) return;
  int slot = (r->gq_head + r->gq_count) & 3;
  glBeginQuery(T3_TIME_ELAPSED, r->gq[slot]);
  r->gq_frame[slot] = r->info.frame;
  r->gq_count++;
  r->gq_active = true;
}
static void gpu_timer_end(t3_renderer *r) {
  if (!r->gq_active) return;
  glEndQuery(T3_TIME_ELAPSED);
  r->gq_active = false;
}
const char *t3_renderer_last_error(t3_renderer *r) { return r->has_error ? r->error : NULL; }

/* ── uploads ─────────────────────────────────────────────────────── */
static GLuint attribute_buffer(t3_attribute *a, GLenum target) {
  attribute_gl *ag = a->_gl;
  GLsizeiptr size = (GLsizeiptr)a->count * a->item_size * (a->type == T3_UINT16 ? 2 : 4);
  if (!ag) {
    ag = calloc(1, sizeof *ag);
    T3_CHECK_ALLOC(ag);
    glGenBuffers(1, &ag->buffer);
    a->_gl = ag;
  }
  if (ag->version != a->version || !ag->size) {
    glBindBuffer(target, ag->buffer);
    size_t item = (size_t)a->item_size * (a->type == T3_UINT16 ? 2 : 4);
    /* only the update range when the buffer already holds the rest */
    if (ag->size == size && a->update_count > 0)
      glBufferSubData(target, (GLintptr)(a->update_start * item), (GLsizeiptr)(a->update_count * item), (const uint8_t *)a->array + a->update_start * item);
    else if (ag->size == size) glBufferSubData(target, 0, size, a->array);
    else glBufferData(target, size, a->array, a->usage);
    a->update_start = a->update_count = 0;
    ag->size = size;
    ag->version = a->version;
    ag->items_valid = a->count;
  }
  return ag->buffer;
}

/* Stream the visible instance prefix into replacement storage. Updating or
 * extending a buffer in place may wait for a previous frame's GPU reads. */
static void instance_buffer(t3_attribute *a, int n) {
  attribute_gl *ag = a->_gl;
  if (n > a->count) n = a->count;
  if (n <= 0) return;
  if (!ag || !ag->size) { attribute_buffer(a, GL_ARRAY_BUFFER); return; }
  if (ag->version == a->version && n <= ag->items_valid) return;
  GLsizeiptr bytes = (GLsizeiptr)n * a->item_size * 4;
  glBindBuffer(GL_ARRAY_BUFFER, ag->buffer);
  glBufferData(GL_ARRAY_BUFFER, bytes, a->array, a->usage);
  ag->size = bytes;
  ag->version = a->version;
  ag->items_valid = n;
}

static void bind_float_attr(t3_attribute *a, GLuint index) {
  GLuint buf = attribute_buffer(a, GL_ARRAY_BUFFER);
  glBindBuffer(GL_ARRAY_BUFFER, buf);
  glEnableVertexAttribArray(index);
  glVertexAttribPointer(index, a->item_size, GL_FLOAT, a->normalized, 0, 0);
}

static void bind_vao(t3_renderer *r, GLuint vao) {
  if (r->cur_vao != vao || r->vao_epoch != vao_epoch) {
    glBindVertexArray(vao);
    r->cur_vao = vao;
    r->vao_epoch = vao_epoch;
  }
}

/* The VAO for a plain mesh lives on the geometry. An instanced mesh needs its
 * own, since the per-instance buffers belong to the mesh; it is kept in the
 * mesh's user-invisible slot below. */
static GLuint build_vao(t3_renderer *r, t3_geometry *g, t3_instanced_mesh *im) {
  GLuint vao;
  glGenVertexArrays(1, &vao);
  bind_vao(r, vao);
  static const GLuint locs[T3_ATTR_COUNT] = { A_POSITION, A_NORMAL, A_UV, A_COLOR, A_TANGENT, A_UV1 };
  for (int s = T3_ATTR_POSITION; s <= T3_ATTR_UV1; s++)
    if (g->attributes[s]) bind_float_attr(g->attributes[s], locs[s]);
  if (g->attributes[T3_ATTR_SKIN_INDEX]) bind_float_attr(g->attributes[T3_ATTR_SKIN_INDEX], A_SKIN_INDEX);
  if (g->attributes[T3_ATTR_SKIN_WEIGHT]) bind_float_attr(g->attributes[T3_ATTR_SKIN_WEIGHT], A_SKIN_WEIGHT);
  if (g->attributes[T3_ATTR_BATCH_ID]) bind_float_attr(g->attributes[T3_ATTR_BATCH_ID], A_BATCH_ID);
  if (g->index) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, attribute_buffer(g->index, GL_ELEMENT_ARRAY_BUFFER));
  if (im) {
    glBindBuffer(GL_ARRAY_BUFFER, attribute_buffer(im->instance_matrix, GL_ARRAY_BUFFER));
    for (int c = 0; c < 4; c++) {
      glEnableVertexAttribArray(A_INSTANCE_MATRIX + c);
      glVertexAttribPointer(A_INSTANCE_MATRIX + c, 4, GL_FLOAT, GL_FALSE, 64, (void *)(intptr_t)(c * 16));
      glVertexAttribDivisor(A_INSTANCE_MATRIX + c, 1);
    }
    if (im->instance_color) {
      glBindBuffer(GL_ARRAY_BUFFER, attribute_buffer(im->instance_color, GL_ARRAY_BUFFER));
      glEnableVertexAttribArray(A_INSTANCE_COLOR);
      glVertexAttribPointer(A_INSTANCE_COLOR, 3, GL_FLOAT, GL_FALSE, 12, NULL);
      glVertexAttribDivisor(A_INSTANCE_COLOR, 1);
    }
  }
  return vao;
}

static void refresh_attributes(t3_geometry *g) {
  /* re-upload any attribute whose version moved; buffers stay bound to the
   * VAO, so only the data changes */
  for (int s = 0; s < T3_ATTR_COUNT; s++) {
    t3_attribute *a = g->attributes[s];
    if (a && a->_gl && ((attribute_gl *)a->_gl)->version != a->version) attribute_buffer(a, GL_ARRAY_BUFFER);
  }
  for (int i = 0; i < g->named_count; i++) {
    t3_attribute *a = g->named[i].attribute;
    if (a->_gl && ((attribute_gl *)a->_gl)->version != a->version) attribute_buffer(a, GL_ARRAY_BUFFER);
  }
  t3_attribute *ix = g->index;
  if (ix && ix->_gl && ((attribute_gl *)ix->_gl)->version != ix->version) {
    /* ELEMENT_ARRAY_BUFFER binding is VAO state: the caller has the VAO bound */
    attribute_buffer(ix, GL_ELEMENT_ARRAY_BUFFER);
  }
}

static void use_geometry_bind(t3_renderer *r, t3_object *o, t3_geometry *g, bool bind);
static void delete_program_vaos(t3_renderer *r, geometry_gl *gg) {
  for (int i = 0; i < gg->pv_n; i++) {
    if (r && r->cur_vao == gg->pv[i].vao) r->cur_vao = 0;
    glDeleteVertexArrays(1, &gg->pv[i].vao);
  }
  gg->pv_n = 0;
}

static void use_plain_geometry(t3_renderer *r, t3_geometry *g, bool bind);
static void use_geometry_bind(t3_renderer *r, t3_object *o, t3_geometry *g, bool bind);
static void use_geometry(t3_renderer *r, t3_object *o, t3_geometry *g) { use_geometry_bind(r, o, g, true); }

/* T3_TEST_INSTANCE_VAO=1 (a test's control): an InstancedMesh's one VAO, kept by the geometry's version and whether it
 * has instance colours, as before 0.187.70 */
static bool instance_vao_old(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_INSTANCE_VAO") != NULL;
  return v;
}
/* im's VAO for geometry g, or NULL. A mesh that draws more than one geometry (one swapped for another, or a
 * shadow_geometry the shadow maps draw) has one for each. */
static geometry_gl *instanced_gl(const t3_instanced_mesh *im, const t3_geometry *g) {
  geometry_gl *gg = im->_gl;
  if (instance_vao_old()) return gg;
  while (gg && gg->geometry_id != g->id) gg = gg->next;
  return gg;
}
/* the VAOs of im that are not for its geometry, its shadow_geometry or g, and the one for g, deleted */
static void drop_instanced_gl(t3_renderer *r, t3_instanced_mesh *im, const t3_geometry *g) {
  const t3_geometry *mg = im->mesh.geometry, *sg = im->mesh.shadow_geometry;
  geometry_gl **at = (geometry_gl **)&im->_gl, *gg;
  while ((gg = *at)) {
    if (!instance_vao_old() && gg->geometry_id != g->id &&
        ((mg && gg->geometry_id == mg->id) || (sg && gg->geometry_id == sg->id))) { at = &gg->next; continue; }
    *at = gg->next;
    delete_program_vaos(r, gg);
    glDeleteVertexArrays(1, &gg->vao);
    if (r->cur_vao == gg->vao) r->cur_vao = 0;
    free(gg);
  }
}

static void use_geometry_bind(t3_renderer *r, t3_object *o, t3_geometry *g, bool bind) {
  if (o->type != T3_INSTANCED_MESH) {
    use_plain_geometry(r, g, bind);
    return;
  }
  {
    t3_instanced_mesh *im = (t3_instanced_mesh *)o;
    geometry_gl *gg = instanced_gl(im, g);
    /* (two geometries are often at one version, and an address comes back after a free: the ids tell them apart) */
    uint32_t mid = im->instance_matrix->id, cid = im->instance_color ? im->instance_color->id : 0;
    if (gg && instance_vao_old()) mid = gg->matrix_id, cid = cid && gg->color_id ? gg->color_id : cid;
    if (!gg || gg->geometry_version != g->version || gg->matrix_id != mid || gg->color_id != cid || vaos_stale(gg)) {
      drop_instanced_gl(r, im, g);
      gg = calloc(1, sizeof *gg);
      T3_CHECK_ALLOC(gg);
      gg->vao = build_vao(r, g, im);
      gg->geometry_version = g->version;
      gg->program_epoch = program_epoch;
      gg->geometry_id = g->id;
      gg->matrix_id = mid, gg->color_id = cid;
      gg->next = im->_gl;
      im->_gl = gg;
    }
    /* (bound when asked, or for an index buffer sent again: ELEMENT_ARRAY_BUFFER is VAO state. A program's own VAO
     * (use_named_geometry) is bound after this, so the instanced mesh's own is not bound for it in between) */
    t3_attribute *ix = g->index;
    bool refresh = gg->refreshed != draw_epoch;
    if (bind || (refresh && ix && ix->_gl && ((attribute_gl *)ix->_gl)->version != ix->version)) bind_vao(r, gg->vao);
    if (refresh) { refresh_attributes(g); gg->refreshed = draw_epoch; }
    instance_buffer(im->instance_matrix, im->count);
    if (im->instance_color) instance_buffer(im->instance_color, im->count);
  }
}

/* A program with attributes of its own (TSL attribute( name ) on attributes the geometry has by name: per vertex, or
 * an InstancedBufferAttribute per instance) draws through a VAO made for that program: the geometry's (or the
 * InstancedMesh's) VAO plus each named attribute at the location the program gave it (gen_program.c
 * custom_locations), with its divisor. Kept on the geometry's GL state by program, most recent first; dropped with the
 * rest when the geometry changes. false when the geometry lacks one of them (the draw is skipped, as r187 would
 * draw garbage). */
static bool use_named_geometry(t3_renderer *r, t3_object *o, t3_geometry *g, const t3_gen_gl *gl) {
  /* the names checked when the program's VAO was made: a VAO kept for this program on the geometry as it is (a named
   * attribute set again moves the geometry's version, which drops the VAOs) needs no check by name */
  const geometry_gl *g0 = o->type == T3_INSTANCED_MESH ? instanced_gl((const t3_instanced_mesh *)o, g) : g->_gl;
  bool known = false;
  if (g0 && g0->geometry_version == g->version)
    for (int k = 0; k < g0->pv_n && !known; k++) known = g0->pv[k].program == gl && g0->pv[k].name == gl->program;
  for (int i = 0; i < gl->n_named && !known; i++) {
    t3_attribute *a = t3_geometry_get_named_attribute(g, gl->named[i].name);
    if (!a || a->type != T3_FLOAT32) return false;
    if (a->mesh_per_attribute && o->type != T3_INSTANCED_MESH) return false;
  }
  use_geometry_bind(r, o, g, false);   /* the base VAO and buffers, made or refreshed; an InstancedMesh's instances */
  t3_instanced_mesh *im = o->type == T3_INSTANCED_MESH ? (t3_instanced_mesh *)o : NULL;
  geometry_gl *gg = im ? instanced_gl(im, g) : g->_gl;
  int k = 0;
  while (k < gg->pv_n && !(gg->pv[k].program == gl && gg->pv[k].name == gl->program)) k++;
  GLuint vao;
  if (k < gg->pv_n) {
    vao = gg->pv[k].vao;
  } else {
    vao = build_vao(r, g, im);
    for (int i = 0; i < gl->n_named; i++) {
      t3_attribute *a = t3_geometry_get_named_attribute(g, gl->named[i].name);
      bind_float_attr(a, gl->named[i].location);
      glVertexAttribDivisor(gl->named[i].location, (GLuint)a->mesh_per_attribute);
    }
    if (gg->pv_n == (int)(sizeof gg->pv / sizeof gg->pv[0])) {
      gg->pv_n--;
      if (r->cur_vao == gg->pv[gg->pv_n].vao) r->cur_vao = 0;
      glDeleteVertexArrays(1, &gg->pv[gg->pv_n].vao);
    }
    k = gg->pv_n++;
    gg->pv[k].program = gl;
    gg->pv[k].name = gl->program;
    gg->pv[k].vao = vao;
  }
  if (k > 0) {   /* most recent first */
    __typeof__(gg->pv[0]) e = gg->pv[k];
    memmove(&gg->pv[1], &gg->pv[0], (size_t)k * sizeof gg->pv[0]);
    gg->pv[0] = e;
  }
  bind_vao(r, vao);
  return true;
}

/* The geometry's own GL state (buffers + plain VAO), created or refreshed;
 * the plain VAO is bound only when asked. */
static void use_plain_geometry(t3_renderer *r, t3_geometry *g, bool bind) {
  geometry_gl *gg = g->_gl;
  GLuint morph_tex = 0;
  uint32_t morph_version = 0;
  if (gg && (gg->geometry_version != g->version || vaos_stale(gg))) {
    delete_program_vaos(r, gg);
    glDeleteVertexArrays(1, &gg->vao);
    if (gg->batch_vao) glDeleteVertexArrays(1, &gg->batch_vao);
    if (r->cur_vao == gg->vao || r->cur_vao == gg->batch_vao) r->cur_vao = 0;
    morph_tex = gg->morph_tex, morph_version = gg->morph_version;   /* (kept: gen_morph_texture checks its version) */
    free(gg);
    gg = g->_gl = NULL;
  }
  if (!gg) {
    gg = calloc(1, sizeof *gg);
    T3_CHECK_ALLOC(gg);
    gg->vao = build_vao(r, g, NULL);
    gg->geometry_version = g->version;
    gg->program_epoch = program_epoch;
    gg->morph_tex = morph_tex, gg->morph_version = morph_version;
    g->_gl = gg;
  }
  /* A batch draw does not need the plain VAO bound, except to re-upload an
   * index buffer: that binds ELEMENT_ARRAY_BUFFER, which is VAO state, and
   * would otherwise land in whichever VAO is current. */
  if (gg->refreshed == draw_epoch) {
    if (bind) bind_vao(r, gg->vao);
    return;
  }
  t3_attribute *ix = g->index;
  if (bind || (ix && ix->_gl && ((attribute_gl *)ix->_gl)->version != ix->version)) bind_vao(r, gg->vao);
  refresh_attributes(g);
  gg->refreshed = draw_epoch;
}

static void flip_rows(uint8_t *dst, const uint8_t *src, int w, int h, size_t texel) {
  size_t row = (size_t)w * texel;
  for (int y = 0; y < h; y++) memcpy(dst + (size_t)(h - 1 - y) * row, src + (size_t)y * row, row);
}

/* WebGLUtils.convert / getInternalFormat (WebGL2) for the formats three.c
 * keeps: RGBA (RGB uploads as RGBA), depth and the integer formats */
static GLenum gl_type(t3_texture_type t) {
  switch (t) {
  case T3_BYTE_TYPE: return 0x1400;   /* GL_BYTE */
  case T3_SHORT_TYPE: return 0x1402;  /* GL_SHORT */
  case T3_INT_TYPE: return 0x1404;    /* GL_INT */
  case T3_FLOAT_TYPE: return GL_FLOAT;
  case T3_HALF_FLOAT_TYPE: return GL_HALF_FLOAT;
  case T3_UNSIGNED_SHORT_TYPE: return GL_UNSIGNED_SHORT;
  case T3_UNSIGNED_INT_TYPE: return GL_UNSIGNED_INT;
  case T3_UNSIGNED_INT_248_TYPE: return GL_UNSIGNED_INT_24_8;
  default: return GL_UNSIGNED_BYTE;
  }
}
static bool is_depth_format(t3_texture_format f) { return f == T3_DEPTH_FORMAT || f == T3_DEPTH_STENCIL_FORMAT; }
static bool is_integer_format(t3_texture_format f) { return f == T3_RED_INTEGER_FORMAT || f == T3_RG_INTEGER_FORMAT || f == T3_RGBA_INTEGER_FORMAT; }
static GLenum gl_format(const t3_texture *t) {
  switch (t->format) {
  case T3_DEPTH_FORMAT: return GL_DEPTH_COMPONENT;
  case T3_DEPTH_STENCIL_FORMAT: return GL_DEPTH_STENCIL;
  case T3_RED_INTEGER_FORMAT: return 0x8D94;    /* GL_RED_INTEGER */
  case T3_RG_INTEGER_FORMAT: return 0x8228;     /* GL_RG_INTEGER */
  case T3_RGBA_INTEGER_FORMAT: return 0x8D99;   /* GL_RGBA_INTEGER */
  default: return GL_RGBA;
  }
}
/* getInternalFormat's integer rows: R8UI .. RGBA32I by channels, size and sign */
static GLenum gl_integer_internal_format(const t3_texture *t) {
  static const GLenum u[3][3] = { { 0x8232, 0x8234, 0x8236 },     /* R8UI R16UI R32UI */
                                  { 0x8238, 0x823A, 0x823C },     /* RG8UI RG16UI RG32UI */
                                  { 0x8D7C, 0x8D76, 0x8D70 } };   /* RGBA8UI RGBA16UI RGBA32UI */
  static const GLenum i[3][3] = { { 0x8231, 0x8233, 0x8235 },     /* R8I R16I R32I */
                                  { 0x8237, 0x8239, 0x823B },     /* RG8I RG16I RG32I */
                                  { 0x8D8E, 0x8D88, 0x8D82 } };   /* RGBA8I RGBA16I RGBA32I */
  int c = t->format == T3_RED_INTEGER_FORMAT ? 0 : t->format == T3_RG_INTEGER_FORMAT ? 1 : 2;
  int z = t->type == T3_UNSIGNED_BYTE_TYPE || t->type == T3_BYTE_TYPE ? 0 : t->type == T3_UNSIGNED_SHORT_TYPE || t->type == T3_SHORT_TYPE ? 1 : 2;
  bool sign = t->type == T3_BYTE_TYPE || t->type == T3_SHORT_TYPE || t->type == T3_INT_TYPE;
  return sign ? i[c][z] : u[c][z];
}
static GLenum gl_internal_format(const t3_texture *t) {
  if (is_integer_format(t->format)) return gl_integer_internal_format(t);
  if (is_depth_format(t->format)) {
    /* uploadTexture's DepthTexture branch (WebGL2 wants a sized format) */
    switch (t->type) {
    case T3_FLOAT_TYPE: return GL_DEPTH_COMPONENT32F;
    case T3_UNSIGNED_INT_TYPE: return GL_DEPTH_COMPONENT24;
    case T3_UNSIGNED_INT_248_TYPE: return GL_DEPTH24_STENCIL8;
    default: return GL_DEPTH_COMPONENT16;
    }
  }
  /* r187 (colour management on): an sRGB texture is stored sRGB and GL
   * decodes on sampling (WebGL backend: SRGB8_ALPHA8); the generated programs
   * do no decode of their own */
  if (t->color_space == T3_SRGB_COLOR_SPACE && t3_get_color_management() && t->type != T3_FLOAT_TYPE && t->type != T3_HALF_FLOAT_TYPE)
    return 0x8C43; /* GL_SRGB8_ALPHA8 */
  return t->type == T3_FLOAT_TYPE ? GL_RGBA32F : t->type == T3_HALF_FLOAT_TYPE ? GL_RGBA16F : GL_RGBA8;
}
static size_t texel_size(const t3_texture *t) { return t3_texture_texel_bytes(t->format, t->type); }

static GLenum gl_wrap(t3_wrapping w) {
  return w == T3_REPEAT ? GL_REPEAT : w == T3_MIRRORED_REPEAT ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE;
}
static GLenum gl_filter(t3_filter f) {
  switch (f) {
  case T3_NEAREST: return GL_NEAREST;
  case T3_NEAREST_MIPMAP_NEAREST: return GL_NEAREST_MIPMAP_NEAREST;
  case T3_NEAREST_MIPMAP_LINEAR: return GL_NEAREST_MIPMAP_LINEAR;
  case T3_LINEAR: return GL_LINEAR;
  case T3_LINEAR_MIPMAP_NEAREST: return GL_LINEAR_MIPMAP_NEAREST;
  default: return GL_LINEAR_MIPMAP_LINEAR;
  }
}

/* ── texture units ───────────────────────────────────────────────────
 * Which texture is bound to each unit, and the active unit: a bind that
 * would change nothing is skipped (WebGLState.bindTexture does the same).
 * Binding state belongs to the GL context, which renderers share, so this is
 * file-wide. A deleted texture's name can come back from glGenTextures, so
 * deleting forgets it; a texture attached to the framebuffer being drawn into
 * is unbound by WebGL hosts (no feedback loops), so binding such a
 * framebuffer forgets it too; t3_renderer_reset_state forgets everything. */
static GLuint tu_tex[32];
static uint32_t tu_valid;
static int tu_active = -1;

static GLuint tu_cube[32];
static uint32_t tu_cube_valid;
/* T3_TEST_GL_CALLS_OLD=1 (gen_program.h): the GLES calls as before 0.187.58 */
bool t3__gl_calls_old(void) {
  static int on = -1;
  if (on < 0) on = getenv("T3_TEST_GL_CALLS_OLD") != NULL;
  return on;
}
/* (the 2D array and 3D bindings too, since 0.187.58; T3_TEST_GL_CALLS_OLD=1 binds those every draw, as before) */
static GLuint tu_arr[32], tu_3d[32];
static uint32_t tu_arr_valid, tu_3d_valid;
static void tu_forget_all(void) { tu_valid = tu_cube_valid = tu_arr_valid = tu_3d_valid = 0; tu_active = -1; }
static void tu_forget_active(void) { tu_active = -1; }
static int tu_active_unit(void) { return tu_active; }
static void tu_forget(GLuint tex) {
  for (int u = 0; u < 32; u++) {
    if ((tu_valid >> u & 1) && tu_tex[u] == tex) tu_valid &= ~(1u << u);
    if ((tu_cube_valid >> u & 1) && tu_cube[u] == tex) tu_cube_valid &= ~(1u << u);
    if ((tu_arr_valid >> u & 1) && tu_arr[u] == tex) tu_arr_valid &= ~(1u << u);
    if ((tu_3d_valid >> u & 1) && tu_3d[u] == tex) tu_3d_valid &= ~(1u << u);
  }
}
static void tu_activate(int unit) {
  if (tu_active == unit) return;
  glActiveTexture(GL_TEXTURE0 + unit);
  tu_active = unit;
}
/* tex on unit; with select, the unit is also left active (to upload to it) */
static void tu_bind(int unit, GLuint tex, bool select) {
  if ((tu_valid >> unit & 1) && tu_tex[unit] == tex) {
    if (select) tu_activate(unit);
    return;
  }
  tu_activate(unit);
  glBindTexture(GL_TEXTURE_2D, tex);
  tu_tex[unit] = tex;
  tu_valid |= 1u << unit;
}

static texture_gl *texture_gl_of(t3_texture *t) {
  texture_gl *tg = t->_gl;
  if (!tg) {
    tg = calloc(1, sizeof *tg);
    T3_CHECK_ALLOC(tg);
    glGenTextures(1, &tg->tex);
    t->_gl = tg;
  }
  return tg;
}

static void gl_release(uint32_t kind, void *thing);

void t3_texture_adopt_gl(t3_texture *t, unsigned gl_name, int w, int h, int levels, bool owns_gl) {
  /* releasing a texture frees its GL object through this hook, set by the
   * first renderer: an adopted texture may come before any renderer */
  t3__gl_release = gl_release;
  if (t->_gl) gl_release(T3_KIND_TEXTURE, t);
  free(t->pixels);
  t->pixels = NULL; /* never uploaded */
  t->width = w;
  t->height = h;
  t->flip_y = false;
  texture_gl *tg = calloc(1, sizeof *tg);
  T3_CHECK_ALLOC(tg);
  tg->tex = gl_name;
  tg->version = t->version;
  tg->max_mip = levels > 1 ? (float)(levels - 1) : 0;
  tg->borrowed = !owns_gl;
  tg->sampler = sampler_key(t);   /* the embedder set its parameters from these fields */
  t->_gl = tg;
  /* the embedder bound it (on some unit) while filling it */
  tu_forget_all();
}

t3_texture *t3_texture_from_gl(unsigned gl_name, int w, int h, int levels, bool is_cube, bool owns_gl) {
  t3_texture *t = t3_texture_new(1, 1, NULL);
  t->generate_mipmaps = false;
  if (is_cube) {
    t->is_cube = t->needs_flip_env_map = true;
    t->mapping = T3_CUBE_REFLECTION_MAPPING;
  }
  t3_texture_adopt_gl(t, gl_name, w, h, levels, owns_gl);
  return t;
}

void t3_texture_swap_gl(t3_texture *a, t3_texture *b) {
  void *g = a->_gl;
  int w = a->width, h = a->height;
  uint8_t *px = a->pixels;
  a->_gl = b->_gl; a->width = b->width; a->height = b->height; a->pixels = b->pixels;
  b->_gl = g; b->width = w; b->height = h; b->pixels = px;
  /* each record matches its new owner's version: nothing re-uploads */
  if (a->_gl) ((texture_gl *)a->_gl)->version = a->version;
  if (b->_gl) ((texture_gl *)b->_gl)->version = b->version;
}

static bool needs_mipmaps(const t3_texture *t) {
  /* textureNeedsGenerateMipmaps: generateMipmaps and a mipmap min filter */
  return t->generate_mipmaps && t->min_filter != T3_NEAREST && t->min_filter != T3_LINEAR;
}

/* the fields setTextureParameters reads: wrap, filters, anisotropy */
static uint32_t sampler_key(const t3_texture *t) {
  uint32_t a = t->anisotropy <= 1 ? 0 : t->anisotropy >= 255 ? 255 : (uint32_t)t->anisotropy;
  return 1u | (uint32_t)(t->wrap_s - 1000) << 1 | (uint32_t)(t->wrap_t - 1000) << 3 | (uint32_t)(t->mag_filter - 1003) << 5
       | (uint32_t)(t->min_filter - 1003) << 8 | a << 11;
}

/* setTextureParameters, on the texture bound to target of the active unit.
 * no_mips: the texture has one level (an adopted texture made without a
 * chain): a mipmap min filter would leave it incomplete, so its base filter.
 * was_aniso: anisotropy was set before (put back to 1 when it is no more) */
static void texture_params_ex(GLenum target, const t3_texture *t, bool no_mips, bool was_aniso) {
  t3_filter min = t->min_filter;
  if (no_mips) min = min == T3_NEAREST || min == T3_NEAREST_MIPMAP_NEAREST || min == T3_NEAREST_MIPMAP_LINEAR ? T3_NEAREST : T3_LINEAR;
  glTexParameteri(target, GL_TEXTURE_WRAP_S, gl_wrap(t->wrap_s));
  glTexParameteri(target, GL_TEXTURE_WRAP_T, gl_wrap(t->wrap_t));
  glTexParameteri(target, GL_TEXTURE_MAG_FILTER, t->mag_filter == T3_NEAREST ? GL_NEAREST : GL_LINEAR);
  glTexParameteri(target, GL_TEXTURE_MIN_FILTER, gl_filter(min));
  if (t->anisotropy > 1) {
    /* min(texture.anisotropy, capabilities.getMaxAnisotropy()) */
    GLfloat mx = 1;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &mx);
    glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT, t->anisotropy < mx ? t->anisotropy : mx);
  } else if (was_aniso) glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1);
}
static void texture_params(GLenum target, const t3_texture *t) { texture_params_ex(target, t, false, false); }

/* tex on unit's cube map target (the unit's 2D binding is its own) */
static void tu_bind_cube(int unit, GLuint tex, bool select) {
  if ((tu_cube_valid >> unit & 1) && tu_cube[unit] == tex) {
    if (select) tu_activate(unit);
    return;
  }
  tu_activate(unit);
  glBindTexture(GL_TEXTURE_CUBE_MAP, tex);
  tu_cube[unit] = tex;
  tu_cube_valid |= 1u << unit;
}

/* a CubeTexture (uploadCubeTexture): six faces, no flipY, then mipmaps */
static void bind_cube_texture(t3_texture *t, int unit) {
  texture_gl *tg = texture_gl_of(t);
  bool upload = tg->version != t->version && t->pixels;
  tu_bind_cube(unit, tg->tex, upload);
  if (!upload) return;
  size_t face = (size_t)t->width * t->height * texel_size(t);
  int align = t->unpack_alignment ? t->unpack_alignment : 4;
  glPixelStorei(GL_UNPACK_ALIGNMENT, align);
  for (int i = 0; i < 6; i++)
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, gl_internal_format(t), t->width, t->height, 0, gl_format(t),
                 gl_type(t->type), t->pixels + face * i);
  if (align != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  texture_params(GL_TEXTURE_CUBE_MAP, t);
  tg->max_mip = 0;
  if (needs_mipmaps(t)) {
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    tg->max_mip = log2f((float)(t->width > t->height ? t->width : t->height));
  }
  tg->version = t->version;
  if (t->on_update) t->on_update(t);   /* texture.onUpdate */
}

static void upload_compressed(t3_texture *t, texture_gl *tg) {
  GLenum target = t->depth ? 0x8C1A : GL_TEXTURE_2D;
  bool srgb = t->color_space == T3_SRGB_COLOR_SPACE && t3_get_color_management();
  GLenum ifmt = t->format == T3_RGBA_BPTC_FORMAT ? (srgb ? 0x8E8D : 0x8E8C) : t->format == T3_RGBA_S3TC_DXT5_FORMAT ? (srgb ? 0x8C4F : 0x83F3)
              : t->format == T3_RED_RGTC1_FORMAT ? 0x8DBB : 0x8DBD;
  size_t bb = t3_texture_block_bytes(t->format), off = 0;
  for (int l = 0; l < t->compressed_levels; l++) {
    int lw = t->width >> l, lh = t->height >> l;
    lw = lw > 0 ? lw : 1, lh = lh > 0 ? lh : 1;
    size_t n = (size_t)((lw + 3) / 4) * (size_t)((lh + 3) / 4) * bb * (size_t)(t->depth ? t->depth : 1);
    if (t->depth) glCompressedTexImage3D(0x8C1A, l, ifmt, lw, lh, t->depth, 0, (GLsizei)n, t->pixels + off);
    else glCompressedTexImage2D(target, l, ifmt, lw, lh, 0, (GLsizei)n, t->pixels + off);
    off += n;
  }
  glTexParameteri(target, 0x813D /* GL_TEXTURE_MAX_LEVEL */, t->compressed_levels - 1);
  texture_params(target, t);
  tg->version = t->version;
  if (t->on_update) t->on_update(t);
}

/* a DataArrayTexture (uploadTexture's isDataArrayTexture branch): its layers
 * with one glTexImage3D on the unit's 2D-array target. (The unit's 2D and
 * cube bindings are their own; the array binding is not cached.) */
static void bind_array_texture(t3_texture *t, int unit) {
  texture_gl *tg = texture_gl_of(t);
  bool upload = tg->version != t->version && t->pixels;
  if (!upload && (tu_arr_valid >> unit & 1) && tu_arr[unit] == tg->tex && !t3__gl_calls_old()) return;
  tu_activate(unit);
  glBindTexture(0x8C1A /* GL_TEXTURE_2D_ARRAY */, tg->tex);
  tu_arr[unit] = tg->tex;
  tu_arr_valid |= 1u << unit;
  if (upload && t->compressed_levels > 0) {
    upload_compressed(t, tg);
  } else if (upload) {
    int align = t->unpack_alignment ? t->unpack_alignment : 4;
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    glTexImage3D(0x8C1A, 0, gl_internal_format(t), t->width, t->height, t->depth, 0, gl_format(t), gl_type(t->type), t->pixels);
    if (align != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    texture_params(0x8C1A, t);
    if (needs_mipmaps(t)) glGenerateMipmap(0x8C1A);
    tg->version = t->version;
    if (t->on_update) t->on_update(t);   /* texture.onUpdate */
  }
}

/* a Data3DTexture (uploadTexture's isData3DTexture branch): its slices with
 * one glTexImage3D on the unit's 3D target, wrapR on the third axis. (Not
 * cached either, as the array binding.) */
static void bind_3d_texture(t3_texture *t, int unit) {
  texture_gl *tg = texture_gl_of(t);
  bool upload = tg->version != t->version && t->pixels;
  uint32_t key = sampler_key(t) ^ (uint32_t)(t->wrap_r - 1000) << 30;
  if (!upload && tg->sampler == key && (tu_3d_valid >> unit & 1) && tu_3d[unit] == tg->tex && !t3__gl_calls_old()) {
    tg->version = t->version;
    return;
  }
  tu_activate(unit);
  glBindTexture(0x806F /* GL_TEXTURE_3D */, tg->tex);
  tu_3d[unit] = tg->tex;
  tu_3d_valid |= 1u << unit;
  if (upload) {
    int align = t->unpack_alignment ? t->unpack_alignment : 4;
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    GLenum ifmt = gl_internal_format(t), fmt = gl_format(t), type = gl_type(t->type);
    if (tg->up_w == t->width && tg->up_h == t->height && tg->up_d == t->depth && tg->up_ifmt == ifmt && tg->up_fmt == fmt && tg->up_type == type)
      glTexSubImage3D(0x806F, 0, 0, 0, 0, t->width, t->height, t->depth, fmt, type, t->pixels);
    else {
      glTexImage3D(0x806F, 0, ifmt, t->width, t->height, t->depth, 0, fmt, type, t->pixels);
      tg->up_w = t->width, tg->up_h = t->height, tg->up_d = t->depth, tg->up_ifmt = ifmt, tg->up_fmt = fmt, tg->up_type = type;
    }
    if (align != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    tg->sampler = 0;
  }
  if (tg->sampler != key) {   /* (at the upload, and when wrap or filters change after it) */
    texture_params(0x806F, t);
    glTexParameteri(0x806F, 0x8072 /* GL_TEXTURE_WRAP_R */, gl_wrap(t->wrap_r ? t->wrap_r : T3_CLAMP_TO_EDGE));
    tg->sampler = key;
  }
  if (upload && needs_mipmaps(t)) glGenerateMipmap(0x806F);
  tg->version = t->version;
  if (upload && t->on_update) t->on_update(t);   /* texture.onUpdate */
}

/* A 2D RGBA8 texture uploaded here whose pixels an onUpdate dropped, and whose colour space then changed (sRGB to
 * none or back): level 0 is read back (the bytes as stored: a read is not decoded) and specified again in the other
 * internal format, then the mip chain made again, as an upload of the same pixels in the new colour space gives.
 * (With its pixels kept the texture keeps its format until a new version, as three.js does.) Bound on the active unit. */
static void gl_recolor(t3_texture *t, texture_gl *tg, GLenum ifmt) {
  size_t n = (size_t)tg->up_w * (size_t)tg->up_h * 4;
  uint8_t *px = malloc(n);
  T3_CHECK_ALLOC(px);
  GLint rfb = 0, pack = 4;
  glGetIntegerv(0x8CAA /* GL_READ_FRAMEBUFFER_BINDING */, &rfb);
  glGetIntegerv(0x0D05 /* GL_PACK_ALIGNMENT */, &pack);
  GLuint fb;
  glGenFramebuffers(1, &fb);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tg->tex, 0);
  glPixelStorei(0x0D05 /* GL_PACK_ALIGNMENT */, 1);
  glReadPixels(0, 0, tg->up_w, tg->up_h, GL_RGBA, GL_UNSIGNED_BYTE, px);
  glPixelStorei(0x0D05 /* GL_PACK_ALIGNMENT */, pack);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
  glDeleteFramebuffers(1, &fb);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, (GLint)ifmt, tg->up_w, tg->up_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  free(px);
  if (needs_mipmaps(t)) glGenerateMipmap(GL_TEXTURE_2D);
  tg->up_ifmt = ifmt;
}

static void bind_texture(t3_texture *t, int unit) {
  if (t->is_3d) { bind_3d_texture(t, unit); return; }
  if (t->depth > 0) { bind_array_texture(t, unit); return; }
  texture_gl *tg = texture_gl_of(t);
  /* a render target's (or depth) texture has no texels to upload: the GPU
   * writes it, and its storage and parameters are set up with the target */
  bool upload = tg->version != t->version && t->pixels;
  tu_bind(unit, tg->tex, upload);
  if (upload && t->compressed_levels > 0) { upload_compressed(t, tg); return; }
  if (upload) {
    const uint8_t *px = t->pixels;
    uint8_t *tmp = NULL;
    size_t ts = texel_size(t);
    if (t->flip_y) {
      /* GLES has no UNPACK_FLIP_Y; WebGL's flipY puts row 0 at the bottom */
      tmp = malloc((size_t)t->width * t->height * ts);
      T3_CHECK_ALLOC(tmp);
      flip_rows(tmp, px, t->width, t->height, ts);
      px = tmp;
    }
    int align = t->unpack_alignment ? t->unpack_alignment : 4;
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    GLenum ifmt = gl_internal_format(t), fmt = gl_format(t), type = gl_type(t->type);
    bool same = tg->up_w == t->width && tg->up_h == t->height && tg->up_ifmt == ifmt && tg->up_fmt == fmt && tg->up_type == type;
    /* texture.updateRanges (WebGLTextures.uploadTexture): the texels they cover alone, into the storage as it is */
    int rects[3 * T3_TEXTURE_UPDATE_RANGES][4], nr = 0;
    if (same && (t->update_range_n || t->update_rect_n) && !t->flip_y && !t3__tex_ranges_off())
      nr = t3__texture_range_rects(t, t3__texture_channels(t), rects, 3 * T3_TEXTURE_UPDATE_RANGES);
    t3_texture_clear_update_ranges(t);
    if (nr) {
      glPixelStorei(0x0CF2 /* GL_UNPACK_ROW_LENGTH */, t->width);
      for (int k = 0; k < nr; k++)
        glTexSubImage2D(GL_TEXTURE_2D, 0, rects[k][0], rects[k][1], rects[k][2], rects[k][3], fmt, type,
                        px + ((size_t)rects[k][1] * t->width + rects[k][0]) * ts);
      glPixelStorei(0x0CF2 /* GL_UNPACK_ROW_LENGTH */, 0);
      t3__tex_range_uploads += (unsigned)nr;
    } else if (same)
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->width, t->height, fmt, type, px);
    else {
      glTexImage2D(GL_TEXTURE_2D, 0, ifmt, t->width, t->height, 0, fmt, type, px);
      tg->up_w = t->width, tg->up_h = t->height, tg->up_ifmt = ifmt, tg->up_fmt = fmt, tg->up_type = type;
    }
    /* leave GL's default behind: an embedder's own uploads assume it */
    if (align != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    free(tmp);
    texture_params(GL_TEXTURE_2D, t);
    if (needs_mipmaps(t)) glGenerateMipmap(GL_TEXTURE_2D);
    /* (__maxMipLevel: a filter change after an onUpdate dropped the pixels keeps the mip chain's filters) */
    tg->max_mip = needs_mipmaps(t) ? log2f((float)(t->width > t->height ? t->width : t->height)) : 0;
    tg->sampler = sampler_key(t);
  } else if (!t->pixels && tg->up_w && !tg->borrowed && (tg->up_ifmt == GL_RGBA8 || tg->up_ifmt == 0x8C43 /* GL_SRGB8_ALPHA8 */) &&
             gl_internal_format(t) != tg->up_ifmt && (gl_internal_format(t) == GL_RGBA8 || gl_internal_format(t) == 0x8C43)) {
    tu_activate(unit);
    gl_recolor(t, tg, gl_internal_format(t));
  }
  if (!upload && tg->sampler && tg->sampler != sampler_key(t)) {
    /* wrap, filter or anisotropy changed since the upload: the WebGPU backend
     * makes its sampler from these fields at every draw, so GL follows them
     * too (a resource texture is never re-uploaded) */
    tu_activate(unit);
    texture_params_ex(GL_TEXTURE_2D, t, tg->max_mip == 0 && !t->pixels, tg->sampler >> 11 != 0);
    tg->sampler = sampler_key(t);
  }
  tg->version = t->version;
  if (upload && t->on_update) t->on_update(t);   /* texture.onUpdate */
}

/* ── render targets (WebGLTextures.setupRenderTarget) ────────────── */
typedef struct {
  GLuint fbo, depth_rb;              /* the target (its texture) and its depth renderbuffer */
  GLuint msaa_fbo, msaa_color, msaa_depth; /* a multisampled target: drawn here, blitted to fbo */
  int w, h;
  int face, mip;                     /* a cube target: what fbo has attached */
} rt_gl;

static void rt_free(t3_render_target *rt) {
  rt_gl *g = rt->_gl;
  if (!g) return;
  glDeleteFramebuffers(1, &g->fbo);
  if (g->depth_rb) glDeleteRenderbuffers(1, &g->depth_rb);
  if (g->msaa_fbo) {
    glDeleteFramebuffers(1, &g->msaa_fbo);
    glDeleteRenderbuffers(1, &g->msaa_color);
    if (g->msaa_depth) glDeleteRenderbuffers(1, &g->msaa_depth);
  }
  free(g);
  rt->_gl = NULL;
}

#define T3_SCRATCH_UNIT 31 /* uploads that are not draws (render target setup, mipmaps) */

/* a target's depth renderbuffer: r187 gives every target a depth texture of
 * UnsignedIntType (UnsignedInt248Type with stencil), so 24 bit unless a
 * depth texture asks for another type */
static void rt_depth_storage(const t3_render_target *rt, int samples, bool reversed) {
  GLenum fmt = rt->stencil_buffer ? GL_DEPTH24_STENCIL8 : reversed ? GL_DEPTH_COMPONENT32F : GL_DEPTH_COMPONENT24;
  if (!rt->stencil_buffer && rt->depth_texture) {
    if (rt->depth_texture->type == T3_FLOAT_TYPE) fmt = GL_DEPTH_COMPONENT32F;
    else if (rt->depth_texture->type == T3_UNSIGNED_SHORT_TYPE) fmt = GL_DEPTH_COMPONENT16;
  }
  if (samples) glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, fmt, rt->width, rt->height);
  else glRenderbufferStorage(GL_RENDERBUFFER, fmt, rt->width, rt->height);
}

static void gl_fbo(t3_renderer *r, GLuint fbo);
static void gl_clear_color(t3_renderer *r, float cr, float cg, float cb, float ca);
static void rt_initial_clear(t3_renderer *r, GLuint fbo, const t3_render_target *rt) {
  gl_fbo(r, fbo);
  if (r->cur_scissor != 0) { glDisable(GL_SCISSOR_TEST); r->cur_scissor = 0; }
  gl_clear_color(r, 0, 0, 0, 0);
  if (r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
  glClear(GL_COLOR_BUFFER_BIT | (rt->depth_buffer ? GL_DEPTH_BUFFER_BIT : 0) | (rt->stencil_buffer ? GL_STENCIL_BUFFER_BIT : 0));
}

static rt_gl *rt_setup(t3_renderer *r, t3_render_target *rt) {
  rt_gl *g = rt->_gl;
  if (g && g->w == rt->width && g->h == rt->height) return g;
  if (g) rt_free(rt);
  g = calloc(1, sizeof *g);
  T3_CHECK_ALLOC(g);
  rt->_gl = g;
  g->w = rt->width;
  g->h = rt->height;
  t3_texture *t = rt->texture;
  GLenum ifmt = gl_internal_format(t);
  glGenFramebuffers(1, &g->fbo);
  if (rt->samples) {
    GLint mx = 4;
    glGetIntegerv(GL_MAX_SAMPLES, &mx);
    int samples = rt->samples < mx ? rt->samples : mx;
    glGenFramebuffers(1, &g->msaa_fbo);
    glGenRenderbuffers(1, &g->msaa_color);
    glBindRenderbuffer(GL_RENDERBUFFER, g->msaa_color);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, ifmt, rt->width, rt->height);
    glBindFramebuffer(GL_FRAMEBUFFER, g->msaa_fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g->msaa_color);
    if (rt->depth_buffer) {
      glGenRenderbuffers(1, &g->msaa_depth);
      glBindRenderbuffer(GL_RENDERBUFFER, g->msaa_depth);
      rt_depth_storage(rt, samples, r->reversed_depth);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, rt->stencil_buffer ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                                GL_RENDERBUFFER, g->msaa_depth);
    }
  }
  /* the color texture */
  texture_gl *tg = texture_gl_of(t);
  if (rt->depth_only) {
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
#ifndef T3_WASMCART   /* (the cart ABI's gl module has no glReadBuffer) */
    glReadBuffer(GL_NONE);
#endif
  } else if (rt->is_cube) {
    /* every face of every level the target has: a PMREM's prefiltered levels, or the full chain */
    int levels = 1;
    if (t->mip_levels > 0) levels = t->mip_levels;
    else if (needs_mipmaps(t)) for (int m = rt->width; m > 1; m >>= 1) levels++;
    tu_bind_cube(T3_SCRATCH_UNIT, tg->tex, true);
    texture_params(GL_TEXTURE_CUBE_MAP, t);
    for (int l = 0; l < levels; l++) for (int f = 0; f < 6; f++)
      glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, ifmt, rt->width >> l, rt->height >> l, 0, gl_format(t), gl_type(t->type), NULL);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, levels - 1);
    g->face = rt->active_face; g->mip = rt->active_mip;
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + g->face, tg->tex, g->mip);
  } else {
    tu_bind(T3_SCRATCH_UNIT, tg->tex, true);
    texture_params(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, rt->width, rt->height, 0, gl_format(t), gl_type(t->type), NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tg->tex, 0);
    if (needs_mipmaps(t)) glGenerateMipmap(GL_TEXTURE_2D);
  }
  tg->version = t->version;
  /* setupDepthRenderbuffer: a depth texture, else a renderbuffer */
  if (rt->depth_buffer) {
    t3_texture *dt = rt->depth_texture;
    if (dt) {
      texture_gl *dg = texture_gl_of(dt);
      dt->width = rt->width;
      dt->height = rt->height;
      tu_bind(T3_SCRATCH_UNIT, dg->tex, true);
      glTexImage2D(GL_TEXTURE_2D, 0, gl_internal_format(dt), rt->width, rt->height, 0, gl_format(dt), gl_type(dt->type), NULL);
      texture_params(GL_TEXTURE_2D, dt);
      dg->version = dt->version;
      glFramebufferTexture2D(GL_FRAMEBUFFER, dt->format == T3_DEPTH_STENCIL_FORMAT ? GL_DEPTH_STENCIL_ATTACHMENT
                             : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, dg->tex, 0);
    } else {
      glGenRenderbuffers(1, &g->depth_rb);
      glBindRenderbuffer(GL_RENDERBUFFER, g->depth_rb);
      rt_depth_storage(rt, 0, r->reversed_depth);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, rt->stencil_buffer ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                                GL_RENDERBUFFER, g->depth_rb);
    }
  }
  glBindRenderbuffer(GL_RENDERBUFFER, 0);
  r->fb_known = true;
  r->cur_fbo = g->fbo;
  /* WebGL hands out new storage cleared (colour 0, depth 1, stencil 0); GLES
   * leaves it undefined, so clear it once, as a WebGL host would */
  rt_initial_clear(r, g->fbo, rt);
  if (g->msaa_fbo) rt_initial_clear(r, g->msaa_fbo, rt);
  gl_fbo(r, g->fbo);
  return g;
}

/* after a render into rt: its mipmaps, then the multisample resolve */
static void rt_finish(t3_renderer *r, t3_render_target *rt) {
  rt_gl *g = rt->_gl;
  if (!g) return;
  t3_texture *t = rt->texture;
  /* resolve first: the mipmaps are built from the resolved image */
  if (rt->samples) {
    GLbitfield mask = GL_COLOR_BUFFER_BIT | (rt->depth_buffer ? GL_DEPTH_BUFFER_BIT : 0) |
                      (rt->stencil_buffer ? GL_STENCIL_BUFFER_BIT : 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g->msaa_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g->fbo);
    glBlitFramebuffer(0, 0, rt->width, rt->height, 0, 0, rt->width, rt->height, mask, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, g->msaa_fbo);
    r->fb_known = true;
    r->cur_fbo = g->msaa_fbo;
  }
  if (needs_mipmaps(t)) {
    if (rt->is_cube) {
      /* (CubeCamera.update: when the last face has been drawn) */
      if (rt->active_face != 5 || rt->active_mip != 0) return;
      tu_bind_cube(T3_SCRATCH_UNIT, ((texture_gl *)t->_gl)->tex, true);
      glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
      return;
    }
    tu_bind(T3_SCRATCH_UNIT, ((texture_gl *)t->_gl)->tex, true);
    glGenerateMipmap(GL_TEXTURE_2D);
  }
}

bool t3_renderer_copy_rects(t3_renderer *r, t3_render_target *src, t3_render_target *dst, const t3_copy_rect *rects, int count) {
  if (!r || !src || !dst || !rects || count <= 0 || src->is_cube || dst->is_cube ||
      src->depth_only || dst->depth_only || src->samples || dst->samples ||
      !src->texture || !dst->texture || src->texture == dst->texture ||
      src->texture->type != dst->texture->type || src->texture->format != dst->texture->format ||
      src->texture->color_space != dst->texture->color_space) return false;
  for (int i = 0; i < count; i++) {
    const t3_copy_rect *q = rects + i;
    if (q->sx < 0 || q->sy < 0 || q->dx < 0 || q->dy < 0 || q->width <= 0 || q->height <= 0 ||
        q->width > src->width - q->sx || q->width > dst->width - q->dx ||
        q->height > src->height - q->sy || q->height > dst->height - q->dy) return false;
  }
#ifdef T3_WGPU
  if (r->wgpu) return t3_wgpu_copy_rects(r->wgpu, src, dst, rects, count);
#endif
  GLuint from = rt_setup(r, src)->fbo;
  GLuint to = rt_setup(r, dst)->fbo;
  if (r->cur_scissor) { glDisable(GL_SCISSOR_TEST); r->cur_scissor = 0; }
  glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
  for (int i = 0; i < count; i++) {
    const t3_copy_rect *q = rects + i;
    int sy = src->height - q->sy, dy = dst->height - q->dy;
    glBlitFramebuffer(q->sx, sy - q->height, q->sx + q->width, sy,
                      q->dx, dy - q->height, q->dx + q->width, dy, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, to);
  r->fb_known = true;
  r->cur_fbo = to;
  return true;
}

static GLuint target_fbo(t3_renderer *r) {
  t3_render_target *rt = r->target;
  if (!rt && !r->gen_direct && (r->output_color_space == T3_SRGB_COLOR_SPACE || r->tone_mapping)) return gen_out_target(r);
  if (!rt) return own_msaa(r) ? msaa_target(r) : r->screen_fbo;
  rt_gl *g = rt_setup(r, rt);
  GLuint fbo = rt->samples ? g->msaa_fbo : g->fbo;
  if (rt->is_cube && (g->face != rt->active_face || g->mip != rt->active_mip)) {
    g->face = rt->active_face; g->mip = rt->active_mip;
    gl_fbo(r, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + g->face, ((texture_gl *)rt->texture->_gl)->tex, g->mip);
  }
  if (!r->fb_known || r->cur_fbo != fbo) {
    /* hosts unbind a texture attached to the framebuffer being drawn into */
    if (rt->texture->_gl) tu_forget(((texture_gl *)rt->texture->_gl)->tex);
    if (rt->depth_texture && rt->depth_texture->_gl) tu_forget(((texture_gl *)rt->depth_texture->_gl)->tex);
  }
  return fbo;
}

/* ── lights (WebGLLights.setup / setupView) ──────────────────────── */
/* r187 orders a program's lights by object id (LightsNode sortLights) */
static void lights_by_id(t3_light **a, int n) {
  for (int i = 1; i < n; i++) {
    t3_light *x = a[i];
    int j = i - 1;
    while (j >= 0 && a[j]->base.id > x->base.id) { a[j + 1] = a[j]; j--; }
    a[j + 1] = x;
  }
}
static void setup_lights(t3_renderer *r, const t3_camera *cam) {
  light_state *ls = &r->ls;
  memset(ls, 0, sizeof *ls);
  /* shadow casters first (a stable sort), so a type's first numXShadows
   * lights are its casters; lights_by_id then orders each type as r187's
   * LightsNode does */
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < r->light_count; i++) {
      t3_light *l = r->lights[i];
      bool casts = l->base.cast_shadow && l->shadow;
      if (pass == 0 ? !casts : casts) continue;
      if (casts) {
        if (l->base.type == T3_DIRECTIONAL_LIGHT) ls->num_dir_shadows++;
        else if (l->base.type == T3_SPOT_LIGHT) ls->num_spot_shadows++;
        else if (l->base.type == T3_POINT_LIGHT) ls->num_point_shadows++;
      }
      switch (l->base.type) {
      case T3_AMBIENT_LIGHT:
        ls->ambient.r += l->color.r * l->intensity;
        ls->ambient.g += l->color.g * l->intensity;
        ls->ambient.b += l->color.b * l->intensity;
        break;
      case T3_DIRECTIONAL_LIGHT:
        if (ls->num_dir < T3_MAX_LIGHTS) ls->dir[ls->num_dir++] = l;
        break;
      case T3_POINT_LIGHT:
        if (ls->num_point < T3_MAX_LIGHTS) ls->point[ls->num_point++] = l;
        break;
      case T3_SPOT_LIGHT:
        if (ls->num_spot < T3_MAX_LIGHTS) ls->spot[ls->num_spot++] = l;
        break;
      case T3_HEMISPHERE_LIGHT:
        if (ls->num_hemi < T3_MAX_LIGHTS) ls->hemi[ls->num_hemi++] = l;
        break;
      default: break;
      }
    }
  lights_by_id(ls->dir, ls->num_dir); lights_by_id(ls->point, ls->num_point);
  lights_by_id(ls->spot, ls->num_spot); lights_by_id(ls->hemi, ls->num_hemi);
  const t3_mat4 *view = &cam->matrix_world_inverse;
  for (int i = 0; i < ls->num_dir; i++) {
    t3_light *l = ls->dir[i];
    t3_vec3 d = t3_vec3_sub(t3_mat4_get_position(&l->base.matrix_world), t3_mat4_get_position(&l->target->matrix_world));
    ls->dir_direction[i] = t3_vec3_transform_direction(d, view);
  }
  for (int i = 0; i < ls->num_point; i++)
    ls->point_position[i] = t3_vec3_apply_mat4(t3_mat4_get_position(&ls->point[i]->base.matrix_world), view);
  for (int i = 0; i < ls->num_spot; i++) {
    t3_light *l = ls->spot[i];
    t3_vec3 p = t3_mat4_get_position(&l->base.matrix_world);
    ls->spot_position[i] = t3_vec3_apply_mat4(p, view);
    ls->spot_direction[i] = t3_vec3_transform_direction(t3_vec3_sub(p, t3_mat4_get_position(&l->target->matrix_world)), view);
  }
  for (int i = 0; i < ls->num_hemi; i++)
    ls->hemi_direction[i] = t3_vec3_transform_direction(t3_mat4_get_position(&ls->hemi[i]->base.matrix_world), view);
}

static void shadow_update_matrices(t3_renderer *r, t3_light *l);
/* an IESSpotLight reads its profile around the light's axis through the shadow matrix (r187 lightProjectionUV); one
 * that casts no shadow in this render has no shadow pass to make it (r187 lightShadowMatrix updates it itself then) */
static void ies_update_matrices(t3_renderer *r) {
  for (int i = 0; i < r->ls.num_spot; i++) {
    t3_light *l = r->ls.spot[i];
    if (l->ies_map && l->shadow && !(r->shadow_map_enabled && l->base.cast_shadow)) shadow_update_matrices(r, l);
  }
}

/* Texture.updateMatrix: setUvTransform(offset, repeat, rotation, center) */
static void uv_transform(const t3_texture *t, float mt[9]) {
  float c = cosf(t->rotation), s = sinf(t->rotation), sx = t->repeat.x, sy = t->repeat.y;
  float cx = t->center.x, cy = t->center.y, tx = t->offset.x, ty = t->offset.y;
  mt[0] = sx * c; mt[1] = -sy * s; mt[2] = 0;
  mt[3] = sx * s; mt[4] = sy * c; mt[5] = 0;
  mt[6] = -sx * (c * cx + s * cy) + cx + tx; mt[7] = -sy * (-s * cx + c * cy) + cy + ty; mt[8] = 1;
}

/* ── GL state ────────────────────────────────────────────────────── */

/* three.js's *Factor (200..210) and *Equation (100..104) constants */
static GLenum gl_factor(int f) {
  static const GLenum map[] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA,
                                GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR,
                                GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE };
  return f >= 200 && f <= 210 ? map[f - 200] : GL_ONE;
}
static GLenum gl_equation(int e) {
  static const GLenum map[] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX };
  return e >= 100 && e <= 104 ? map[e - 100] : GL_FUNC_ADD;
}
/* NormalBlending on an opaque material is NoBlending, as three.js */
static bool blend_enabled(const t3_material *m) {
  return m->blending > T3_NO_BLENDING && (m->transparent || m->blending != T3_NORMAL_BLENDING);
}
static int blend_key(const t3_material *m) {
  int b = m->blending;
  if (!blend_enabled(m)) return 0;
  if (b != 5) return b | (m->premultiplied_alpha ? 8 : 0);
  int sa = m->blend_src_alpha < 0 ? 0 : m->blend_src_alpha - 199;
  int da = m->blend_dst_alpha < 0 ? 0 : m->blend_dst_alpha - 199;
  int ea = m->blend_equation_alpha < 0 ? 0 : m->blend_equation_alpha - 99;
  return 5 | (m->blend_src - 199) << 4 | (m->blend_dst - 199) << 8 | (m->blend_equation - 99) << 12 | sa << 15 |
         da << 19 | ea << 23;
}
/* WebGLState.setBlending (gen_wgpu.c wgpu_blend_state is the WebGPU copy) */
static void apply_blending(const t3_material *m) {
  int b = m->blending;
  if (b == 5) {
    glBlendEquationSeparate(gl_equation(m->blend_equation),
                            gl_equation(m->blend_equation_alpha < 0 ? m->blend_equation : m->blend_equation_alpha));
    glBlendFuncSeparate(gl_factor(m->blend_src), gl_factor(m->blend_dst),
                        gl_factor(m->blend_src_alpha < 0 ? m->blend_src : m->blend_src_alpha),
                        gl_factor(m->blend_dst_alpha < 0 ? m->blend_dst : m->blend_dst_alpha));
    return;
  }
  glBlendEquation(GL_FUNC_ADD);
  if (m->premultiplied_alpha) {
    switch (b) {
    case 2: glBlendFunc(GL_ONE, GL_ONE); break;
    case 3: glBlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_ZERO, GL_ONE); break;
    case 4: glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE); break;
    default: glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
    }
  } else {
    switch (b) {
    case 2: glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE); break;
    case 3: glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR); break;   /* r187 refuses Subtractive and Multiply without premultipliedAlpha; these are the older straight-alpha functions */
    case 4: glBlendFunc(GL_ZERO, GL_SRC_COLOR); break;
    default: glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
    }
  }
}
static GLenum gl_depth_func(int f) {
  static const GLenum map[] = { GL_NEVER, GL_ALWAYS, GL_LESS, GL_LEQUAL, GL_EQUAL, GL_GEQUAL, GL_GREATER, GL_NOTEQUAL };
  return f >= 0 && f <= 7 ? map[f] : GL_LEQUAL;
}

static void set_color_mask(t3_renderer *r, int on) {
  if (r->cur_color_mask == on) return;
  glColorMask(on, on, on, on);
  r->cur_color_mask = on;
}

/* GLES MRT (t3_renderer_set_mrt): the draw buffers for a draw whose program writes outputs colour outputs (0: the
 * colour alone, as every draw outside the generated programs) */
static void set_mrt_buffers(t3_renderer *r, int outputs, bool blended, bool color) {
  if (r->mrt_count <= 0) return;
  int n = outputs > 1 && color && (!blended || r->mrt_blended) ? outputs - 1 : 0;
  if (n > r->mrt_count) n = r->mrt_count;
  if (r->cur_mrt == n + 1) return;
  GLenum b[4] = { GL_COLOR_ATTACHMENT0, GL_NONE, GL_NONE, GL_NONE };
  for (int i = 1; i <= r->mrt_count && i < 4; i++) b[i] = i <= n ? (GLenum)(GL_COLOR_ATTACHMENT0 + i) : GL_NONE;
  glDrawBuffers(1 + (r->mrt_count < 3 ? r->mrt_count : 3), b);
  r->cur_mrt = n + 1;
}
bool t3_renderer_texture_format_supported(const t3_renderer *r, t3_texture_format format) {
  if (!r) return false;
  if (!t3_texture_block_bytes(format)) return true;
#ifdef T3_WGPU
  if (r->wgpu) return t3_wgpu_has_bc(r->wgpu);
#endif
  const char *want = format == T3_RGBA_BPTC_FORMAT ? "texture_compression_bptc" : format == T3_RGBA_S3TC_DXT5_FORMAT ? "texture_compression_s3tc"
                   : "texture_compression_rgtc";
  GLint n = 0;
  glGetIntegerv(0x821D /* GL_NUM_EXTENSIONS */, &n);
  for (GLint i = 0; i < n; i++) {
    const char *e = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
    if (e && strstr(e, want)) return true;
  }
  return false;
}
bool t3_renderer_mrt_supported(const t3_renderer *r) {
  if (!r) return false;
#ifdef T3_WGPU
  if (r->wgpu) return !t3_wgpu_compat(r->wgpu);
#endif
  return true;
}
void t3_renderer_set_mrt(t3_renderer *r, int count, bool blended) {
  if (!r) return;
  if (r->mrt_count > 0 && r->wgpu == NULL) set_mrt_buffers(r, 0, false, false);   /* (what was bound before: its colour alone) */
  r->mrt_count = count < 0 ? 0 : count > 3 ? 3 : count;
  r->mrt_blended = blended;
  r->cur_mrt = 0;
}

/* WebGLState.setMaterial */
static void set_material_state(t3_renderer *r, const t3_material *m) {
  int cull = m->side == T3_DOUBLE_SIDE ? 0 : m->side == T3_BACK_SIDE ? 2 : 1;
  if (cull != r->cur_cull) {
    if (!cull) glDisable(GL_CULL_FACE);
    else {
      /* (enabled only from off or unknown; the face set only when it changes: a double-sided draw between two
       * front-sided ones turns culling off and on, the face stays. T3_TEST_GL_CALLS_OLD=1: both every change, as before) */
      bool old = t3__gl_calls_old();
      if (r->cur_cull <= 0 || old) glEnable(GL_CULL_FACE);
      GLenum face = cull == 1 ? GL_BACK : GL_FRONT;
      if (face != r->cur_cull_face || old) { glCullFace(face); r->cur_cull_face = face; }
    }
    r->cur_cull = cull;
  }
  /* depth test on, with the material's function, as one cached value
   * (1 + depthFunc), 0 = off */
  int dt = m->depth_test ? 1 + m->depth_func : 0;
  if (dt != r->cur_depth_test) {
    if (dt) {
      if (r->cur_depth_test <= 0) glEnable(GL_DEPTH_TEST);
      /* ReversedDepthFuncs: less and greater trade places */
      int df = m->depth_func;
      if (r->reversed_depth) df = df == 2 ? 6 : df == 3 ? 5 : df == 5 ? 3 : df == 6 ? 2 : df;
      glDepthFunc(gl_depth_func(df));
    } else {
      glDisable(GL_DEPTH_TEST);
    }
    r->cur_depth_test = dt;
  }
  int dw = m->depth_write && !r->pp_nowrite;
  if (dw != r->cur_depth_write) {
    glDepthMask(dw ? GL_TRUE : GL_FALSE);
    r->cur_depth_write = dw;
  }
#ifndef GL_SAMPLE_ALPHA_TO_COVERAGE
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E /* a GL header without it (wasmcart's imports) */
#endif
  int a2c = m->alpha_to_coverage ? 1 : 0;
  if (a2c != r->cur_a2c) {
    if (a2c) glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    r->cur_a2c = a2c;
  }
  int bl = blend_key(m);
  if (bl != r->cur_blend) {
    if (bl) {
      if (r->cur_blend <= 0) glEnable(GL_BLEND);
      apply_blending(m);
      r->blend_func_set = true;
    } else {
      glDisable(GL_BLEND);
    }
    r->cur_blend = bl;
  }
  set_color_mask(r, m->color_write && !r->depth_prepass);
}

/* ── render list ─────────────────────────────────────────────────── */
static void list_push(render_list *l, render_item it) {
  if (l->n == l->cap) {
    l->cap = l->cap ? l->cap * 2 : 256;
    l->items = realloc(l->items, l->cap * sizeof *l->items);
    T3_CHECK_ALLOC(l->items);
  }
  l->items[l->n++] = it;
}
/* the materials of the back-face pass, set to one side for a pass (r187
 * mutates material.side the same way) */
static void backpass_side(t3_renderer *r, t3_side side) {
  for (int i = 0; i < r->backpass.n; i++) ((t3_material *)r->backpass.items[i].material)->side = side;
}

/* r187 Renderer.renderObject (and WebGLRenderer's): a transparent double-sided material draws each object's back faces,
 * then its front ones, with that side's programs, unless it says forceSinglePass. (A transmissive one's back faces were
 * drawn in the back-face pass, which leaves it FrontSide: it isn't one here.) */
static bool two_passes(const t3_material *m) {
  return m->transparent && m->side == T3_DOUBLE_SIDE && !m->force_single_pass;
}

/* Frustum.intersectsObject: the geometry's bounding sphere through the world
 * matrix. World matrices are affine, so the centre needs no divide
 * (three.js's applyMatrix4 divides by w = 1). */
T3_HOT static bool intersects_frustum(t3_renderer *r, t3_object *o, t3_geometry *g) {
  /* the world sphere is cached on the object (raycasting shares it) */
  const float *ws = t3__world_sphere(o, g);
  const float cx = ws[0], cy = ws[1], cz = ws[2], neg = -ws[3];
  const t3_plane *p = r->frustum.planes;
  for (int i = 0; i < 6; i++)
    if (p[i].normal.x * cx + p[i].normal.y * cy + p[i].normal.z * cz + p[i].constant < neg) return false;
  return true;
}

T3_HOT static bool batchable_matrix(const t3_mat4 *m);
static void batch_add(t3_renderer *r, t3_object *o, t3_geometry *g, t3_material *m, const t3_group *grp);

/* a renderer's once-a-render skeleton update (WebGLRenderer.projectObject's skeleton.update()): skipped when no world
 * matrix changed since this skeleton was last updated, its bones, count and inverses the same (bone_matrices would come
 * out the same bytes); after a world change elsewhere, only the rows whose bone was moved (its world version) or
 * replaced are computed again, each row the product its bone alone gives (the same bytes as the whole update).
 * T3_TEST_SKELETON_KEEP=0: every render updates (three.js's rule, a reference); =1: kept only while no world matrix
 * changed anywhere, else every row (0.187.65's rule, a reference); =2: kept even after a world change (a test's control
 * that must draw a different picture); =3 (the default): by row; =4: by row, a row kept while its bone is the same object
 * however it moved (a test's control that must draw a different picture) */
static int skeleton_keep_mode(void) {
  static int mode = -1;
  if (mode < 0) { const char *e = getenv("T3_TEST_SKELETON_KEEP"); mode = e ? atoi(e) : 3; }
  return mode;
}
static unsigned skel_rows_done;   /* rows computed again by the row rule, and kept by it (t3__skeleton_rows: tests) */
static unsigned skel_rows_kept;
void t3__skeleton_rows(unsigned out[2]);
void t3__skeleton_rows(unsigned out[2]) { out[0] = skel_rows_done; out[1] = skel_rows_kept; }
static void skeleton_note_rows(t3_skeleton *sk) {
  if (sk->_kept_cap < sk->bone_count) {
    int cap = sk->bone_count;
    sk->_kept_wv = realloc(sk->_kept_wv, sizeof *sk->_kept_wv * (size_t)cap);
    sk->_kept_bone = realloc(sk->_kept_bone, sizeof *sk->_kept_bone * (size_t)cap);
    T3_CHECK_ALLOC(sk->_kept_wv);
    T3_CHECK_ALLOC(sk->_kept_bone);
    sk->_kept_cap = cap;
  }
  for (int i = 0; i < sk->bone_count; i++) {
    sk->_kept_bone[i] = sk->bones[i];
    sk->_kept_wv[i] = sk->bones[i] ? sk->bones[i]->_world_version : 0;
  }
}
void t3__skeleton_refresh(t3_skeleton *sk) {
  int mode = skeleton_keep_mode();
  bool same = sk->_kept && sk->_kept_inv == sk->bone_inverses && sk->_kept_n == sk->bone_count;
  if (mode && same && (sk->_kept_epoch == t3__world_epoch || mode == 2)) return;
  if ((mode == 3 || mode == 4) && same && sk->_kept_cap >= sk->bone_count) {
    /* the rows whose bone moved or was replaced (a row of no bone is its inverse, which moves with no world) */
    bool any = false;
    for (int i = 0; i < sk->bone_count; i++) {
      const t3_object *b = sk->bones[i];
      if (b == sk->_kept_bone[i] && (!b || mode == 4 || b->_world_version == sk->_kept_wv[i])) { skel_rows_kept++; continue; }
      t3_mat4 m;
      if (b) t3_mat4_multiply(&m, &b->matrix_world, &sk->bone_inverses[i]);
      else m = sk->bone_inverses[i];
      memcpy(sk->bone_matrices + i * 16, m.e, sizeof m.e);
      sk->_kept_bone[i] = b;
      sk->_kept_wv[i] = b ? b->_world_version : 0;
      skel_rows_done++;
      any = true;
    }
    if (any) sk->version++;
    sk->_kept_epoch = t3__world_epoch;
    return;
  }
  t3_skeleton_update(sk);
  sk->_kept = true;
  sk->_kept_epoch = t3__world_epoch;
  sk->_kept_inv = sk->bone_inverses;
  sk->_kept_n = sk->bone_count;
  if (mode >= 3) skeleton_note_rows(sk);
}

/* The projected depth three.js sorts by: the object's origin through
 * projection * view. */
static float item_z(const t3_renderer *r, t3_object *o, t3_geometry *g, bool opaque) {
  if (r->sort_bounds && opaque && (o->type == T3_MESH || o->type == T3_INSTANCED_MESH)) {
    const float *s = t3__world_sphere(o, g);
    return t3_vec3_apply_mat4(t3_v3(s[0], s[1], s[2]), &r->proj_screen).z;
  }
  const float *e = o->matrix_world.e;
  return t3_vec3_apply_mat4(t3_v3(e[12], e[13], e[14]), &r->proj_screen).z;
}

static bool ext_batches(const t3_renderer *r, uint16_t id) { return id < r->ext_hook_cap && r->ext_hooks[id].batch; }

/* Opaque items get their z later (build_batches): a batched mesh never needs
 * one, and that was a perspective divide per mesh per frame. */
T3_HOT static void push_mesh_item(t3_renderer *r, t3_object *o, t3_geometry *g, t3_material *m, const t3_group *grp,
                           bool can_batch) {
  if (!m) return;
  if (r->mat_hook) r->mat_hook(m, o, r->depth_prepass ? T3_MATERIAL_PASS_PREPASS : T3_MATERIAL_PASS_COLOR, r->mat_hook_user);
  if (!m->visible) return;
  /* r187 RenderList: transmission goes with the transparent objects */
  bool tr = m->transparent || (m->type == T3_MESH_PHYSICAL_MATERIAL && m->transmission > 0);
  /* (an extension program's hook fills each object's values: its meshes draw one by one,
   * unless the extension said its hook reads nothing of the object) */
  if (can_batch && !tr && (!m->extension || ext_batches(r, m->extension))) { batch_add(r, o, g, m, grp); return; }
  render_item it = { o, g, m, grp, item_z(r, o, g, !tr), o->render_order, 0, 0 };
  list_push(tr ? &r->transparent : &r->opaque, it);
}

/* projectObject for one object (not its children). in_frustum: the frustum
 * test's answer if the caller has it (1 / 0), or -1 to test here. */
/* an LOD's level pick, out of the per-object loop's way */
__attribute__((noinline)) static void project_lod(t3_renderer *r, t3_object *o) {
  if (((t3_lod *)o)->auto_update) t3_lod_update_view((t3_lod *)o, r->camera, (float)r->lod_height);
}

T3_HOT static void project_one(t3_renderer *r, t3_object *o, int in_frustum) {
  switch (o->type) {
  case T3_AMBIENT_LIGHT: case T3_HEMISPHERE_LIGHT: case T3_DIRECTIONAL_LIGHT:
  case T3_POINT_LIGHT: case T3_SPOT_LIGHT:
    if (r->light_count == r->light_cap) {
      r->light_cap = r->light_cap ? r->light_cap * 2 : 8;
      r->lights = realloc(r->lights, r->light_cap * sizeof *r->lights);
      T3_CHECK_ALLOC(r->lights);
    }
    r->lights[r->light_count++] = (t3_light *)o;
    if (o->cast_shadow && ((t3_light *)o)->shadow) {
      if (r->caster_count == r->caster_cap) {
        r->caster_cap = r->caster_cap ? r->caster_cap * 2 : 4;
        r->casters = realloc(r->casters, (size_t)r->caster_cap * sizeof *r->casters);
        T3_CHECK_ALLOC(r->casters);
      }
      r->casters[r->caster_count++] = (t3_light *)o;
    }
    break;
  case T3_MESH: case T3_INSTANCED_MESH: case T3_SKINNED_MESH: case T3_BATCHED_MESH: {
    t3_mesh *m = (t3_mesh *)o;
    t3_geometry *g = m->geometry;
    if (!g || !g->attributes[T3_ATTR_POSITION]) break;
    if (o->type == T3_SKINNED_MESH) {
      /* WebGLRenderer.projectObject: each skeleton updates once a frame,
       * before culling */
      t3_skeleton *sk = ((t3_skinned_mesh *)o)->skeleton;
      if (sk && sk->frame != r->info.frame) {
        t3__skeleton_refresh(sk);
        sk->frame = r->info.frame;
      }
    }
    if (o->frustum_culled && !(in_frustum >= 0 ? in_frustum : intersects_frustum(r, o, g))) break;
    /* a morphed mesh draws on its own: its attributes and influences are its own */
    /* (nor one whose attributes a program may read by name: they are its own, as its draw binds them) */
    bool can_batch = r->auto_instancing && o->type == T3_MESH && !g->morph_count && !g->named_count && batchable_matrix(&o->matrix_world);
    if (m->material_count > 1 && g->group_count) {
      for (int i = 0; i < g->group_count; i++) {
        int mi = g->groups[i].material_index;
        if (mi >= 0 && mi < m->material_count) push_mesh_item(r, o, g, m->materials[mi], &g->groups[i], can_batch);
      }
    } else if (m->material_count) {
      push_mesh_item(r, o, g, m->materials[0], NULL, can_batch);
    }
    break;
  }
  case T3_LOD:
    /* projectObject: an LOD picks its level before its children are seen */
    project_lod(r, o);
    break;
  case T3_LINE: case T3_LINE_SEGMENTS: case T3_LINE_LOOP: case T3_POINTS: case T3_SPRITE: {
    t3_mesh *m = (t3_mesh *)o;
    t3_geometry *g = m->geometry;
    if (!g || !g->attributes[T3_ATTR_POSITION] ||
        (o->frustum_culled && !(in_frustum >= 0 ? in_frustum : intersects_frustum(r, o, g)))) break;
    if (m->material_count) push_mesh_item(r, o, g, m->materials[0], NULL, false);
    break;
  }
  default: break;
  }
}

/* ── the scene, flattened (projectObject's traversal, batched culling) ──
 * The scene graph in traversal order, each entry with the index past its
 * subtree (an invisible object skips its children), and the world bounding
 * spheres of the entries that are meshes or lines, as arrays. Rebuilt only
 * when the scene graph changed; when world matrices changed only the
 * spheres of the entries that moved (their world version) are refreshed,
 * all of them when bounds changed. The frustum test then runs over the
 * arrays 4 spheres at a time. visible, frustumCulled and materials are read
 * live each frame; an entry whose geometry was swapped since the build is
 * tested the scalar way. */
typedef struct {
  t3_object *root;
  uint32_t world_epoch, bounds_epoch, graph_epoch;
  t3_object **obj; int *end, *sph; const t3_geometry **geo; int n, cap;
  float *cx, *cy, *cz, *rad; uint8_t *vis; uint32_t *wv; int ns, scap;
  int *sobj; /* each sphere's entry (the occlusion test's box of a plain mesh) */
  int *inst, ninst, instcap; /* the entries that are instanced meshes: their spheres follow the instances */
  /* each instanced entry's instance attribute, its version and count when its sphere was last taken: an
   * unchanged one is skipped without touching its sphere (read from arrays, so the checks of many meshes overlap) */
  uint32_t *iattr, *iver; int *icount;   /* (iattr: the instance matrices' id, 0 none) */
  /* once a frame (t3_renderer_begin_frame): the frame those were checked in (inst_frame, t3__frame_mark; 0 = not this
   * list's); iscal[i] marks entry i an instanced mesh hidden then, which a later render of the frame that finds it shown
   * tests the scalar way (its sphere taken then, from its instances as they are) */
  uint32_t inst_frame; uint8_t *iscal;
  /* qof[i]: entry i's place in inst (-1: not an instanced mesh); ichk[q]: the frame mark instanced entry q was last
   * checked in (t3_renderer_begin_frame's frames: each is checked when a walk first reaches it shown, inst_live) */
  int *qof; uint32_t *ichk;
  int *skin, nskin, skincap; /* the entries that are skinned meshes (depth passes update their skeletons) */
  /* inert[i]: nothing in entry i's subtree is anything a walk acts on (no mesh, line, point, sprite, light or LOD: a
   * skeleton's bones, empty groups, cameras), so a walk goes on at end[i] without reading the objects; the type alone
   * decides, so it holds while the graph does */
  uint8_t *inert;
  int n_inert; /* (entries in inert subtrees: t3_renderer_flat_stats) */
  uint8_t *svis; /* a shadow pass's frustum test, as vis */
  /* the frustum tests are made 4 spheres at a time when a walk first reads a block of 4 (cull_lazy): the render (vcull,
   * scull) each block was last tested for, and the frustum and serial of the render's test */
  uint32_t *vblk, *sblk; int bcap;
  const t3_frustum *vfr, *sfr; uint32_t vser, sser;
  bool spheres_valid; /* the arrays match the current world */
} scene_flat;

static scene_flat g_flat; /* one per process: rendering another scene rebuilds it */

static bool sphere_kind(const t3_object *o) {
  switch (o->type) {
  case T3_MESH: case T3_INSTANCED_MESH: case T3_SKINNED_MESH: case T3_LINE: case T3_LINE_SEGMENTS: case T3_LINE_LOOP:
  case T3_POINTS: case T3_SPRITE: {
    const t3_geometry *g = ((const t3_mesh *)o)->geometry;
    return g && g->attributes[T3_ATTR_POSITION];
  }
  default: return false;
  }
}

/* an object no walk of the flattened scene acts on (project_one, the caster and cull-ahead walks, the lights' walk) */
static bool inert_kind(const t3_object *o) {
  switch (o->type) {
  case T3_OBJECT3D: case T3_GROUP: case T3_BONE: case T3_PERSPECTIVE_CAMERA: case T3_ORTHOGRAPHIC_CAMERA: case T3_ARRAY_CAMERA:
    return true;
  default: return false;
  }
}
/* T3_TEST_FLAT_INERT=0: no subtree skipped as inert (a reference); =2: every bone's subtree skipped, the meshes a bone
 * holds too (a test's control that must draw a different picture) */
static int flat_inert_mode(void) {
  static int v = -1;
  if (v < 0) { const char *e = getenv("T3_TEST_FLAT_INERT"); v = e ? atoi(e) : 1; }
  return v;
}
static bool flat_add(scene_flat *f, t3_object *o) {
  if (f->n == f->cap) {
    f->cap = f->cap ? f->cap * 2 : 256;
    f->obj = realloc(f->obj, (size_t)f->cap * sizeof *f->obj);
    f->end = realloc(f->end, (size_t)f->cap * sizeof *f->end);
    f->sph = realloc(f->sph, (size_t)f->cap * sizeof *f->sph);
    f->geo = realloc(f->geo, (size_t)f->cap * sizeof *f->geo);
    f->iscal = realloc(f->iscal, (size_t)f->cap);
    f->qof = realloc(f->qof, (size_t)f->cap * sizeof *f->qof);
    T3_CHECK_ALLOC(f->qof);
    f->inert = realloc(f->inert, (size_t)f->cap);
    T3_CHECK_ALLOC(f->inert);
    T3_CHECK_ALLOC(f->obj); T3_CHECK_ALLOC(f->end); T3_CHECK_ALLOC(f->sph); T3_CHECK_ALLOC(f->geo); T3_CHECK_ALLOC(f->iscal);
  }
  int i = f->n++;
  f->obj[i] = o;
  o->_flat_gen = t3__flat_gen;
  o->_flat_i = i;
  if (o->type == T3_SKINNED_MESH) {
    if (f->nskin == f->skincap) {
      f->skincap = f->skincap ? f->skincap * 2 : 16;
      f->skin = realloc(f->skin, (size_t)f->skincap * sizeof *f->skin);
      T3_CHECK_ALLOC(f->skin);
    }
    f->skin[f->nskin++] = i;
  }
  f->sph[i] = -1;
  f->geo[i] = NULL;
  f->iscal[i] = 0;
  f->qof[i] = -1;
  if (sphere_kind(o)) {
    if (f->ns + 4 > f->scap) {
      f->scap = f->scap ? f->scap * 2 : 256;
      f->cx = realloc(f->cx, (size_t)f->scap * sizeof(float));
      f->cy = realloc(f->cy, (size_t)f->scap * sizeof(float));
      f->cz = realloc(f->cz, (size_t)f->scap * sizeof(float));
      f->rad = realloc(f->rad, (size_t)f->scap * sizeof(float));
      f->vis = realloc(f->vis, (size_t)f->scap);
      f->svis = realloc(f->svis, (size_t)f->scap);
      T3_CHECK_ALLOC(f->svis);
      f->wv = realloc(f->wv, (size_t)f->scap * sizeof(uint32_t));
      f->sobj = realloc(f->sobj, (size_t)f->scap * sizeof(int));
      T3_CHECK_ALLOC(f->sobj);
      int nb = f->scap / 4 + 1;
      f->vblk = realloc(f->vblk, (size_t)nb * sizeof(uint32_t));
      f->sblk = realloc(f->sblk, (size_t)nb * sizeof(uint32_t));
      T3_CHECK_ALLOC(f->vblk); T3_CHECK_ALLOC(f->sblk);
      for (int b = f->bcap; b < nb; b++) f->vblk[b] = f->sblk[b] = 0;
      f->bcap = nb;
      T3_CHECK_ALLOC(f->cx); T3_CHECK_ALLOC(f->cy); T3_CHECK_ALLOC(f->cz); T3_CHECK_ALLOC(f->rad); T3_CHECK_ALLOC(f->vis);
      T3_CHECK_ALLOC(f->wv);
    }
    t3_geometry *g = ((t3_mesh *)o)->geometry;
    const float *ws = t3__world_sphere(o, g);
    int k = f->ns++;
    f->cx[k] = ws[0]; f->cy[k] = ws[1]; f->cz[k] = ws[2]; f->rad[k] = ws[3];
    f->wv[k] = o->_world_version;
    f->sph[i] = k;
    f->sobj[k] = i;
    if (o->type == T3_INSTANCED_MESH) {
      if (f->ninst == f->instcap) {
        f->instcap = f->instcap ? f->instcap * 2 : 16;
        f->inst = realloc(f->inst, (size_t)f->instcap * sizeof *f->inst);
        f->iattr = realloc(f->iattr, (size_t)f->instcap * sizeof *f->iattr);
        f->iver = realloc(f->iver, (size_t)f->instcap * sizeof *f->iver);
        f->icount = realloc(f->icount, (size_t)f->instcap * sizeof *f->icount);
        f->ichk = realloc(f->ichk, (size_t)f->instcap * sizeof *f->ichk);
        T3_CHECK_ALLOC(f->ichk);
        T3_CHECK_ALLOC(f->inst); T3_CHECK_ALLOC(f->iattr); T3_CHECK_ALLOC(f->iver); T3_CHECK_ALLOC(f->icount);
      }
      const t3_instanced_mesh *im = (const t3_instanced_mesh *)o;
      f->iattr[f->ninst] = im->instance_matrix ? im->instance_matrix->id : 0;
      f->iver[f->ninst] = im->instance_matrix ? im->instance_matrix->version : 0;
      f->icount[f->ninst] = im->count;
      f->ichk[f->ninst] = 0;
      f->qof[i] = f->ninst;
      f->inst[f->ninst++] = i;
    }
    f->geo[i] = g;
  }
  bool inert = inert_kind(o);
  for (int c = 0; c < o->child_count; c++) inert &= flat_add(f, o->children[c]);
  f->end[i] = f->n;
  int mode = flat_inert_mode();
  if (mode == 2 && o->type == T3_BONE) inert = true;
  f->inert[i] = (uint8_t)(inert && mode != 0);
  return inert;
}

/* an instanced mesh's sphere moves with its instances, not only its world matrix: one whose instance attribute (its
 * version) and count are as they were, and whose cached world sphere is current (a sphere set or cleared with
 * t3_instanced_mesh_set_bounding_sphere makes it stale), keeps its sphere (a world change was handled before this, a
 * bounds change refreshed every sphere, and an entry whose geometry was swapped is tested the scalar way) */
/* instanced entry q's sphere again when its instances changed (the check flat_instances makes) */
static void inst_refresh(scene_flat *f, int q) {
  int i = f->inst[q], k = f->sph[i];
  t3_instanced_mesh *im = (t3_instanced_mesh *)f->obj[i];
  t3_object *o = &im->mesh.base;
  t3_geometry *g = im->mesh.geometry;
  f->iattr[q] = im->instance_matrix ? im->instance_matrix->id : 0;
  f->iver[q] = im->instance_matrix ? im->instance_matrix->version : 0;
  f->icount[q] = im->count;
  if (g != f->geo[i] || !g || !g->attributes[T3_ATTR_POSITION]) return; /* tested the scalar way */
  const float *ws = t3__world_sphere(o, g);
  f->cx[k] = ws[0]; f->cy[k] = ws[1]; f->cz[k] = ws[2]; f->rad[k] = ws[3];
}
static bool inst_changed(const scene_flat *f, int q) {
  const t3_instanced_mesh *im = (const t3_instanced_mesh *)f->obj[f->inst[q]];
  const t3_attribute *a = im->instance_matrix;
  return !a || a->id != f->iattr[q] || a->version != f->iver[q] || im->count != f->icount[q] || im->mesh.base._ws_world != im->mesh.base._world_version;
}
static bool inst_per_pass(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_INST_PER_PASS") != NULL;
  return v;
}
void t3_renderer_begin_frame(t3_renderer *r) {
  (void)r;
  if (++t3__frame_mark == 0) t3__frame_mark = 1;
}
static bool inst_eager(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_INST_EAGER") != NULL;
  return v;
}
/* entry i, reached shown by a walk: an instanced mesh not yet checked this frame is checked now (its instances, count
 * and world as when its sphere was taken), its sphere taken again when they changed. Returns the walk's batched frustum
 * answer, or -1 (test it the scalar way) when the sphere was just taken again: the answer came from the old one */
static inline int inst_live(scene_flat *f, int i, int in_frustum) {
  int q = f->qof[i];
  if (q < 0 || !f->inst_frame || f->inst_frame != t3__frame_mark || f->ichk[q] == t3__frame_mark || inst_eager()) return in_frustum;
  f->ichk[q] = t3__frame_mark;
  if (!inst_changed(f, q)) return in_frustum;
  inst_refresh(f, q);
  return -1;
}
static void flat_instances(scene_flat *f) {
  /* once a frame when the embedder marks frames: later renders of the frame keep the spheres (an entry hidden at the
   * frame's check is tested the scalar way by a render that finds it shown: iscal) */
  bool once = t3__frame_mark && !inst_per_pass();
  if (once && f->inst_frame == t3__frame_mark) return;
  f->inst_frame = once ? t3__frame_mark : 0;
  /* once a frame: each instanced entry checked when a walk first reaches it shown (inst_live), not all of them here:
   * most of a large scene's instanced meshes sit under hidden groups (a city's tree cells out of range), and the check
   * reads three places of each mesh that are rarely in cache. T3_TEST_INST_EAGER=1: all of them here, as before */
  if (once && !inst_eager()) return;
  /* first every shown entry's test alone, with no branch on what it finds: each reads three places of its mesh (the
   * mesh's walk fields, its instance fields, its instance attribute) that are rarely in cache, and a loop that
   * branches on each answer before reading the next entry waits for those reads one entry at a time; this one lets
   * the reads of many entries overlap. Then the few changed ones. */
  enum { CHUNK = 256 };
  uint8_t chg[CHUNK];
  for (int q0 = 0; q0 < f->ninst; q0 += CHUNK) {
    int n = f->ninst - q0 < CHUNK ? f->ninst - q0 : CHUNK;
    unsigned any = 0;
    for (int j = 0; j < n; j++) {
      int q = q0 + j;
      const t3_instanced_mesh *im = (const t3_instanced_mesh *)f->obj[f->inst[q]];
      /* a hidden mesh is neither drawn nor cast, and no pass reads its sphere: checked once it is shown again (the
       * walk reads visible live, before any test) */
      f->iscal[f->inst[q]] = (uint8_t)(once && !im->mesh.base.visible);
      if (!im->mesh.base.visible) { chg[j] = 0; continue; }
      const t3_attribute *a = im->instance_matrix;
      uint32_t ver = a ? a->version : ~f->iver[q];   /* (no attribute: changed, as the scalar test said) */
      unsigned c = (unsigned)((a ? a->id : 0) != f->iattr[q]) | (unsigned)(ver != f->iver[q]) | (unsigned)(im->count != f->icount[q]) |
                   (unsigned)(im->mesh.base._ws_world != im->mesh.base._world_version);
      chg[j] = (uint8_t)c;
      any |= c;
    }
    if (!any) continue;
    for (int j = 0; j < n; j++)
      if (chg[j]) inst_refresh(f, q0 + j);
  }
}

static bool flat_moved_off(void) {
  static int off = -1;   /* T3_TEST_FLAT_SCAN=1: every entry checked when anything moved (a test's reference) */
  if (off < 0) off = getenv("T3_TEST_FLAT_SCAN") != NULL;
  return off;
}
static scene_flat *flatten_scene(t3_object *root) {
  scene_flat *f = &g_flat;
  bool same_world = f->world_epoch == t3__world_epoch && f->bounds_epoch == t3__bounds_epoch;
  if (f->root == root && same_world && f->obj && f->spheres_valid) {
    t3__flat_moved_n = 0;   /* (what moved moved nothing culled: cameras) */
    flat_instances(f);
    return f;
  }
  if (f->root == root && f->graph_epoch == t3__graph_epoch && f->obj) {
    /* things moved or bounds changed: refresh the spheres of the entries whose
     * world matrix changed since they were copied (every entry when bounds did). The entries that moved are noted
     * as their world matrices are recomputed (t3__flat_moved): those alone, unless the notes overflowed */
    bool all = f->bounds_epoch != t3__bounds_epoch || !f->spheres_valid;
    bool listed = !all && t3__flat_moved_n <= T3__FLAT_MOVED_MAX && !flat_moved_off();
    int nm = listed ? t3__flat_moved_n : f->n;
    t3__flat_moved_n = 0;
    f->world_epoch = t3__world_epoch;
    f->bounds_epoch = t3__bounds_epoch;
    for (int j = 0; j < nm; j++) {
      int i = listed ? t3__flat_moved_i[j] : j;
      if (i < 0 || i >= f->n) continue;
      int k = f->sph[i];
      if (k < 0) continue;
      t3_object *o = f->obj[i];
      t3_geometry *g = ((t3_mesh *)o)->geometry;
      if (!all && o->_world_version == f->wv[k] && g == f->geo[i]) continue;
      if (!g || !g->attributes[T3_ATTR_POSITION]) { f->geo[i] = NULL; continue; }
      const float *ws = t3__world_sphere(o, g);
      f->cx[k] = ws[0]; f->cy[k] = ws[1]; f->cz[k] = ws[2]; f->rad[k] = ws[3];
      f->wv[k] = o->_world_version;
      f->geo[i] = g;
    }
    f->spheres_valid = true;
    flat_instances(f);
    return f;
  }
  t3__ahead_settle();   /* (a cull-ahead run reads the list being made again) */
  f->n = f->ns = f->ninst = f->nskin = 0;
  f->inst_frame = 0; /* (a new list: its next render checks the instanced entries) */
  t3__flat_gen++;   /* (entries numbered by an earlier list are not this one's) */
  t3__flat_moved_n = 0;
  flat_add(f, root);
  f->n_inert = 0;
  for (int i = 0; i < f->n;) {   /* (the entries inside inert subtrees, counted once a build) */
    if (f->inert[i]) { f->n_inert += f->end[i] - i; i = f->end[i]; } else i++;
  }
  f->root = root;
  f->graph_epoch = t3__graph_epoch;
  f->spheres_valid = true;
  f->world_epoch = t3__world_epoch;
  f->bounds_epoch = t3__bounds_epoch;
  return f;
}

/* Frustum.intersectsObject for every sphere, 4 at a time: the scalar test's
 * float operations lane by lane (per plane, n.x*cx + n.y*cy + n.z*cz + c < -r
 * rejects), so the same answers */
static void cull_flat_to(const t3_frustum *fr, scene_flat *f, uint8_t *vis) {
  int n = f->ns;
  while (n & 3) { f->cx[n] = f->cy[n] = f->cz[n] = f->rad[n] = 0; n++; }
  const t3_plane *pl = fr->planes;
  for (int i = 0; i < n; i += 4) {
    t3v4 cx = v4_load(f->cx + i), cy = v4_load(f->cy + i), cz = v4_load(f->cz + i);
    t3v4 neg = -v4_load(f->rad + i);
    t3m4 out = { 0, 0, 0, 0 };
    for (int p = 0; p < 6; p++) {
      t3v4 d = v4_set1(pl[p].normal.x) * cx + v4_set1(pl[p].normal.y) * cy + v4_set1(pl[p].normal.z) * cz +
               v4_set1(pl[p].constant);
      out |= d < neg;
    }
    unsigned rejected = m4_bits(out);
    for (int k = 0; k < 4; k++) vis[i + k] = !(rejected >> k & 1);
  }
}
/* The same tests made when a walk first reads a block of 4 spheres: a walk reads the spheres of the entries it reaches
 * shown, a few thousand of a city's tens of thousands (the rest sit under hidden groups), and each block is tested
 * exactly as cull_flat_to tests it. cull_lazy starts a render's tests (the spheres' padding zeroed, a new serial: every
 * block untested), vis_lazy answers sphere k. T3_TEST_CULL_EAGER=1: every sphere tested at the start, as before (a
 * reference) */
static uint32_t cull_serial;
static bool cull_eager(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_CULL_EAGER") != NULL;
  return v;
}
static void cull_lazy(scene_flat *f, const t3_frustum *fr, bool shadow) {
  if (cull_eager()) { cull_flat_to(fr, f, shadow ? f->svis : f->vis); return; }
  int n = f->ns;
  while (n & 3) { f->cx[n] = f->cy[n] = f->cz[n] = f->rad[n] = 0; n++; }
  if (++cull_serial == 0) {   /* (wrapped: every block's serial cleared, none can match a new one by chance) */
    for (int b = 0; b < f->bcap; b++) f->vblk[b] = f->sblk[b] = 0;
    cull_serial = 1;
  }
  if (shadow) f->sfr = fr, f->sser = cull_serial;
  else f->vfr = fr, f->vser = cull_serial;
}
/* block b's 4 spheres against the planes: bit q set when sphere 4b + q is wholly outside one */
static inline unsigned block_rejected4(const float *X, const float *Y, const float *Z, const float *R, const t3_plane *pl) {
  t3v4 cx = v4_load(X), cy = v4_load(Y), cz = v4_load(Z);
  t3v4 neg = -v4_load(R);
  t3m4 out = { 0, 0, 0, 0 };
  for (int p = 0; p < 6; p++) {
    t3v4 d = v4_set1(pl[p].normal.x) * cx + v4_set1(pl[p].normal.y) * cy + v4_set1(pl[p].normal.z) * cz +
             v4_set1(pl[p].constant);
    out |= d < neg;
  }
  return m4_bits(out);
}
static inline unsigned flat_block_rejected(const scene_flat *f, int b, const t3_plane *pl) {
  int i = b * 4;
  return block_rejected4(f->cx + i, f->cy + i, f->cz + i, f->rad + i, pl);
}
static inline int vis_lazy(scene_flat *f, int k, bool shadow) {
  uint8_t *vis = shadow ? f->svis : f->vis;
  if (cull_eager()) return vis[k];
  uint32_t *blk = shadow ? f->sblk : f->vblk, ser = shadow ? f->sser : f->vser;
  int b = k >> 2;
  if (blk[b] != ser) {
    const t3_plane *pl = (shadow ? f->sfr : f->vfr)->planes;
    int i = b * 4;
    unsigned rejected = flat_block_rejected(f, b, pl);
    for (int q = 0; q < 4; q++) vis[i + q] = !(rejected >> q & 1);
    blk[b] = ser;
  }
  return vis[k];
}

/* the depth's max and min pyramids (level k: each texel the farthest / nearest of a 2^k square of the grid), made
 * again on the first test after each t3_renderer_set_occlusion (the embedder sets it each frame, the grid refilled
 * in place): a rectangle's farthest and nearest depth over a square of at most 2 x 2 coarse texels around it, a
 * bound that decides most tests without reading their texels (occl_hidden) */
static uint32_t occl_gen;
static struct { const float *depth; int w, h, levels; uint32_t gen; float *mx[16], *mn[16]; int lw[16], lh[16]; } occl_pyr;
static int occl_pyr_mode = -1;   /* T3_TEST_OCCL_PYRAMID: 0 the texel loops alone (the reference), 2 the sweep left out of the bound (a control) */
static bool occl_pyr_off(void) { if (occl_pyr_mode < 0) { const char *e = getenv("T3_TEST_OCCL_PYRAMID"); occl_pyr_mode = e ? atoi(e) : 1; } return occl_pyr_mode == 0; }
static bool occl_pyramid(const t3_occlusion *oc) {
  if (occl_pyr_off() || oc->w <= 0 || oc->h <= 0) return false;
  if (occl_pyr.depth == oc->depth && occl_pyr.gen == occl_gen && occl_pyr.w == oc->w && occl_pyr.h == oc->h) return occl_pyr.levels > 0;
  for (int k = 0; k < 16; k++) { free(occl_pyr.mx[k]); free(occl_pyr.mn[k]); occl_pyr.mx[k] = occl_pyr.mn[k] = NULL; }
  occl_pyr.depth = oc->depth; occl_pyr.gen = occl_gen; occl_pyr.w = oc->w; occl_pyr.h = oc->h; occl_pyr.levels = 0;
  int w = oc->w, h = oc->h;
  const float *pmx = oc->depth, *pmn = oc->depth;
  for (int k = 1; k < 16 && (w > 1 || h > 1); k++) {
    int nw = (w + 1) / 2, nh = (h + 1) / 2;
    float *mx = malloc(sizeof(float) * (size_t)(nw * nh)), *mn = malloc(sizeof(float) * (size_t)(nw * nh));
    T3_CHECK_ALLOC(mx); T3_CHECK_ALLOC(mn);
    for (int y = 0; y < nh; y++)
      for (int x = 0; x < nw; x++) {
        float a = -1e38f, b = 1e38f;
        for (int dy = 0; dy < 2; dy++)
          for (int dx = 0; dx < 2; dx++) {
            int sx = 2 * x + dx, sy = 2 * y + dy;
            if (sx >= w || sy >= h) continue;
            float u = pmx[sy * w + sx], v = pmn[sy * w + sx];
            if (u > a) a = u;
            if (v < b) b = v;
          }
        mx[y * nw + x] = a; mn[y * nw + x] = b;
      }
    occl_pyr.mx[k] = mx; occl_pyr.mn[k] = mn; occl_pyr.lw[k] = nw; occl_pyr.lh[k] = nh;
    occl_pyr.levels = k;
    pmx = mx; pmn = mn; w = nw; h = nh;
  }
  return occl_pyr.levels > 0;
}
/* a square of the pyramid: level k's texel (bx, by), the grid's texels [bx << k, (bx + 1) << k) on each axis */
static inline float occl_pyr_at(int k, int bx, int by, bool far) {
  return k ? (far ? occl_pyr.mx[k] : occl_pyr.mn[k])[by * occl_pyr.lw[k] + bx] : occl_pyr.depth[by * occl_pyr.w + bx];
}
/* the farthest (or nearest) depth over a superset of texels [x0, x1] x [y0, y1] (x0 <= x1, y0 <= y1, inside the grid):
 * the pyramid's level where the rectangle spans at most 2 x 2 texels */
static float occl_pyr_range(int x0, int y0, int x1, int y1, bool far) {
  int k = 0;
  while (k < occl_pyr.levels && ((x1 >> k) - (x0 >> k) > 1 || (y1 >> k) - (y0 >> k) > 1)) k++;
  float v = far ? -1e38f : 1e38f;
  for (int y = y0 >> k; y <= y1 >> k; y++)
    for (int x = x0 >> k; x <= x1 >> k; x++) { float z = occl_pyr_at(k, x, y, far); v = far ? (z > v ? z : v) : (z < v ? z : v); }
  return v;
}
/* a texel of [x0, x1] x [y0, y1] within the square as far as zmin allows (depth x grow no nearer than zmin) */
static bool occl_pyr_seen(int k, int bx, int by, int x0, int y0, int x1, int y1, float zmin, float grow) {
  int sx0 = bx << k, sy0 = by << k, sx1 = ((bx + 1) << k) - 1, sy1 = ((by + 1) << k) - 1;
  if (sx0 > x1 || sy0 > y1 || sx1 < x0 || sy1 < y0) return false;
  if (!(occl_pyr_at(k, bx, by, true) * grow >= zmin)) return false;
  if (!k || (sx0 >= x0 && sy0 >= y0 && sx1 <= x1 && sy1 <= y1)) return true;
  int lw = k - 1 ? occl_pyr.lw[k - 1] : occl_pyr.w, lh = k - 1 ? occl_pyr.lh[k - 1] : occl_pyr.h;
  for (int dy = 0; dy < 2; dy++)
    for (int dx = 0; dx < 2; dx++)
      if (2 * bx + dx < lw && 2 * by + dy < lh && occl_pyr_seen(k - 1, 2 * bx + dx, 2 * by + dy, x0, y0, x1, y1, zmin, grow)) return true;
  return false;
}
/* occl_pyr_seen over the rectangle, from the level where it spans at most 2 x 2 squares */
static bool occl_pyr_seen_rect(int x0, int y0, int x1, int y1, float zmin, float grow) {
  int k = 0;
  while (k < occl_pyr.levels && ((x1 >> k) - (x0 >> k) > 1 || (y1 >> k) - (y0 >> k) > 1)) k++;
  for (int y = y0 >> k; y <= y1 >> k; y++)
    for (int x = x0 >> k; x <= x1 >> k; x++)
      if (occl_pyr_seen(k, x, y, x0, y0, x1, y1, zmin, grow)) return true;
  return false;
}
void t3_renderer_set_occlusion(t3_renderer *r, const t3_occlusion *o) { t3__ahead_settle(); r->occl = o; occl_gen++; }
static bool occl_hidden(const t3_occlusion *oc, float x0, float y0, float x1, float y1, float zmin);
/* (test/test_occl_pyramid.c: one test with the pyramids (mode 1), without (0), or the control (2); the grid's contents
 * changed since the last call: changed true) */
bool t3__occl_hidden_test(const t3_occlusion *oc, float x0, float y0, float x1, float y1, float zmin, int mode, bool changed);
bool t3__occl_hidden_test(const t3_occlusion *oc, float x0, float y0, float x1, float y1, float zmin, int mode, bool changed) {
  occl_pyr_mode = mode;
  if (changed) occl_gen++;
  return occl_hidden(oc, x0, y0, x1, y1, zmin);
}
void t3_renderer_occlusion_stats(const t3_renderer *r, unsigned *tested, unsigned *occluded) {
  if (tested) *tested = r->occl_tested;
  if (occluded) *occluded = r->occl_culled;
}
/* the depth's rectangle [x0, x1] x [y0, y1] (NDC of that frame) holds nothing nearer than zmin? The farthest depth
 * over it, widened by the dilation and the sweep of the nearest depth it holds, against zmin (a share margin of it) */
static bool occl_hidden(const t3_occlusion *oc, float x0, float y0, float x1, float y1, float zmin) {
  int W = oc->w, H = oc->h;
  /* kept unless wholly inside that view: what lay outside it then is not in its depth (a turning camera) */
  if (x0 < -1 || x1 > 1 || y0 < -1 || y1 > 1) return false;
  /* NDC to texels (rows top-down), clamped */
  int tx0 = (int)floorf((x0 * 0.5f + 0.5f) * W), tx1 = (int)floorf((x1 * 0.5f + 0.5f) * W);
  int ty0 = (int)floorf((0.5f - y1 * 0.5f) * H), ty1 = (int)floorf((0.5f - y0 * 0.5f) * H);
  int d = oc->dilate;
  /* the same answer as the texel loops below, from the depth's pyramids: the nearest depth of the rectangle and
   * whether any texel of the widened one is as far as zmin allows, each by walking the pyramid down from its top and
   * leaving out every square that cannot change the answer (one nearer than the nearest found so far; one wholly nearer
   * than zmin allows) */
  int ax0 = tx0 < 0 ? 0 : tx0, ay0 = ty0 < 0 ? 0 : ty0, ax1 = tx1 >= W ? W - 1 : tx1, ay1 = ty1 >= H ? H - 1 : ty1;
  if (ax0 <= ax1 && ay0 <= ay1 && occl_pyramid(oc)) {
    float grow = 1 + oc->margin;
    /* seen: the rectangle's middle texel, or any texel of the rectangle widened by the least dilation (both inside the
     * rectangle the loops below read, however far the sweep widens it), as far as zmin allows */
    if (oc->depth[((ay0 + ay1) / 2) * W + (ax0 + ax1) / 2] * grow >= zmin) return false;
    int bx0 = tx0 - d, by0 = ty0 - d, bx1 = tx1 + d, by1 = ty1 + d;
    bx0 = bx0 < 0 ? 0 : bx0, by0 = by0 < 0 ? 0 : by0, bx1 = bx1 >= W ? W - 1 : bx1, by1 = by1 >= H ? H - 1 : by1;
    if (occl_pyr_seen_rect(bx0, by0, bx1, by1, zmin, grow)) return false;
    /* hidden: no such texel in the rectangle widened by a sweep at least as wide as the loops' (from the pyramid's
     * nearest depth over a superset of the rectangle, no farther than its own), which is no smaller than theirs */
    int dc = d;
    if (oc->sweep > 0 && occl_pyr_mode != 2) {
      float zn = occl_pyr_range(ax0, ay0, ax1, ay1, false);
      int ds = zn < 1e29f ? (int)ceilf(oc->sweep / (zn > 0.5f ? zn : 0.5f)) : 0;
      if (ds > dc) dc = ds;
    }
    bx0 = tx0 - dc, by0 = ty0 - dc, bx1 = tx1 + dc, by1 = ty1 + dc;
    bx0 = bx0 < 0 ? 0 : bx0, by0 = by0 < 0 ? 0 : by0, bx1 = bx1 >= W ? W - 1 : bx1, by1 = by1 >= H ? H - 1 : by1;
    if ((bx1 - bx0 + 1) * (by1 - by0 + 1) * 4 <= W * H && !occl_pyr_seen_rect(bx0, by0, bx1, by1, zmin, grow)) return true;
    /* else the rectangle's own nearest depth (its texels read, as below) and the rectangle it widens to */
    if (oc->sweep > 0 && occl_pyr_mode != 2 && dc > d) {
      float zn = 1e30f;
      for (int y = ay0; y <= ay1; y++)
        for (int x = ax0; x <= ax1; x++) { float z = oc->depth[y * W + x]; if (z < zn) zn = z; }
      int ds = zn < 1e29f ? (int)ceilf(oc->sweep / (zn > 0.5f ? zn : 0.5f)) : 0;
      if (ds > d) d = ds;
    } else d = dc;
    tx0 -= d, ty0 -= d, tx1 += d, ty1 += d;
    tx0 = tx0 < 0 ? 0 : tx0, ty0 = ty0 < 0 ? 0 : ty0, tx1 = tx1 >= W ? W - 1 : tx1, ty1 = ty1 >= H ? H - 1 : ty1;
    if ((tx1 - tx0 + 1) * (ty1 - ty0 + 1) * 4 > W * H) return false;
    return !occl_pyr_seen_rect(tx0, ty0, tx1, ty1, zmin, grow);
  }
  if (oc->sweep > 0) {
    /* the nearest depth the rectangle holds sets how far its occluders' edges may have moved */
    int ax0 = tx0 < 0 ? 0 : tx0, ay0 = ty0 < 0 ? 0 : ty0, ax1 = tx1 >= W ? W - 1 : tx1, ay1 = ty1 >= H ? H - 1 : ty1;
    float zn = 1e30f;
    for (int y = ay0; y <= ay1; y++)
      for (int x = ax0; x <= ax1; x++) { float z = oc->depth[y * W + x]; if (z < zn) zn = z; }
    int ds = zn < 1e29f ? (int)ceilf(oc->sweep / (zn > 0.5f ? zn : 0.5f)) : 0;
    if (ds > d) d = ds;
  }
  tx0 -= d, ty0 -= d, tx1 += d, ty1 += d;
  tx0 = tx0 < 0 ? 0 : tx0, ty0 = ty0 < 0 ? 0 : ty0, tx1 = tx1 >= W ? W - 1 : tx1, ty1 = ty1 >= H ? H - 1 : ty1;
  if ((tx1 - tx0 + 1) * (ty1 - ty0 + 1) * 4 > W * H) return false;
  float far = 0;
  for (int y = ty0; y <= ty1 && far < 1e29f; y++)
    for (int x = tx0; x <= tx1; x++) { float z = oc->depth[y * W + x]; if (z > far) far = z; }
  return zmin > far * (1 + oc->margin);
}

/* a mesh's world box (its geometry's box through its world matrix, grown by grow) hidden by the depth: the box
 * corners' rectangle and their nearest depth. A large low mesh (a district's ground, a block of low buildings) has a
 * sphere that reaches far above it into what the depth holds as sky; its box does not. T3_TEST_OCCL_BOX=0: spheres only */
#define OCCL_BOX_RADIUS 20.0f   /* metres: the smallest sphere tested again by its box */
#define OCCL_BOX_SLACK 0.02f    /* of the sphere's radius: the box grown by it on every side */
static bool occl_box_hidden(const t3_occlusion *oc, const t3_object *o, const t3_geometry *g, float rad) {
  if (!g->has_bounding_box) t3_geometry_compute_bounding_box((t3_geometry *)g);
  const t3_box3 *b = &g->bounding_box;
  if (!(b->min.x <= b->max.x)) return false;
  const float *e = o->matrix_world.e, *m = oc->view_proj.e;
  /* the world box of the local box's corners */
  float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
  for (int c = 0; c < 8; c++) {
    float px = c & 1 ? b->max.x : b->min.x, py = c & 2 ? b->max.y : b->min.y, pz = c & 4 ? b->max.z : b->min.z;
    for (int a = 0; a < 3; a++) {
      float v = e[a] * px + e[4 + a] * py + e[8 + a] * pz + e[12 + a];
      lo[a] = v < lo[a] ? v : lo[a], hi[a] = v > hi[a] ? v : hi[a];
    }
  }
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, zmin = 1e30f, gr = oc->grow + OCCL_BOX_SLACK * rad;
  for (int c = 0; c < 8; c++) {
    float px = (c & 1 ? hi[0] : lo[0]) + (c & 1 ? gr : -gr), py = (c & 2 ? hi[1] : lo[1]) + (c & 2 ? gr : -gr),
          pz = (c & 4 ? hi[2] : lo[2]) + (c & 4 ? gr : -gr);
    float w = m[3] * px + m[7] * py + m[11] * pz + m[15];
    if (w <= 0.5f) return false; /* reaching the eye or behind it */
    float sx = (m[0] * px + m[4] * py + m[8] * pz + m[12]) / w, sy = (m[1] * px + m[5] * py + m[9] * pz + m[13]) / w;
    x0 = sx < x0 ? sx : x0, x1 = sx > x1 ? sx : x1, y0 = sy < y0 ? sy : y0, y1 = sy > y1 ? sy : y1;
    zmin = w < zmin ? w : zmin; /* (the view depth is linear in position: the box's nearest is a corner) */
  }
  return occl_hidden(oc, x0, y0, x1, y1, zmin);
}

/* the screen rectangle of a sphere's box (centre c, half side rad) through the clip matrix m: its 8 corners projected,
 * false when one reaches the eye (w <= 1e-4). Each corner's clip values are the products of the matrix with the
 * corner's coordinates summed in the same order as the plain loop, so the same answers; the products of each
 * coordinate's two values are made once, not once a corner */
static inline bool sphere_box_rect_scalar(const float *m, float cx, float cy, float cz, float rad, float *rx0, float *ry0, float *rx1, float *ry1) {
  const float px[2] = { cx + -rad, cx + rad }, py[2] = { cy + -rad, cy + rad }, pz[2] = { cz + -rad, cz + rad };
  float xw[2], yw[2], zw[2], xx[2], yx[2], zx[2], xy[2], yy[2], zy[2];
  for (int s = 0; s < 2; s++) {
    xw[s] = m[3] * px[s], yw[s] = m[7] * py[s], zw[s] = m[11] * pz[s];
    xx[s] = m[0] * px[s], yx[s] = m[4] * py[s], zx[s] = m[8] * pz[s];
    xy[s] = m[1] * px[s], yy[s] = m[5] * py[s], zy[s] = m[9] * pz[s];
  }
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
  for (int c = 0; c < 8; c++) {
    int a = c & 1, b = c >> 1 & 1, d = c >> 2 & 1;
    float w = xw[a] + yw[b] + zw[d] + m[15];
    if (w <= 1e-4f) return false;
    float sx = (xx[a] + yx[b] + zx[d] + m[12]) / w, sy = (xy[a] + yy[b] + zy[d] + m[13]) / w;
    x0 = sx < x0 ? sx : x0, x1 = sx > x1 ? sx : x1, y0 = sy < y0 ? sy : y0, y1 = sy > y1 ? sy : y1;
  }
  *rx0 = x0, *ry0 = y0, *rx1 = x1, *ry1 = y1;
  return true;
}
/* the sphere's box corners through m: the rectangle they span (false when a corner reaches the eye). The 8 corners 4 at
 * a time: each lane's sums in the scalar order, the same quotients, and the extremes of the same values (a signed zero
 * may come out as the other zero, which no rectangle's texels tell apart). T3_TEST_OCCL_RECT_SCALAR=1: one corner at a
 * time (the reference) */
static int occl_rect_scalar = -1;
static inline bool sphere_box_rect(const float *m, float cx, float cy, float cz, float rad, float *rx0, float *ry0, float *rx1, float *ry1) {
  if (occl_rect_scalar < 0) occl_rect_scalar = getenv("T3_TEST_OCCL_RECT_SCALAR") != NULL;
  if (occl_rect_scalar) return sphere_box_rect_scalar(m, cx, cy, cz, rad, rx0, ry0, rx1, ry1);
  const float px0 = cx + -rad, px1 = cx + rad, py0 = cy + -rad, py1 = cy + rad, pz0 = cz + -rad, pz1 = cz + rad;
  /* lanes: corners (a, b) = (0,0) (1,0) (0,1) (1,1); the two halves d = 0 and d = 1 */
  const t3v4 X = { px0, px1, px0, px1 }, Y = { py0, py0, py1, py1 };
  const t3v4 sw = v4_set1(m[3]) * X + v4_set1(m[7]) * Y, sx_ = v4_set1(m[0]) * X + v4_set1(m[4]) * Y,
             sy_ = v4_set1(m[1]) * X + v4_set1(m[5]) * Y;
  const float zw[2] = { m[11] * pz0, m[11] * pz1 }, zx[2] = { m[8] * pz0, m[8] * pz1 }, zy[2] = { m[9] * pz0, m[9] * pz1 };
  t3v4 lo_x = v4_set1(1e30f), hi_x = v4_set1(-1e30f), lo_y = lo_x, hi_y = hi_x;
  for (int d = 0; d < 2; d++) {
    t3v4 w = sw + v4_set1(zw[d]) + v4_set1(m[15]);
    if (m4_bits(w <= v4_set1(1e-4f))) return false;
    t3v4 sx = (sx_ + v4_set1(zx[d]) + v4_set1(m[12])) / w, sy = (sy_ + v4_set1(zy[d]) + v4_set1(m[13])) / w;
    lo_x = v4_select(sx < lo_x, sx, lo_x), hi_x = v4_select(sx > hi_x, sx, hi_x);
    lo_y = v4_select(sy < lo_y, sy, lo_y), hi_y = v4_select(sy > hi_y, sy, hi_y);
  }
  float x0 = lo_x[0], x1 = hi_x[0], y0 = lo_y[0], y1 = hi_y[0];
  for (int k = 1; k < 4; k++) {
    x0 = lo_x[k] < x0 ? lo_x[k] : x0, x1 = hi_x[k] > x1 ? hi_x[k] : x1;
    y0 = lo_y[k] < y0 ? lo_y[k] : y0, y1 = hi_y[k] > y1 ? hi_y[k] : y1;
  }
  *rx0 = x0, *ry0 = y0, *rx1 = x1, *ry1 = y1;
  return true;
}
/* (test/test_occl_rect.c: the 4-wide rectangle against the corner-by-corner one; wrong: a control whose rectangle
 * leaves out its last corner) */
bool t3__sphere_box_rect_test(const float *m, const float c[4], float out[4], int mode);
bool t3__sphere_box_rect_test(const float *m, const float c[4], float out[4], int mode) {
  if (mode == 0) return sphere_box_rect_scalar(m, c[0], c[1], c[2], c[3], &out[0], &out[1], &out[2], &out[3]);
  bool ok = sphere_box_rect(m, c[0], c[1], c[2], c[3], &out[0], &out[1], &out[2], &out[3]);
  if (mode == 2 && ok) out[2] = nextafterf(out[2], 0);
  return ok;
}
/* a world sphere wholly behind what the occlusion depth holds (rad already grown by the depth's grow) */
static bool occl_sphere_hidden(const t3_occlusion *oc, float cx, float cy, float cz, float rad) {
  const float *m = oc->view_proj.e;
  float wc = m[3] * cx + m[7] * cy + m[11] * cz + m[15];
  if (wc - rad <= 0.5f) return false;   /* reaching the eye or behind it */
  float x0, y0, x1, y1;
  if (!sphere_box_rect(m, cx, cy, cz, rad, &x0, &y0, &x1, &y1)) return false;
  /* (a block over more than 16 x 16 texels is kept untested: few that large are hidden, and each costs its texels) */
  if ((x1 - x0) * (y1 - y0) * 0.25f * (float)oc->w * (float)oc->h > 256) return false;
  return occl_hidden(oc, x0, y0, x1, y1, wc - rad);
}
/* (t3__instance_runs: a block of instances the occlusion depth hides, for the camera that depth was drawn from) */
bool t3__occl_block_hidden(void *user, const t3_instanced_mesh *im, int idx, const float c[3], float rad);
static int ahead_block_answer(const t3_renderer *r, const t3_instanced_mesh *im, int idx, const float c[3], float rad);
bool t3__occl_block_hidden(void *user, const t3_instanced_mesh *im, int idx, const float c[3], float rad) {
  t3_renderer *r = user;
  const t3_occlusion *oc = r->occl;
  r->occl_tested++;
  int a = ahead_block_answer(r, im, idx, c, rad);
  bool h = a >= 0 ? a != 0 : occl_sphere_hidden(oc, c[0], c[1], c[2], rad + oc->grow);
  r->occl_culled += h;
  return h;
}
/* the spheres in view that the occlusion depth says are hidden: vis cleared (t3_renderer_set_occlusion); a plain mesh
 * whose sphere is not, tested again by its box */
static bool occl_box_on(void) {
  static int box = -1;
  if (box < 0) { const char *e = getenv("T3_TEST_OCCL_BOX"); box = !(e && *e == '0'); }
  return box;
}
/* sphere k's test by the occlusion depth oc (k in view): 0 not tested (it reaches the eye and no box test is made), 1
 * tested and seen, 2 tested and hidden; -1 when may_compute is false and its geometry's box is not computed yet (the
 * cull-ahead run computes nothing an object keeps) */
static int occl_verdict_of(const t3_occlusion *oc, const scene_flat *f, int k, const float sv[4], bool may_compute) {
  const float *m = oc->view_proj.e;
  bool box = occl_box_on();
  {
    float cx = sv[0], cy = sv[1], cz = sv[2], rad = sv[3] + oc->grow;
    /* the sphere's nearest depth along that camera's axis (a perspective clip w is the view depth) */
    float wc = m[3] * cx + m[7] * cy + m[11] * cz + m[15];
    float dist = wc;
    if (wc - rad <= 0.5f && !box) return 0;   /* reaching the eye or behind it */
    bool hidden = false;
    if (wc - rad > 0.5f) {
    /* the sphere's box corners in the depth's clip space: the rectangle they span */
    float x0, y0, x1, y1;
    hidden = sphere_box_rect(m, cx, cy, cz, rad, &x0, &y0, &x1, &y1) && occl_hidden(oc, x0, y0, x1, y1, dist - rad);
    }
    /* not hidden by its sphere: a large plain mesh by its box (an instanced mesh's instances have no one box). Only past
     * OCCL_BOX_RADIUS: a vertex program may move a mesh's vertices off its geometry (wind, a billboard turned to the eye,
     * a ripple), which the sphere's cube around them absorbs and a tight box would not; a mesh that large is ground or
     * buildings, and its box is still grown by a share of its size */
    if (!hidden && box && f->sobj && sv[3] >= OCCL_BOX_RADIUS) {
      const t3_object *o = f->obj[f->sobj[k]];
      const t3_geometry *g = f->geo[f->sobj[k]];
      if (o->type == T3_MESH && g && g == ((const t3_mesh *)o)->geometry) {
        if (!may_compute && !g->has_bounding_box) return -1;
        hidden = occl_box_hidden(oc, o, g, sv[3]);
      }
    }
    return hidden ? 2 : 1;
  }
}
static int occl_verdict(const t3_occlusion *oc, const scene_flat *f, int k, bool may_compute) {
  const float sv[4] = { f->cx[k], f->cy[k], f->cz[k], f->rad[k] };
  return occl_verdict_of(oc, f, k, sv, may_compute);
}
/* sphere k (in view) hidden by the occlusion depth? (vis[k] cleared, counted) */
static void occlude_one(t3_renderer *r, scene_flat *f, int k) {
  if (!f->vis[k]) return;
  int v = occl_verdict(r->occl, f, k, true);
  if (!v) return;
  r->occl_tested++;
  if (v == 2) { f->vis[k] = 0; r->occl_culled++; }
}
/* T3_TEST_OCCL_BULK=1: every sphere in view tested before the walk, as before (a reference): the walk tests only the
 * entries it reaches shown and on the camera's layers, the ones whose answer is read */
static bool occl_bulk(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_OCCL_BULK") != NULL;
  return v;
}
static void occlude_flat(t3_renderer *r, scene_flat *f) {
  for (int k = 0; k < f->ns; k++) occlude_one(r, f, k);
}

/* ── the camera's sphere tests made ahead (t3_renderer_cull_ahead) ──
 * A run on another thread walks the flattened scene as project_scene will (visible, on the camera's layers) and makes
 * the tests project_scene would make of the plain meshes it reaches: the frustum's, 4 spheres at a time as vis_lazy
 * makes them, and the occlusion depth's (occl_verdict). For the instanced meshes it reaches it makes the occlusion
 * tests of their blocks of instances (t3__instance_runs' blocks, computed again from the instances into its own
 * buffers): a table from a block's sphere to its answer, which t3__occl_block_hidden reads. Every answer is the same
 * function of the same values as the render's own test, so a render that reads them draws what it would have drawn.
 * Nothing the run reads may change while it runs: what would (the flattened scene refreshed or rebuilt, the scene
 * graph changed, the occlusion depth set again, an attribute freed, a render that builds lists) first waits for it
 * (t3__ahead_settle). A sphere refreshed after the run (its object moved) loses its answer; a change of the bounds,
 * the flattened list, the camera's frustum or the occlusion depth drops them all. Instanced meshes' own spheres are
 * left to the render: a shadow pass drawn meanwhile may take them again (inst_live). */
enum { AH_NONE, AH_OUT, AH_IN, AH_SEEN, AH_HIDDEN };
static int ahead_cancel;   /* set by the thread that renders: the run stops early */
static int ahead_ended;    /* set by the run as it returns (however it returns) */
static double ah_now_us(void);
/* the run's own copy of an InstancedMesh's blocks' spheres (in its space), kept while its instances are the same */
struct ah_mesh { const t3_instanced_mesh *tag;   /* the slot's mesh, claimed once (never given back) */
                 /* this run's answers (gen: the run they are of; 0 while written): the blocks' world spheres and super-blocks
                  * as t3__iblk_world makes them, and each one's answer (0 none, 1 seen, 2 hidden) */
                 uint32_t gen; int nb; float *W; int wcap; uint8_t *v; int vcap;
                 const t3_instanced_mesh *im; uint32_t attr, ver, bounds; int n; const t3_geometry *g; float *loc; int cap; };
static struct {
  bool done;   /* the run ended and was waited for: its answers may be read */
  t3_renderer *r;
  t3_object *root;
  const t3_camera *cam;
  uint32_t layers;
  t3_frustum fr;
  bool occl_on;
  const t3_occlusion *occl_ptr;
  t3_occlusion occ;
  uint32_t occl_gen, flat_gen, bounds_epoch, graph_epoch;
  bool irflat, control;
  uint8_t *ans; int ans_n, ans_cap;            /* per sphere of the flattened scene */
  float *sv;                                   /* each sphere as the run read it (4 a sphere) */
  uint32_t *wv;                                /* and its object's world version then */
  uint32_t run_gen;                            /* names this run's answers in the meshes' slots */
  float *scr; int scr_cap;                     /* a mesh's blocks, the run's own */
  struct ah_mesh *meshes; int mesh_cap;        /* (open addressing by the mesh's address; a power of two) */
  unsigned finished, run_us, cancels, abandons;
  bool abandoned;   /* a render went on without the run (ahead_settle_slow): none of its answers are read */
  double t_begin, t_run;   /* (T3_CULL_AHEAD_TRACE: when the run was set up and when it began) */
  t3_cull_wait_fn wait; t3_cull_for_fn pfor; void *user;
  int *items; int items_cap;                   /* the entries the run's walk reached, tested in parts */
  unsigned answered, used, blocks, blocks_used, drops;
} ahead;

static double ah_now_us(void);
/* A render that builds lists comes to a run still going: it stops the run and waits for it at most AH_GRACE_US (50 us) (its parts
 * leave at their next entry; what they answered stands, the render tests the rest). A run whose thread does not get to
 * stop in that time (its thread not on a CPU: more threads than the machine gives the program) is left to end on its
 * own: the render reads none of its answers, and the next wait that must not let it run on (a change of the scene graph,
 * the flattened scene made again, the occlusion depth set again, an attribute freed, the next run) waits for it. */
#define AH_GRACE_US 50.0
static void ahead_settle_slow(const char *why) {
  if (!t3__ahead_pending) return;
  bool render = !strcmp(why, "view_lists");
  if (render && ahead.abandoned) return;   /* (left to end on its own already: this render tests everything too) */
  if (render && !__atomic_load_n(&ahead_ended, __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&ahead_cancel, 1, __ATOMIC_RELAXED);
    double t0 = ah_now_us();
    while (!__atomic_load_n(&ahead_ended, __ATOMIC_ACQUIRE) && ah_now_us() - t0 < AH_GRACE_US) {}
    if (!__atomic_load_n(&ahead_ended, __ATOMIC_ACQUIRE)) {
      ahead.abandoned = true;
      ahead.done = false;
      ahead.abandons++;
      return;
    }
  }
  static int tr = -1;   /* T3_CULL_AHEAD_TRACE=1: what waited for each run, and how far it had got */
  if (tr < 0) tr = getenv("T3_CULL_AHEAD_TRACE") != NULL;
  if (tr) fprintf(stderr, "cull_ahead: %s waits %.0f us after the start, the run began %.0f us after it (answered %u so far)\n", why,
                  ah_now_us() - ahead.t_begin, ahead.t_run ? ahead.t_run - ahead.t_begin : -1.0, __atomic_load_n(&ahead.answered, __ATOMIC_RELAXED));
  t3__ahead_pending = 0;
  /* (a run still going stops at its next entry: what it answered stands, the render tests the rest) */
  __atomic_store_n(&ahead_cancel, 1, __ATOMIC_RELAXED);
  ahead.wait(ahead.user);
  ahead.done = !ahead.abandoned;
}

/* the run: sphere k of entry e, tested as vis_lazy and occlude_one test it, from one copy of its block: the values and
 * the object's world version are kept with the answer, and the render reads the answer only when its sphere is those
 * values to the bit and the object has not moved (a shadow pass may take an instanced mesh's sphere again meanwhile,
 * inst_live; something may move an object and the flattened scene refresh its sphere) */
static void ah_sphere(const scene_flat *f, int e, int k, const t3_plane *pl, const t3_occlusion *oc) {
  ahead.wv[k] = __atomic_load_n(&f->obj[e]->_world_version, __ATOMIC_ACQUIRE);
  int i = k & ~3;
  float X[4], Y[4], Z[4], R[4];
  for (int q = 0; q < 4; q++) X[q] = f->cx[i + q], Y[q] = f->cy[i + q], Z[q] = f->cz[i + q], R[q] = f->rad[i + q];
  unsigned rej = block_rejected4(X, Y, Z, R, pl);
  int q = k & 3;
  float *sv = ahead.sv + 4 * (size_t)k;
  sv[0] = X[q], sv[1] = Y[q], sv[2] = Z[q], sv[3] = R[q];
  uint8_t a;
  if (rej >> q & 1) a = AH_OUT;
  else if (!oc) a = AH_IN;
  else {
    int v = occl_verdict_of(oc, f, k, sv, false);
    a = v < 0 ? AH_NONE : v == 0 ? AH_IN : v == 1 ? AH_SEEN : AH_HIDDEN;
  }
  if (a == AH_SEEN && ahead.control) a = AH_HIDDEN;   /* (T3_TEST_CULL_AHEAD_WRONG=1: a control that must draw less) */
  ahead.ans[k] = a;
  if (a != AH_NONE) __atomic_fetch_add(&ahead.answered, 1, __ATOMIC_RELAXED);
}
/* the run: an instanced mesh's blocks, as t3__instance_runs will ask about them (every block it may ask about) */
static void ah_instanced(const scene_flat *f, int i, const t3_occlusion *oc) {
  const t3_instanced_mesh *im = (const t3_instanced_mesh *)f->obj[i];
  const t3_object *o = &im->mesh.base;
  const t3_geometry *g = im->mesh.geometry;
  if (!o->frustum_culled || im->_isph_fixed || !im->instance_matrix || !g || !g->has_bounding_sphere || g->bounding_sphere.radius < 0) return;
  int n = im->count < im->instance_matrix->count ? im->count : im->instance_matrix->count;
  if (n < 2 || t3__iblock_size(n) == 1) return;
  int B = t3__iblock_size(n), nb = (n + B - 1) / B, need = t3__iblk_world_floats(nb);
  /* the blocks in the mesh's space: the run's kept copy while the instances, count, geometry and bounds are the same */
  if (!ahead.mesh_cap) return;
  uint32_t mm = (uint32_t)ahead.mesh_cap - 1, h = (uint32_t)((uintptr_t)im >> 4) * 0x9E3779B1u & mm;
  struct ah_mesh *e = NULL;
  for (int t = 0; t < 16 && !e; t++, h = (h + 1) & mm) {
    const t3_instanced_mesh *got = __atomic_load_n(&ahead.meshes[h].tag, __ATOMIC_ACQUIRE), *none = NULL;
    if (got == im || (!got && __atomic_compare_exchange_n(&ahead.meshes[h].tag, &none, im, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) ||
        none == im)
      e = &ahead.meshes[h];
  }
  if (!e) return;   /* (a full neighbourhood: left to the render) */
  if (e->im != im || e->attr != im->instance_matrix->id || e->ver != im->instance_matrix->version || e->n != n || e->g != g ||
      e->bounds != t3__bounds_epoch || !e->loc) {
    if (e->cap < nb * 4) {
      free(e->loc);
      e->cap = nb * 4;
      e->loc = malloc(sizeof(float) * (size_t)e->cap);
      if (!e->loc) { e->cap = 0; e->im = NULL; return; }
    }
    e->im = im, e->attr = im->instance_matrix->id, e->ver = im->instance_matrix->version, e->n = n, e->g = g, e->bounds = t3__bounds_epoch;
    t3__iblk_local(im, g, n, e->loc);
  }
  __atomic_store_n(&e->gen, 0, __ATOMIC_RELAXED);
  if (e->wcap < need) {
    free(e->W);
    e->wcap = need;
    e->W = malloc(sizeof(float) * (size_t)need);
    if (!e->W) { e->wcap = 0; return; }
  }
  int nv = nb + (nb + T3__IRUNS_SUPER - 1) / T3__IRUNS_SUPER;
  if (e->vcap < nv) {
    free(e->v);
    e->vcap = nv;
    e->v = malloc((size_t)nv);
    if (!e->v) { e->vcap = 0; return; }
  }
  memset(e->v, 0, (size_t)nv);
  e->nb = nb;
  float *W = e->W;
  t3__iblk_world(o, e->loc, nb, W);
  const float *S = W + 4 * nb;
  const t3_plane *pl = ahead.fr.planes;
  bool sup = !ahead.irflat && nb > T3__IRUNS_SUPER;
  for (int b = 0; b < nb; b++) {
    if (sup && b % T3__IRUNS_SUPER == 0) {
      const float *u = S + 4 * (b / T3__IRUNS_SUPER);
      bool out = false;
      for (int p = 0; p < 6 && !out; p++)
        out = pl[p].normal.x * u[0] + pl[p].normal.y * u[1] + pl[p].normal.z * u[2] + pl[p].constant < -u[3];
      if (out) { b += T3__IRUNS_SUPER - 1; continue; }
      __atomic_fetch_add(&ahead.blocks, 1, __ATOMIC_RELAXED);
      int v = occl_sphere_hidden(oc, u[0], u[1], u[2], u[3] + oc->grow) ? 2 : 1;
      e->v[nb + b / T3__IRUNS_SUPER] = (uint8_t)v;
      if (v == 2) { b += T3__IRUNS_SUPER - 1; continue; }
    }
    const float *w = W + 4 * b;
    t3_sphere s = { t3_v3(w[0], w[1], w[2]), w[3] * T3__IRUNS_GROW };
    if (!t3_frustum_intersects_sphere(&ahead.fr, s)) continue;
    __atomic_fetch_add(&ahead.blocks, 1, __ATOMIC_RELAXED);
    e->v[b] = (uint8_t)(occl_sphere_hidden(oc, w[0], w[1], w[2], s.radius + oc->grow) || ahead.control ? 2 : 1);   /* (the control: hidden) */
  }
  __atomic_store_n(&e->gen, ahead.run_gen, __ATOMIC_RELEASE);
}
/* the slot of mesh im in the run's mesh table, or NULL */
static struct ah_mesh *ah_mesh_of(const t3_instanced_mesh *im) {
  if (!ahead.mesh_cap) return NULL;
  uint32_t mm = (uint32_t)ahead.mesh_cap - 1, h = (uint32_t)((uintptr_t)im >> 4) * 0x9E3779B1u & mm;
  for (int t = 0; t < 16; t++, h = (h + 1) & mm) {
    if (ahead.meshes[h].tag == im) return &ahead.meshes[h];
    if (!ahead.meshes[h].tag) return NULL;
  }
  return NULL;
}


bool t3_renderer_cull_ahead(t3_renderer *r, t3_scene *scene, t3_camera *cam, t3_cull_wait_fn wait, t3_cull_for_fn pfor, void *user) {
  t3__ahead_settle();
  ahead.done = false;
  ahead.r = NULL;
  if (!r || !scene || !cam || !wait || cam->base.type == T3_ARRAY_CAMERA || cull_eager() || occl_bulk()) return false;
  /* the camera's world as the render's view_camera brings it, then the flattened scene as the render will find it */
  if (!cam->base.parent) t3_object_update_matrix_world(cam, false);
  scene_flat *f = flatten_scene(&scene->base);
  if (!f->spheres_valid || !f->ns) return false;
  t3_mat4 ps;
  t3_mat4_multiply(&ps, &cam->projection_matrix, &cam->matrix_world_inverse);
  t3_frustum_from_matrix(&ahead.fr, &ps);
  ahead.occl_on = r->occl && r->occl->depth && r->occl->camera == cam;
  ahead.occl_ptr = ahead.occl_on ? r->occl : NULL;
  if (ahead.occl_on) ahead.occ = *r->occl;
  ahead.occl_gen = occl_gen;
  ahead.flat_gen = t3__flat_gen, ahead.bounds_epoch = t3__bounds_epoch, ahead.graph_epoch = t3__graph_epoch;
  /* (the settings read once, here: the run reads only their kept values) */
  (void)occl_box_on(), (void)occl_pyr_off();
  if (occl_rect_scalar < 0) occl_rect_scalar = getenv("T3_TEST_OCCL_RECT_SCALAR") != NULL;
  ahead.irflat = getenv("T3_TEST_IRUNS_FLAT") != NULL || t3__instance_runs_mode() != 1;
  ahead.control = getenv("T3_TEST_CULL_AHEAD_WRONG") != NULL;
  int n = f->ns + 4;
  if (ahead.ans_cap < n) {
    free(ahead.ans), free(ahead.sv), free(ahead.wv);
    ahead.ans_cap = n + n / 4;
    ahead.ans = malloc((size_t)ahead.ans_cap);
    ahead.sv = malloc((size_t)ahead.ans_cap * 4 * sizeof(float));
    ahead.wv = malloc((size_t)ahead.ans_cap * sizeof(uint32_t));
    T3_CHECK_ALLOC(ahead.ans); T3_CHECK_ALLOC(ahead.sv); T3_CHECK_ALLOC(ahead.wv);
  }
  memset(ahead.ans, 0, (size_t)n);
  ahead.ans_n = n;
  if (++ahead.run_gen == 0) ahead.run_gen = 1;
  ahead.answered = ahead.used = ahead.blocks = ahead.blocks_used = 0;
  ahead.r = r, ahead.root = &scene->base, ahead.cam = cam, ahead.layers = cam->base.layers;
  ahead_cancel = 0;
  ahead_ended = 0;
  ahead.abandoned = false;
  ahead.finished = 0;
  /* the occlusion depth's pyramids made here, on the thread that renders: the run and the render only read them
   * (occl_pyramid makes them on first use) */
  if (ahead.occl_on) (void)occl_pyramid(&ahead.occ);
  ahead.wait = wait, ahead.pfor = pfor, ahead.user = user;
  ahead.t_begin = ah_now_us(), ahead.t_run = 0;
  if (ahead.items_cap < f->n) {
    free(ahead.items);
    ahead.items_cap = f->n + f->n / 4;
    ahead.items = malloc(sizeof(int) * (size_t)ahead.items_cap);
    T3_CHECK_ALLOC(ahead.items);
  }
  if (!ahead.meshes) {
    ahead.mesh_cap = 4096;
    ahead.meshes = calloc((size_t)ahead.mesh_cap, sizeof *ahead.meshes);
    T3_CHECK_ALLOC(ahead.meshes);
  }
  t3__ahead_settle_fn = ahead_settle_slow;
  t3__ahead_pending = 1;
  return true;
}

void t3_renderer_cull_ahead_finish(t3_renderer *r) { (void)r; t3__ahead_settle(); }
static double ah_now_us(void) {   /* (the stats' and trace's time only) */
#ifdef CLOCK_MONOTONIC
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
#else
  /* a strict C99 build without POSIX clocks: clock() is this process's CPU time, not wall time, so run_us there counts
   * the run's threads' CPU (summed over the parts), not how long the run took */
  return (double)clock() * 1e6 / CLOCKS_PER_SEC;
#endif
}
/* the run's tests of listed entries [b, e) (any thread) */
static void ah_part(int b, int e, void *ctx) {
  (void)ctx;
  const scene_flat *f = &g_flat;
  const t3_plane *pl = ahead.fr.planes;
  const t3_occlusion *oc = ahead.occl_on ? &ahead.occ : NULL;
  for (int j = b; j < e; j++) {
    if (__atomic_load_n(&ahead_cancel, __ATOMIC_RELAXED)) return;
    int i = ahead.items[j], k = f->sph[i];
    ah_sphere(f, i, k, pl, oc);
    /* (an instanced mesh's blocks when its sphere, as the run read it, is in view and not hidden: else the render asks
     * about none of them, or one taken again since, which the render then tests itself) */
    if (f->qof[i] >= 0 && oc && !ahead.irflat && (ahead.ans[k] == AH_SEEN || ahead.ans[k] == AH_IN)) ah_instanced(f, i, oc);
  }
}
static void ahead_run(t3_renderer *r);
void t3_renderer_cull_ahead_run(t3_renderer *r) {
  ahead_run(r);
  __atomic_store_n(&ahead_ended, 1, __ATOMIC_RELEASE);
}
static void ahead_run(t3_renderer *r) {
  if (!t3__ahead_pending || ahead.r != r || __atomic_load_n(&ahead_cancel, __ATOMIC_RELAXED)) return;
  double t0 = ah_now_us();
  ahead.t_run = t0;
  const scene_flat *f = &g_flat;
  uint32_t lay = ahead.layers;
  ahead.finished = 0;
  /* the walk, as project_scene's: the entries it reaches shown with a sphere of their geometry */
  int n = 0;
  for (int i = 0; i < f->n;) {
    if (f->inert[i]) { i = f->end[i]; continue; }
    const t3_object *o = f->obj[i];
    if (!o->visible) { i = f->end[i]; continue; }
    if ((o->layers & lay) && f->sph[i] >= 0 && ((const t3_mesh *)o)->geometry == f->geo[i]) ahead.items[n++] = i;
    i++;
  }
  /* then their tests, in parts on the embedder's threads */
  if (ahead.pfor && n > 64) ahead.pfor(n, 32, ah_part, NULL, ahead.user);
  else ah_part(0, n, NULL);
  if (__atomic_load_n(&ahead_cancel, __ATOMIC_RELAXED)) ahead.cancels++;
  else ahead.finished = 1;
  ahead.run_us = (unsigned)(ah_now_us() - t0);
}

void t3_renderer_cull_ahead_stats(const t3_renderer *r, unsigned out[8]) {
  bool mine = r && ahead.r == r;
  out[0] = mine ? ahead.answered : 0, out[1] = mine ? ahead.used : 0, out[2] = mine ? ahead.blocks : 0;
  out[3] = mine ? ahead.blocks_used : 0, out[4] = ahead.drops;
  out[5] = mine ? ahead.finished : 0, out[6] = mine ? ahead.run_us : 0, out[7] = ahead.cancels + ahead.abandons;
}

static bool ahead_same_sphere(const scene_flat *f, int k) {
  const float *sv = ahead.sv + 4 * (size_t)k, v[4] = { f->cx[k], f->cy[k], f->cz[k], f->rad[k] };
  return !memcmp(sv, v, sizeof v);
}
/* the run's answers, for a render of r through its camera with this occlusion (occl: project_scene's) */
static bool ahead_usable(const t3_renderer *r, const t3_object *root, bool occl) {
  if (!ahead.done || ahead.r != r || ahead.root != root || ahead.cam != r->camera) return false;
  if (ahead.flat_gen != t3__flat_gen || ahead.bounds_epoch != t3__bounds_epoch || ahead.graph_epoch != t3__graph_epoch ||
      occl != ahead.occl_on || (occl && (r->occl != ahead.occl_ptr || occl_gen != ahead.occl_gen)) ||
      memcmp(&ahead.fr, &r->frustum, sizeof ahead.fr)) {
    ahead.done = false;
    ahead.drops++;
    return false;
  }
  return true;
}
static int ahead_block_answer(const t3_renderer *r, const t3_instanced_mesh *im, int idx, const float c[3], float rad) {
  if (!ahead.done || ahead.r != r || !ahead.occl_on || r->occl != ahead.occl_ptr || occl_gen != ahead.occl_gen ||
      r->camera != ahead.cam)
    return -1;
  static const t3_instanced_mesh *last_im;   /* (a mesh's blocks are asked about one after another) */
  static struct ah_mesh *last_e;
  static uint32_t last_gen;
  struct ah_mesh *e = last_im == im && last_gen == ahead.run_gen ? last_e : ah_mesh_of(im);
  last_im = im, last_e = e, last_gen = ahead.run_gen;
  if (!e || e->gen != ahead.run_gen || idx < 0) return -1;
  int nb = e->nb, nv = nb + (nb + T3__IRUNS_SUPER - 1) / T3__IRUNS_SUPER;
  if (idx >= nv || !e->v[idx]) return -1;
  /* the very sphere the run tested: a block's grown as the render grows it, a super-block's as it is */
  const float *w = idx < nb ? e->W + 4 * idx : e->W + 4 * nb + 4 * (idx - nb);
  float wr = idx < nb ? w[3] * T3__IRUNS_GROW : w[3];
  if (memcmp(w, c, 3 * sizeof(float)) || memcmp(&wr, &rad, sizeof(float))) return -1;
  ahead.blocks_used++;
  return e->v[idx] == 2;
}

static void project_scene(t3_renderer *r, t3_object *root, uint32_t camera_layers) {
  scene_flat *f = flatten_scene(root);
  bool batched = f->spheres_valid;
  bool occl = batched && r->occl && r->occl->depth && r->occl->camera == r->camera;
  /* the cull-ahead run's answers for this camera: read in place of the tests (the same answers) */
  bool ah = batched && ahead_usable(r, root, occl);
  if (batched) {
    cull_lazy(f, &r->frustum, false);
    /* (the bulk occlusion reference reads every sphere's answer: every block tested first) */
    if (occl && occl_bulk()) for (int k = 0; k < f->ns; k += 4) vis_lazy(f, k, false);
  }
  if (occl && occl_bulk()) { occlude_flat(r, f); occl = false; }
  for (int i = 0; i < f->n;) {
    if (f->inert[i]) { i = f->end[i]; continue; }
    t3_object *o = f->obj[i];
    if (!o->visible) { i = f->end[i]; continue; }
    /* object.layers.test(camera.layers): this object only; its children
     * are still projected, as three.js's projectObject */
    if (!(o->layers & camera_layers)) { i++; continue; }
    int k = f->sph[i];
    uint8_t a;
    if (ah && k >= 0 && (a = ahead.ans[k]) != AH_NONE && f->qof[i] < 0 && ((t3_mesh *)o)->geometry == f->geo[i] &&
        ahead.wv[k] == o->_world_version && ahead_same_sphere(f, k)) {
      int in_frustum = a != AH_OUT;
      if (occl && a >= AH_SEEN) {
        r->occl_tested++;
        if (a == AH_HIDDEN) r->occl_culled++, in_frustum = 0;
      }
      ahead.used++;
      project_one(r, o, in_frustum);
      i++;
      continue;
    }
    /* an instanced mesh: its answer when its sphere is still the one the run tested (inst_live may take it again first) */
    if (ah && k >= 0 && ahead.ans[k] != AH_NONE && f->qof[i] >= 0 && !f->iscal[i] && ((t3_mesh *)o)->geometry == f->geo[i]) {
      /* (its sphere taken again just now: the scalar test, as the walk below makes it then) */
      if (inst_live(f, i, 1) < 0) { project_one(r, o, -1); i++; continue; }
    }
    if (ah && k >= 0 && ahead.ans[k] != AH_NONE && f->qof[i] >= 0 && !f->iscal[i] && ((t3_mesh *)o)->geometry == f->geo[i] &&
        ahead_same_sphere(f, k)) {
      a = ahead.ans[k];
      int in_frustum = a != AH_OUT;
      if (occl && a >= AH_SEEN) {
        r->occl_tested++;
        if (a == AH_HIDDEN) r->occl_culled++, in_frustum = 0;
      }
      ahead.used++;
      project_one(r, o, in_frustum);
      i++;
      continue;
    }
    int in_frustum = batched && k >= 0 && ((t3_mesh *)o)->geometry == f->geo[i] && !f->iscal[i] ? vis_lazy(f, k, false) : -1;
    if (in_frustum >= 0) in_frustum = inst_live(f, i, in_frustum);
    if (in_frustum > 0 && occl) { occlude_one(r, f, k); in_frustum = f->vis[k]; }
    project_one(r, o, in_frustum);
    i++;
  }
}

/* the scene's lights alone, as project_scene finds them (visible, on the camera's layers; a hidden parent hides them) */
static void project_lights(t3_renderer *r, t3_object *root, uint32_t camera_layers) {
  scene_flat *f = flatten_scene(root);
  for (int i = 0; i < f->n;) {
    if (f->inert[i]) { i = f->end[i]; continue; }
    t3_object *o = f->obj[i];
    if (!o->visible) { i = f->end[i]; continue; }
    if ((o->layers & camera_layers) && (o->type == T3_AMBIENT_LIGHT || o->type == T3_HEMISPHERE_LIGHT || o->type == T3_DIRECTIONAL_LIGHT ||
                                        o->type == T3_POINT_LIGHT || o->type == T3_SPOT_LIGHT))
      project_one(r, o, -1);
    i++;
  }
}

/* r187 RenderList painterSortStable: groupOrder, renderOrder, z, id */
static int painter_sort(const void *pa, const void *pb) {
  const render_item *a = pa, *b = pb;
  if (a->render_order != b->render_order) return a->render_order - b->render_order;
  if (a->z != b->z) return a->z < b->z ? -1 : 1;
  return a->object->id < b->object->id ? -1 : a->object->id > b->object->id;
}

/* reversePainterSortStable: groupOrder, renderOrder, z (far first), id */
static int reverse_painter_sort(const void *pa, const void *pb) {
  const render_item *a = pa, *b = pb;
  if (a->render_order != b->render_order) return a->render_order - b->render_order;
  if (a->z != b->z) return b->z < a->z ? -1 : 1;
  return a->object->id < b->object->id ? -1 : a->object->id > b->object->id;
}

/* ── auto-instancing ─────────────────────────────────────────────── */
/* r187's instanced program transforms the normal by mat3(instanceMatrix)
 * divided by the squared column lengths (transformNormal): exact for
 * rotation x any axis scale, wrong under shear, so only shear-free,
 * non-mirrored world matrices are batched. */
T3_HOT static bool batchable_matrix(const t3_mat4 *m) {
  const float *e = m->e;
#define D3(a, b) (e[a] * e[b] + e[(a) + 1] * e[(b) + 1] + e[(a) + 2] * e[(b) + 2])
  float l0 = D3(0, 0), l1 = D3(4, 4), l2 = D3(8, 8), d01 = D3(0, 4), d02 = D3(0, 8), d12 = D3(4, 8);
#undef D3
  const float tol = 1e-6f;
  if (d01 * d01 > tol * l0 * l1 || d02 * d02 > tol * l0 * l2 || d12 * d12 > tol * l1 * l2) return false;
  /* (c0 x c1) . c2 > 0: not mirrored */
  return (e[1] * e[6] - e[2] * e[5]) * e[8] + (e[2] * e[4] - e[0] * e[6]) * e[9] + (e[0] * e[5] - e[1] * e[4]) * e[10] > 0;
}

/* One interleaved instance record: the world matrix, then the color (rgb +
 * pad). A separate tightly packed color buffer cost ~0.5 us per frame more
 * in Chromium's GPU process on a three-mesh scene. */
#define INST_FLOATS 20
#define INST_STRIDE (INST_FLOATS * 4)

static void batch_reserve(t3_renderer *r, int n) {
  if (r->inst_n + n <= r->inst_cap) return;
  while (r->inst_cap < r->inst_n + n) r->inst_cap = r->inst_cap ? r->inst_cap * 2 : 1024;
  r->inst = realloc(r->inst, (size_t)r->inst_cap * INST_FLOATS * sizeof(float));
  T3_CHECK_ALLOC(r->inst);
}

static uint32_t batch_hash(t3_material *m, const t3_geometry *g, const t3_group *grp, int ro) {
  uintptr_t h = (uintptr_t)m * 0x9E3779B1u;   /* a batch shares one material */
  h ^= (uintptr_t)g * 0x85EBCA77u;
  h ^= (uintptr_t)grp * 0xC2B2AE3Du;
  h ^= (uintptr_t)(unsigned)ro * 0x27D4EB2Fu;
  return (uint32_t)(h ^ (h >> 15) ^ (h >> 7));
}

static void batch_table_reset(t3_renderer *r, int expect) {
  int cap = 64;
  while (cap < 4 * expect) cap <<= 1;
  if (cap != r->hcap) {
    r->hcap = cap;
    r->htab = realloc(r->htab, (size_t)cap * sizeof *r->htab);
    T3_CHECK_ALLOC(r->htab);
  }
  memset(r->htab, 0xff, (size_t)r->hcap * sizeof *r->htab);
  r->batch_n = 0;
  r->m_n = 0;
}

static void batch_rehash(t3_renderer *r) {
  r->hcap *= 2;
  r->htab = realloc(r->htab, (size_t)r->hcap * sizeof *r->htab);
  T3_CHECK_ALLOC(r->htab);
  memset(r->htab, 0xff, (size_t)r->hcap * sizeof *r->htab);
  for (int i = 0; i < r->batch_n; i++) {
    struct batch_entry *e = &r->batches[i];
    uint32_t h = batch_hash(e->material, e->geometry, e->group, e->render_order) & (uint32_t)(r->hcap - 1);
    while (r->htab[h] >= 0) h = (h + 1) & (uint32_t)(r->hcap - 1);
    r->htab[h] = i;
  }
}

/* Add a batchable opaque mesh to the batch for its (material, geometry,
 * group, renderOrder). */
static void batch_add(t3_renderer *r, t3_object *o, t3_geometry *g, t3_material *m, const t3_group *grp) {
  if (r->m_n == r->m_cap) {
    r->m_cap = r->m_cap ? r->m_cap * 2 : 1024;
    r->mobj = realloc(r->mobj, (size_t)r->m_cap * sizeof *r->mobj);
    r->mnext = realloc(r->mnext, (size_t)r->m_cap * sizeof *r->mnext);
    T3_CHECK_ALLOC(r->mobj); T3_CHECK_ALLOC(r->mnext);
  }
  int mi = r->m_n++;
  r->mobj[mi] = o;
  r->mnext[mi] = -1;
  uint32_t mask = (uint32_t)(r->hcap - 1), h = batch_hash(m, g, grp, o->render_order) & mask;
  for (;;) {
    int bi = r->htab[h];
    if (bi < 0) break;
    struct batch_entry *e = &r->batches[bi];
    if (e->geometry == g && e->group == grp && e->render_order == o->render_order &&
        e->receive_shadow == o->receive_shadow &&
        e->material == m) {
      r->mnext[e->tail] = mi;
      e->tail = mi;
      e->count++;
      return;
    }
    h = (h + 1) & mask;
  }
  if (r->batch_n == r->batch_cap) {
    r->batch_cap = r->batch_cap ? r->batch_cap * 2 : 64;
    r->batches = realloc(r->batches, (size_t)r->batch_cap * sizeof *r->batches);
    T3_CHECK_ALLOC(r->batches);
  }
  struct batch_entry *e = &r->batches[r->batch_n];
  e->material = m; e->geometry = g; e->group = grp; e->render_order = o->render_order;
  e->receive_shadow = o->receive_shadow;
  e->head = e->tail = mi;
  e->count = 1;
  r->htab[h] = r->batch_n++;
  if (2 * r->batch_n > r->hcap) batch_rehash(r);
}

/* Turn the batch table into render items: a single member becomes an
 * ordinary item; two or more become one instanced item whose world matrices
 * go to the instance buffer. Instance order is scene order, which cannot
 * change an opaque depth-tested result; a batch sorts by its first member's
 * z. */
/* Upload n floats per instance to vbo unless they equal last frame's (then
 * the buffer already holds them). */
static void upload_if_changed(GLuint *vbo, const float *data, int n_floats, float **prev, int *prev_n, int *prev_cap) {
  if (*prev && *prev_n == n_floats && !memcmp(*prev, data, (size_t)n_floats * sizeof(float))) return;
  if (!*vbo) glGenBuffers(1, vbo);
  glBindBuffer(GL_ARRAY_BUFFER, *vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n_floats * 4, data, GL_DYNAMIC_DRAW);
  if (*prev_cap < n_floats) {
    *prev_cap = n_floats;
    *prev = realloc(*prev, (size_t)n_floats * sizeof(float));
    T3_CHECK_ALLOC(*prev);
  }
  memcpy(*prev, data, (size_t)n_floats * sizeof(float));
  *prev_n = n_floats;
}

static void finish_batches(t3_renderer *r) {
  if (!r->inst_keep) r->inst_n = 0;
  for (int bi = 0; bi < r->batch_n; bi++) {
    struct batch_entry *e = &r->batches[bi];
    t3_object *first = r->mobj[e->head];
    render_item it = { first, e->geometry, e->material, e->group, item_z(r, first, e->geometry, true), e->render_order, 0, 0 };
    if (e->count == 1) {
      /* a lone mesh: an instanced draw of one costs more than a plain draw */
      list_push(&r->opaque, it);
      continue;
    }
    /* a batch of meshes sharing geometry and material is one draw of
     * r187's instanced program, their world matrices the instance attribute;
     * a frame where nothing moved re-uses the instance buffer untouched */
    it.batch_count = e->count;
    it.batch_offset = r->inst_n;
    batch_reserve(r, e->count);
    float *dst = r->inst + (size_t)r->inst_n * INST_FLOATS;
    for (int k = e->head; k >= 0; k = r->mnext[k], dst += INST_FLOATS) {
      memcpy(dst, r->mobj[k]->matrix_world.e, 16 * sizeof(float));
      dst[16] = dst[17] = dst[18] = 1; dst[19] = 0;
    }
    r->inst_n += e->count;
    list_push(&r->opaque, it);
  }
  if (r->inst_n && !r->inst_keep)
    if (!r->wgpu) upload_if_changed(&r->inst_vbo, r->inst, r->inst_n * INST_FLOATS, &r->prev_inst, &r->prev_inst_n, &r->prev_cap);
}

static void use_batch_geometry(t3_renderer *r, t3_object *o, t3_geometry *g, int offset) {

  use_geometry_bind(r, o, g, false); /* creates / refreshes the plain VAO and buffers */
  geometry_gl *gg = g->_gl;
  GLuint *vao = &gg->batch_vao;
  int *off = &gg->batch_off;
  uint64_t *buf = &gg->batch_buf;
  /* keyed by renderer too: a destroyed renderer's buffer name can come back */
  GLuint vbo = r->batch_vbo ? r->batch_vbo : r->inst_vbo;
  uint64_t key = (uint64_t)r->serial << 32 | vbo;
  if (!*vao) {
    *vao = build_vao(r, g, NULL);
    for (int c = 0; c < 4; c++) {
      glEnableVertexAttribArray(A_INSTANCE_MATRIX + c);
      glVertexAttribDivisor(A_INSTANCE_MATRIX + c, 1);
    }
    *off = -1;
  }
  bind_vao(r, *vao);
  /* The pointers are VAO state and the buffers keep their names across
   * re-uploads, so a batch at the same offset as last time needs none. */
  if (*off != offset || *buf != key) {
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    intptr_t base = (intptr_t)offset * INST_STRIDE;
    for (int c = 0; c < 4; c++)
      glVertexAttribPointer(A_INSTANCE_MATRIX + c, 4, GL_FLOAT, GL_FALSE, INST_STRIDE, (void *)(base + c * 16));
    *off = offset;
    *buf = key;
  }
}

/* LightShadow.updateMatrices (and SpotLightShadow's): a directional or spot
 * light's shadow camera and matrix (point lights: renderer_gen.inc) */
static void shadow_update_matrices(t3_renderer *r, t3_light *l) {
  t3_light_shadow *sh = l->shadow;
  t3_camera *c = sh->camera;
  t3_vec3 lp = t3_mat4_get_position(&l->base.matrix_world);
  if (l->base.type == T3_SPOT_LIGHT) {
    float fov = 180.0f / 3.14159265358979f * 2 * l->angle * sh->focus;
    float aspect = (float)sh->map_width / sh->map_height, far = l->distance ? l->distance : c->far;
    if (fov != c->fov || aspect != c->aspect || far != c->far) {
      c->fov = fov; c->aspect = aspect; c->far = far;
      t3_camera_update_projection_matrix(c);
    }
  }
  t3_vec3 tp = t3_mat4_get_position(&l->target->matrix_world);
  c->base.position = lp;
  t3_object_look_at(c, tp.x, tp.y, tp.z);
  t3_object_update_matrix_world(c, false);
  t3_mat4 bias = { { 0.5f, 0, 0, 0, 0, 0.5f, 0, 0, 0, 0, 0.5f, 0, 0.5f, 0.5f, 0.5f, 1 } }, tmp;
  t3_mat4_multiply(&tmp, &bias, &c->projection_matrix);
  t3_mat4_multiply(&sh->matrix, &tmp, &c->matrix_world_inverse);
  /* a reversed camera's z: 1 - z (LightShadow.updateMatrices with reversedDepth) */
  if (r->reversed_depth && !r->forward_shadows) for (int k = 0; k < 4; k++) sh->matrix.e[k * 4 + 2] = sh->matrix.e[k * 4 + 3] - sh->matrix.e[k * 4 + 2];
  t3_mat4_multiply(&r->shadow_proj_screen, &c->projection_matrix, &c->matrix_world_inverse);
  t3_frustum_from_matrix(&r->shadow_frustum, &r->shadow_proj_screen);
}

static bool in_shadow_frustum(t3_renderer *r, t3_object *o, t3_geometry *g) {
  /* the cached world sphere (an instanced mesh's covers its instances) */
  const float *ws = t3__world_sphere(o, g);
  t3_sphere s = { t3_v3(ws[0], ws[1], ws[2]), ws[3] };
  return t3_frustum_intersects_sphere(&r->shadow_frustum, s);
}

/* A stable merge sort: musl's qsort (smoothsort) cost more than the rest of
 * a 2000-mesh frame's sorting work. Sorts through r->scratch. */
static void sort_items(render_list *l, render_list *tmp, int (*cmp)(const void *, const void *)) {
  int n = l->n;
  if (n < 2) return;
  if (tmp->cap < n) {
    tmp->cap = n;
    tmp->items = realloc(tmp->items, (size_t)n * sizeof *tmp->items);
    T3_CHECK_ALLOC(tmp->items);
  }
  /* insertion-sort runs of 16, then merge passes */
  const int RUN = 16;
  render_item *a = l->items, *b = tmp->items;
  for (int s0 = 0; s0 < n; s0 += RUN) {
    int e = s0 + RUN < n ? s0 + RUN : n;
    for (int i = s0 + 1; i < e; i++) {
      render_item x = a[i];
      int j = i - 1;
      while (j >= s0 && cmp(&a[j], &x) > 0) { a[j + 1] = a[j]; j--; }
      a[j + 1] = x;
    }
  }
  for (int w = RUN; w < n; w *= 2) {
    for (int s0 = 0; s0 < n; s0 += 2 * w) {
      int m = s0 + w < n ? s0 + w : n, e = s0 + 2 * w < n ? s0 + 2 * w : n, i = s0, j = m, k = s0;
      while (i < m && j < e) b[k++] = cmp(&a[j], &a[i]) < 0 ? a[j++] : a[i++];
      while (i < m) b[k++] = a[i++];
      while (j < e) b[k++] = a[j++];
    }
    render_item *t = a; a = b; b = t;
  }
  if (a != l->items) {
    memcpy(l->items, a, (size_t)n * sizeof *a);
  }
}

unsigned t3_texture_gl_name(const t3_texture *t) {
  return t && t->_gl ? ((const texture_gl *)t->_gl)->tex : 0;
}

/* ── draw ────────────────────────────────────────────────────────── */
/* the draw call of an item: draw range x group range, as
 * three.js's renderBufferDirect */
static void issue_draw(t3_renderer *r, const render_item *it, t3_object *o, t3_geometry *g) {
  int total = g->index ? g->index->count : g->attributes[T3_ATTR_POSITION]->count;
  int start = g->draw_start, end = g->draw_count < 0 ? total : g->draw_start + g->draw_count;
  if (it->group) {
    if (it->group->start > start) start = it->group->start;
    if (it->group->start + it->group->count < end) end = it->group->start + it->group->count;
  }
  if (start < 0) start = 0;
  if (end > total) end = total;
  int count = end - start;
  if (count <= 0) return;
  if (o->type == T3_BATCHED_MESH) {
    /* the runs of visible instances, each a range of the index buffer (t3__batched_runs) */
    const int *runs;
    bool tr = it->material && it->material->transparent && !r->rendering_shadows;
    int nr = t3__batched_runs((t3_batched_mesh *)o, r->rendering_shadows ? &r->shadow_frustum : &r->frustum,
                              tr && r->camera ? &r->camera->matrix_world_inverse : NULL, &runs);
    for (int k = 0; k < nr; k++) {
      glDrawElements(GL_TRIANGLES, runs[k * 2 + 1], GL_UNSIGNED_INT, (void *)(intptr_t)(runs[k * 2] * 4));
      r->info.calls++;
      r->info.triangles += (unsigned)(runs[k * 2 + 1] / 3);
    }
    return;
  }
  bool instanced = o->type == T3_INSTANCED_MESH || it->batch_count;
  int instances = it->batch_count ? it->batch_count : o->type == T3_INSTANCED_MESH ? ((t3_instanced_mesh *)o)->count : 1;
  /* renderBufferDirect: LINES for LineSegments, LINE_LOOP, LINE_STRIP for Line */
  GLenum mode = o->type == T3_LINE_SEGMENTS ? GL_LINES : o->type == T3_LINE_LOOP ? GL_LINE_LOOP
              : o->type == T3_LINE ? GL_LINE_STRIP : o->type == T3_POINTS ? GL_POINTS : GL_TRIANGLES;
  if (g->index) {
    GLenum t = g->index->type == T3_UINT16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    void *off = (void *)(intptr_t)(start * (t == GL_UNSIGNED_SHORT ? 2 : 4));
    if (instanced) glDrawElementsInstanced(mode, count, t, off, instances);
    else glDrawElements(mode, count, t, off);
  } else {
    if (instanced) glDrawArraysInstanced(mode, start, count, instances);
    else glDrawArrays(mode, start, count);
  }
  r->info.calls++;
  if (mode == GL_TRIANGLES) r->info.triangles += (unsigned)(count / 3 * instances);
}

static const t3_camera *mv_enter(t3_renderer *r, int k);
/* the prepass inside the colour render takes an opaque mesh whose world bounds hold the camera (t3_renderer_set_prepass_enclosing) */
int t3__prepass_enclosing = -1;
static bool pp_inline_takes(const t3_renderer *r, const render_item *it, const t3_camera *cam);
static bool pp_enclosing_on(const t3_renderer *r);
/* the prepass's draws (below, t3_renderer_set_prepass_loaded) */
static void pp_add(t3_renderer *r, const render_item *it);
static bool pp_drawn(const t3_renderer *r, const render_item *it);
static void pp_reset(t3_renderer *r);
#include "renderer_gen.inc"
static void count_output_pass(t3_renderer *r);
#include "renderer_wgpu.inc"
#include "renderer_env.inc"

/* ── r187's output pass: the scene is drawn into a linear target, this pass
 * writes it to the screen with the output colour space applied ───────── */
static GLuint gen_out_target(t3_renderer *r) {
  int w = r->width, h = r->height;
  r->out_on = true;
  if (r->out_fbo && r->out_w == w && r->out_h == h) return r->out_fbo;
  if (!r->out_fbo) { glGenFramebuffers(1, &r->out_fbo); glGenTextures(1, &r->out_tex); glGenRenderbuffers(1, &r->out_depth); }
  tu_bind(31, r->out_tex, true);
  glTexImage2D(GL_TEXTURE_2D, 0, 0x881A /* GL_RGBA16F */, w, h, 0, GL_RGBA, 0x140B /* GL_HALF_FLOAT */, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindRenderbuffer(GL_RENDERBUFFER, r->out_depth);
  glRenderbufferStorage(GL_RENDERBUFFER, r->reversed_depth ? 0x8CAD /* GL_DEPTH32F_STENCIL8 */ : GL_DEPTH24_STENCIL8, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, r->out_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->out_tex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, r->out_depth);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    snprintf(r->error, sizeof r->error, "output target: RGBA16F framebuffer incomplete");
    r->has_error = true;
  }
  r->fb_known = true;
  r->cur_fbo = r->out_fbo;
  r->out_w = w; r->out_h = h;
  return r->out_fbo;
}

/* the output pass is r187's own program for the frame's tone mapping and
 * output colour space (tools/gen-programs.mjs kind "output"), drawn over its
 * QuadMesh triangle */
static void gen_output_pass(t3_renderer *r) {
  static const char *const tm[] = { NULL, "tmlinear", "tmreinhard", "tmcineon", "tmaces", NULL, "tmagx", "tmneutral" };
  char name[64] = "output";
  if (r->tone_mapping > 0 && r->tone_mapping < 8 && tm[r->tone_mapping]) {
    strcat(name, "+"); strcat(name, tm[r->tone_mapping]);
    if (r->output_color_space != T3_SRGB_COLOR_SPACE) strcat(name, "+lin");
  }
  const t3_gen_program *src = gen_by_name(r, name);
  t3_gen_gl *gl = src ? gen_program_enc(r, src, false) : NULL;
  if (!gl || !gl->complete) { gen_note(r, "no output pass program"); return; }
  if (!r->out_vao) {
    static const float tri[9] = { -1, 3, 0, -1, -1, 0, 3, -1, 0 };   /* QuadMesh's triangle */
    glGenVertexArrays(1, &r->out_vao);
    glGenBuffers(1, &r->out_vbo);
    bind_vao(r, r->out_vao);
    glBindBuffer(GL_ARRAY_BUFFER, r->out_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof tri, tri, GL_STATIC_DRAW);
    glEnableVertexAttribArray(A_POSITION);
    glVertexAttribPointer(A_POSITION, 3, GL_FLOAT, GL_FALSE, 0, 0);
  }
  gl_fbo(r, r->screen_fbo);
  gl_viewport(r, r->view_x, view_gl_y(r, r->view_y, r->view_h), r->view_w, r->view_h);
  gl_scissor_box(r, r->scissor_test, r->sc_x, view_gl_y(r, r->sc_y, r->sc_h), r->sc_w, r->sc_h);
  if (r->cur_depth_test != 0) { glDisable(GL_DEPTH_TEST); r->cur_depth_test = 0; }
  if (r->cur_blend != 0) { glDisable(GL_BLEND); r->cur_blend = 0; }
  if (r->cur_cull != 0) { glDisable(GL_CULL_FACE); r->cur_cull = 0; }
  set_color_mask(r, 1);
  if (r->cur_program != gl->program) { glUseProgram(gl->program); r->cur_program = gl->program; }
  gen_fill_frame(r, gl, NULL);
  /* its one per-draw value: the framebuffer texture's flip flag */
  for (int k = gl->n_frame_ops; k < gl->n_ops; k++)
    if (gl->ops[k].op == GOP_TEX_FLIPY) { uint32_t one = 1; memcpy(t3_gen_gl_op(gl, &gl->ops[k]), &one, 4); }
  t3_gen_gl_flush(gl);
  for (int i = 0; i < gl->n_groups; i++) {
    if (!gl->ubo[i]) continue;
    if (i == gl->draw_group) {
      glBindBuffer(GL_UNIFORM_BUFFER, gl->ubo[i]);
      glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)gl->bytes[i], gl->mirror[i]);
    }
    glBindBufferBase(GL_UNIFORM_BUFFER, (GLuint)i, gl->ubo[i]);
    r->gen_bound_buf[i] = gl->ubo[i];
    r->gen_bound_off[i] = -1;
  }
  for (int i = 0; i < gl->n_textures; i++)
    if (!strcmp(gl->tex[i].layout->source, "output")) tu_bind(gl->tex[i].unit, r->out_tex, false);
  bind_vao(r, r->out_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}
/* r187 counts its output pass (one triangle) in renderer.info whenever a
 * render to the screen needs one (needsFrameBufferTarget: an sRGB output or
 * tone mapping), so three.c does too, also when it encoded in each program
 * instead */
static void count_output_pass(t3_renderer *r) {
  if (r->output_color_space == T3_SRGB_COLOR_SPACE || r->tone_mapping) { r->info.calls++; r->info.triangles++; }
}

static void draw_item(t3_renderer *r, const render_item *it, const t3_camera *cam) {
  gen_draw(r, it, cam);
}
static void draw_transparent(t3_renderer *r, const render_item *it, const t3_camera *cam) {
  if (!two_passes(it->material)) { draw_item(r, it, cam); return; }
  t3_material *m = (t3_material *)it->material;
  m->side = T3_BACK_SIDE;    /* (gen_prepare_list left it no program: each side picks its own) */
  draw_item(r, it, cam);
  m->side = T3_FRONT_SIDE;
  draw_item(r, it, cam);
  m->side = T3_DOUBLE_SIDE;
}

/* renderer.compile( scene, camera ): every visible object's program for the
 * scene's lights and fog, built now instead of on its first draw */
static void compile_lights(t3_object *o, void *ctx) {
  t3_renderer *r = ctx;
  if (o->visible && (o->type == T3_AMBIENT_LIGHT || o->type == T3_HEMISPHERE_LIGHT || o->type == T3_DIRECTIONAL_LIGHT ||
                     o->type == T3_POINT_LIGHT || o->type == T3_SPOT_LIGHT)) project_one(r, o, 1);
}
static void compile_object(t3_object *o, void *ctx) {
  t3_renderer *r = ctx;
  switch (o->type) {
  case T3_MESH: case T3_INSTANCED_MESH: case T3_SKINNED_MESH: case T3_BATCHED_MESH: case T3_LINE: case T3_LINE_SEGMENTS: case T3_LINE_LOOP:
  case T3_POINTS: case T3_SPRITE: {
    t3_mesh *m = (t3_mesh *)o;
    if (!m->geometry) break;
    for (int i = 0; i < m->material_count; i++) {
      if (r->mat_hook) r->mat_hook(m->materials[i], o, T3_MATERIAL_PASS_COLOR, r->mat_hook_user);
      gen_pick(r, m->materials[i], o, m->geometry, false);
    }
    break;
  }
  default: break;
  }
}
void t3_renderer_compile(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  r->camera = cam;
  r->environment = scene->environment;
  r->light_count = r->caster_count = 0;
  r->fog = scene->fog.type != T3_FOG_NONE ? &scene->fog : NULL;
  t3_object_traverse(scene, compile_lights, r);
  setup_lights(r, cam); ies_update_matrices(r);
  t3_object_traverse(scene, compile_object, r);
}

/* renderer.initTexture( texture ): uploads it now (WebGPU: Textures.updateTexture; GL: setTexture2D / setTextureCube
 * on unit 0), not at its first draw; its onUpdate runs as at a draw's upload */
void t3_renderer_init_texture(t3_renderer *r, t3_texture *t) {
  if (!r || !t || !t->pixels || t->gpu_made) return;
#ifdef T3_WGPU
  if (r->wgpu) { t3_wgpu_texture(r->wgpu, t); return; }
#endif
  if (t->is_cube) bind_cube_texture(t, 0);
  else bind_texture(t, 0);
}

void t3_renderer_set_prepass_layers(t3_renderer *r, uint32_t layers) { if (r) r->prepass_layers = layers; }
void t3_renderer_set_prepass_enclosing(t3_renderer *r, int max_triangles) { if (r) r->prepass_enclosing = max_triangles > 0 ? max_triangles : 0; }
/* T3_TEST_PREPASS_ENCLOSING=<n>: the most triangles whatever the renderer was told (0: none), for tests */
static int pp_enclosing_max(const t3_renderer *r) {
  if (t3__prepass_enclosing == -1) { const char *e = getenv("T3_TEST_PREPASS_ENCLOSING"); t3__prepass_enclosing = e ? atoi(e) : -2; }
  return t3__prepass_enclosing == -2 ? r->prepass_enclosing : t3__prepass_enclosing;
}
static bool pp_enclosing_on(const t3_renderer *r) { return pp_enclosing_max(r) > 0; }
/* an opaque mesh drawn depth-only first: on the prepass layers, or (t3_renderer_set_prepass_enclosing) a plain mesh
 * whose world bounding sphere holds the camera (a sky box, a sea or ground plane, a room around the view): the painter
 * sort cannot place it behind the meshes in front of it, so without its depth first it shades every pixel they cover */
static bool pp_inline_takes(const t3_renderer *r, const render_item *it, const t3_camera *cam) {
  const t3_material *m = it->material;
  if (!m->depth_write || !m->depth_test) return false;
  if (it->object->layers & r->prepass_layers) return true;
  /* (a plain mesh: an InstancedMesh's bounds hold its instances spread over a scene, not one surface around the view) */
  if (!pp_enclosing_on(r) || m->alpha_test > 0 || m->alpha_to_coverage || it->batch_count > 0 || it->object->type != T3_MESH) return false;
  /* (a light mesh only: its depth-only draw costs next to nothing, where a heavy one's vertex work would cost more
   * than the pixels it saves) */
  const t3_geometry *g = it->geometry;
  const t3_attribute *pos = g->attributes[T3_ATTR_POSITION];
  int64_t n = g->index ? g->index->count : pos ? pos->count : 0;
  if (g->draw_count >= 0 && g->draw_count < n) n = g->draw_count;
  if (n / 3 > pp_enclosing_max(r)) return false;
  const float *s = t3__world_sphere(it->object, it->geometry);
  const float *c = cam->base.matrix_world.e;
  float dx = s[0] - c[12], dy = s[1] - c[13], dz = s[2] - c[14];
  return dx * dx + dy * dy + dz * dz < s[3] * s[3];
}
/* ── the prepass's draws, for the colour draws over its depth (t3_renderer_set_prepass_loaded) ── */
static uint64_t pp_key(const render_item *it) {
  uint64_t h = (uint64_t)(uintptr_t)it->object * 0x9E3779B97F4A7C15ull;
  h ^= (uint64_t)(uintptr_t)it->material * 0xC2B2AE3D27D4EB4Full;
  h ^= (uint64_t)(uintptr_t)it->group * 0x165667B19E3779F9ull;
  h ^= h >> 29;
  return h | 1;   /* (never 0, the empty slot) */
}
static void pp_reset(t3_renderer *r) {
  if (r->pp_n && r->pp_keys) memset(r->pp_keys, 0, sizeof *r->pp_keys * r->pp_cap);
  r->pp_n = 0;
  r->pp_nocolor = false;
}
static void pp_add(t3_renderer *r, const render_item *it) {
  if (!it->material->color_write) r->pp_nocolor = true;
  if (it->batch_count > 0) return;   /* (an auto-instanced batch: its members may differ between renders) */
  if ((r->pp_n + 1) * 2 > r->pp_cap) {
    uint32_t oc = r->pp_cap, nc = oc ? oc * 2 : 1024;
    uint64_t *old = r->pp_keys, *k = calloc(nc, sizeof *k);
    T3_CHECK_ALLOC(k);
    r->pp_keys = k, r->pp_cap = nc, r->pp_n = 0;
    for (uint32_t i = 0; i < oc; i++)
      if (old[i]) { uint32_t j = (uint32_t)(old[i] >> 32) & (nc - 1); while (k[j]) j = (j + 1) & (nc - 1); k[j] = old[i]; r->pp_n++; }
    free(old);
  }
  uint64_t key = pp_key(it);
  uint32_t j = (uint32_t)(key >> 32) & (r->pp_cap - 1);
  while (r->pp_keys[j]) { if (r->pp_keys[j] == key) return; j = (j + 1) & (r->pp_cap - 1); }
  r->pp_keys[j] = key;
  r->pp_n++;
}
/* T3_TEST_PREPASS_DEPTH_WRITE=1: the colour draws over a prepass write depth, as before (the control) */
static bool pp_write_test(void) {
  static int on = -1;
  if (on < 0) { const char *e = getenv("T3_TEST_PREPASS_DEPTH_WRITE"); on = e && atoi(e); }
  return on;
}
/* T3_TEST_PREPASS_LOADED_ALL=1: every opaque colour draw over a prepass writes no depth, drawn by the prepass or not (a
 * test's control: a mesh the prepass left out then loses its depth, and the picture changes) */
static bool pp_all_test(void) {
  static int on = -1;
  if (on < 0) { const char *e = getenv("T3_TEST_PREPASS_LOADED_ALL"); on = e && atoi(e); }
  return on;
}
/* a colour draw over the prepass's depth of a mesh the prepass drew: no depth written */
static bool pp_drawn(const t3_renderer *r, const render_item *it) {
  if (!(r->pp_loaded || r->pp_inline) || r->depth_prepass || r->rendering_shadows || !r->pp_n || it->batch_count > 0 ||
      !it->material->depth_write || it->material->transparent || pp_write_test())
    return false;
  if (pp_all_test()) { ((t3_renderer *)r)->info.prepass_loaded++; return true; }
  uint64_t key = pp_key(it);
  uint32_t j = (uint32_t)(key >> 32) & (r->pp_cap - 1);
  while (r->pp_keys[j]) { if (r->pp_keys[j] == key) { ((t3_renderer *)r)->info.prepass_loaded++; return true; } j = (j + 1) & (r->pp_cap - 1); }
  return false;
}
void t3_renderer_set_prepass_loaded(t3_renderer *r, bool on) { if (r) r->pp_loaded = on; }
/* (timing experiments and checks, t3__triangle_cull_mode: 1 the compute runs and every draw draws as before; 2 every
 * triangle kept; 3 the cull dispatch alone; 4 and 5 parts of it; 6 the faces the pipeline keeps culled, the control; 7 every
 * triangle kept, drawn directly from the compacted list; 8 every triangle kept, the indirect arguments read with the
 * original indices) */
int t3__tricull_mode;
void t3__triangle_cull_mode(int mode);
void t3__triangle_cull_mode(int mode) { t3__tricull_mode = mode; }
void t3_renderer_set_meshlet_occlusion(t3_renderer *r, bool enabled) { if (r) r->tc_hiz = enabled; }
void t3_renderer_set_meshlet_culling(t3_renderer *r, bool enabled) { if (r) r->tc_meshlets = enabled; }
void t3_renderer_set_triangle_culling(t3_renderer *r, int min_triangles) { if (r) r->tc_min = min_triangles < 0 ? -1 : min_triangles; }
/* GLES: the opaque meshes on the prepass layers drawn depth-only first, in the colour render and from its own sorted list
 * (as WebGPU's wgpu_inline_prepass): the depth programs where they draw the same depth, no colour written; the colour
 * draws after them shade each of their pixels once. No second walk, sort or render of the scene */
static void gl_inline_prepass(t3_renderer *r, const t3_camera *cam) {
  if (!(r->prepass_layers || pp_enclosing_on(r)) || r->depth_prepass || r->transparent_only) return;
  /* T3_TEST_PREPASS_NEAR=1: the prepass's depth pulled nearer (the control of test/test_prepass_layers_gl.c: the colour
   * draws behind it are lost, the picture changes) */
  static int near = -1;
  if (near < 0) { const char *e = getenv("T3_TEST_PREPASS_NEAR"); near = e && atoi(e); }
  if (near) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(0, -4000); }
  r->depth_prepass = true;
  pp_reset(r);
  for (int i = 0; i < r->opaque.n; i++) {
    const render_item *it = &r->opaque.items[i];
    if (!pp_inline_takes(r, it, cam)) continue;
    draw_item(r, it, cam);
  }
  r->depth_prepass = false;
  r->pp_inline = !near;   /* (the control's nearer depth is not the colour draws': they write their own) */
  if (near) glDisable(GL_POLYGON_OFFSET_FILL);
}
uint32_t t3_renderer_get_prepass_layers(const t3_renderer *r) { return r ? r->prepass_layers : 0; }

void t3_renderer_render_prepass(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  bool previous = r->depth_prepass;
  pp_reset(r);
  r->depth_prepass = true;
  t3_renderer_render_opaque(r, scene, cam);
  r->depth_prepass = previous;
}

void t3_renderer_render_opaque(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  bool previous = r->opaque_only;
  r->opaque_only = true;
  t3_renderer_render(r, scene, cam);
  r->opaque_only = previous;
}

void t3_renderer_render_transparent(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  bool previous = r->transparent_only, hold = r->shadow_hold;
  r->transparent_only = true;
  r->shadow_hold = true;   /* (the shadow maps the opaque render drew this frame) */
  t3_renderer_render(r, scene, cam);
  r->transparent_only = previous;
  r->shadow_hold = hold;
}

/* a view's camera as the draws read it: its matrices, its frustum, the lights in its view space */
static void view_camera(t3_renderer *r, t3_camera *cam) {
  r->camera = cam;
  if (!cam->base.parent) t3_object_update_matrix_world(cam, false);
  t3_mat4_multiply(&r->proj_screen, &cam->projection_matrix, &cam->matrix_world_inverse);
  t3_mat3_normal_matrix(&r->view_normal, &cam->matrix_world_inverse);
  t3_frustum_from_matrix(&r->frustum, &r->proj_screen);
  r->last_proj = cam->projection_matrix;
}
/* the lists of what a camera sees, from index o0 / t0 of the opaque / transparent lists on (0, 0: an ordinary
 * render; an ArrayCamera's views follow each other in the lists), each sorted for that camera */
static void view_lists(t3_renderer *r, t3_scene *scene, t3_camera *cam, int o0, int t0) {
  t3__ahead_settle();
  view_camera(r, cam);
  r->occl_tested = r->occl_culled = 0;
  r->opaque.n = o0, r->transparent.n = t0;
  r->light_count = 0;
  r->caster_count = 0;
  r->fog = scene->fog.type != T3_FOG_NONE ? &scene->fog : NULL;
  batch_table_reset(r, r->m_n);
  if (r->only) {   /* t3_renderer_render_objects: these alone, no lights, no fog (_lit: the scene's lights and fog) */
    if (r->only_lit) project_lights(r, &scene->base, cam->base.layers);
    else r->fog = NULL;
    for (int i = 0; i < r->only_n; i++) {
      t3_object *o = r->only[i];
      if (o && o->visible && (o->layers & cam->base.layers) && o->type != T3_AMBIENT_LIGHT && o->type != T3_HEMISPHERE_LIGHT &&
          o->type != T3_DIRECTIONAL_LIGHT && o->type != T3_POINT_LIGHT && o->type != T3_SPOT_LIGHT)
        project_one(r, o, -1);
    }
  } else
  project_scene(r, &scene->base, cam->base.layers);
  setup_lights(r, cam);
  ies_update_matrices(r);

  finish_batches(r);
  render_list seg = { r->opaque.items + o0, r->opaque.n - o0, 0 };
  sort_items(&seg, &r->scratch, painter_sort);
  if (r->opaque_only) r->transparent.n = t0;
  if (r->transparent_only) r->opaque.n = o0;
  seg = (render_list){ r->transparent.items + t0, r->transparent.n - t0, 0 };
  sort_items(&seg, &r->scratch, reverse_painter_sort);
}
/* an ArrayCamera render, view k: the camera state its draws read, and its viewport and scissor on GLES */
static const t3_camera *mv_enter(t3_renderer *r, int k) {
  struct mv_view *v = &r->mv[k];
  r->camera = v->cam;
  r->frustum = v->frustum;
  r->proj_screen = v->proj_screen;
  r->view_normal = v->view_normal;
  r->last_proj = v->cam->projection_matrix;
  setup_lights(r, v->cam);
  ies_update_matrices(r);
  r->stamp++;   /* the programs' per-frame values are this camera's */
  if (!r->wgpu) {
    int th = r->target ? r->target->height >> r->target->active_mip : 0;
    int y = r->target ? th - v->vp[1] - v->vp[3] : view_gl_y(r, v->vp[1], v->vp[3]);
    gl_viewport(r, v->vp[0], y, v->vp[2], v->vp[3]);
    gl_scissor_box(r, true, v->vp[0], y, v->vp[2], v->vp[3]);
  }
  return v->cam;
}

void t3_renderer_render_objects(t3_renderer *r, t3_scene *scene, t3_camera *cam, t3_object *const *objects, int count) {
  if (!r || !scene || !cam || cam->base.type == T3_ARRAY_CAMERA || count <= 0 || !objects) return;
  bool hold = r->shadow_hold, au = scene->auto_update;
  bool had_bg = scene->has_background;
  t3_texture *bg = scene->background_texture;
  r->only = objects, r->only_n = count;
  r->shadow_hold = true;
  scene->auto_update = false;
  scene->has_background = false;
  scene->background_texture = NULL;
  t3_renderer_render(r, scene, cam);
  scene->background_texture = bg;
  scene->has_background = had_bg;
  scene->auto_update = au;
  r->shadow_hold = hold;
  r->only = NULL, r->only_n = 0;
}

void t3_renderer_render_objects_lit(t3_renderer *r, t3_scene *scene, t3_camera *cam, t3_object *const *objects, int count) {
  if (!r) return;
  r->only_lit = true;
  t3_renderer_render_objects(r, scene, cam, objects, count);
  r->only_lit = false;
}

static void render_body(t3_renderer *r, t3_scene *scene, t3_camera *cam);
void t3_renderer_render(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  /* GLES MRT: every render starts and ends drawing the colour alone (set_mrt_buffers) */
  bool mrt = !r->wgpu && r->mrt_count > 0;
  if (mrt) r->cur_mrt = 0, set_mrt_buffers(r, 0, false, false);
  render_body(r, scene, cam);
  if (mrt) set_mrt_buffers(r, 0, false, false);
}
static void render_body(t3_renderer *r, t3_scene *scene, t3_camera *cam) {
  draw_epoch++;
  r->hook_casts = 0;
  r->stamp++;
  r->info.frame++;
  r->info.gpu_sample_count = 0;
  r->info.calls = r->info.triangles = r->info.skipped = r->info.prepass_depth = r->info.prepass_loaded = r->info.instances_culled = r->info.triangle_cull_draws = r->info.triangle_cull_tested = r->info.meshlets_tested = r->info.meshlets_hiz = 0;
  r->info.background_tested = 0;
  r->info.prepass_alpha = 0;
  r->info.prepass_equal = 0;
  r->pp_inline = false;

  r->environment = scene->environment;
  if (r->gpu_timing && !r->wgpu) gpu_timer_begin(r);
  if (scene->auto_update) t3_object_update_matrix_world(scene, false);
  r->mv_n = 0;
  if (cam->base.type == T3_ARRAY_CAMERA) {
    /* every view's lists first, one after another: the uploads that follow (instances, per-draw values) are the
     * frame's, not a view's */
    t3_array_camera *ac = (t3_array_camera *)cam;
    if (ac->count < 1) { if (r->gpu_timing) gpu_timer_end(r); return; }
    r->inst_n = 0;
    r->inst_keep = true;
    for (int k = 0; k < ac->count; k++) {
      struct mv_view *v = &r->mv[k];
      v->cam = ac->cameras[k];
      v->o0 = k ? r->mv[k - 1].o1 : 0, v->t0 = k ? r->mv[k - 1].t1 : 0;
      r->lod_height = ac->viewports[k][3];
      view_lists(r, scene, ac->cameras[k], v->o0, v->t0);
      v->o1 = r->opaque.n, v->t1 = r->transparent.n;
      memcpy(v->vp, ac->viewports[k], sizeof v->vp);
      v->frustum = r->frustum, v->proj_screen = r->proj_screen, v->view_normal = r->view_normal;
    }
    r->inst_keep = false;
    r->mv_n = ac->count;
    if (r->inst_n && !r->wgpu) upload_if_changed(&r->inst_vbo, r->inst, r->inst_n * INST_FLOATS, &r->prev_inst, &r->prev_inst_n, &r->prev_cap);
    cam = ac->cameras[0];
  } else {
    r->lod_height = r->target ? r->target->viewport[3] : r->view_h;
    view_lists(r, scene, cam, 0, 0);
  }
  /* r187 _renderTransparents: double-sided transmissive objects draw their back
   * faces first (material.side set to BackSide, then FrontSide for the
   * transparent list, then back to DoubleSide) */
  r->backpass.n = 0;
  r->vp_done[0] = r->vp_done[1] = false;
  for (int i = 0; i < r->transparent.n && !r->mv_n; i++) {
    const t3_material *m = r->transparent.items[i].material;
    if (m->type == T3_MESH_PHYSICAL_MATERIAL && m->transmission > 0 && m->side == T3_DOUBLE_SIDE && !m->force_single_pass) list_push(&r->backpass, r->transparent.items[i]);
  }

  /* t3_renderer_render_transparent with nothing transparent in view: nothing to draw, no pass to begin */
  if (r->transparent_only && r->transparent.n == 0) {
    if (r->gpu_timing) gpu_timer_end(r);
    return;
  }
  r->info.programs = (unsigned)r->gen_n;
  gen_env_prepare(r, scene);
#ifdef T3_WGPU
  if (r->wgpu) {
    r->gen_direct = false;
    wgpu_render(r, scene, cam);
    r->pp_inline = false;
    return;
  }
#endif
  gen_render_shadow_maps(r, scene);
  material_hook_colour_again(r);

  /* r187 draws into a linear target and encodes in a final pass; with nothing
   * blended and no tone mapping the result is the same with the encode done in
   * each program, straight into the screen, without the extra target and pass */
  r->gen_direct = !r->exact_output && !r->target && r->output_color_space == T3_SRGB_COLOR_SPACE && !r->tone_mapping &&
                  r->transparent.n == 0 && !scene->background_texture &&
                  !r->opaque_only && !r->transparent_only;   /* (a split render's two halves meet in the linear target) */

  /* Explicit blending can also be requested in the opaque list. These
   * draws must combine linear colors before the final sRGB encode. */
  for (int i = 0; r->gen_direct && i < r->opaque.n; i++)
    if (blend_enabled(r->opaque.items[i].material)) r->gen_direct = false;

  /* GL state persists across frames, as in three.js's WebGLState: a call
   * that would set what is already set is skipped. Code that touches GL
   * behind the renderer's back calls t3_renderer_reset_state. */
  bind_target(r);
  /* a scene background colour clears to it, else autoClear clears
   * to the clear color */
  bool bg_color = scene->has_background && !scene->background_texture;
  if (r->transparent_only) {
    /* over what the opaque render (and the embedder) drew: nothing is cleared */
  } else if (r->has_ext_target && !r->target) {
    /* an embedder's target: clear only what it does not LOAD, to its values
     * (a scene background colour still wins for the colour) */
    const t3_external_target *et = &r->ext_target;
    GLbitfield bits = (!et->load_color ? GL_COLOR_BUFFER_BIT : 0) | (!et->load_depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : 0);
    if (bg_color) bits |= GL_COLOR_BUFFER_BIT;
    if (bits) {
      if (bg_color) gl_clear_color(r, scene->background.r, scene->background.g, scene->background.b, 1);
      else gl_clear_color(r, et->clear_rgba[0], et->clear_rgba[1], et->clear_rgba[2], et->clear_rgba[3]);
      if (r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
      if (bits & GL_DEPTH_BUFFER_BIT) { glClearDepthf(et->clear_depth); glClearStencil(et->clear_stencil); }
      glClear(bits);
      if (bits & GL_DEPTH_BUFFER_BIT) { glClearDepthf(r->reversed_depth ? 0 : 1); glClearStencil(0); }
    }
  } else if (bg_color || r->auto_clear) {
    t3_color cc = bg_color ? scene->background : r->clear_color;
    if (r->gen_direct) { cc.r = t3_linear_to_srgb(cc.r); cc.g = t3_linear_to_srgb(cc.g); cc.b = t3_linear_to_srgb(cc.b); }
    gl_clear_color(r, cc.r, cc.g, cc.b, bg_color ? 1 : r->clear_alpha);
    if (r->cur_depth_write != 1) { glDepthMask(GL_TRUE); r->cur_depth_write = 1; }
    GLbitfield bits = (r->auto_clear || bg_color ? GL_COLOR_BUFFER_BIT : 0) |
                      (r->auto_clear ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : 0);
    glClear(bits);
  }
  backpass_side(r, T3_FRONT_SIDE);   /* (after the shadow maps, which see DoubleSide as r187's do) */
  gen_prepare(r, cam);
  if (r->mv_n) {
    /* an ArrayCamera: each view's part of the lists into its viewport */
    for (int k = 0; k < r->mv_n; k++) {
      const t3_camera *vc = mv_enter(r, k);
      if (!r->depth_prepass && !r->transparent_only) gen_background(r, scene, vc);
      for (int i = r->mv[k].o0; i < r->mv[k].o1; i++) draw_item(r, &r->opaque.items[i], vc);
      for (int i = r->mv[k].t0; i < r->mv[k].t1; i++) draw_transparent(r, &r->transparent.items[i], vc);
    }
    bind_target(r);   /* the renderer's own viewport and scissor again */
  } else {
  if (!r->depth_prepass && !r->transparent_only) gen_background(r, scene, cam);
  gl_inline_prepass(r, cam);

  for (int i = 0; i < r->opaque.n; i++) draw_item(r, &r->opaque.items[i], cam);
  if (r->backpass.n) {
    backpass_side(r, T3_BACK_SIDE);
    for (int i = 0; i < r->backpass.n; i++) draw_item(r, &r->backpass.items[i], cam);
    backpass_side(r, T3_FRONT_SIDE);
  }
  for (int i = 0; i < r->transparent.n; i++) draw_transparent(r, &r->transparent.items[i], cam);
  }
  backpass_side(r, T3_DOUBLE_SIDE);

  if (!r->depth_prepass && !r->target) count_output_pass(r);
  if (r->target) {
    rt_finish(r, r->target);
  } else if (!r->depth_prepass && r->out_on && r->cur_fbo == r->out_fbo) {
    gen_output_pass(r);
  } else if (own_msaa(r)) {
    /* resolve what this render drew (the scissor still applies to the blit) */
    msaa_resolve(r);
  }
  set_color_mask(r, 1); /* colour writes back on for the next clear */
  r->pp_inline = false;
  gpu_timer_end(r);
}
