/* The WebGPU side of r187's generated programs (src/gen/programs_wgpu.c):
 * shader modules from the captured WGSL, bind group layouts from the
 * manifest, pipelines per render state, and the frame's resources (vertex
 * and index buffers, textures, samplers, the streamed uniform data).
 *
 * The program object is the same t3_gen_gl the GLES path uses (ops, mirrors,
 * constants and template parameters are backend-neutral); `wg` holds the
 * WebGPU objects. Only built with T3_WGPU. */
#ifndef T3_GEN_WGPU_H
#define T3_GEN_WGPU_H
#ifdef T3_WGPU

#include <webgpu/webgpu.h>

#include "gen_program.h"

typedef struct t3_wgpu t3_wgpu;

t3_wgpu *t3_wgpu_new(WGPUDevice device, WGPUQueue queue, WGPUTextureFormat out_format);
void t3_wgpu_destroy(t3_wgpu *w);
int t3_wgpu_timer_begin(t3_wgpu *w, t3_render_info *info);
void t3_wgpu_timer_end(t3_wgpu *w, int slot);

/* a program's WebGPU half: modules, bind group layouts, pipeline layout and
 * the pipelines made for it so far; NULL with err set on failure */
/* encode: what the program does to its colour last (t3_gen_encoding), 0 for r187's linear output */
t3_gen_gl *t3_gen_wgpu_build(t3_wgpu *w, const t3_gen_program *src, uint8_t encode, t3_gen_params params, char *err, size_t errcap);
void t3_gen_wgpu_free(t3_gen_gl *g);

/* the render state a pipeline is made for */
typedef struct {
  uint8_t topology;       /* 0 triangles, 1 lines, 2 line strip, 3 points */
  uint8_t cull;           /* 0 none, 1 back, 2 front */
  uint8_t depth_test, depth_write, depth_func;   /* depth_func: three.js's constants */
  uint8_t blend;          /* t3 blending, 0 = off */
  uint8_t premult;        /* material.premultipliedAlpha */
  uint8_t bf[6];          /* CustomBlending: blendSrc, blendDst, blendEquation, blendSrcAlpha, blendDstAlpha, blendEquationAlpha as three.js constants minus 200 (factors) / 100 (equations); 255: null */
  uint8_t color_write;
  uint8_t instance;       /* 0 none, 1 InstancedMesh matrices (stride 64), 2 a batch (stride 80) */
  uint8_t strides[12];    /* the geometry's item size for each non-instance attribute, manifest order */
  uint8_t samples;        /* 0 or 1: single sampled, else the MSAA count */
  uint8_t flip_y;         /* clip y negated, front face CW: a target stored bottom-up (t3_external_target.flip_y) */
  uint8_t reversed;       /* reversedDepthBuffer: the depth compare mirrored */
  uint8_t a2c;            /* material.alphaToCoverage on a multisampled pass: the fragment alpha is the sample coverage */
  uint16_t named_instanced; /* bit a: the program's attribute a (manifest order) is a geometry attribute by name stepped per instance (an InstancedBufferAttribute) */
  /* bit a: the program's attribute a reads the geometry's interleaved buffer (t3_wgpu_geometry_interleaved), at
   * float offset inter_off[a]; those attributes share one vertex buffer, its stride in strides at its place */
  uint16_t inter_mask;
  uint8_t inter_off[16];
  /* MRT (t3_external_target.mrt_count): the pass's extra colour targets, their formats, and how many of them this
   * draw writes (its program's outputs beyond the colour; the rest have a write mask of none) */
  uint8_t mrt_n, mrt_write;
  WGPUTextureFormat mrt_fmt[3];
  /* bit a: the program's attribute a (an instance input) reads the InstancedMesh's instance record
   * (t3_wgpu_instance_record), at float offset inter_off[a]; irec_stride: the record's floats an instance */
  uint16_t irec_mask;
  uint8_t irec_stride;
  WGPUTextureFormat color, depth;
  /* bit t of a group: its texture t (manifest order), declared filterable, is bound with a 32-bit float format on a
   * device without float32-filterable, so the pipeline layout says unfilterable-float with a non-filtering sampler
   * there (t3_wgpu_format_unfilterable) */
  uint32_t ufloat[T3_GEN_MAX_GROUPS];
} t3_wgpu_state;

/* one frame: begin a pass on a color + depth view (clear or load), draw,
 * end, and submit (or record on an external encoder) */
typedef struct {
  WGPUTextureView color, depth;
  WGPUTextureView resolve;    /* MSAA: where the colour resolves, else NULL */
  bool load_color, load_depth;
  float clear[4];
  bool depth_clear_set; float clear_depth;   /* else depth clears to 1 */
  bool stencil; uint32_t clear_stencil;     /* the depth view has a stencil aspect */
  int vx, vy, vw, vh;         /* viewport (top-left origin, as WebGPU) */
  float dmin, dmax;           /* its depth range (both 0 = 0..1) */
  bool scissor; int sx, sy, sw, sh;
  /* MRT: extra colour attachments (locations 1..mrt_n), loaded with load_color, else cleared to 0 */
  int mrt_n;
  WGPUTextureView mrt[3], mrt_resolve[3];
  /* MSAA: the multisampled colour (and MRT) attachments are not stored at the pass's end, only resolved: nothing
   * reads the samples after it (t3_external_target.discard_multisampled) */
  bool discard_msaa;
} t3_wgpu_pass;
void t3_wgpu_begin_frame(t3_wgpu *w, size_t stream_estimate);
void t3_wgpu_begin_pass(t3_wgpu *w, const t3_wgpu_pass *p);
/* the frame's uniform stream: copy n bytes, get the dynamic offset */
uint32_t t3_wgpu_stream(t3_wgpu *w, const void *data, uint32_t n);
/* t3_wgpu_stream for data that may already be in the stream: when it has not
 * changed (changed false) since it was streamed at *off, and the stream
 * still holds what was written then (*tok), *off again; else streamed anew
 * and *tok / *off updated */
uint32_t t3_wgpu_stream_keep(t3_wgpu *w, uint32_t *tok, uint32_t *off, const void *data, uint32_t n, bool changed);
/* t3_wgpu_stream_keep for a block of frame values several programs may hold the same bytes of: streamed once a stage
 * serial for each distinct content (another program's block of the same bytes takes its offset) */
uint32_t t3_wgpu_stream_shared(t3_wgpu *w, uint32_t *tok, uint32_t *off, const void *data, uint32_t n, bool changed);
WGPUBuffer t3_wgpu_stream_buffer(t3_wgpu *w);
uint32_t t3_wgpu_stage_serial(const t3_wgpu *w);   /* (a stream offset kept with this serial is still valid) */
const uint8_t *t3_wgpu_staged(const t3_wgpu *w, uint32_t off);   /* (the bytes streamed at off, while the serial holds) */
WGPURenderPassEncoder t3_wgpu_pass_encoder(t3_wgpu *w);
void t3_wgpu_end_pass(t3_wgpu *w);
void t3_wgpu_end_frame(t3_wgpu *w);    /* uploads the stream, submits (unless deferred / external) */
/* the open pass's state, set only when it changes (a pass begins with none) */
void t3_wgpu_set_pipeline(t3_wgpu *w, WGPURenderPipeline p);
void t3_wgpu_set_bind_group(t3_wgpu *w, int group, WGPUBindGroup bg, int nd, const uint32_t *offs);
void t3_wgpu_set_vertex_buffer(t3_wgpu *w, int slot, WGPUBuffer b, uint64_t off);
void t3_wgpu_set_index_buffer(t3_wgpu *w, WGPUBuffer b, uint32_t fmt);
void t3_wgpu_flush(t3_wgpu *w);        /* submits an open deferred frame */
void t3_wgpu_submitted(t3_wgpu *w);
unsigned t3_wgpu_msaa_discards(const t3_wgpu *w);
void t3_wgpu_counters(const t3_wgpu *w, unsigned out[3]);   /* bind groups made, pass sets, sets skipped */    /* the embedder submitted its encoder (t3_renderer_wgpu_submit) */
void t3_wgpu_set_defer(t3_wgpu *w, bool on);
void t3_wgpu_set_encoder_hook(t3_wgpu *w, void (*fn)(void *user, uintptr_t enc, bool end), void *user);
void t3_wgpu_set_encoder(t3_wgpu *w, WGPUCommandEncoder enc);   /* NULL: back to our own */

/* the pipeline for a program in a state, made on first use: here, or with pending given, by
 * wgpuDeviceCreateRenderPipelineAsync (t3_renderer_set_async_pipelines), NULL with *pending set until it is made */
WGPURenderPipeline t3_wgpu_pipeline(t3_wgpu *w, t3_gen_gl *g, const t3_wgpu_state *st, bool *pending);
/* the program's vertex stage reads @builtin( instance_index ), whose value includes a draw's firstInstance (so such a
 * program's batch draws start their instance buffer at the batch instead) */
bool t3_wgpu_reads_instance_index(const t3_gen_gl *g);
/* and @builtin( vertex_index ), which counts a draw's baseVertex and firstVertex */
bool t3_wgpu_reads_vertex_index(const t3_gen_gl *g);
/* an index attribute in an index arena: the buffer and the attribute's first index in it (see gen_wgpu.c) */
WGPUBuffer t3_wgpu_index(t3_wgpu *w, t3_attribute *a, uint32_t *index_format, uint32_t *first);
/* an InstancedMesh's instance inputs as one record (see gen_wgpu.c): the buffer and the record's first instance in
 * it, its floats an instance, the colour's offset (255: none), the per-instance attributes of g with theirs, and the
 * instances it holds; false: none (draw from the attributes' own buffers) */
#define T3_WGPU_IREC_NAMED 8
typedef struct {
  WGPUBuffer buf;
  uint32_t base;   /* the record's first instance in buf */
  uint8_t stride, off_color, nn, off_named[T3_WGPU_IREC_NAMED];
  const t3_attribute *named[T3_WGPU_IREC_NAMED];
  int n;
} t3_wgpu_irec;
bool t3_wgpu_instance_record(t3_wgpu *w, t3_instanced_mesh *im, const t3_geometry *g, t3_wgpu_irec *out);
/* a group's bind group for this draw: its uniform struct and buffers come
 * from the stream (dynamic offsets), its textures and samplers given in
 * manifest order */
WGPUBindGroup t3_wgpu_bind_group(t3_wgpu *w, t3_gen_gl *g, int group, WGPUTextureView const *views, WGPUSampler const *samplers);
/* the same against the group's layout with the textures of bit mask ufloat (t3_wgpu_state.ufloat) bound as
 * unfilterable-float with a non-filtering sampler */
WGPUBindGroup t3_wgpu_bind_group_ex(t3_wgpu *w, t3_gen_gl *g, int group, WGPUTextureView const *views, WGPUSampler const *samplers,
                                    uint32_t ufloat);
/* r187 WebGPUBindingUtils: a 32-bit float texture is filterable only on a device with the float32-filterable
 * feature. true: the device lacks it and fmt is such a format (R32Float, RG32Float, RGBA32Float), which a filtering
 * sampler may not read (a bind group with it in a filterable slot is a validation error and the draw is lost):
 * three.c binds it as unfilterable-float with a nearest sampler there, and makes it no mipmaps.
 * T3_TEST_WGPU_F32_OLD=1 (a test's control) answers false: the bind before this rule. */
bool t3_wgpu_format_unfilterable(const t3_wgpu *w, WGPUTextureFormat fmt);
/* the same for a texture three.c has made or adopted (t3_wgpu_texture, a render target's texture) */
bool t3_wgpu_texture_unfilterable(const t3_wgpu *w, const t3_texture *t);
/* the device has float32-filterable */
bool t3_wgpu_float32_filterable(const t3_wgpu *w);

/* resources made from three.c objects, cached on them */
WGPUBuffer t3_wgpu_attribute(t3_wgpu *w, t3_attribute *a, bool index, uint32_t *index_format);
WGPUBuffer t3_wgpu_attribute_uint(t3_wgpu *w, t3_attribute *a);   /* as uint32 (a uvecN shader input) */
WGPUBuffer t3_wgpu_floats(t3_wgpu *w, void **slot, const float *data, size_t n_floats);   /* a vertex buffer of floats, reused */
WGPUTextureView t3_wgpu_texture(t3_wgpu *w, t3_texture *t);
/* the WebGPU texture of a texture three.c has made (t3_wgpu_texture first); NULL when it has none */
WGPUTexture t3_wgpu_texture_handle(const t3_texture *t);
/* the smallest side of a target a mip pass has drawn into in this process (0: none yet): test_wgpu_mip_small */
int t3_wgpu_mip_min_target(void);
WGPUTextureView t3_wgpu_data_texture(t3_wgpu *w, void **slot, int width, int height, WGPUTextureFormat fmt, const void *data, uint32_t bytes_per_row);
WGPUSampler t3_wgpu_sampler(t3_wgpu *w, const t3_texture *t, bool compare);
/* t3_wgpu_sampler with every filter nearest (a non-filtering sampler: an unfilterable texture's) */
WGPUSampler t3_wgpu_sampler_nearest(t3_wgpu *w, const t3_texture *t);
/* t3_texture_adopt_wgpu; and releasing a freed object's WebGPU side */
void t3_wgpu_adopt(t3_texture *t, WGPUTexture tex, WGPUTextureView view, int levels, bool owns);
void t3_wgpu_release(uint32_t kind, void *thing);
/* a render target texture of a format, recreated when the size changes */
WGPUTextureView t3_wgpu_target(t3_wgpu *w, void **slot, int width, int height, WGPUTextureFormat fmt, bool sampled);
/* the same, with samples per pixel (1, or 4 for MSAA: only drawn into and resolved) */
WGPUTextureView t3_wgpu_target_ms(t3_wgpu *w, void **slot, int width, int height, WGPUTextureFormat fmt, bool sampled, int samples);
/* a target made by t3_wgpu_target(_ms) let go (the slot left empty) */
void t3_wgpu_target_free(void **slot);

/* a render target's attachments (made, or remade after a resize): colour
 * (the multisampled one when samples > 1, with `resolve` the target's own
 * texture), depth (its DepthTexture or an internal buffer; NULL without a
 * depth buffer) */
typedef struct {
  WGPUTextureView color, resolve, depth;
  WGPUTextureFormat color_format, depth_format;
  int samples;
} t3_wgpu_rt;
void t3_wgpu_render_target(t3_wgpu *w, t3_render_target *rt, t3_wgpu_rt *out);
/* after a render into rt: its texture's mipmaps */
void t3_wgpu_render_target_done(t3_wgpu *w, t3_render_target *rt);
/* a square of src's texture (layer, level, origin from the top left) into dst's (layer, level), on the open frame's encoder */
bool t3_wgpu_copy_rects(t3_wgpu *w, t3_render_target *src, t3_render_target *dst, const t3_copy_rect *rects, int count);
void t3_wgpu_copy_target(t3_wgpu *w, t3_render_target *src, int sx, int sy, int slayer, int smip, t3_render_target *dst, int dlayer, int dmip, int size);
/* transmission's framebuffer copy (r187 ViewportTextureNode): src is the colour
 * attachment just drawn into, with no pass open; returns the mipmapped copy */
WGPUTextureView t3_wgpu_viewport_copy(t3_wgpu *w, void **slot, WGPUTextureView src, WGPUTextureFormat fmt, int width, int height, bool flip);
void t3_wgpu_render_target_free(t3_render_target *rt);

/* a shadow map: a Depth24Plus texture (6 layers for a point light's cube)
 * kept in *slot, its view for sampling (2D or cube) and one attachment view
 * per face */
WGPUTextureView t3_wgpu_depth_map(t3_wgpu *w, void **slot, int width, int height, bool cube, WGPUTextureView *face_views);
/* r187's shadow sampler: LessEqual comparison, linear (PCF) or nearest */
WGPUSampler t3_wgpu_compare_sampler(t3_wgpu *w, bool linear);
/* an RGBA32Float 2D array (morph targets), remade when version changes */
WGPUTextureView t3_wgpu_array_texture(t3_wgpu *w, void **slot, uint32_t version, int width, int height, int layers, const float *data);
/* the array in *slot if it is still that version, else NULL */
WGPUTextureView t3_wgpu_array_current(void *slot, uint32_t version);
/* a geometry's WebGPU morph texture slot (for t3_wgpu_array_texture / _current) */
void **t3_wgpu_geometry_morph_slot(t3_geometry *g);
/* the geometry's static float32 per-vertex attributes in fixed slots (position, normal, uv, ...) in one vertex buffer,
 * each vertex's items side by side, so a draw binds one buffer for all of them: NULL when the geometry has fewer
 * than two such attributes or keeps changing them; off[slot] the slot's float offset in a vertex (255: not in it),
 * stride the floats a vertex */
#define T3_WGPU_INTER_SLOTS (T3_ATTR_COUNT + 8)
WGPUBuffer t3_wgpu_geometry_interleaved(t3_wgpu *w, t3_geometry *g, uint8_t off[T3_WGPU_INTER_SLOTS], uint8_t *stride, uint32_t *base,
                                        const t3_attribute *named[T3_WGPU_INTER_SLOTS - T3_ATTR_COUNT]);

/* read a view's texture back (RGBA8), blocking: for checks and the bench */
bool t3_wgpu_read_rgba8(t3_wgpu *w, void *texture_slot, int width, int height, uint8_t *out);
WGPUDevice t3_wgpu_device(t3_wgpu *w);
/* the device lacks core-features-and-limits (WebGPU compatibility mode, as wasmcart gives carts) */
bool t3_wgpu_compat(t3_wgpu *w);
/* the device samples BC1 to BC7 textures (texture-compression-bc) */
bool t3_wgpu_has_bc(t3_wgpu *w);
/* reversedDepthBuffer: depth clears to 0, shadow compares mirror, the renderer's own depth buffers are 32-bit float */
void t3_wgpu_set_reversed_depth(t3_wgpu *w, bool on);
/* shadow maps stay forward under it: their format and compare (t3_renderer_set_forward_shadows) */
void t3_wgpu_set_forward_shadows(t3_wgpu *w, bool on);
WGPUTextureFormat t3_wgpu_depth_format(const t3_wgpu *w);

/* Triangle culling before rasterisation (gen_wgpu_cull.inc): a draw of many triangles gets the list of those that can
 * draw a sample, made by a compute pass before its render pass, and draws it indirectly. */
typedef struct {
  float mvp[16];          /* the clip position's matrix (projection x view x model, made in double), column-major */
  WGPUBuffer vbuf;        /* the positions: vbuf's vec4s at vbase + index (t3_wgpu_cull_positions) */
  uint32_t vbase, nverts;
  WGPUBuffer ibuf;        /* the indices (NULL: not indexed), from element first (the draw's start included) */
  uint32_t first;
  bool u16;
  uint32_t ntri;
  uint8_t cull;           /* the pipeline's cull mode: 0 none, 1 back, 2 front */
  float u;                /* a bound on the clip position's difference from the vertex program's, clip units */
  int32_t base_vertex;    /* the draw's base vertex */
  uint32_t tbase;         /* the geometry's tile spheres in vbuf (t3_wgpu_cull_tiles), UINT32_MAX: none */
  float hiz[20];         /* old view-projection times model, clip expansion XYZ, relative depth margin */
  uint32_t meshlets;     /* variable tiles when nonzero */
  uint32_t ttile0;        /* the draw's first triangle counted in the geometry (start / 3) */
  int id_; uint32_t out0_;   /* (internal) */
} t3_wgpu_cull_job;
bool t3_wgpu_index_in_arena(t3_wgpu *w, const t3_attribute *a);
WGPUBuffer t3_wgpu_cull_positions(t3_wgpu *w, t3_attribute *a, uint32_t *base);
/* the model-space spheres of each 128 triangles of a geometry (from its first), in the 16-byte arena: their first vec4,
 * made on the CPU when *budget (triangles) allows, kept while the index and positions are the same; UINT32_MAX: none
 * yet. buf: the arena's buffer */
uint32_t t3_wgpu_cull_tiles(t3_wgpu *w, t3_attribute *index, t3_attribute *pos, int *budget, WGPUBuffer *buf, uint32_t *meshlets);
void t3_wgpu_cull_begin(t3_wgpu *w);
int t3_wgpu_cull_add(t3_wgpu *w, const t3_wgpu_cull_job *j);   /* the job's id, or -1: draw it as before */
typedef struct {
  int levels, w, h;
  const float *max_depth[16]; /* level 1 starts at ceil(w/2) x ceil(h/2) */
  unsigned submitted;
  float dilation, sweep;
  const float *min_depth[16];
} t3_wgpu_hiz;
bool t3_wgpu_cull_run(t3_wgpu *w, float vx, float vy, float vw, float vh, int samples, t3_wgpu_hiz *hz);
bool t3_wgpu_cull_draw(t3_wgpu *w, int id);
int32_t t3_wgpu_cull_base_vertex(t3_wgpu *w, int id);
void t3_wgpu_cull_end(t3_wgpu *w);
void t3_wgpu_cull_stats(const t3_wgpu *w, unsigned out[3]);
bool t3_wgpu_cull_kept(t3_wgpu *w, uint64_t *kept, uint64_t *tested, uint32_t tiles[2]);   /* tiles: with none kept, all */   /* jobs culled, triangles tested, draws made indirect */

/* Internal diagnostics and owned stream cleanup. */
unsigned t3_wgpu_vertex_buffer_creates(const t3_wgpu *w);
/* the frames begun (any renderer's) and the times a vertex buffer three.c made may have moved (an arena grown or
 * started over, a vertex set, instance record or index made again): a render object's plan holds while both are the
 * same as when it was made, and its inputs' versions are */
uint32_t t3_wgpu_memo_epoch(void);
uint32_t t3_wgpu_buf_moves(void);
/* T3_TEST_IREC_ADDRESS=1 (a test's control): instance records and plans kept by their inputs' addresses, which another
 * object may be given, as before 0.187.70 */
bool t3_wgpu_by_address(void);
uint32_t t3_wgpu_irec_partial_writes(void);   /* instance records written again in place, their changed rows alone (tests) */
void t3_wgpu_floats_free(void **slot);

#endif
#endif
