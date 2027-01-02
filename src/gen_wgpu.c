/* See gen_wgpu.h. */
#ifdef T3_WGPU
#include "gen_wgpu.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include "gen_wgpu_write.h"

#define SV(s) ((WGPUStringView){ (s), WGPU_STRLEN })
#define MAX_BG 64

struct pipe { t3_wgpu_state st; WGPURenderPipeline p; };
struct bg { WGPUTextureView views[T3_GEN_MAX_TEXTURES]; WGPUSampler samplers[T3_GEN_MAX_TEXTURES]; uint32_t gen, epoch, ufloat; WGPUBindGroup g; };
/* a program's layouts with textures bound unfilterable (t3_wgpu_state.ufloat): a group's layout per mask, and a
 * pipeline layout per set of masks (mask 0 everywhere is the program's own bgl and layout) */
#define MAX_UVAR 8
struct ubgl { uint32_t mask; WGPUBindGroupLayout bgl; };
struct ulayout { uint32_t mask[T3_GEN_MAX_GROUPS]; WGPUPipelineLayout layout; };
/* bumped when three.c releases a view it may have named in a cached bind
 * group: a cached bind group keyed by a view pointer must not match a new
 * view that reuses the address (a cart's WebGPU handles are its own heap
 * allocations, so a view made right after one is released usually gets the
 * same address). Every path that releases such a view bumps it, the ones
 * that remake a texture at a new size included. */
static uint32_t view_epoch;
/* A render's answers kept for its other draws: memo_epoch moves at every frame begun (an embedder may change anything
 * between renders, nothing changes during one), buf_moves whenever a vertex buffer three.c made may have moved (an
 * arena grown or started over, a vertex set or instance record made again): what a draw found earlier in the render
 * holds while both are the same (t3_wgpu_geometry_interleaved, t3_wgpu_instance_record) */
static uint32_t memo_epoch = 1, buf_moves;
static uint32_t partial_writes;   /* instance records written again in place, their changed rows alone */
uint32_t t3_wgpu_irec_partial_writes(void) { return partial_writes; }
uint32_t t3_wgpu_memo_epoch(void) { return memo_epoch; }
uint32_t t3_wgpu_buf_moves(void) { return buf_moves; }

struct gen_wgpu_prog {
  WGPUShaderModule vs, fs;
  WGPUShaderModule vs_flip;   /* made on first use: clip y negated */
  bool instance_index;        /* the vertex program reads @builtin( instance_index ) (t3_wgpu_reads_instance_index) */
  bool vertex_index;          /* and @builtin( vertex_index ) (t3_wgpu_reads_vertex_index) */
  WGPUShaderModule fs_flip;   /* made on first use: screen y derivatives negated */
  char *vtext, *ftext;        /* the sources, for vs_flip and fs_flip */
  WGPUBindGroupLayout bgl[T3_GEN_MAX_GROUPS];
  bool present[T3_GEN_MAX_GROUPS];
  WGPUPipelineLayout layout;
  /* the pipelines made for it, one a render state (grown as states are met: a state past a fixed table made its
   * pipeline again on every draw); last_pipe the one the last lookup returned (consecutive draws mostly repeat it) */
  struct pipe *pipes; int n_pipes, cap_pipes, last_pipe;
  struct bg bgs[T3_GEN_MAX_GROUPS][MAX_BG]; int n_bgs[T3_GEN_MAX_GROUPS], next_bg[T3_GEN_MAX_GROUPS];
  int last_bg[T3_GEN_MAX_GROUPS];   /* the entry the group's last lookup returned (consecutive draws mostly repeat it) */
  /* per group: its textures (manifest order) and extra buffers */
  int n_tex[T3_GEN_MAX_GROUPS];
  const t3_bk_texture_layout *tex[T3_GEN_MAX_GROUPS][T3_GEN_MAX_TEXTURES];
  struct ubgl ubgl[T3_GEN_MAX_GROUPS][MAX_UVAR]; int n_ubgl[T3_GEN_MAX_GROUPS];
  struct ulayout ulayouts[MAX_UVAR]; int n_ulayouts;
};

struct target { WGPUTexture tex; WGPUTextureView view; int w, h; WGPUTextureFormat fmt; };
struct vbstore;
struct vbuse {
  struct vbstore *buffer;
  t3_wgpu *owner;
  bool internal, external;
  struct vbuse *buffer_next, *owner_next, *owner_prev;
};
struct vbstore {
  WGPUBuffer b;
  size_t size;
  WGPUBufferUsage usage;
  bool orphan;
  struct vbuse *uses;
  struct vbstore *pool_next, *hash_next;
};
/* (serial: the attribute's number for the interleaved buffers' table, never reused, 0 until it needs one) */
struct irec;
struct vbuf { struct vbstore *current, *pool; uint32_t version; bool uint; uint32_t serial;
              struct irec *rec; /* an instance matrix attribute's: its mesh's instance record buffer (t3_wgpu_instance_record) */
              /* an index attribute's place in an index arena (t3_wgpu_index): its renderer, generation, first index,
               * indices, version, how often it was made again, and whether it moved to a buffer of its own */
              t3_wgpu *iw; uint32_t igen, ibase, in, iver; int iremakes; bool imade, iown;
              /* a position attribute's copy for triangle culling (t3_wgpu_cull_positions): xyz and a pad a vertex, in a
               * 16-byte arena, the same fields as the index's */
              t3_wgpu *cw; uint32_t cgen, cbase, cn, cver; bool cmade;
              /* the tile spheres of triangle culling (t3_wgpu_cull_tiles), on the index (or the unindexed positions) */
              t3_wgpu *tw; uint32_t tgen, tbase, tn, tiver, tpver, tiid, tpid, tepoch; bool tmade, tmesh; };
static void arena_leave(t3_wgpu *w, uint32_t gen, uint32_t n);
static void irec_free(struct irec *R);
struct sampler_entry { uint32_t key; WGPUSampler s; };

struct t3_wgpu {
  struct render_timer *timer;
  bool reversed, forward_shadows;
  uint64_t max_buffer;   /* the device's maxBufferSize (0: not read yet): an arena never grows past it */
  bool f32_filterable;   /* the device has float32-filterable (t3_wgpu_format_unfilterable) */
  WGPUDevice dev;
  WGPUQueue q;
  WGPUTextureFormat out_format;
  WGPUBuffer stream;
  size_t stream_size;
  uint32_t stream_gen;
  uint32_t stage_serial;   /* bumped when the stage starts over or the stream buffer is replaced: earlier offsets are stale */
  bool stream_ext;   /* the stream holds data for commands on an embedder's encoder (not yet known to be submitted) */
  size_t stream_short; /* what the stream lacked since the last begin_frame (draws that got no room): the next one grows by it */
  uint8_t *stage;
  size_t stage_n, stage_cap;
  /* the frame blocks streamed under this serial (t3_wgpu_stream_shared): another program's block of the same bytes
   * takes the same offset */
  struct { uint32_t serial, off, n; uint64_t h; } shared[64];
  /* the bind groups of a uniform block alone, shared by every program whose group is only that block (the same
   * binding and size: group-equivalent layouts), so a program change keeps the group bound */
  struct { uint32_t binding, bytes, gen; WGPUBindGroup bg; } ubg[32];
  int n_ubg;
  WGPUCommandEncoder enc;
  WGPURenderPassEncoder pass;
  /* submits: one per render (r187's), or deferred until t3_wgpu_flush, or
   * an embedder's encoder (never submitted here); `written`: how much of the
   * stage is already in the stream buffer */
  bool defer;
  WGPUCommandEncoder ext;
  size_t written;
  /* t3_renderer_set_encoder_hook: told of each encoder of our own as it opens and before it finishes */
  void (*enc_hook)(void *user, uintptr_t enc, bool end);
  void *enc_hook_user;
  /* what the embedder hooks cost (t3__wgpu_counters, test_wgpu_external):
   * bind groups made, pass state set and set calls skipped */
  unsigned n_bg_made, n_sets, n_sets_skipped;
  unsigned n_msaa_discards;   /* passes whose multisampled colour was resolved and not stored (t3__wgpu_msaa_discards) */
  unsigned n_vertex_buffers_made;
  struct vbuse *vertex_uses;
  /* what the open pass has bound (t3_wgpu_set_*): a draw re-sets only what
   * changed. Each setter is a call through the WebGPU API (in a browser a
   * JS call and a command for the GPU process). The slots hold no reference
   * (an AddRef and a Release a change were two more API calls each, host
   * calls in a cart): instead every place three.c releases a pipeline, bind
   * group or buffer first forgets it here (forget_*), so a released object's
   * address, reused by a new one, can never compare equal and skip a set
   * (a bind group evicted from a program's ring, a renamed vertex buffer).
   * The pass encoder keeps what it recorded alive itself. */
  struct {
    WGPURenderPipeline pipe;
    WGPUBindGroup bg[T3_GEN_MAX_GROUPS];
    uint32_t nd[T3_GEN_MAX_GROUPS], offs[T3_GEN_MAX_GROUPS][8];
    WGPUBuffer vb[16];
    uint64_t voff[16];
    WGPUBuffer ib;
    uint32_t ifmt;
  } bound;
  struct sampler_entry samplers[64];
  int n_samplers;
  /* the instance record arenas (t3_wgpu_instance_record), one a record stride */
  struct rarena { uint32_t unit; bool index; struct vbuf *vb; uint32_t cap, top, live, gen; } arenas[24];
  int n_arenas;
  /* r187's mipmap generator (WebGPUTexturePassUtils): one pipeline per format */
  WGPUShaderModule mip_module, cube_mip_module;
  WGPUSampler cube_mip_sampler;
  struct { WGPUTextureFormat fmt; WGPURenderPipeline p; } cube_mip_pipes[4];
  int n_cube_mip_pipes;
  WGPUSampler mip_sampler;
  WGPUBuffer mip_noflip, mip_flip;
  struct { WGPUTextureFormat fmt; bool array; WGPURenderPipeline p; } mip_pipes[8];
  int n_mip_pipes;
  WGPURenderPipeline depth_resolves[8];
  struct t3_wgpu_cull *cull;   /* triangle culling (gen_wgpu_cull.inc), made on first use */
};
static void cull_free(t3_wgpu *w);

WGPUDevice t3_wgpu_device(t3_wgpu *w) { return w->dev; }
void t3_wgpu_set_reversed_depth(t3_wgpu *w, bool on) { w->reversed = on; }
void t3_wgpu_set_forward_shadows(t3_wgpu *w, bool on) { w->forward_shadows = on; }
#define SHADOW_REV(w) ((w)->reversed && !(w)->forward_shadows)
#define SHADOW_FMT(w) (SHADOW_REV(w) ? WGPUTextureFormat_Depth32Float : WGPUTextureFormat_Depth24Plus)
WGPUTextureFormat t3_wgpu_depth_format(const t3_wgpu *w) { return w->reversed ? WGPUTextureFormat_Depth32Float : WGPUTextureFormat_Depth24Plus; }
bool t3_wgpu_compat(t3_wgpu *w) { return !wgpuDeviceHasFeature(w->dev, WGPUFeatureName_CoreFeaturesAndLimits); }
bool t3_wgpu_has_bc(t3_wgpu *w) { return wgpuDeviceHasFeature(w->dev, WGPUFeatureName_TextureCompressionBC); }

/* every live t3_wgpu, for forget_*: a program or an attribute is freed without naming its device's t3_wgpu */
#define MAX_LIVE 16
static t3_wgpu *live[MAX_LIVE];
static void forget_pipeline(WGPURenderPipeline p) {
  for (int k = 0; k < MAX_LIVE; k++)
    if (live[k] && live[k]->bound.pipe == p) live[k]->bound.pipe = NULL;
}
static void forget_bind_group(WGPUBindGroup g) {
  for (int k = 0; k < MAX_LIVE; k++)
    for (int i = 0; live[k] && i < T3_GEN_MAX_GROUPS; i++)
      if (live[k]->bound.bg[i] == g) live[k]->bound.bg[i] = NULL;
}
static void forget_buffer(WGPUBuffer b) {
  for (int k = 0; k < MAX_LIVE; k++) {
    if (!live[k]) continue;
    for (int i = 0; i < 16; i++) if (live[k]->bound.vb[i] == b) live[k]->bound.vb[i] = NULL;
    if (live[k]->bound.ib == b) live[k]->bound.ib = NULL;
  }
}
static void release_pipeline(WGPURenderPipeline p) { forget_pipeline(p); wgpuRenderPipelineRelease(p); }
static void release_bind_group(WGPUBindGroup g) { forget_bind_group(g); wgpuBindGroupRelease(g); }
static void release_buffer(WGPUBuffer b) { forget_buffer(b); wgpuBufferRelease(b); }

/* Dynamic vertex/index storage is registered by handle so bindings mark only
 * buffers that recorded commands can read. A use survives encoder detachment
 * and uniform-stream replacement. Queue submission, not GPU completion, makes
 * subsequent queue writes safe: writes and submitted draws are ordered. */
/* The table by handle grows with the buffers in it (at most two a bucket): every draw's buffer sets look their
 * buffers up in it, and a scene of many meshes with buffers of their own (thousands of InstancedMeshes) made chains
 * of dozens in a fixed table. The hash takes the product's high bits (the low ones depend on the handle's low bits
 * alone). */
static struct vbstore **vb_table;
static unsigned vb_bits, vb_n;
static size_t vb_hash(WGPUBuffer b) { return vb_bits ? (size_t)(((uint32_t)((uintptr_t)b >> 3) * 2654435761u) >> (32 - vb_bits)) : 0; }
static void vb_insert(struct vbstore *b) {
  if (!vb_table || vb_n + 1 > (2u << vb_bits)) {
    unsigned bits = vb_bits ? vb_bits + 1 : 10;
    struct vbstore **old = vb_table;
    unsigned old_n = vb_table ? 1u << vb_bits : 0;
    vb_table = calloc((size_t)1 << bits, sizeof *vb_table);
    T3_CHECK_ALLOC(vb_table);
    vb_bits = bits;
    for (unsigned i = 0; i < old_n; i++)
      for (struct vbstore *e = old[i], *next; e; e = next) {
        next = e->hash_next;
        size_t h = vb_hash(e->b);
        e->hash_next = vb_table[h]; vb_table[h] = e;
      }
    free(old);
  }
  size_t h = vb_hash(b->b);
  b->hash_next = vb_table[h]; vb_table[h] = b;
  vb_n++;
}
static bool vb_busy(const struct vbstore *b) {
  for (const struct vbuse *u = b->uses; u; u = u->buffer_next)
    if (u->internal || u->external) return true;
  return false;
}
static void vb_unlink_use(struct vbuse *u) {
  if (u->owner_prev) u->owner_prev->owner_next = u->owner_next;
  else u->owner->vertex_uses = u->owner_next;
  if (u->owner_next) u->owner_next->owner_prev = u->owner_prev;
  struct vbuse **p = &u->buffer->uses;
  while (*p != u) p = &(*p)->buffer_next;
  *p = u->buffer_next;
  free(u);
}
static void vb_free(struct vbstore *b) {
  struct vbstore **p = &vb_table[vb_hash(b->b)];
  while (*p != b) p = &(*p)->hash_next;
  *p = b->hash_next;
  vb_n--;
  while (b->uses) vb_unlink_use(b->uses);
  release_buffer(b->b);
  free(b);
}
static void vb_note_use(t3_wgpu *w, WGPUBuffer handle) {
  struct vbstore *b = vb_table ? vb_table[vb_hash(handle)] : NULL;
  while (b && b->b != handle) b = b->hash_next;
  if (!b) return; /* caller-owned buffer, never rewritten by these helpers */
  struct vbuse *u = b->uses;
  while (u && u->owner != w) u = u->buffer_next;
  if (!u) {
    u = calloc(1, sizeof *u); T3_CHECK_ALLOC(u);
    u->owner = w; u->buffer = b;
    u->buffer_next = b->uses; b->uses = u;
    u->owner_next = w->vertex_uses;
    if (u->owner_next) u->owner_next->owner_prev = u;
    w->vertex_uses = u;
  }
  if (w->ext && w->enc == w->ext) u->external = true;
  else u->internal = true;
}
static void vb_submitted(t3_wgpu *w, bool external) {
  for (struct vbuse *u = w->vertex_uses, *next; u; u = next) {
    next = u->owner_next;
    if (external) u->external = false; else u->internal = false;
    if (u->buffer->orphan && !vb_busy(u->buffer)) vb_free(u->buffer);
  }
}
static void vb_destroy_owner(t3_wgpu *w) {
  while (w->vertex_uses) {
    struct vbuse *u = w->vertex_uses;
    struct vbstore *b = u->buffer;
    vb_unlink_use(u);
    if (b->orphan && !vb_busy(b)) vb_free(b);
  }
}
static struct vbstore *vb_select(t3_wgpu *w, struct vbuf *v, size_t bytes, size_t capacity, WGPUBufferUsage usage) {
  struct vbstore *b = v->current;
  if (b && b->size >= bytes && b->usage == usage && !vb_busy(b)) return b;
  /* Discard obsolete capacities instead of accumulating every past size.
   * Encoders retain their uses until submission even after leaving the pool. */
  for (struct vbstore **p = &v->pool; *p;) {
    b = *p;
    if (b->size < bytes || b->usage != usage) {
      *p = b->pool_next;
      if (v->current == b) v->current = NULL;
      b->orphan = true;
      forget_buffer(b->b);
      if (!vb_busy(b)) vb_free(b);
    } else p = &b->pool_next;
  }
  for (b = v->pool; b; b = b->pool_next)
    if (b->size >= bytes && b->usage == usage && !vb_busy(b)) { v->current = b; return b; }
  b = calloc(1, sizeof *b); T3_CHECK_ALLOC(b);
  b->size = capacity; b->usage = usage;
  WGPUBufferDescriptor d = { .usage = usage | WGPUBufferUsage_CopyDst, .size = capacity };
  b->b = wgpuDeviceCreateBuffer(w->dev, &d);
  w->n_vertex_buffers_made++;
  vb_insert(b);
  b->pool_next = v->pool; v->pool = b; v->current = b;
  return b;
}
static void vb_drop(struct vbuf *v) {
  if (!v) return;
  if (v->rec) irec_free(v->rec);
  if (v->igen) arena_leave(v->iw, v->igen, v->in);
  if (v->cgen) arena_leave(v->cw, v->cgen, v->cn);
  if (v->tgen) arena_leave(v->tw, v->tgen, v->tn);
  for (struct vbstore *b = v->pool, *next; b; b = next) {
    next = b->pool_next;
    b->orphan = true;
    if (!vb_busy(b)) vb_free(b);
  }
  free(v);
}
unsigned t3_wgpu_vertex_buffer_creates(const t3_wgpu *w) { return w->n_vertex_buffers_made; }
void t3_wgpu_floats_free(void **slot) { vb_drop(*slot); *slot = NULL; }

t3_wgpu *t3_wgpu_new(WGPUDevice device, WGPUQueue queue, WGPUTextureFormat out_format) {
  t3_wgpu *w = calloc(1, sizeof *w);
  T3_CHECK_ALLOC(w);
  for (int k = 0; k < MAX_LIVE; k++) if (!live[k]) { live[k] = w; break; }
  w->dev = device;
  w->q = queue;
  w->out_format = out_format;
  w->f32_filterable = wgpuDeviceHasFeature(device, WGPUFeatureName_Float32Filterable);
  return w;
}
bool t3_wgpu_float32_filterable(const t3_wgpu *w) { return w->f32_filterable; }
bool t3_wgpu_format_unfilterable(const t3_wgpu *w, WGPUTextureFormat fmt) {
  static int old = -1;
  if (old < 0) { const char *e = getenv("T3_TEST_WGPU_F32_OLD"); old = e && atoi(e) == 1; }
  if (old || w->f32_filterable) return false;
  return fmt == WGPUTextureFormat_R32Float || fmt == WGPUTextureFormat_RG32Float || fmt == WGPUTextureFormat_RGBA32Float;
}
/* Render timings. The only state a spontaneous callback sees is a reference
 * counted completion flag. It can outlive both the buffer and the renderer. */
enum { TIMER_SLOTS = 4 };
typedef struct { atomic_int refs, status; } timer_flag;
typedef struct {
  WGPUBuffer buffer;
  timer_flag *flag;
  unsigned frame;
  uint64_t serial;
  enum { TIMER_IDLE, TIMER_OWNED, TIMER_EXTERNAL, TIMER_MAPPING } state;
} timer_slot;
struct render_timer {
  WGPUQuerySet queries;
  WGPUBuffer resolve;
  timer_slot slots[TIMER_SLOTS];
  uint64_t issued, received;
};

static void timer_unref(timer_flag *f) {
  if (atomic_fetch_sub(&f->refs, 1) == 1) free(f);
}
static void timer_ready(WGPUMapAsyncStatus status, WGPUStringView msg, void *data, void *unused) {
  (void)msg; (void)unused;
  timer_flag *f = data;
  atomic_store(&f->status, status == WGPUMapAsyncStatus_Success ? 1 : -1);
  timer_unref(f);
}
static void timer_destroy(struct render_timer *t) {
  if (!t) return;
  for (int i = 0; i < TIMER_SLOTS; i++) {
    wgpuBufferRelease(t->slots[i].buffer);
    timer_unref(t->slots[i].flag);
  }
  wgpuBufferRelease(t->resolve);
  wgpuQuerySetRelease(t->queries);
  free(t);
}

/* The command reading into this buffer must already have been submitted.
 * Detaching an external encoder does not submit it. */
static void timer_submitted(t3_wgpu *w, bool external) {
  if (!w->timer) return;
  for (int i = 0; i < TIMER_SLOTS; i++) {
    timer_slot *s = &w->timer->slots[i];
    if (s->state != (external ? TIMER_EXTERNAL : TIMER_OWNED)) continue;
    s->state = TIMER_MAPPING;
    atomic_store(&s->flag->status, 0);
    atomic_fetch_add(&s->flag->refs, 1);
    wgpuBufferMapAsync(s->buffer, WGPUMapMode_Read, 0, 16, (WGPUBufferMapCallbackInfo){
        .mode = WGPUCallbackMode_AllowSpontaneous, .callback = timer_ready, .userdata1 = s->flag });
  }
}

/* Bracket the complete render (shadows through output conversion) using
 * portable pass writes. No command-encoder timestamp extension is required. */
static void timer_mark(t3_wgpu *w, int i, bool end) {
  uint32_t first = (uint32_t)i * 2;
  WGPUPassTimestampWrites writes = { .querySet = w->timer->queries,
      .beginningOfPassWriteIndex = end ? WGPU_QUERY_SET_INDEX_UNDEFINED : first,
      .endOfPassWriteIndex = end ? first + 1 : WGPU_QUERY_SET_INDEX_UNDEFINED };
  WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(w->enc,
      &(WGPUComputePassDescriptor){ .timestampWrites = &writes });
  wgpuComputePassEncoderEnd(pass);
  wgpuComputePassEncoderRelease(pass);
}

int t3_wgpu_timer_begin(t3_wgpu *w, t3_render_info *info) {
  if (info->gpu_timer_supported < 0)
    info->gpu_timer_supported = wgpuDeviceHasFeature(w->dev, WGPUFeatureName_TimestampQuery) ? 1 : 0;
  if (!info->gpu_timer_supported) return -1;
  struct render_timer *t = w->timer;
  if (!t) {
    w->timer = t = calloc(1, sizeof *t);
    T3_CHECK_ALLOC(t);
    t->queries = wgpuDeviceCreateQuerySet(w->dev, &(WGPUQuerySetDescriptor){
        .type = WGPUQueryType_Timestamp, .count = TIMER_SLOTS * 2 });
    t->resolve = wgpuDeviceCreateBuffer(w->dev, &(WGPUBufferDescriptor){
        .usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc, .size = 16 });
    for (int i = 0; i < TIMER_SLOTS; i++) {
      timer_slot *s = &t->slots[i];
      s->buffer = wgpuDeviceCreateBuffer(w->dev, &(WGPUBufferDescriptor){
          .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = 16 });
      s->flag = malloc(sizeof *s->flag);
      T3_CHECK_ALLOC(s->flag);
      atomic_init(&s->flag->refs, 1);
      atomic_init(&s->flag->status, 0);
    }
  }
  int next = -1;
  for (int i = 0; i < TIMER_SLOTS; i++) {
    timer_slot *s = &t->slots[i];
    if (s->state == TIMER_MAPPING) {
      int status = atomic_load(&s->flag->status);
      if (!status) continue;
      if (status > 0) {
        const uint64_t *ns = wgpuBufferGetConstMappedRange(s->buffer, 0, 16);
        if (ns && ns[1] >= ns[0]) {
          _Static_assert(T3_GPU_SAMPLE_CAP >= TIMER_SLOTS, "timer results must fit the readback ring");
          double ms = (double)(ns[1] - ns[0]) / 1e6;
          info->gpu_samples[info->gpu_sample_count++] = (t3_gpu_sample){ s->frame, ms };
          if (s->serial > t->received) {
            info->gpu_ms = ms;
            info->gpu_frame = s->frame;
            t->received = s->serial;
          }
        }
        wgpuBufferUnmap(s->buffer);
      }
      s->state = TIMER_IDLE;
    }
    if (next < 0 && s->state == TIMER_IDLE) next = i;
  }
  if (next >= 0) {
    timer_slot *s = &t->slots[next];
    s->serial = ++t->issued;
    s->frame = info->frame;
    timer_mark(w, next, false);
  }
  return next;
}

void t3_wgpu_timer_end(t3_wgpu *w, int i) {
  timer_mark(w, i, true);
  timer_slot *s = &w->timer->slots[i];
  wgpuCommandEncoderResolveQuerySet(w->enc, w->timer->queries, (uint32_t)i * 2, 2, w->timer->resolve, 0);
  wgpuCommandEncoderCopyBufferToBuffer(w->enc, w->timer->resolve, 0, s->buffer, 0, 16);
  s->state = w->ext ? TIMER_EXTERNAL : TIMER_OWNED;
}

void t3_wgpu_destroy(t3_wgpu *w) {
  if (!w) return;
  timer_destroy(w->timer);
  vb_destroy_owner(w);
  for (int k = 0; k < MAX_LIVE; k++) if (live[k] == w) live[k] = NULL;
  if (w->stream) wgpuBufferRelease(w->stream);
  for (int i = 0; i < w->n_samplers; i++) wgpuSamplerRelease(w->samplers[i].s);
  for (int i = 0; i < w->n_mip_pipes; i++) wgpuRenderPipelineRelease(w->mip_pipes[i].p);
  for (int i = 0; i < 8; i++) if (w->depth_resolves[i]) wgpuRenderPipelineRelease(w->depth_resolves[i]);
  if (w->mip_module) wgpuShaderModuleRelease(w->mip_module);
  for (int i = 0; i < w->n_cube_mip_pipes; i++) wgpuRenderPipelineRelease(w->cube_mip_pipes[i].p);
  if (w->cube_mip_module) wgpuShaderModuleRelease(w->cube_mip_module);
  if (w->cube_mip_sampler) wgpuSamplerRelease(w->cube_mip_sampler);
  if (w->mip_sampler) wgpuSamplerRelease(w->mip_sampler);
  if (w->mip_noflip) wgpuBufferRelease(w->mip_noflip);
  if (w->mip_flip) wgpuBufferRelease(w->mip_flip);
  for (int i = 0; i < w->n_arenas; i++) vb_drop(w->arenas[i].vb);
  for (int i = 0; i < w->n_ubg; i++) wgpuBindGroupRelease(w->ubg[i].bg);
  cull_free(w);
  free(w->stage);
  free(w);
}

/* ── programs ───────────────────────────────────────────────────────── */
static WGPUShaderModule module(t3_wgpu *w, const char *code) {
  WGPUShaderSourceWGSL wgsl = { .chain = { .sType = WGPUSType_ShaderSourceWGSL }, .code = SV(code) };
  WGPUShaderModuleDescriptor d = { .nextInChain = &wgsl.chain };
  return wgpuDeviceCreateShaderModule(w->dev, &d);
}
static WGPUTextureSampleType sample_type(t3_bk_sample_type s) {
  switch (s) {
  case T3_BK_SAMPLE_UNFILTERABLE_FLOAT: return WGPUTextureSampleType_UnfilterableFloat;
  case T3_BK_SAMPLE_DEPTH: return WGPUTextureSampleType_Depth;
  case T3_BK_SAMPLE_SINT: return WGPUTextureSampleType_Sint;
  case T3_BK_SAMPLE_UINT: return WGPUTextureSampleType_Uint;
  default: return WGPUTextureSampleType_Float;
  }
}
static WGPUTextureViewDimension view_dim(t3_bk_tex_dim d) {
  switch (d) {
  case T3_BK_DIM_CUBE: return WGPUTextureViewDimension_Cube;
  case T3_BK_DIM_2D_ARRAY: return WGPUTextureViewDimension_2DArray;
  case T3_BK_DIM_3D: return WGPUTextureViewDimension_3D;
  default: return WGPUTextureViewDimension_2D;
  }
}

/* a group's bind group layout: the uniform struct (a dynamic offset into the frame stream), its textures +
 * samplers, its extra buffers (dynamic offsets too). Bit t of ufloat: texture t is bound with an unfilterable
 * format (t3_wgpu_format_unfilterable), so a slot the program declares filterable says unfilterable-float with a
 * non-filtering sampler (r187 WebGPUBindingUtils: FloatType without float32-filterable) */
static WGPUBindGroupLayout group_layout(t3_wgpu *w, const t3_gen_gl *g, int i, uint32_t ufloat) {
  const struct gen_wgpu_prog *wg = g->wg;
  const t3_bk_group_layout *L = g->src->groups[i];
  WGPUBindGroupLayoutEntry e[1 + 2 * T3_GEN_MAX_TEXTURES + T3_GEN_MAX_BUFFERS];
  int n = 0;
  memset(e, 0, sizeof e);
  if (g->bytes[i]) {
    e[n].binding = L->uniform_binding;
    e[n].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    e[n].buffer.type = WGPUBufferBindingType_Uniform;
    e[n].buffer.hasDynamicOffset = 1;
    e[n].buffer.minBindingSize = g->bytes[i];
    n++;
  }
  for (int t = 0; t < wg->n_tex[i]; t++) {
    const t3_bk_texture_layout *T = wg->tex[i][t];
    bool uf = (ufloat >> t & 1) && T->sample == T3_BK_SAMPLE_FLOAT && !T->compare_sampler;
    e[n].binding = T->binding;
    e[n].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    e[n].texture.sampleType = uf ? WGPUTextureSampleType_UnfilterableFloat : sample_type(T->sample);
    e[n].texture.viewDimension = view_dim(T->dim);
    n++;
    if (T->has_sampler) {
      e[n].binding = T->sampler_binding;
      e[n].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
      e[n].sampler.type = T->compare_sampler ? WGPUSamplerBindingType_Comparison
                        : uf || T->sample == T3_BK_SAMPLE_UNFILTERABLE_FLOAT ? WGPUSamplerBindingType_NonFiltering
                        : WGPUSamplerBindingType_Filtering;
      n++;
    }
  }
  for (int bi = 0; bi < g->n_buffers; bi++) {
    if ((int)g->buf[bi].point != i) continue;
    e[n].binding = g->buf[bi].ubo;
    e[n].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    e[n].buffer.type = L->buffers[g->buf[bi].index].storage ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Uniform;
    e[n].buffer.hasDynamicOffset = 1;
    e[n].buffer.minBindingSize = g->buf[bi].bytes;
    n++;
  }
  WGPUBindGroupLayoutDescriptor d = { .entryCount = (size_t)n, .entries = e };
  return wgpuDeviceCreateBindGroupLayout(w->dev, &d);
}
/* the mask's bits that change the group's layout (filterable slots only) */
static uint32_t ufloat_bits(const struct gen_wgpu_prog *wg, int i, uint32_t ufloat) {
  uint32_t m = 0;
  for (int t = 0; t < wg->n_tex[i] && t < 32; t++)
    if ((ufloat >> t & 1) && wg->tex[i][t]->sample == T3_BK_SAMPLE_FLOAT && !wg->tex[i][t]->compare_sampler) m |= 1u << t;
  return m;
}
/* the group's layout for a mask (made on first use; the program's own for none) */
static WGPUBindGroupLayout group_layout_for(t3_wgpu *w, t3_gen_gl *g, int i, uint32_t ufloat) {
  struct gen_wgpu_prog *wg = g->wg;
  uint32_t m = ufloat_bits(wg, i, ufloat);
  if (!m) return wg->bgl[i];
  for (int k = 0; k < wg->n_ubgl[i]; k++) if (wg->ubgl[i][k].mask == m) return wg->ubgl[i][k].bgl;
  WGPUBindGroupLayout b = group_layout(w, g, i, m);
  if (wg->n_ubgl[i] < MAX_UVAR) wg->ubgl[i][wg->n_ubgl[i]++] = (struct ubgl){ m, b };
  else { wgpuBindGroupLayoutRelease(wg->ubgl[i][MAX_UVAR - 1].bgl); wg->ubgl[i][MAX_UVAR - 1] = (struct ubgl){ m, b }; }
  return b;
}
/* the pipeline layout for a state's masks */
static WGPUPipelineLayout pipeline_layout_for(t3_wgpu *w, t3_gen_gl *g, const uint32_t *ufloat) {
  struct gen_wgpu_prog *wg = g->wg;
  uint32_t m[T3_GEN_MAX_GROUPS] = { 0 };
  bool any = false;
  for (int i = 0; i < g->n_groups; i++) any |= (m[i] = ufloat_bits(wg, i, ufloat[i])) != 0;
  if (!any) return wg->layout;
  for (int k = 0; k < wg->n_ulayouts; k++) if (!memcmp(wg->ulayouts[k].mask, m, sizeof m)) return wg->ulayouts[k].layout;
  WGPUBindGroupLayout bgl[T3_GEN_MAX_GROUPS];
  for (int i = 0; i < g->n_groups; i++) bgl[i] = group_layout_for(w, g, i, m[i]);
  WGPUPipelineLayoutDescriptor pd = { .bindGroupLayoutCount = (size_t)g->n_groups, .bindGroupLayouts = bgl };
  WGPUPipelineLayout l = wgpuDeviceCreatePipelineLayout(w->dev, &pd);
  int k = wg->n_ulayouts < MAX_UVAR ? wg->n_ulayouts++ : MAX_UVAR - 1;
  if (k == MAX_UVAR - 1 && wg->ulayouts[k].layout) wgpuPipelineLayoutRelease(wg->ulayouts[k].layout);   /* (a pipeline keeps its own) */
  memcpy(wg->ulayouts[k].mask, m, sizeof m);
  wg->ulayouts[k].layout = l;
  return l;
}

t3_gen_gl *t3_gen_wgpu_build(t3_wgpu *w, const t3_gen_program *src, t3_gen_params params, char *err, size_t errcap) {
  if (src->n_groups > T3_GEN_MAX_GROUPS) { snprintf(err, errcap, "%s: %d groups", src->state, src->n_groups); return NULL; }
  /* every binding is visible to both stages: the program's textures and
   * samplers count against each stage's limit (never dropped: a program over
   * it does not build, and the renderer names it) */
  {
    uint32_t nt = t3_gen_texture_count(src), ns = 0;
    for (int i = 0; i < src->n_groups; i++)
      for (uint32_t t = 0; t < src->groups[i]->n_textures; t++) ns += src->groups[i]->textures[t].has_sampler;
    WGPULimits lim = { 0 };
    uint32_t maxt = 16, maxs = 16, maxvb = 8;
    if (wgpuDeviceGetLimits(w->dev, &lim) == WGPUStatus_Success) {
      maxt = lim.maxSampledTexturesPerShaderStage; maxs = lim.maxSamplersPerShaderStage;
      if (lim.maxVertexBuffers) maxvb = lim.maxVertexBuffers;
    }
    /* the vertex buffers t3_wgpu_pipeline binds (the instance matrix columns share one, as r187's
     * InstancedInterleavedBuffer): a program over the device's maxVertexBuffers does not build and the
     * renderer names it, where a pipeline would be a validation error and the draw lost */
    uint32_t nvb = t3_gen_vertex_buffer_count(src);
    if (maxvb > 16) maxvb = 16;
    if (nvb > maxvb) {
      snprintf(err, errcap, "%s: %u vertex buffers, more than the %u the device allows", src->state, nvb, maxvb);
      return NULL;
    }
    if (maxt > T3_GEN_MAX_TEXTURES) maxt = T3_GEN_MAX_TEXTURES;
    if (maxs > T3_GEN_MAX_TEXTURES) maxs = T3_GEN_MAX_TEXTURES;
    if (nt > maxt || ns > maxs) {
      snprintf(err, errcap, "%s: %u textures and %u samplers, more than the %u and %u a shader stage may have", src->state, nt, ns, maxt, maxs);
      return NULL;
    }
  }
  char *vsrc = t3_gen_source(src, false, err, errcap);
  if (!vsrc) return NULL;
  char *vtt = t3_gen_apply_templates(vsrc, src, params, err, errcap);
  free(vsrc);
  if (!vtt) return NULL;
  /* the same position in every pipeline of the program: a depth prepass's and the colour pass's (gen_program.h) */
  char *vt = t3_gen_wgsl_invariant_position(vtt, src->state, err, errcap);
  free(vtt);
  if (!vt) return NULL;
  char *fsrc = t3_gen_source(src, true, err, errcap);
  if (!fsrc) { free(vt); return NULL; }
  char *ftt = t3_gen_apply_templates(fsrc, src, params, err, errcap);
  free(fsrc);
  if (!ftt) { free(vt); return NULL; }
  /* fewer values held across the light loop (t3_gen_sink_statements) */
  char *ft = t3_gen_sink_statements(ftt, true, NULL);
  free(ftt);
  if (!ft) { snprintf(err, errcap, "%s: out of memory", src->state); free(vt); return NULL; }
  /* (the colour program of a draw tested depth EQUAL over a prepass that drew its discards: t3_gen_params.no_discard) */
  bool discards = t3_gen_frag_discards(ft);
  if (params.no_discard) {
    int nd = 0;
    ft = t3_gen_drop_discards(ft, &nd);
    if (!ft) { snprintf(err, errcap, "%s: out of memory", src->state); free(vt); return NULL; }
  }
  t3_gen_gl *g = calloc(1, sizeof *g);
  struct gen_wgpu_prog *wg = calloc(1, sizeof *wg);
  T3_CHECK_ALLOC(g); T3_CHECK_ALLOC(wg);
  g->discards = discards;
  g->src = src;
  g->params = params;
  g->wg = wg;
  g->n_groups = src->n_groups;
  wg->vs = module(w, vt);
  wg->vtext = vt;
  wg->instance_index = strstr(vt, "instance_index") != NULL;
  wg->vertex_index = strstr(vt, "vertex_index") != NULL;
  wg->fs = module(w, ft);
  /* which groups the stages declare */
  for (int i = 0; i < src->n_groups; i++) {
    char tag[32];
    snprintf(tag, sizeof tag, "@group( %d )", i);
    wg->present[i] = strstr(vt, tag) || strstr(ft, tag);
  }
  wg->ftext = ft;
  /* groups: the uniform struct (a dynamic offset into the frame stream), its
   * textures + samplers, its extra buffers (dynamic offsets too) */
  for (int i = 0; i < src->n_groups; i++) {
    const t3_bk_group_layout *L = src->groups[i];
    if (wg->present[i] && L->uniform_bytes) {
      g->bytes[i] = L->uniform_bytes;
      g->mirror[i] = calloc(1, L->uniform_bytes);
      T3_CHECK_ALLOC(g->mirror[i]);
    }
    for (uint32_t t = 0; t < L->n_textures; t++) wg->tex[i][wg->n_tex[i]++] = &L->textures[t];   /* (counted against the limits above) */
    for (uint32_t k = 0; k < L->n_buffers && g->n_buffers < T3_GEN_MAX_BUFFERS; k++) {
      const t3_bk_buffer_layout *B = &L->buffers[k];
      uint32_t bytes = B->bytes;
      if (B->source && !strcmp(B->source, "boneMatrices")) bytes = (uint32_t)params.bones * 64;
      else if (B->source && !strcmp(B->source, "morphInfluences")) bytes = (uint32_t)params.morphs * 16;
      int bi = g->n_buffers++;
      g->buf[bi].bytes = bytes;
      g->buf[bi].source = B->source;
      g->buf[bi].name = B->name;
      g->buf[bi].group = (uint8_t)i;
      g->buf[bi].index = (uint8_t)k;
      g->buf[bi].point = (GLuint)i;          /* (WebGPU: the group it belongs to) */
      g->buf[bi].ubo = B->binding;           /* (WebGPU: its binding number) */
    }
    wg->bgl[i] = group_layout(w, g, i, 0);
  }
  WGPUPipelineLayoutDescriptor pd = { .bindGroupLayoutCount = (size_t)src->n_groups, .bindGroupLayouts = wg->bgl };
  wg->layout = wgpuDeviceCreatePipelineLayout(w->dev, &pd);
  t3_gen_common(g);
  return g;
}

void t3_gen_wgpu_free(t3_gen_gl *g) {
  if (!g || !g->wg) return;
  struct gen_wgpu_prog *wg = g->wg;
  for (int i = 0; i < wg->n_pipes; i++) release_pipeline(wg->pipes[i].p);
  free(wg->pipes);
  for (int i = 0; i < T3_GEN_MAX_GROUPS; i++) {
    for (int k = 0; k < wg->n_bgs[i]; k++) release_bind_group(wg->bgs[i][k].g);
    if (wg->bgl[i]) wgpuBindGroupLayoutRelease(wg->bgl[i]);
    for (int k = 0; k < wg->n_ubgl[i]; k++) wgpuBindGroupLayoutRelease(wg->ubgl[i][k].bgl);
    free(g->mirror[i]);
  }
  for (int i = 0; i < g->n_buffers; i++) free(g->buf[i].mirror);
  wgpuPipelineLayoutRelease(wg->layout);
  for (int k = 0; k < wg->n_ulayouts; k++) wgpuPipelineLayoutRelease(wg->ulayouts[k].layout);
  wgpuShaderModuleRelease(wg->vs);
  if (wg->vs_flip) wgpuShaderModuleRelease(wg->vs_flip);
  if (wg->fs_flip) wgpuShaderModuleRelease(wg->fs_flip);
  free(wg->vtext);
  free(wg->ftext);
  wgpuShaderModuleRelease(wg->fs);
  free(g->ops);
  free(g->ext_sl);
  free(wg);
  free(g);
}

/* ── pipelines ──────────────────────────────────────────────────────── */
static WGPUCompareFunction compare(int f) {
  /* three.js depth functions: Never, Always, Less, LessEqual, Equal, GreaterEqual, Greater, NotEqual */
  static const WGPUCompareFunction m[8] = { WGPUCompareFunction_Never, WGPUCompareFunction_Always, WGPUCompareFunction_Less,
    WGPUCompareFunction_LessEqual, WGPUCompareFunction_Equal, WGPUCompareFunction_GreaterEqual, WGPUCompareFunction_Greater,
    WGPUCompareFunction_NotEqual };
  return f >= 0 && f < 8 ? m[f] : WGPUCompareFunction_LessEqual;
}
/* ReversedDepthFuncs: less and greater trade places */
static WGPUCompareFunction depth_compare(int f, bool reversed) {
  WGPUCompareFunction c = compare(f);
  if (!reversed) return c;
  switch (c) {
  case WGPUCompareFunction_Less: return WGPUCompareFunction_Greater;
  case WGPUCompareFunction_LessEqual: return WGPUCompareFunction_GreaterEqual;
  case WGPUCompareFunction_Greater: return WGPUCompareFunction_Less;
  case WGPUCompareFunction_GreaterEqual: return WGPUCompareFunction_LessEqual;
  default: return c;
  }
}
static WGPUVertexFormat float_format(int n) {
  return n == 1 ? WGPUVertexFormat_Float32 : n == 2 ? WGPUVertexFormat_Float32x2 : n == 3 ? WGPUVertexFormat_Float32x3 : WGPUVertexFormat_Float32x4;
}
static int attr_components(const char *type) {
  if (!strcmp(type, "vec2")) return 2;
  if (!strcmp(type, "vec3")) return 3;
  if (!strcmp(type, "vec4")) return 4;
  return 1;
}

/* flip_y draws are rendered upside down (clip y negated), so the screen's y
 * runs the other way: r187's fragment programs take the y derivative of the
 * WebGPU framebuffer (y down; they negate dpdy where GL's dFdy points up),
 * which is the GL direction here. Every dpdy / dpdyFine / dpdyCoarse call
 * is negated, (-dpdy( ... )), so a normal map's tangent frame (built from
 * screen derivatives when the geometry has no tangents) and anything else
 * read along screen y matches the unflipped picture and GLES. */
static char *negate_dpdy(const char *src) {
  size_t n = strlen(src), cap = n * 2 + 64, o = 0;
  char *out = malloc(cap);
  T3_CHECK_ALLOC(out);
  /* close[i]: a ')' to emit after source byte i (nesting counted) */
  int *closes = calloc(n + 1, sizeof *closes);
  T3_CHECK_ALLOC(closes);
  for (size_t i = 0; i < n; i++) {
    bool start = !strncmp(src + i, "dpdy", 4) && (i == 0 || !(isalnum((unsigned char)src[i - 1]) || src[i - 1] == '_'));
    if (start) {
      size_t e = i + 4;
      if (!strncmp(src + e, "Fine", 4) || !strncmp(src + e, "Coarse", 6)) e += src[e] == 'F' ? 4 : 6;
      while (src[e] == ' ') e++;
      if (src[e] == '(') {
        int depth = 0;
        size_t c = e;
        for (; c < n; c++) {
          if (src[c] == '(') depth++;
          else if (src[c] == ')' && --depth == 0) break;
        }
        if (c < n) { out[o++] = '('; out[o++] = '-'; closes[c]++; }
      }
    }
    out[o++] = src[i];
    for (int k = 0; k < closes[i]; k++) out[o++] = ')';
    if (o + 8 > cap) { cap *= 2; out = realloc(out, cap); T3_CHECK_ALLOC(out); }
  }
  out[o] = 0;
  free(closes);
  return out;
}
static WGPUShaderModule flip_fragment(t3_wgpu *w, struct gen_wgpu_prog *wg) {
  if (!strstr(wg->ftext, "dpdy")) return wg->fs;   /* nothing reads screen y */
  if (!wg->fs_flip) {
    char *t = negate_dpdy(wg->ftext);
    wg->fs_flip = module(w, t);
    free(t);
  }
  return wg->fs_flip;
}

/* three.js's *Factor (200..210) and *Equation (100..104) constants, and WebGLState.setBlending's per-mode functions (renderer.c apply_blending), as
 * WebGPU blend state. WebGPU requires both factors One on a Min or Max equation (GL ignores them there). */
static WGPUBlendFactor wgpu_factor(int f) {
  static const WGPUBlendFactor map[] = { WGPUBlendFactor_Zero, WGPUBlendFactor_One, WGPUBlendFactor_Src, WGPUBlendFactor_OneMinusSrc, WGPUBlendFactor_SrcAlpha,
    WGPUBlendFactor_OneMinusSrcAlpha, WGPUBlendFactor_DstAlpha, WGPUBlendFactor_OneMinusDstAlpha, WGPUBlendFactor_Dst, WGPUBlendFactor_OneMinusDst, WGPUBlendFactor_SrcAlphaSaturated };
  return f >= 0 && f <= 10 ? map[f] : WGPUBlendFactor_One;
}
static WGPUBlendOperation wgpu_equation(int e) {
  static const WGPUBlendOperation map[] = { WGPUBlendOperation_Add, WGPUBlendOperation_Subtract, WGPUBlendOperation_ReverseSubtract, WGPUBlendOperation_Min, WGPUBlendOperation_Max };
  return e >= 0 && e <= 4 ? map[e] : WGPUBlendOperation_Add;
}
static WGPUBlendComponent wgpu_component(int op, WGPUBlendFactor s, WGPUBlendFactor d) {
  WGPUBlendComponent c = { wgpu_equation(op), s, d };
  if (c.operation == WGPUBlendOperation_Min || c.operation == WGPUBlendOperation_Max) c.srcFactor = c.dstFactor = WGPUBlendFactor_One;
  return c;
}
static WGPUBlendState wgpu_blend_state(const t3_wgpu_state *st) {
  const WGPUBlendFactor Z = WGPUBlendFactor_Zero, O = WGPUBlendFactor_One, SA = WGPUBlendFactor_SrcAlpha, OSA = WGPUBlendFactor_OneMinusSrcAlpha, SC = WGPUBlendFactor_Src, OSC = WGPUBlendFactor_OneMinusSrc;
  WGPUBlendState b;
  switch (st->blend) {
  case 5: {   /* CustomBlending: the material's own factors and equations, the alpha ones defaulting to the color ones */
    int sa = st->bf[3] == 255 ? st->bf[0] : st->bf[3], da = st->bf[4] == 255 ? st->bf[1] : st->bf[4], ea = st->bf[5] == 255 ? st->bf[2] : st->bf[5];
    b.color = wgpu_component(st->bf[2], wgpu_factor(st->bf[0]), wgpu_factor(st->bf[1]));
    b.alpha = wgpu_component(ea, wgpu_factor(sa), wgpu_factor(da));
    break; }
  /* the rest as r187's WebGLState.setBlending (renderer.c apply_blending); r187 refuses Subtractive and Multiply without
   * premultipliedAlpha, three.c keeps their older straight-alpha functions there */
  case 2:   /* AdditiveBlending */
    b.color = wgpu_component(0, st->premult ? O : SA, O); b.alpha = wgpu_component(0, O, O); break;
  case 3:   /* SubtractiveBlending */
    if (st->premult) { b.color = wgpu_component(0, Z, OSC); b.alpha = wgpu_component(0, Z, O); }
    else { b.color = wgpu_component(0, Z, OSC); b.alpha = wgpu_component(0, Z, OSC); }
    break;
  case 4:   /* MultiplyBlending */
    if (st->premult) { b.color = wgpu_component(0, WGPUBlendFactor_Dst, OSA); b.alpha = wgpu_component(0, Z, O); }
    else { b.color = wgpu_component(0, Z, SC); b.alpha = wgpu_component(0, Z, SC); }
    break;
  default:  /* NormalBlending */
    b.color = wgpu_component(0, st->premult ? O : SA, OSA); b.alpha = wgpu_component(0, O, OSA); break;
  }
  return b;
}

bool t3_wgpu_reads_instance_index(const t3_gen_gl *g) { return g->wg->instance_index; }
bool t3_wgpu_reads_vertex_index(const t3_gen_gl *g) { return g->wg->vertex_index; }
WGPURenderPipeline t3_wgpu_pipeline(t3_wgpu *w, t3_gen_gl *g, const t3_wgpu_state *st) {
  struct gen_wgpu_prog *wg = g->wg;
  if (wg->last_pipe < wg->n_pipes && !memcmp(&wg->pipes[wg->last_pipe].st, st, sizeof *st)) return wg->pipes[wg->last_pipe].p;
  for (int i = 0; i < wg->n_pipes; i++) if (!memcmp(&wg->pipes[i].st, st, sizeof *st)) { wg->last_pipe = i; return wg->pipes[i].p; }
  /* vertex buffers: one per geometry attribute (float32), the instance
   * matrix columns (nodeAttribute0..3) from one instance-step buffer */
  const t3_gen_program *src = g->src;
  WGPUVertexBufferLayout vb[16];
  WGPUVertexAttribute va[16], vai[16], var[16];   /* (vai: the interleaved buffer's, var: the instance record's, kept together) */
  int nb = 0, na = 0, nai = 0, nar = 0, inst_buf = -1, icol_buf = -1, inter_buf = -1, rec_buf = -1;
  for (int a = 0; a < src->n_attributes && nb < 16; a++) {
    const t3_gen_attribute *A = &src->attributes[a];
    if (st->irec_mask >> a & 1) {   /* from the instance record (t3_wgpu_instance_record), at its offset */
      if (rec_buf < 0) {
        rec_buf = nb++;
        vb[rec_buf] = (WGPUVertexBufferLayout){ .stepMode = WGPUVertexStepMode_Instance, .arrayStride = (uint64_t)st->irec_stride * 4,
                                                .attributeCount = 0, .attributes = var };
      }
      var[nar++] = (WGPUVertexAttribute){ .format = float_format(attr_components(A->type)), .offset = (uint64_t)st->inter_off[a] * 4, .shaderLocation = A->location };
      vb[rec_buf].attributeCount++;
      continue;
    }
    if (st->inter_mask >> a & 1) {
      if (inter_buf < 0) {
        inter_buf = nb++;
        vb[inter_buf] = (WGPUVertexBufferLayout){ .stepMode = WGPUVertexStepMode_Vertex, .arrayStride = 0 /* below */, .attributeCount = 0, .attributes = vai };
      }
      vai[nai++] = (WGPUVertexAttribute){ .format = float_format(attr_components(A->type)), .offset = (uint64_t)st->inter_off[a] * 4, .shaderLocation = A->location };
      vb[inter_buf].attributeCount++;
      continue;
    }
    if (!strncmp(A->name, "nodeAttribute", 13)) {
      int col = A->name[13] - '0';
      if (inst_buf < 0) {
        inst_buf = nb++;
        vb[inst_buf] = (WGPUVertexBufferLayout){ .stepMode = WGPUVertexStepMode_Instance, .arrayStride = st->instance == 2 ? 80 : 64,
                                                 .attributeCount = 0, .attributes = &va[na] };
      }
      va[na++] = (WGPUVertexAttribute){ .format = WGPUVertexFormat_Float32x4, .offset = (uint64_t)col * 16, .shaderLocation = A->location };
      vb[inst_buf].attributeCount++;
      continue;
    }
    if (!strcmp(A->name, "instanceColor")) {   /* InstancedMesh.instanceColor: rgb float32 per instance */
      va[na] = (WGPUVertexAttribute){ .format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = A->location };
      vb[nb++] = (WGPUVertexBufferLayout){ .stepMode = WGPUVertexStepMode_Instance, .arrayStride = 12, .attributeCount = 1, .attributes = &va[na] };
      na++;
      icol_buf = nb - 1;
      continue;
    }
    int c = attr_components(A->type[0] == 'u' ? A->type + 1 : A->type);
    /* a uvecN input (skinIndex) reads uint32 (t3_wgpu_attribute_uint) */
    static const WGPUVertexFormat uf[5] = { 0, WGPUVertexFormat_Uint32, WGPUVertexFormat_Uint32x2, WGPUVertexFormat_Uint32x3, WGPUVertexFormat_Uint32x4 };
    va[na] = (WGPUVertexAttribute){ .format = A->type[0] == 'u' ? uf[c] : float_format(c), .offset = 0, .shaderLocation = A->location };
    /* (a geometry attribute by name may be an InstancedBufferAttribute: stepped per instance) */
    vb[nb++] = (WGPUVertexBufferLayout){ .stepMode = (st->named_instanced >> a) & 1 ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex,
                                         .arrayStride = 0 /* set per geometry: see below */,
                                         .attributeCount = 1, .attributes = &va[na] };
    na++;
  }
  /* geometry attribute buffers are tightly packed float32 of the geometry's
   * item size, which the program's type may exceed (vec4 uv1 from a vec2):
   * the stride comes in through the state */
  for (int b = 0, k = 0; b < nb; b++) {
    if (b == inst_buf || b == icol_buf || b == rec_buf) continue;
    vb[b].arrayStride = (uint64_t)st->strides[k++] * 4;
  }
  WGPUBlendState blend = wgpu_blend_state(st);
  WGPUColorTargetState ct = { .format = st->color, .blend = st->blend ? &blend : NULL,
                              .writeMask = st->color_write ? WGPUColorWriteMask_All : WGPUColorWriteMask_None };
  /* MRT: the pass's extra targets, written by the outputs this draw's program has (r187's mrt()), else masked */
  WGPUColorTargetState cts[4] = { ct };
  size_t nct = st->color ? 1 : 0;
  for (int k = 0; st->color && k < st->mrt_n && k < 3; k++)
    cts[nct++] = (WGPUColorTargetState){ .format = st->mrt_fmt[k], .writeMask = k < st->mrt_write ? WGPUColorWriteMask_All : WGPUColorWriteMask_None };
  WGPUFragmentState fs = { .module = st->flip_y ? flip_fragment(w, wg) : wg->fs, .entryPoint = SV("main"), .targetCount = nct, .targets = cts };
  WGPUDepthStencilState ds = { .format = st->depth, .depthWriteEnabled = st->depth_write ? WGPUOptionalBool_True : WGPUOptionalBool_False,
    .depthCompare = st->depth_test ? depth_compare(st->depth_func, st->reversed) : WGPUCompareFunction_Always,
    .stencilFront = { .compare = WGPUCompareFunction_Always, .failOp = WGPUStencilOperation_Keep, .depthFailOp = WGPUStencilOperation_Keep, .passOp = WGPUStencilOperation_Keep },
    .stencilBack = { .compare = WGPUCompareFunction_Always, .failOp = WGPUStencilOperation_Keep, .depthFailOp = WGPUStencilOperation_Keep, .passOp = WGPUStencilOperation_Keep },
    .stencilReadMask = 0xFFFFFFFF, .stencilWriteMask = 0xFFFFFFFF };
  static const WGPUPrimitiveTopology topo[4] = { WGPUPrimitiveTopology_TriangleList, WGPUPrimitiveTopology_LineList,
                                                 WGPUPrimitiveTopology_LineStrip, WGPUPrimitiveTopology_PointList };
  WGPUShaderModule vs = wg->vs;
  if (st->flip_y) {
    if (!wg->vs_flip) {
      /* every r187 vertex program ends `return varyings;` with the clip
       * position in varyings.builtinClipSpace: negate its y just before */
      const char *ret = "\treturn varyings;";
      char *at = strstr(wg->vtext, ret);
      if (!at || strstr(at + 1, ret) || !strstr(wg->vtext, "builtinClipSpace")) return NULL;
      size_t pre = (size_t)(at - wg->vtext);
      const char *neg = "\tvaryings.builtinClipSpace.y = - varyings.builtinClipSpace.y;\n";
      char *t = malloc(strlen(wg->vtext) + strlen(neg) + 1);
      T3_CHECK_ALLOC(t);
      memcpy(t, wg->vtext, pre);
      strcpy(t + pre, neg);
      strcat(t, at);
      wg->vs_flip = module(w, t);
      free(t);
    }
    vs = wg->vs_flip;
  }
  WGPURenderPipelineDescriptor d = {
    .layout = pipeline_layout_for(w, g, st->ufloat),
    .vertex = { .module = vs, .entryPoint = SV("main"), .bufferCount = (size_t)nb, .buffers = vb },
    .primitive = { .topology = topo[st->topology & 3], .frontFace = st->flip_y ? WGPUFrontFace_CW : WGPUFrontFace_CCW,
                   .cullMode = st->cull == 1 ? WGPUCullMode_Back : st->cull == 2 ? WGPUCullMode_Front : WGPUCullMode_None },
    .depthStencil = st->depth ? &ds : NULL,
    .multisample = { .count = st->samples > 1 ? st->samples : 1, .mask = 0xFFFFFFFF, .alphaToCoverageEnabled = st->a2c && st->samples > 1 },
    .fragment = &fs,
  };
  WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(w->dev, &d);
  if (wg->n_pipes == wg->cap_pipes) {
    wg->cap_pipes = wg->cap_pipes ? wg->cap_pipes * 2 : 8;
    wg->pipes = realloc(wg->pipes, (size_t)wg->cap_pipes * sizeof *wg->pipes);
    T3_CHECK_ALLOC(wg->pipes);
  }
  wg->last_pipe = wg->n_pipes;
  wg->pipes[wg->n_pipes++] = (struct pipe){ *st, p };
  return p;
}

static bool shared_off(void) {
  static int v = -1;   /* T3_TEST_WGPU_SHARED_OFF=1: every program's frame block streamed and bound on its own (a reference) */
  if (v < 0) v = getenv("T3_TEST_WGPU_SHARED_OFF") != NULL;
  return v;
}
/* ── bind groups ────────────────────────────────────────────────────── */
WGPUBindGroup t3_wgpu_bind_group(t3_wgpu *w, t3_gen_gl *g, int group, WGPUTextureView const *views, WGPUSampler const *samplers) {
  return t3_wgpu_bind_group_ex(w, g, group, views, samplers, 0);
}
WGPUBindGroup t3_wgpu_bind_group_ex(t3_wgpu *w, t3_gen_gl *g, int group, WGPUTextureView const *views, WGPUSampler const *samplers,
                                    uint32_t ufloat) {
  struct gen_wgpu_prog *wg = g->wg;
  int nt = wg->n_tex[group];
  /* a group that is its uniform block alone: one bind group for every program with that binding and size */
  if (!nt && g->bytes[group] && !shared_off()) {
    bool alone = true;
    for (int bi = 0; bi < g->n_buffers && alone; bi++) alone = (int)g->buf[bi].point != group;
    uint32_t binding = g->src->groups[group]->uniform_binding, bytes = g->bytes[group];
    if (alone) {
      int k = 0;
      while (k < w->n_ubg && !(w->ubg[k].binding == binding && w->ubg[k].bytes == bytes)) k++;
      if (k < w->n_ubg && w->ubg[k].gen == w->stream_gen) return w->ubg[k].bg;
      if (k < (int)(sizeof w->ubg / sizeof w->ubg[0])) {
        WGPUBindGroupEntry e = { .binding = binding, .buffer = w->stream, .offset = 0, .size = bytes };
        WGPUBindGroupDescriptor d = { .layout = group_layout_for(w, g, group, 0), .entryCount = 1, .entries = &e };
        WGPUBindGroup bg = wgpuDeviceCreateBindGroup(w->dev, &d);
        w->n_bg_made++;
        if (k < w->n_ubg) release_bind_group(w->ubg[k].bg);
        else w->n_ubg++;
        w->ubg[k].binding = binding, w->ubg[k].bytes = bytes, w->ubg[k].gen = w->stream_gen, w->ubg[k].bg = bg;
        return bg;
      }
    }
  }
  ufloat = ufloat_bits(wg, group, ufloat);
  for (int i = -1; i < wg->n_bgs[group]; i++) {
    int k = i < 0 ? wg->last_bg[group] : i;
    if (k >= wg->n_bgs[group]) continue;
    struct bg *b = &wg->bgs[group][k];
    if (b->gen == w->stream_gen && b->epoch == view_epoch && b->ufloat == ufloat && !memcmp(b->views, views, sizeof(WGPUTextureView) * (size_t)nt) &&
        !memcmp(b->samplers, samplers, sizeof(WGPUSampler) * (size_t)nt)) {
      wg->last_bg[group] = k;
      return b->g;
    }
  }
  const t3_bk_group_layout *L = g->src->groups[group];
  WGPUBindGroupEntry e[1 + 2 * T3_GEN_MAX_TEXTURES + T3_GEN_MAX_BUFFERS];
  int n = 0;
  memset(e, 0, sizeof e);
  if (g->bytes[group]) e[n++] = (WGPUBindGroupEntry){ .binding = L->uniform_binding, .buffer = w->stream, .offset = 0, .size = g->bytes[group] };
  for (int t = 0; t < nt; t++) {
    const t3_bk_texture_layout *T = wg->tex[group][t];
    e[n++] = (WGPUBindGroupEntry){ .binding = T->binding, .textureView = views[t] };
    if (T->has_sampler) e[n++] = (WGPUBindGroupEntry){ .binding = T->sampler_binding, .sampler = samplers[t] };
  }
  for (int bi = 0; bi < g->n_buffers; bi++)
    if ((int)g->buf[bi].point == group)
      e[n++] = (WGPUBindGroupEntry){ .binding = g->buf[bi].ubo, .buffer = w->stream, .offset = 0, .size = g->buf[bi].bytes };
  WGPUBindGroupDescriptor d = { .layout = group_layout_for(w, g, group, ufloat), .entryCount = (size_t)n, .entries = e };
  WGPUBindGroup bg = wgpuDeviceCreateBindGroup(w->dev, &d);
  w->n_bg_made++;
  int slot;
  if (wg->n_bgs[group] < MAX_BG) slot = wg->n_bgs[group]++;
  else { slot = wg->next_bg[group]; wg->next_bg[group] = (slot + 1) % MAX_BG; release_bind_group(wg->bgs[group][slot].g); }
  struct bg *b = &wg->bgs[group][slot];
  memset(b, 0, sizeof *b);
  memcpy(b->views, views, sizeof(WGPUTextureView) * (size_t)nt);
  memcpy(b->samplers, samplers, sizeof(WGPUSampler) * (size_t)nt);
  b->gen = w->stream_gen;
  b->epoch = view_epoch;
  b->ufloat = ufloat;
  b->g = bg;
  wg->last_bg[group] = slot;
  return bg;
}

/* ── the frame ──────────────────────────────────────────────────────── */
void t3_wgpu_flush(t3_wgpu *w) {
  if (!w->enc) return;
  if (w->enc != w->ext) {
    if (w->enc_hook) w->enc_hook(w->enc_hook_user, (uintptr_t)w->enc, true);
    WGPUCommandBufferDescriptor cd = { 0 };
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(w->enc, &cd);
    wgpuQueueSubmit(w->q, 1, &cb);
    timer_submitted(w, false);
    vb_submitted(w, false);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(w->enc);
  }
  w->enc = NULL;
}
/* the embedder submitted its encoder: the stream's data has been read by
 * every command recorded so far, so the next render may overwrite it */
void t3_wgpu_submitted(t3_wgpu *w) {
  t3_wgpu_flush(w);
  w->stream_ext = false;
  timer_submitted(w, true);
  vb_submitted(w, true);
}
void t3_wgpu_set_defer(t3_wgpu *w, bool on) { if (!on) t3_wgpu_flush(w); w->defer = on; }
void t3_wgpu_set_encoder_hook(t3_wgpu *w, void (*fn)(void *user, uintptr_t enc, bool end), void *user) { w->enc_hook = fn, w->enc_hook_user = user; }
void t3_wgpu_set_encoder(t3_wgpu *w, WGPUCommandEncoder enc) { t3_wgpu_flush(w); w->ext = enc; }
/* the stream's data staged since the last write (queue writes land before the submit) */
static void stage_write(t3_wgpu *w) {
  size_t end = (w->stage_n + 3) & ~(size_t)3;
  if (w->stream && end > w->written) t3_write_buffer(w->q, w->stream, w->written, w->stage + w->written, end - w->written);
  w->written = end;
}
void t3_wgpu_begin_frame(t3_wgpu *w, size_t estimate) {
  memo_epoch++;
  /* a render that ran out of stream drew with another draw's data: the
   * buffer grows by what it lacked (the estimate does not see every draw:
   * shadow casters are walked during the render), and stays grown */
  if (w->stream_short) {
    size_t need = w->stream_size + w->stream_short;
    if (estimate < need) estimate = need;
    w->stream_short = 0;
  }
  if (w->enc) {
    /* a frame is open (deferred or the embedder's encoder): keep streaming
     * into it while the rest of the buffer holds this render */
    if (w->stage_n + estimate + 256 <= w->stream_size) return;
    stage_write(w);   /* (data a render left unwritten, t3_renderer_render_depth_views: before the stage starts over) */
    t3_wgpu_flush(w);
  }
  /* commands recorded on an embedder's encoder read this buffer when the
   * embedder submits, after any queue write made now. Until the embedder
   * says it submitted (t3_wgpu_submitted), a render appends after the data
   * those commands read instead of overwriting it; once it has, the buffer
   * is reused from the start (queue writes made after a submit are ordered
   * after it). Only a buffer too small for the append is replaced (the
   * commands keep the old one alive). Keeping the buffer keeps its bind
   * groups: a new buffer is a new generation of them. */
  bool append = w->stream_ext && w->stream;
  size_t want = estimate < 65536 ? 65536 : estimate;
  if (append && ((w->stage_n + 255) & ~(size_t)255) + estimate + 256 > w->stream_size) {
    wgpuBufferRelease(w->stream);
    w->stream = NULL;
    append = false;
    if (want < w->stream_size) want = w->stream_size;
  }
  if (!append) {
    w->stage_n = 0;
    w->written = 0;
    w->stage_serial++;
  }
  w->stream_ext = append || w->ext != NULL;
  /* the stream buffer must exist (and be big enough) before bind groups refer
   * to it: a new buffer is a new generation of bind groups */
  if (!w->stream || w->stream_size < want) {
    if (w->stream) wgpuBufferRelease(w->stream);
    w->stream_size = want * 2;
    WGPUBufferDescriptor d = { .usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, .size = w->stream_size };
    w->stream = wgpuDeviceCreateBuffer(w->dev, &d);
    w->stream_gen++;
    w->stage_serial++;
  }
  if (w->stage_cap < w->stream_size) {
    w->stage_cap = w->stream_size;
    w->stage = realloc(w->stage, w->stage_cap);
    T3_CHECK_ALLOC(w->stage);
  }
  if (w->ext) w->enc = w->ext;
  else {
    WGPUCommandEncoderDescriptor ed = { 0 };
    w->enc = wgpuDeviceCreateCommandEncoder(w->dev, &ed);
    if (w->enc_hook) w->enc_hook(w->enc_hook_user, (uintptr_t)w->enc, false);
  }
}
uint32_t t3_wgpu_stream(t3_wgpu *w, const void *data, uint32_t n) {
  size_t off = (w->stage_n + 255) & ~(size_t)255;
  if (off + n > w->stream_size) {   /* (the estimate was too small: drawn with stale data; begin_frame grows it next frame) */
    w->stream_short += (n + 255) & ~(size_t)255;
    return 0;
  }
  memcpy(w->stage + off, data, n);
  w->stage_n = off + n;
  return (uint32_t)off;
}
uint32_t t3_wgpu_stream_keep(t3_wgpu *w, uint32_t *tok, uint32_t *off, const void *data, uint32_t n, bool changed) {
  if (!changed && *tok && *tok == w->stage_serial) return *off;
  size_t short_before = w->stream_short;
  uint32_t o = t3_wgpu_stream(w, data, n);
  *tok = w->stream_short == short_before ? w->stage_serial : 0;   /* (no room: not kept) */
  *off = o;
  return o;
}
uint32_t t3_wgpu_stream_shared(t3_wgpu *w, uint32_t *tok, uint32_t *off, const void *data, uint32_t n, bool changed) {
  if (!changed && *tok && *tok == w->stage_serial) return *off;
  if (shared_off()) return t3_wgpu_stream_keep(w, tok, off, data, n, true);
  uint64_t h = 0xCBF29CE484222325ull;
  const uint8_t *b = data;
  for (uint32_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
  int k = (int)((h ^ (h >> 29) ^ n) & 63);
  if (w->shared[k].serial == w->stage_serial && w->stage_serial && w->shared[k].n == n && w->shared[k].h == h &&
      !memcmp(w->stage + w->shared[k].off, data, n)) {
    *tok = w->stage_serial;
    *off = w->shared[k].off;
    return *off;
  }
  uint32_t o = t3_wgpu_stream_keep(w, tok, off, data, n, true);
  if (*tok) { w->shared[k].serial = w->stage_serial; w->shared[k].off = o; w->shared[k].n = n; w->shared[k].h = h; }
  return o;
}
WGPUBuffer t3_wgpu_stream_buffer(t3_wgpu *w) { return w->stream; }
uint32_t t3_wgpu_stage_serial(const t3_wgpu *w) { return w->stage_serial; }
const uint8_t *t3_wgpu_staged(const t3_wgpu *w, uint32_t off) { return w->stage + off; }
void t3_wgpu_begin_pass(t3_wgpu *w, const t3_wgpu_pass *p) {
  WGPURenderPassColorAttachment ca = { .view = p->color, .resolveTarget = p->resolve, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
    .loadOp = p->load_color ? WGPULoadOp_Load : WGPULoadOp_Clear,
    .storeOp = p->discard_msaa && p->resolve ? WGPUStoreOp_Discard : WGPUStoreOp_Store,
    .clearValue = { p->clear[0], p->clear[1], p->clear[2], p->clear[3] } };
  WGPURenderPassDepthStencilAttachment da = { .view = p->depth, .depthLoadOp = p->load_depth ? WGPULoadOp_Load : WGPULoadOp_Clear,
    .depthStoreOp = WGPUStoreOp_Store, .depthClearValue = p->depth_clear_set ? p->clear_depth : w->reversed ? 0.0f : 1.0f };
  if (p->stencil) {
    da.stencilLoadOp = p->load_depth ? WGPULoadOp_Load : WGPULoadOp_Clear;
    da.stencilStoreOp = WGPUStoreOp_Store;
    da.stencilClearValue = p->clear_stencil;
  }
  WGPURenderPassColorAttachment cas[4] = { ca };
  int nc = p->color ? 1 : 0;
  for (int k = 0; p->color && k < p->mrt_n && k < 3; k++)
    cas[nc++] = (WGPURenderPassColorAttachment){ .view = p->mrt[k], .resolveTarget = p->mrt_resolve[k], .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED,
      .loadOp = p->load_color ? WGPULoadOp_Load : WGPULoadOp_Clear,
      .storeOp = p->discard_msaa && p->mrt_resolve[k] ? WGPUStoreOp_Discard : WGPUStoreOp_Store, .clearValue = { 0, 0, 0, 0 } };
  WGPURenderPassDescriptor d = { .colorAttachmentCount = (size_t)nc, .colorAttachments = cas, .depthStencilAttachment = p->depth ? &da : NULL };
  w->pass = wgpuCommandEncoderBeginRenderPass(w->enc, &d);
  if (p->discard_msaa && p->resolve) w->n_msaa_discards++;
  if (p->vw > 0) wgpuRenderPassEncoderSetViewport(w->pass, (float)p->vx, (float)p->vy, (float)p->vw, (float)p->vh, p->dmax > 0 ? p->dmin : 0, p->dmax > 0 ? p->dmax : 1);
  if (p->scissor) wgpuRenderPassEncoderSetScissorRect(w->pass, (uint32_t)p->sx, (uint32_t)p->sy, (uint32_t)p->sw, (uint32_t)p->sh);
}
WGPURenderPassEncoder t3_wgpu_pass_encoder(t3_wgpu *w) { return w->pass; }
unsigned t3_wgpu_msaa_discards(const t3_wgpu *w) { return w->n_msaa_discards; }
void t3_wgpu_counters(const t3_wgpu *w, unsigned out[3]) { out[0] = w->n_bg_made; out[1] = w->n_sets; out[2] = w->n_sets_skipped; }
void t3_wgpu_set_pipeline(t3_wgpu *w, WGPURenderPipeline p) {
  if (w->bound.pipe == p) { w->n_sets_skipped++; return; }
  w->n_sets++;
  w->bound.pipe = p;
  wgpuRenderPassEncoderSetPipeline(w->pass, p);
}
void t3_wgpu_set_bind_group(t3_wgpu *w, int group, WGPUBindGroup bg, int nd, const uint32_t *offs) {
  if (group < 0 || group >= T3_GEN_MAX_GROUPS || nd > 8) {   /* untracked: the slot is unknown after it */
    if (group >= 0 && group < T3_GEN_MAX_GROUPS) w->bound.bg[group] = NULL;
    wgpuRenderPassEncoderSetBindGroup(w->pass, (uint32_t)group, bg, (size_t)nd, offs);
    return;
  }
  if (w->bound.bg[group] == bg && w->bound.nd[group] == (uint32_t)nd && !memcmp(w->bound.offs[group], offs, sizeof(uint32_t) * (size_t)nd)) { w->n_sets_skipped++; return; }
  w->n_sets++;
  w->bound.bg[group] = bg;
  w->bound.nd[group] = (uint32_t)nd;
  memcpy(w->bound.offs[group], offs, sizeof(uint32_t) * (size_t)nd);
  wgpuRenderPassEncoderSetBindGroup(w->pass, (uint32_t)group, bg, (size_t)nd, offs);
}
/* (a buffer still bound in this pass was noted when it was bound: the pass's encoder, not yet submitted) */
void t3_wgpu_set_vertex_buffer(t3_wgpu *w, int slot, WGPUBuffer b, uint64_t off) {
  if (slot >= 0 && slot < 16) {
    if (w->bound.vb[slot] == b && w->bound.voff[slot] == off) { w->n_sets_skipped++; return; }
    w->bound.vb[slot] = b;
    w->bound.voff[slot] = off;
  }
  vb_note_use(w, b);
  w->n_sets++;
  wgpuRenderPassEncoderSetVertexBuffer(w->pass, (uint32_t)slot, b, off, WGPU_WHOLE_SIZE);
}
void t3_wgpu_set_index_buffer(t3_wgpu *w, WGPUBuffer b, uint32_t fmt) {
  if (w->bound.ib == b && w->bound.ifmt == fmt) { w->n_sets_skipped++; return; }
  vb_note_use(w, b);
  w->n_sets++;
  w->bound.ib = b;
  w->bound.ifmt = fmt;
  wgpuRenderPassEncoderSetIndexBuffer(w->pass, b, (WGPUIndexFormat)fmt, 0, WGPU_WHOLE_SIZE);
}
void t3_wgpu_end_pass(t3_wgpu *w) {
  wgpuRenderPassEncoderEnd(w->pass);
  wgpuRenderPassEncoderRelease(w->pass);
  w->pass = NULL;
  /* the next pass begins with nothing bound */
  memset(&w->bound, 0, sizeof w->bound);
}
void t3_wgpu_end_frame(t3_wgpu *w) {
  stage_write(w);
  if (!w->defer && !w->ext) t3_wgpu_flush(w);
}

/* ── mipmaps: r187's WebGPUTexturePassUtils, a pass per level drawing the
 * level above through a linear-min sampler over one big triangle ────── */
/* r187's mipmap shader (WebGPUTexturePassUtils): a level drawn from the one
 * above, the source bound with the view dimension the texture is bound with
 * (main_2d; main_2d_array for a DataArrayTexture, which in compatibility mode
 * may be bound only as a 2D array: the layer is the instance index) */
static const char mip_wgsl[] =
  "struct VarysStruct { @builtin( position ) Position: vec4f, @location( 0 ) vTex : vec2f, @location( 1 ) @interpolate(flat, either) vBaseArrayLayer: u32 };\n"
  "@group( 0 ) @binding ( 2 ) var<uniform> flipY: u32;\n"
  "@vertex fn mainVS( @builtin( vertex_index ) vertexIndex : u32, @builtin( instance_index ) instanceIndex : u32 ) -> VarysStruct {\n"
  "  var Varys : VarysStruct;\n"
  "  var pos = array( vec2f( -1, -1 ), vec2f( -1, 3 ), vec2f( 3, -1 ) );\n"
  "  let p = pos[ vertexIndex ];\n"
  "  let mult = select( vec2f( 0.5, -0.5 ), vec2f( 0.5, 0.5 ), flipY != 0 );\n"
  "  Varys.vTex = p * mult + vec2f( 0.5 );\n"
  "  Varys.Position = vec4f( p, 0, 1 );\n"
  "  Varys.vBaseArrayLayer = instanceIndex;\n"
  "  return Varys;\n"
  "}\n"
  "@group( 0 ) @binding( 0 ) var imgSampler : sampler;\n"
  "@group( 0 ) @binding( 1 ) var img2d : texture_2d<f32>;\n"
  "@fragment fn main_2d( Varys: VarysStruct ) -> @location( 0 ) vec4<f32> { return textureSample( img2d, imgSampler, Varys.vTex ); }\n"
  "@group( 0 ) @binding( 1 ) var img2dArray : texture_2d_array<f32>;\n"
  "@fragment fn main_2d_array( Varys: VarysStruct ) -> @location( 0 ) vec4<f32> { return textureSample( img2dArray, imgSampler, Varys.vTex, Varys.vBaseArrayLayer ); }\n";

static WGPURenderPipeline mip_pipeline(t3_wgpu *w, WGPUTextureFormat fmt, bool array) {
  for (int i = 0; i < w->n_mip_pipes; i++) if (w->mip_pipes[i].fmt == fmt && w->mip_pipes[i].array == array) return w->mip_pipes[i].p;
  if (!w->mip_module) {
    w->mip_module = module(w, mip_wgsl);
    WGPUSamplerDescriptor sd = { .addressModeU = WGPUAddressMode_ClampToEdge, .addressModeV = WGPUAddressMode_ClampToEdge,
      .addressModeW = WGPUAddressMode_ClampToEdge, .magFilter = WGPUFilterMode_Nearest, .minFilter = WGPUFilterMode_Linear,
      .mipmapFilter = WGPUMipmapFilterMode_Nearest, .lodMinClamp = 0, .lodMaxClamp = 32, .maxAnisotropy = 1 };
    w->mip_sampler = wgpuDeviceCreateSampler(w->dev, &sd);
    WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = 16 };
    w->mip_noflip = wgpuDeviceCreateBuffer(w->dev, &bd);
    w->mip_flip = wgpuDeviceCreateBuffer(w->dev, &bd);
    uint32_t zero[4] = { 0 }, one[4] = { 1 };
    t3_write_buffer(w->q, w->mip_noflip, 0, zero, 16);
    t3_write_buffer(w->q, w->mip_flip, 0, one, 16);
  }
  WGPUColorTargetState ct = { .format = fmt, .writeMask = WGPUColorWriteMask_All };
  WGPUFragmentState fs = { .module = w->mip_module, .entryPoint = SV(array ? "main_2d_array" : "main_2d"), .targetCount = 1, .targets = &ct };
  WGPURenderPipelineDescriptor d = {
    .vertex = { .module = w->mip_module, .entryPoint = SV("mainVS") },
    .primitive = { .topology = WGPUPrimitiveTopology_TriangleList, .cullMode = WGPUCullMode_None, .frontFace = WGPUFrontFace_CCW },
    .multisample = { .count = 1, .mask = 0xFFFFFFFF },
    .fragment = &fs };
  WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(w->dev, &d);
  if (w->n_mip_pipes < 8) { w->mip_pipes[w->n_mip_pipes].fmt = fmt; w->mip_pipes[w->n_mip_pipes].array = array; w->mip_pipes[w->n_mip_pipes++].p = p; }
  return p;
}

static void generate_mipmaps_layers(t3_wgpu *w, WGPUTexture tex, WGPUTextureFormat fmt, uint32_t levels, uint32_t layers, bool array);
static void generate_mipmaps(t3_wgpu *w, WGPUTexture tex, WGPUTextureFormat fmt, uint32_t levels) { generate_mipmaps_layers(w, tex, fmt, levels, 1, false); }
/* each level from the one above, per layer. array: the texture is bound as a
 * 2D array (a DataArrayTexture): the source is the whole level above as a 2D
 * array, the layer picked by the instance, as r187's main_2d_array pass;
 * compatibility mode allows no 2D view of one layer for binding. (Cubes make
 * their chains on the CPU, cube_mips_cpu.) */
/* A level under MIP_TARGET_MIN texels on a side is drawn into a scratch target of at least that size (its own size as
 * the viewport and scissor, so every fragment and its derivatives are the ones drawing it in place gives: the same
 * bytes) and copied into the level. Mesa's lavapipe (26.0 and 26.2 on x86-64) drawing into such a level of a mipmapped
 * texture corrupts memory outside it now and then: on CI runners about one run in a hundred of a lit scene with a
 * mipmapped map came out with +Inf in every lit pixel from then on, and drawing those levels through a scratch target
 * (or not drawing them) never did in thousands. T3_TEST_MIP_DIRECT=1 draws every level in place, as before
 * (test_wgpu_mip_small's control). */
#define MIP_TARGET_MIN 8u
static bool mip_direct_test(void) {
  static int v = -1;
  if (v < 0) { const char *e = getenv("T3_TEST_MIP_DIRECT"); v = e && atoi(e); }
  return v;
}
static int mip_min_target;   /* the smallest side of a target a mip pass drew into, in the process (0: none yet) */
int t3_wgpu_mip_min_target(void) { return mip_min_target; }
static void generate_mipmaps_layers(t3_wgpu *w, WGPUTexture tex, WGPUTextureFormat fmt, uint32_t levels, uint32_t layers, bool array) {
  WGPURenderPipeline p = mip_pipeline(w, fmt, array);
  uint32_t tw = wgpuTextureGetWidth(tex), th = wgpuTextureGetHeight(tex);
  /* (three.c makes every mipmapped texture a copy's destination; one an embedder made without it is drawn in place) */
  bool copy_dst = (wgpuTextureGetUsage(tex) & WGPUTextureUsage_CopyDst) != 0;
  WGPUBindGroupLayout bgl = wgpuRenderPipelineGetBindGroupLayout(p, 0);
  /* into the open frame when there is one (its draws into the texture come first) */
  bool own = !w->enc || w->pass;
  WGPUCommandEncoder enc = own ? wgpuDeviceCreateCommandEncoder(w->dev, NULL) : w->enc;
  if (own && w->enc_hook) w->enc_hook(w->enc_hook_user, (uintptr_t)enc, false);
  for (uint32_t lv = 1; lv < levels; lv++) for (uint32_t layer = 0; layer < layers; layer++) {
    WGPUTextureViewDescriptor sv = { .format = fmt, .dimension = array ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D,
                                     .baseMipLevel = lv - 1, .mipLevelCount = 1, .baseArrayLayer = array ? 0 : layer,
                                     .arrayLayerCount = array ? layers : 1, .aspect = WGPUTextureAspect_All };
    WGPUTextureView src = wgpuTextureCreateView(tex, &sv);
    WGPUTextureViewDescriptor dv = { .format = fmt, .dimension = WGPUTextureViewDimension_2D, .baseMipLevel = lv, .mipLevelCount = 1,
                                     .baseArrayLayer = layer, .arrayLayerCount = 1, .aspect = WGPUTextureAspect_All };
    uint32_t lw = tw >> lv, lh = th >> lv;
    if (!lw) lw = 1;
    if (!lh) lh = 1;
    WGPUTexture scratch = NULL;
    if ((lw < MIP_TARGET_MIN || lh < MIP_TARGET_MIN) && copy_dst && !mip_direct_test()) {
      WGPUTextureDescriptor sd = { .label = SV("three.c mip scratch"), .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc,
                                   .dimension = WGPUTextureDimension_2D, .format = fmt, .mipLevelCount = 1, .sampleCount = 1,
                                   .size = { lw < MIP_TARGET_MIN ? MIP_TARGET_MIN : lw, lh < MIP_TARGET_MIN ? MIP_TARGET_MIN : lh, 1 } };
      scratch = wgpuDeviceCreateTexture(w->dev, &sd);
    }
    WGPUTextureView dst = scratch ? wgpuTextureCreateView(scratch, NULL) : wgpuTextureCreateView(tex, &dv);
    uint32_t side = scratch ? MIP_TARGET_MIN : (lw < lh ? lw : lh);
    if (!mip_min_target || (int)side < mip_min_target) mip_min_target = (int)side;
    WGPUBindGroupEntry e[3] = { { .binding = 0, .sampler = w->mip_sampler }, { .binding = 1, .textureView = src },
                                { .binding = 2, .buffer = w->mip_noflip, .size = 4 } };
    WGPUBindGroupDescriptor bd = { .layout = bgl, .entryCount = 3, .entries = e };
    WGPUBindGroup bg = wgpuDeviceCreateBindGroup(w->dev, &bd);
    WGPURenderPassColorAttachment ca = { .view = dst, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store };
    WGPURenderPassDescriptor pd = { .colorAttachmentCount = 1, .colorAttachments = &ca };
    WGPURenderPassEncoder pe = wgpuCommandEncoderBeginRenderPass(enc, &pd);
    wgpuRenderPassEncoderSetPipeline(pe, p);
    wgpuRenderPassEncoderSetBindGroup(pe, 0, bg, 0, NULL);
    if (scratch) {
      wgpuRenderPassEncoderSetViewport(pe, 0, 0, (float)lw, (float)lh, 0, 1);
      wgpuRenderPassEncoderSetScissorRect(pe, 0, 0, lw, lh);
    }
    wgpuRenderPassEncoderDraw(pe, 3, 1, 0, array ? layer : 0);
    wgpuRenderPassEncoderEnd(pe);
    wgpuRenderPassEncoderRelease(pe);
    if (scratch) {
      WGPUTexelCopyTextureInfo cs = { .texture = scratch, .aspect = WGPUTextureAspect_All };
      WGPUTexelCopyTextureInfo cd = { .texture = tex, .mipLevel = lv, .origin = { 0, 0, layer }, .aspect = WGPUTextureAspect_All };
      wgpuCommandEncoderCopyTextureToTexture(enc, &cs, &cd, &(WGPUExtent3D){ lw, lh, 1 });
      wgpuTextureRelease(scratch);   /* (the encoder holds it until its commands are done) */
    }
    wgpuBindGroupRelease(bg);
    wgpuTextureViewRelease(src);
    wgpuTextureViewRelease(dst);
  }
  if (own) {
    if (w->enc_hook) w->enc_hook(w->enc_hook_user, (uintptr_t)enc, true);
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
    wgpuQueueSubmit(w->q, 1, &cb);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(enc);
  }
  wgpuBindGroupLayoutRelease(bgl);
}

/* a cube target's mip chain: each level of each face from the whole cube at
 * the level above (a 2 x 2 average: the sample sits on the corner of four
 * texels), into a 2D texture and copied into place. Compatibility mode samples
 * a cube only as a whole cube and allows no 2D view of one face, so r187's
 * pass per face cannot run there. */
static const char cube_mip_wgsl[] =
  "struct V { @builtin( position ) p : vec4f, @location( 0 ) t : vec2f, @location( 1 ) @interpolate( flat, either ) i : u32 };\n"
  "@group( 0 ) @binding( 0 ) var s : sampler;\n"
  "@group( 0 ) @binding( 1 ) var c : texture_cube<f32>;\n"
  "@vertex fn vs( @builtin( vertex_index ) v : u32, @builtin( instance_index ) i : u32 ) -> V {\n"
  "  var pos = array( vec2f( -1, -1 ), vec2f( -1, 3 ), vec2f( 3, -1 ) );\n"
  "  var o : V;\n"
  "  o.p = vec4f( pos[ v ], 0, 1 );\n"
  "  o.t = vec2f( pos[ v ].x, -pos[ v ].y );\n"
  "  o.i = i;\n"
  "  return o;\n"
  "}\n"
  "@fragment fn fs( in : V ) -> @location( 0 ) vec4f {\n"
  "  let u = in.t.x; let v = in.t.y; let f = in.i % 6u;\n"
  "  var d = vec3f( -u, -v, -1 );\n"
  "  if ( f == 0u ) { d = vec3f( 1, -v, -u ); } else if ( f == 1u ) { d = vec3f( -1, -v, u ); }\n"
  "  else if ( f == 2u ) { d = vec3f( u, 1, v ); } else if ( f == 3u ) { d = vec3f( u, -1, -v ); }\n"
  "  else if ( f == 4u ) { d = vec3f( u, -v, 1 ); }\n"
  "  return textureSampleLevel( c, s, d, f32( in.i / 6u ) );\n"
  "}\n";
static WGPURenderPipeline cube_mip_pipeline(t3_wgpu *w, WGPUTextureFormat fmt) {
  for (int i = 0; i < w->n_cube_mip_pipes; i++) if (w->cube_mip_pipes[i].fmt == fmt) return w->cube_mip_pipes[i].p;
  if (!w->cube_mip_module) {
    w->cube_mip_module = module(w, cube_mip_wgsl);
    WGPUSamplerDescriptor sd = { .addressModeU = WGPUAddressMode_ClampToEdge, .addressModeV = WGPUAddressMode_ClampToEdge,
      .addressModeW = WGPUAddressMode_ClampToEdge, .magFilter = WGPUFilterMode_Linear, .minFilter = WGPUFilterMode_Linear,
      .mipmapFilter = WGPUMipmapFilterMode_Nearest, .lodMinClamp = 0, .lodMaxClamp = 32, .maxAnisotropy = 1 };
    w->cube_mip_sampler = wgpuDeviceCreateSampler(w->dev, &sd);
  }
  WGPUColorTargetState ct = { .format = fmt, .writeMask = WGPUColorWriteMask_All };
  WGPUFragmentState fs = { .module = w->cube_mip_module, .entryPoint = SV("fs"), .targetCount = 1, .targets = &ct };
  WGPURenderPipelineDescriptor d = {
    .vertex = { .module = w->cube_mip_module, .entryPoint = SV("vs") },
    .primitive = { .topology = WGPUPrimitiveTopology_TriangleList, .cullMode = WGPUCullMode_None, .frontFace = WGPUFrontFace_CCW },
    .multisample = { .count = 1, .mask = 0xFFFFFFFF },
    .fragment = &fs };
  WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(w->dev, &d);
  if (w->n_cube_mip_pipes < 4) { w->cube_mip_pipes[w->n_cube_mip_pipes].fmt = fmt; w->cube_mip_pipes[w->n_cube_mip_pipes++].p = p; }
  return p;
}
static void generate_cube_mipmaps(t3_wgpu *w, WGPUTexture tex, WGPUTextureView cube, WGPUTextureFormat fmt, int size, uint32_t levels) {
  WGPURenderPipeline p = cube_mip_pipeline(w, fmt);
  WGPUBindGroupLayout bgl = wgpuRenderPipelineGetBindGroupLayout(p, 0);
  WGPUBindGroupEntry e[2] = { { .binding = 0, .sampler = w->cube_mip_sampler }, { .binding = 1, .textureView = cube } };
  WGPUBindGroupDescriptor bd = { .layout = bgl, .entryCount = 2, .entries = e };
  WGPUBindGroup bg = wgpuDeviceCreateBindGroup(w->dev, &bd);
  bool own = !w->enc || w->pass;
  WGPUCommandEncoder enc = own ? wgpuDeviceCreateCommandEncoder(w->dev, NULL) : w->enc;
  if (own && w->enc_hook) w->enc_hook(w->enc_hook_user, (uintptr_t)enc, false);
  /* (a release while the encoder still records is safe: the commands hold the texture) */
  for (uint32_t lv = 1; lv < levels; lv++) {
    uint32_t s = (uint32_t)size >> lv;
    WGPUTextureDescriptor td = { .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc, .dimension = WGPUTextureDimension_2D,
                                 .size = { s, s, 1 }, .format = fmt, .mipLevelCount = 1, .sampleCount = 1 };
    WGPUTexture tmp = wgpuDeviceCreateTexture(w->dev, &td);
    WGPUTextureView tv = wgpuTextureCreateView(tmp, NULL);
    for (uint32_t face = 0; face < 6; face++) {
      WGPURenderPassColorAttachment ca = { .view = tv, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store };
      WGPURenderPassDescriptor pd = { .colorAttachmentCount = 1, .colorAttachments = &ca };
      WGPURenderPassEncoder pe = wgpuCommandEncoderBeginRenderPass(enc, &pd);
      wgpuRenderPassEncoderSetPipeline(pe, p);
      wgpuRenderPassEncoderSetBindGroup(pe, 0, bg, 0, NULL);
      wgpuRenderPassEncoderDraw(pe, 3, 1, 0, face + 6 * (lv - 1));
      wgpuRenderPassEncoderEnd(pe);
      wgpuRenderPassEncoderRelease(pe);
      WGPUTexelCopyTextureInfo from = { .texture = tmp, .aspect = WGPUTextureAspect_All };
      WGPUTexelCopyTextureInfo to = { .texture = tex, .mipLevel = lv, .origin = { 0, 0, face }, .aspect = WGPUTextureAspect_All };
      WGPUExtent3D ext = { s, s, 1 };
      wgpuCommandEncoderCopyTextureToTexture(enc, &from, &to, &ext);
    }
    wgpuTextureViewRelease(tv);
    wgpuTextureRelease(tmp);
  }
  if (own) {
    if (w->enc_hook) w->enc_hook(w->enc_hook_user, (uintptr_t)enc, true);
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
    wgpuQueueSubmit(w->q, 1, &cb);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(enc);
  }
  wgpuBindGroupRelease(bg);
  wgpuBindGroupLayoutRelease(bgl);
}

/* ── resources ──────────────────────────────────────────────────────── */
/* a geometry attribute as float32 (vertex) or as uint16 / uint32 (index) */
static WGPUBuffer attribute_buf(t3_wgpu *w, t3_attribute *a, bool index, uint32_t *index_format, bool as_uint);
WGPUBuffer t3_wgpu_attribute(t3_wgpu *w, t3_attribute *a, bool index, uint32_t *index_format) { return attribute_buf(w, a, index, index_format, false); }
WGPUBuffer t3_wgpu_attribute_uint(t3_wgpu *w, t3_attribute *a) { return attribute_buf(w, a, false, NULL, true); }
static WGPUBuffer attribute_buf(t3_wgpu *w, t3_attribute *a, bool index, uint32_t *index_format, bool as_uint) {
  struct vbuf *v = a->_wgpu;
  struct vbstore *b = v ? v->current : NULL;
  size_t n = (size_t)a->count * a->item_size;
  size_t bytes = index ? n * (a->type == T3_UINT16 ? 2 : 4) : n * 4;
  size_t padded = (bytes + 3) & ~(size_t)3;
  if (index_format) *index_format = a->type == T3_UINT16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
  if (b && v->version == a->version && b->size >= padded && v->uint == as_uint) return b->b;
  /* only the update range: a plain float vertex buffer that already holds the rest and no open frame reads */
  if (b && a->update_count > 0 && !index && !as_uint && a->type == T3_FLOAT32 && b->b && b->size == padded && v->uint == as_uint &&
      !vb_busy(b)) {
    size_t item = (size_t)a->item_size * 4;
    t3_write_buffer(w->q, b->b, a->update_start * item, (const uint8_t *)a->array + a->update_start * item, a->update_count * item);
    a->update_start = a->update_count = 0;
    v->version = a->version;
    return b->b;
  }
  if (!v) { v = calloc(1, sizeof *v); T3_CHECK_ALLOC(v); a->_wgpu = v; }
  if (b && v->version == a->version) buf_moves++;   /* (a buffer moved with its contents unchanged: a draw kept with it plans again) */
  b = vb_select(w, v, padded, padded, index ? WGPUBufferUsage_Index : WGPUBufferUsage_Vertex);
  void *tmp = NULL;
  const void *data = a->array;
  if (as_uint) {
    uint32_t *u = malloc(n * sizeof *u);
    T3_CHECK_ALLOC(u);
    for (size_t i = 0; i < n; i++) u[i] = a->type == T3_UINT16 ? ((const uint16_t *)a->array)[i] : a->type == T3_UINT32 ? ((const uint32_t *)a->array)[i]
                                         : (uint32_t)((const float *)a->array)[i];
    data = tmp = u;
  } else if (!index && a->type != T3_FLOAT32) {
    float *f = malloc(n * sizeof *f);
    T3_CHECK_ALLOC(f);
    for (size_t i = 0; i < n; i++) f[i] = a->type == T3_UINT16 ? (float)((const uint16_t *)a->array)[i] : (float)((const uint32_t *)a->array)[i];
    data = tmp = f;
  } else if (padded != bytes) {
    tmp = calloc(1, padded);
    T3_CHECK_ALLOC(tmp);
    memcpy(tmp, a->array, bytes);
    data = tmp;
  }
  t3_write_buffer(w->q, b->b, 0, data, padded);
  free(tmp);
  v->version = a->version;
  v->uint = as_uint;
  a->update_start = a->update_count = 0;
  return b->b;
}
WGPUBuffer t3_wgpu_floats(t3_wgpu *w, void **slot, const float *data, size_t n) {
  struct vbuf *v = *slot;
  if (!n) return v && v->current ? v->current->b : NULL;
  if (!v) { v = calloc(1, sizeof *v); T3_CHECK_ALLOC(v); *slot = v; }
  size_t bytes = n * 4;
  size_t capacity = v->current && v->current->size > bytes * 2 ? v->current->size : bytes * 2;
  struct vbstore *b = vb_select(w, v, bytes, capacity, WGPUBufferUsage_Vertex);
  t3_write_buffer(w->q, b->b, 0, data, bytes);
  return b->b;
}

static float srgb_dec(uint8_t c) { float v = c / 255.0f; return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
static uint8_t srgb_enc(float v) { v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f; v = v < 0 ? 0 : v > 1 ? 1 : v; return (uint8_t)(v * 255 + 0.5f); }
static void cube_mips_cpu(t3_wgpu *w, WGPUTexture tex, const uint8_t *faces, int fw, int fh, uint32_t levels, bool srgb) {
  for (int f = 0; f < 6; f++) {
    const uint8_t *prev = faces + (size_t)fw * fh * 4 * f;
    uint8_t *own = NULL;
    int pw = fw, ph = fh;
    for (uint32_t lv = 1; lv < levels; lv++) {
      int nw = pw > 1 ? pw / 2 : 1, nh = ph > 1 ? ph / 2 : 1;
      uint8_t *next = malloc((size_t)nw * nh * 4);
      T3_CHECK_ALLOC(next);
      for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) for (int c = 0; c < 4; c++) {
        int x0 = x * 2 < pw ? x * 2 : pw - 1, x1 = x * 2 + 1 < pw ? x * 2 + 1 : pw - 1;
        int y0 = y * 2 < ph ? y * 2 : ph - 1, y1 = y * 2 + 1 < ph ? y * 2 + 1 : ph - 1;
        uint8_t s[4] = { prev[(y0 * pw + x0) * 4 + c], prev[(y0 * pw + x1) * 4 + c], prev[(y1 * pw + x0) * 4 + c], prev[(y1 * pw + x1) * 4 + c] };
        if (srgb && c < 3) next[(y * nw + x) * 4 + c] = srgb_enc((srgb_dec(s[0]) + srgb_dec(s[1]) + srgb_dec(s[2]) + srgb_dec(s[3])) * 0.25f);
        else next[(y * nw + x) * 4 + c] = (uint8_t)((s[0] + s[1] + s[2] + s[3] + 2) / 4);
      }
      WGPUTexelCopyTextureInfo dst = { .texture = tex, .mipLevel = lv, .origin = { 0, 0, (uint32_t)f }, .aspect = WGPUTextureAspect_All };
      WGPUTexelCopyBufferLayout lay = { .bytesPerRow = (uint32_t)nw * 4, .rowsPerImage = (uint32_t)nh };
      WGPUExtent3D ext = { (uint32_t)nw, (uint32_t)nh, 1 };
      wgpuQueueWriteTexture(w->q, &dst, next, (size_t)nw * nh * 4, &lay, &ext);
      free(own);
      own = next; prev = next; pw = nw; ph = nh;
    }
    free(own);
  }
}

struct dmap { WGPUTexture t; WGPUTextureView sample, faces[6]; int w, h; bool cube; uint32_t version; };
/* Arenas: one buffer holding the data of many draws of one kind (a vertex record stride, an index size), appended to
 * and never written in place: data made again takes new room and its old room is never written, so no write reaches
 * a draw already recorded. A full arena is replaced by one twice its live data (generations never repeat), and
 * everything in the old one is made again on its next draw. Data made again more than ARENA_REMAKES times moves to a
 * buffer of its own. */
#define ARENA_REMAKES 8
static uint32_t arena_gens;
static uint64_t arena_peak;   /* the largest arena buffer made (t3__wgpu_arena_peak: tests) */
uint64_t t3__wgpu_arena_peak(void);
uint64_t t3__wgpu_arena_peak(void) { return arena_peak; }
static bool inter_disabled(void);
static struct rarena *arena_of(t3_wgpu *w, uint32_t unit, bool index) {
  for (int i = 0; i < w->n_arenas; i++) if (w->arenas[i].unit == unit && w->arenas[i].index == index) return &w->arenas[i];
  if (w->n_arenas == (int)(sizeof w->arenas / sizeof w->arenas[0])) return NULL;
  struct rarena *A = &w->arenas[w->n_arenas++];
  memset(A, 0, sizeof *A);
  A->unit = unit; A->index = index;
  return A;
}
static struct rarena *arena_by_gen(t3_wgpu *w, uint32_t gen) {
  for (int i = 0; gen && i < w->n_arenas; i++) if (w->arenas[i].gen == gen) return &w->arenas[i];
  return NULL;
}
/* room for n units (rounded so the room is whole 4-byte words): its first unit. A full arena moves to a buffer twice
 * the size, its contents copied there on the GPU (submitted at once, so before any draw that reads the new buffer),
 * and what is in it keeps its place: nothing is made again from its source (which may hold values written since
 * without a version bump). Only an arena mostly of abandoned room (four times its live data, past a million units)
 * starts over, everything in it made again on its next draw. The buffer never exceeds the device's maxBufferSize (a
 * larger one is a validation error, and every command buffer that draws from it with it: the whole frame lost): a
 * grown arena is at most that size, and when what it holds and n do not fit there it starts over (UINT32_MAX when
 * even n and its live data do not: the caller gives the data a buffer of its own). */
static uint32_t arena_take(t3_wgpu *w, struct rarena *A, uint32_t n) {
  while (((size_t)n * A->unit) & 3) n++;
  if (!A->vb || A->top + n > A->cap) {
    if (!w->max_buffer) {
      const char *tl = getenv("T3_TEST_ARENA_LIMIT");   /* tests: a device limit of this many bytes */
      WGPULimits lim = { 0 };
      w->max_buffer = wgpuDeviceGetLimits(w->dev, &lim) == WGPUStatus_Success && lim.maxBufferSize ? lim.maxBufferSize : 268435456u;
      if (w->max_buffer > (1u << 30)) w->max_buffer = 1u << 30;   /* (sizes in a 32-bit size_t) */
      if (tl && atoi(tl) > 0) w->max_buffer = (uint64_t)atoi(tl);
    }
    uint64_t lim_units = w->max_buffer / A->unit;
    if (lim_units > 0x80000000u) lim_units = 0x80000000u;
    if (getenv("T3_TEST_ARENA_UNCAPPED")) lim_units = 0x80000000u;   /* the test's control: arenas grow past the limit */
    if (n > lim_units || (A->vb && A->live + n > lim_units && A->top + n > lim_units)) return UINT32_MAX;
    buf_moves++;
    /* (Storage: triangle culling reads the positions and indices, gen_wgpu_cull.inc) */
    WGPUBufferUsage use = (A->index ? WGPUBufferUsage_Index : WGPUBufferUsage_Vertex) | WGPUBufferUsage_CopySrc | WGPUBufferUsage_Storage;
    bool restart = !A->vb || (A->top > 4 * (A->live + n) && A->cap >= (1u << 20)) || A->top + n > lim_units;
    uint32_t keep = restart ? 0 : A->top;
    uint64_t cap = 4096;
    while (cap < 2 * (uint64_t)((restart ? A->live : A->top) + n)) cap *= 2;
    if (cap > lim_units) cap = lim_units;
    if (!A->vb) { A->vb = calloc(1, sizeof *A->vb); T3_CHECK_ALLOC(A->vb); }
    WGPUBuffer old = A->vb->current ? A->vb->current->b : NULL;
    if (old && keep) wgpuBufferAddRef(old);   /* (vb_select may release it: it is copied from first) */
    size_t bytes = (size_t)cap * A->unit;
    vb_select(w, A->vb, bytes, bytes, use);
    if (old && keep) {
      WGPUCommandEncoderDescriptor ed = { 0 };
      WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(w->dev, &ed);
      wgpuCommandEncoderCopyBufferToBuffer(enc, old, 0, A->vb->current->b, 0, (uint64_t)keep * A->unit);
      WGPUCommandBufferDescriptor cd = { 0 };
      WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, &cd);
      wgpuQueueSubmit(w->q, 1, &cb);
      wgpuCommandBufferRelease(cb);
      wgpuCommandEncoderRelease(enc);
      wgpuBufferRelease(old);
    }
    A->cap = (uint32_t)(A->vb->current->size / A->unit);
    if (A->vb->current->size > arena_peak) arena_peak = A->vb->current->size;
    if (restart) { A->top = 0; A->live = 0; A->gen = ++arena_gens; }
  }
  A->top += n; A->live += n;
  return A->top - n;
}
static bool t3w_alive(const t3_wgpu *w) {
  for (int k = 0; k < MAX_LIVE; k++) if (w && live[k] == w) return true;
  return false;
}
static void arena_leave(t3_wgpu *w, uint32_t gen, uint32_t n) {
  struct rarena *A = t3w_alive(w) ? arena_by_gen(w, gen) : NULL;
  if (A && A->live >= n) A->live -= n;
}
static bool arenas_off(void) {
  static int off = -1;   /* T3_TEST_WGPU_ARENAS_OFF=1: every vertex record and index in a buffer of its own (a test's reference) */
  if (off < 0) off = getenv("T3_TEST_WGPU_ARENAS_OFF") != NULL;
  return off;
}

/* an index attribute in its size's index arena (see the arenas above): the arena and the attribute's first index in
 * it (a draw adds it to its firstIndex), or its own buffer and 0 once it keeps changing */
/* a float32 xyz position attribute's positions for triangle culling: four floats a vertex (x, y, z, 0) in a 16-byte
 * arena, so the compute reads 16 bytes a vertex in one load where the draw's interleaved vertex has every attribute;
 * made again when the attribute's version moves. NULL: none (draw as before) */
WGPUBuffer t3_wgpu_cull_positions(t3_wgpu *w, t3_attribute *a, uint32_t *base) {
  if (a->type != T3_FLOAT32 || a->item_size != 3 || !a->array || a->count <= 0 || arenas_off()) return NULL;
  struct vbuf *v = a->_wgpu;
  if (!v) { v = calloc(1, sizeof *v); T3_CHECK_ALLOC(v); a->_wgpu = v; }
  struct rarena *A = v->cw == w ? arena_by_gen(w, v->cgen) : NULL;
  if (!(v->cmade && A && v->cver == a->version)) {
    if (v->cgen) arena_leave(v->cw, v->cgen, v->cn);
    v->cgen = 0; v->cmade = false;
    uint32_t n = (uint32_t)a->count;
    A = arena_of(w, 16, false);
    if (!A) return NULL;
    uint32_t at = arena_take(w, A, n);
    if (at == UINT32_MAX) return NULL;
    float *d = malloc((size_t)n * 16);
    T3_CHECK_ALLOC(d);
    const float *s = a->array;
    for (uint32_t i = 0; i < n; i++) { d[i * 4] = s[i * 3]; d[i * 4 + 1] = s[i * 3 + 1]; d[i * 4 + 2] = s[i * 3 + 2]; d[i * 4 + 3] = 0; }
    t3_write_buffer(w->q, A->vb->current->b, (uint64_t)at * 16, d, (size_t)n * 16);
    free(d);
    v->cw = w; v->cgen = A->gen; v->cbase = at; v->cn = n; v->cver = a->version; v->cmade = true;
  }
  *base = v->cbase;
  return A->vb->current->b;
}
/* the index attribute lives in an index arena of w (whose buffers triangle culling can read) */
bool t3_wgpu_index_in_arena(t3_wgpu *w, const t3_attribute *a) {
  const struct vbuf *v = a->_wgpu;
  return v && !v->iown && v->imade && v->iw == w && v->igen;
}
WGPUBuffer t3_wgpu_index(t3_wgpu *w, t3_attribute *a, uint32_t *index_format, uint32_t *first) {
  *first = 0;
  bool u16 = a->type == T3_UINT16;
  if (inter_disabled() || arenas_off()) return attribute_buf(w, a, true, index_format, false);
  struct vbuf *v = a->_wgpu;
  if (!v) { v = calloc(1, sizeof *v); T3_CHECK_ALLOC(v); a->_wgpu = v; }
  if (v->iown || !a->array) return attribute_buf(w, a, true, index_format, false);
  *index_format = u16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
  struct rarena *A = v->iw == w ? arena_by_gen(w, v->igen) : NULL;
  if (!(v->imade && A && v->iver == a->version)) {
    if (v->imade && v->iw != w) buf_moves++;   /* (made again for another renderer: a draw kept with the old place plans again) */
    bool changed = v->imade && v->iw == w;
    if (v->igen) arena_leave(v->iw, v->igen, v->in);
    v->igen = 0;
    if (changed && ++v->iremakes > ARENA_REMAKES) { v->iown = true; return attribute_buf(w, a, true, index_format, false); }
    uint32_t unit = u16 ? 2 : 4, n = (uint32_t)a->count;
    A = arena_of(w, unit, true);
    if (!A || !n) { v->iown = true; return attribute_buf(w, a, true, index_format, false); }
    uint32_t at = arena_take(w, A, n);
    if (at == UINT32_MAX) { v->iown = true; return attribute_buf(w, a, true, index_format, false); }   /* (past the device's buffer size) */
    size_t bytes = (size_t)n * unit, padded = (bytes + 3) & ~(size_t)3;
    void *tmp = NULL;
    const void *data = a->array;
    if (padded != bytes) { tmp = calloc(1, padded); T3_CHECK_ALLOC(tmp); memcpy(tmp, a->array, bytes); data = tmp; }
    t3_write_buffer(w->q, A->vb->current->b, (uint64_t)at * unit, data, padded);
    free(tmp);
    v->iw = w; v->igen = A->gen; v->ibase = at; v->in = n; v->iver = a->version; v->imade = true;
  }
  *first = v->ibase;
  return A->vb->current->b;
}
/* The interleaved vertex buffers: one for each set of attributes interleaved together, shared by every geometry made
 * of the same attribute objects (geometries that share attributes, as an InstancedMesh each with its own instanced
 * attribute beside a shared shape, bind one buffer and upload it once, as r187 binds the attributes' own buffers).
 * A set is found by its attributes' serials (never reused, unlike an address), slot by slot, and lives while a
 * geometry uses it. */
#define IS T3_WGPU_INTER_SLOTS   /* the geometry's slots, then its per-vertex attributes by name (in its order) */
struct iset {
  uint32_t key[IS];              /* each slot's attribute serial, 0 for none */
  uint32_t hash;
  uint32_t ver[IS];              /* the versions the buffer holds */
  uint8_t off[IS], stride;
  struct vbuf *vb;               /* its own buffer, once it has moved out of the arena (above) */
  t3_wgpu *w; uint32_t gen, base, base_n; /* its arena's generation (0: none), its first vertex there and its vertices */
  int remakes;
  bool made, own;
  int refs;
  struct iset *next;             /* the table's chain */
};
static void iset_leave(struct iset *S) {
  if (S->gen) arena_leave(S->w, S->gen, S->base_n);
  S->gen = 0;
}
/* a geometry's own: its morph texture, the set it draws from and what it had when it found it */
struct gpriv {
  void *morph;
  struct iset *set;
  const t3_attribute *a[IS]; uint32_t gver;
  int builds;        /* a geometry whose attributes keep changing is drawn from per-attribute buffers instead */
  bool off_for_good;
  /* what the geometry held when its set was last found current: its version, its slots' and named attributes and
   * their versions (the same again: the set's candidates are the same, and only the set's own check runs) */
  bool seen;
  uint32_t seen_gver; int seen_nn;
  const t3_attribute *seen_a[IS]; uint32_t seen_v[IS];
  /* this render's answer (memo_epoch, buf_moves, the renderer) */
  uint32_t m_epoch, m_moves; t3_wgpu *m_w; WGPUBuffer m_buf;
};
static struct gpriv *gpriv_of(t3_geometry *g) {
  if (!g->_wgpu) { g->_wgpu = calloc(1, sizeof(struct gpriv)); T3_CHECK_ALLOC(g->_wgpu); }
  return g->_wgpu;
}
void **t3_wgpu_geometry_morph_slot(t3_geometry *g) { return &gpriv_of(g)->morph; }
/* the slots interleaved: float32 per-vertex inputs (the instance slots and skinIndex, a uint input, are not) */
static bool inter_slot(int s) { return s != T3_ATTR_INSTANCE_MATRIX && s != T3_ATTR_INSTANCE_COLOR && s != T3_ATTR_SKIN_INDEX; }
static bool inter_attr(const t3_attribute *a, int count) {
  return a && a->type == T3_FLOAT32 && !a->mesh_per_attribute && a->usage != T3_DYNAMIC_DRAW && a->count == count && a->item_size >= 1 &&
         a->item_size <= 4 && a->array;
}
static bool inter_disabled(void) {
  static int off = -1;   /* T3_TEST_WGPU_SEPARATE=1: every attribute its own buffer (a test's comparison) */
  if (off < 0) off = getenv("T3_TEST_WGPU_SEPARATE") != NULL;
  return off;
}
static bool inter_memo_off(void) {
  static int off = -1;   /* T3_TEST_WGPU_MEMO_OFF=1: every draw checks its geometry and instance record in full (a test's reference) */
  if (off < 0) off = getenv("T3_TEST_WGPU_MEMO_OFF") != NULL;
  return off;
}
static uint32_t attr_serial(t3_attribute *a) {
  static uint32_t next;
  struct vbuf *v = a->_wgpu;
  if (!v) { v = calloc(1, sizeof *v); T3_CHECK_ALLOC(v); a->_wgpu = v; }
  if (!v->serial) v->serial = ++next;
  return v->serial;
}
static struct iset **iset_table;
static unsigned iset_bits, iset_n;
static void iset_unref(struct iset *S) {
  if (!S || --S->refs > 0) return;
  struct iset **p = &iset_table[S->hash >> (32 - iset_bits)];
  while (*p != S) p = &(*p)->next;
  *p = S->next;
  iset_n--;
  iset_leave(S);
  vb_drop(S->vb);
  free(S);
}
static struct iset *iset_find(const uint32_t key[IS]) {
  uint32_t h = 2166136261u;
  for (int s = 0; s < IS; s++) h = (h ^ key[s]) * 16777619u;
  h *= 2654435761u;
  if (iset_table)
    for (struct iset *S = iset_table[h >> (32 - iset_bits)]; S; S = S->next)
      if (S->hash == h && !memcmp(S->key, key, sizeof S->key)) return S;
  if (!iset_table || iset_n + 1 > (2u << iset_bits)) {
    unsigned bits = iset_bits ? iset_bits + 1 : 8;
    struct iset **old = iset_table;
    unsigned old_n = iset_table ? 1u << iset_bits : 0;
    iset_table = calloc((size_t)1 << bits, sizeof *iset_table);
    T3_CHECK_ALLOC(iset_table);
    iset_bits = bits;
    for (unsigned i = 0; i < old_n; i++)
      for (struct iset *e = old[i], *next; e; e = next) {
        next = e->next;
        struct iset **slot = &iset_table[e->hash >> (32 - bits)];
        e->next = *slot; *slot = e;
      }
    free(old);
  }
  struct iset *S = calloc(1, sizeof *S);
  T3_CHECK_ALLOC(S);
  memcpy(S->key, key, sizeof S->key);
  S->hash = h;
  struct iset **slot = &iset_table[h >> (32 - iset_bits)];
  S->next = *slot; *slot = S;
  iset_n++;
  return S;
}
/* the attributes a geometry interleaves, slot by slot: its float32 per-vertex inputs (the instance slots and
 * skinIndex, a uint input, are not), then its float32 per-vertex attributes by name, in its order */
static void inter_candidates(const t3_geometry *g, int count, const t3_attribute *c[IS]) {
  for (int s = 0; s < T3_ATTR_COUNT; s++) c[s] = inter_slot(s) && inter_attr(g->attributes[s], count) ? g->attributes[s] : NULL;
  int k = T3_ATTR_COUNT;
  for (int i = 0; i < g->named_count && k < IS; i++)
    if (inter_attr(g->named[i].attribute, count)) c[k++] = g->named[i].attribute;
  while (k < IS) c[k++] = NULL;
}
WGPUBuffer t3_wgpu_geometry_interleaved(t3_wgpu *w, t3_geometry *g, uint8_t off[IS], uint8_t *stride, uint32_t *base,
                                        const t3_attribute *named[IS - T3_ATTR_COUNT]) {
  const t3_attribute *pos = g->attributes[T3_ATTR_POSITION];
  if (!pos || inter_disabled()) return NULL;
  struct gpriv *gp = gpriv_of(g);
  if (gp->off_for_good) return NULL;
  if (gp->set && gp->m_w == w && gp->m_epoch == memo_epoch && gp->m_moves == buf_moves && !inter_memo_off()) {
    /* (found earlier in this render, nothing moved since) */
    struct iset *S = gp->set;
    memcpy(off, S->off, sizeof S->off);
    memcpy(named, gp->a + T3_ATTR_COUNT, sizeof(gp->a[0]) * (IS - T3_ATTR_COUNT));
    *stride = S->stride;
    *base = S->own ? 0 : S->base;
    return gp->m_buf;
  }
  /* the geometry as it was when its set was last current (its version, the same attribute objects at the same
   * versions): its candidates are the same; otherwise they are found again */
  bool seen = gp->seen && gp->set && gp->seen_gver == g->version && g->named_count == gp->seen_nn && !inter_memo_off();
  for (int s = 0; s < T3_ATTR_COUNT && seen; s++)
    seen = g->attributes[s] == gp->seen_a[s] && (!g->attributes[s] || g->attributes[s]->version == gp->seen_v[s]);
  for (int i = 0; i < g->named_count && seen; i++)
    seen = g->named[i].attribute == gp->seen_a[T3_ATTR_COUNT + i] &&
           (!g->named[i].attribute || g->named[i].attribute->version == gp->seen_v[T3_ATTR_COUNT + i]);
  /* the geometry's attributes as when it found its set (it holds them, so the same addresses are the same objects;
   * a slot changed, or an attribute by name set, moves its version) */
  const t3_attribute *cand[IS];
  bool same = seen;
  if (!seen) {
    inter_candidates(g, pos->count, cand);
    same = gp->set && gp->gver == g->version && !memcmp(cand, gp->a, sizeof cand);
  }
  if (!same) {
    uint32_t key[IS];
    for (int s = 0; s < IS; s++) {
      gp->a[s] = cand[s];
      key[s] = cand[s] ? attr_serial((t3_attribute *)cand[s]) : 0;
    }
    gp->gver = g->version;
    struct iset *S = iset_find(key);
    if (S != gp->set) {
      S->refs++;
      iset_unref(gp->set);
      gp->set = S;
      if (gp->set->made && ++gp->builds > 3) { gp->off_for_good = true; return NULL; }   /* (a set it had not drawn from) */
    }
  }
  struct iset *S = gp->set;
  struct rarena *A = S->own ? NULL : S->w == w ? arena_by_gen(w, S->gen) : NULL;
  bool current = S->made && (S->own ? S->vb && S->vb->current && S->w == w : A != NULL);
  for (int s = 0; s < IS && current; s++) current = !gp->a[s] || gp->a[s]->version == S->ver[s];
  if (!current) {
    if (S->made && S->w != w) buf_moves++;
    bool changed = S->made && S->w == w;   /* (not its first making, nor an arena replaced: its attributes changed) */
    if (changed && ++gp->builds > 3) { gp->off_for_good = true; return NULL; }
    if (changed && ++S->remakes > ARENA_REMAKES) S->own = true;
    if (arenas_off()) S->own = true;
    iset_leave(S);
    S->w = w;
    int n = 0, fl = 0;
    for (int s = 0; s < IS; s++) {
      const t3_attribute *a = gp->a[s];
      S->ver[s] = a ? a->version : 0;
      S->off[s] = a ? (uint8_t)fl : 255;
      if (a) { fl += a->item_size; n++; }
    }
    S->stride = (uint8_t)fl;
    if (n < 2) { gp->off_for_good = true; return NULL; }
    size_t verts = (size_t)pos->count, bytes = verts * (size_t)fl * 4;
    if (!bytes) return NULL;
    float *data = malloc(bytes);
    T3_CHECK_ALLOC(data);
    for (int s = 0; s < IS; s++) {
      const t3_attribute *a = gp->a[s];
      if (!a) continue;
      const float *src = a->array;
      int k = a->item_size;
      for (size_t v = 0; v < verts; v++) memcpy(data + v * fl + S->off[s], src + v * k, (size_t)k * 4);
    }
    A = S->own ? NULL : arena_of(w, (uint32_t)fl * 4, false);
    if (A && (S->base = arena_take(w, A, (uint32_t)verts)) == UINT32_MAX) A = NULL;   /* (past the device's buffer size: its own) */
    if (A) {
      S->base_n = (uint32_t)verts;
      S->gen = A->gen;
      t3_write_buffer(w->q, A->vb->current->b, (uint64_t)S->base * fl * 4, data, bytes);
    } else {
      S->own = true;
      if (!S->vb) { S->vb = calloc(1, sizeof *S->vb); T3_CHECK_ALLOC(S->vb); }
      struct vbstore *b = vb_select(w, S->vb, bytes, bytes, WGPUBufferUsage_Vertex);
      t3_write_buffer(w->q, b->b, 0, data, bytes);
    }
    free(data);
    S->made = true;
    if (!S->own) A = arena_by_gen(w, S->gen);
  }
  memcpy(off, S->off, sizeof S->off);
  memcpy(named, gp->a + T3_ATTR_COUNT, sizeof(gp->a[0]) * (IS - T3_ATTR_COUNT));
  *stride = S->stride;
  *base = S->own ? 0 : S->base;
  WGPUBuffer buf = S->own ? S->vb->current->b : A->vb->current->b;
  /* (what the geometry holds now, and this render's answer) */
  gp->seen = g->named_count <= IS - T3_ATTR_COUNT;
  gp->seen_gver = g->version;
  gp->seen_nn = g->named_count;
  for (int s = 0; s < T3_ATTR_COUNT; s++) { gp->seen_a[s] = g->attributes[s]; gp->seen_v[s] = g->attributes[s] ? g->attributes[s]->version : 0; }
  for (int i = 0; i < g->named_count && i < IS - T3_ATTR_COUNT; i++) {
    const t3_attribute *a = g->named[i].attribute;
    gp->seen_a[T3_ATTR_COUNT + i] = a;
    gp->seen_v[T3_ATTR_COUNT + i] = a ? a->version : 0;
  }
  gp->m_w = w; gp->m_epoch = memo_epoch; gp->m_moves = buf_moves; gp->m_buf = buf;
  return buf;
}
/* An InstancedMesh's instance inputs (its matrices, its colours and its geometry's per-instance attributes) side by
 * side, each instance's values together, as one instance record: a draw binds it once for every instance input the
 * program reads, at each input's offset, where a buffer each made two to four setVertexBuffer calls a draw. A record
 * is kept with the mesh's instance matrix attribute and made again when an input changes (a version, the geometry's
 * attribute list, the colour attribute).
 * Records of one stride live in an arena (above), one buffer for all of them: a draw starts at its record with
 * firstInstance and the arena stays bound across draws (a program that reads instance_index, which counts
 * firstInstance, binds the arena at its record instead). A record whose inputs keep changing in part (update ranges)
 * draws from the attributes' own buffers instead. */
struct irec {
  struct irec *next;            /* other parts sharing the matrices */
  t3_wgpu *w; uint32_t gen;     /* the arena's generation it was written to (0: none, or its own buffer) */
  uint32_t base;                /* its first instance in the arena */
  struct vbuf *vb;              /* its own buffer, once it has moved there */
  const t3_geometry *g; uint32_t gid, gver;
  const t3_attribute *color;
  uint32_t mver, cver, nver[T3_WGPU_IREC_NAMED];
  uint32_t cser, nser[T3_WGPU_IREC_NAMED];   /* the colour's and the named inputs' ids */
  const t3_attribute *named[T3_WGPU_IREC_NAMED];
  uint8_t nn, stride, off_color, off_named[T3_WGPU_IREC_NAMED];
  int n, remakes;
  float *mirror;                /* what the record holds (n x stride) */
  size_t mirror_bytes;          /* (its allocation: a record made again in place into it while it is big enough) */
  uint32_t m_epoch, m_moves; t3_wgpu *m_w; WGPUBuffer m_buf;   /* this render's answer (memo_epoch, buf_moves, the renderer) */
  bool off_for_good, made, own;
  bool beside;                  /* allocated with the attribute's vbuf (freed with it) */
};
static void irec_leave(struct irec *R) {   /* its room is no longer its */
  if (R->gen) arena_leave(R->w, R->gen, (uint32_t)(R->n > 0 ? R->n : 1));
  R->gen = 0;
}
static void irec_free(struct irec *R) {
  if (R->next) irec_free(R->next);
  irec_leave(R);
  free(R->mirror);
  vb_drop(R->vb);
  if (!R->beside) free(R);
}
/* one input's column of a record made again, as the input's own buffer would hold it: its last values kept (from the
 * record before, at off0 of stride fl0, n0 instances; off0 255: none) unless its version moved, then its update range
 * (or all of it) from the attribute, the range consumed as an upload consumes it. A value written to an attribute
 * without a version bump reaches the record no sooner than it would reach that buffer. */
/* rows [from, to) of an item of `item` floats from src (its rows packed) into m at off of stride fl: a copy of the item's
 * fixed size a row (a variable size was a library call a row) */
static void irec_rows(float *m, int fl, int off, const float *src, int item, int sstride, int soff, int from, int to) {
  float *d = m + (size_t)from * fl + off;
  const float *s = src + (size_t)from * sstride + soff;
  switch (item) {
  case 16: for (int i = from; i < to; i++, d += fl, s += sstride) memcpy(d, s, 64); break;
  case 4: for (int i = from; i < to; i++, d += fl, s += sstride) memcpy(d, s, 16); break;
  case 3: for (int i = from; i < to; i++, d += fl, s += sstride) memcpy(d, s, 12); break;
  case 2: for (int i = from; i < to; i++, d += fl, s += sstride) memcpy(d, s, 8); break;
  case 1: for (int i = from; i < to; i++, d += fl, s += sstride) memcpy(d, s, 4); break;
  default: for (int i = from; i < to; i++, d += fl, s += sstride) memcpy(d, s, (size_t)item * 4); break;
  }
}
static void irec_column(float *m, int n, int fl, int off, const t3_attribute *ac, const float *m0, int n0, int fl0, int off0, uint32_t ver0) {
  t3_attribute *a = (t3_attribute *)ac;
  int item = a->item_size;
  const float *src = a->array;
  bool have = m0 && off0 != 255;
  int kept = have ? (n < n0 ? n : n0) : 0;
  if (kept) irec_rows(m, fl, off, m0, item, fl0, off0, 0, kept);
  irec_rows(m, fl, off, src, item, item, 0, kept, n);
  if (have && a->version == ver0) return;
  int from = 0, to = n;
  if (have && a->update_count > 0) { from = a->update_start; to = a->update_start + a->update_count; if (to > n) to = n; }
  if (from < to) irec_rows(m, fl, off, src, item, item, 0, from, to);
  a->update_start = a->update_count = 0;
}
/* the same for a record whose columns sit where they sat in the record before (data already holds its first
 * min(n, n0) rows, copied whole): only the rows that record lacked and the ones the input's version moved */
/* (the rows it wrote are added to [*lo, *hi)) */
static void irec_column_in_place(float *m, int n, int fl, int off, const t3_attribute *ac, int n0, uint32_t ver0, int *lo, int *hi) {
  t3_attribute *a = (t3_attribute *)ac;
  int item = a->item_size, kept = n < n0 ? n : n0;
  const float *src = a->array;
  irec_rows(m, fl, off, src, item, item, 0, kept, n);
  if (kept < n) { if (kept < *lo) *lo = kept; if (n > *hi) *hi = n; }
  if (a->version == ver0) return;
  int from = 0, to = n;
  if (a->update_count > 0) { from = a->update_start; to = a->update_start + a->update_count; if (to > n) to = n; }
  if (from < to) {
    irec_rows(m, fl, off, src, item, item, 0, from, to);
    if (from < *lo) *lo = from;
    if (to > *hi) *hi = to;
  }
  a->update_start = a->update_count = 0;
}
static int irec_whole_off(void) {
  static int v = -1;   /* T3_TEST_IREC_COLUMNS=1: every column copied row by row from the record before, as before (a reference) */
  if (v < 0) v = getenv("T3_TEST_IREC_COLUMNS") != NULL;
  return v;
}
/* the record's columns are the ones g's draw would make: the same per-instance attributes of the geometry (none, for
 * most), so InstancedMeshes of other geometries sharing one instance attribute (a model's parts drawing one set of
 * instances) share its record, made once, instead of making it again at each part's draw. Its own geometry, unchanged,
 * is the quick answer. T3_TEST_IREC_GEOMETRY=1: the record follows the geometry it was made for, as before (a reference) */
bool t3_wgpu_by_address(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_IREC_ADDRESS") != NULL;
  return v;
}
static bool irec_color_ok(const struct irec *R, const t3_attribute *ca) {
  return R->color == ca && (!ca || ((R->cser == ca->id || t3_wgpu_by_address()) && R->cver == ca->version));
}
static bool irec_geometry_ok(const struct irec *R, const t3_geometry *g) {
  if (R->g == g && (R->gid == g->id || t3_wgpu_by_address()) && R->gver == g->version) return true;
  static int old = -1;
  if (old < 0) old = getenv("T3_TEST_IREC_GEOMETRY") != NULL;
  if (old) return false;
  int k = 0;
  for (int i = 0; i < g->named_count; i++) {
    const t3_attribute *a = g->named[i].attribute;
    if (!a || a->mesh_per_attribute != 1 || a->type != T3_FLOAT32 || a->item_size < 1 || a->item_size > 4 || !a->array) continue;
    if (k == T3_WGPU_IREC_NAMED) break;
    if (k >= R->nn || R->named[k] != a || R->nser[k] != a->id) return false;
    k++;
  }
  return k == R->nn;
}
bool t3_wgpu_instance_record(t3_wgpu *w, t3_instanced_mesh *im, const t3_geometry *g, t3_wgpu_irec *out) {
  t3_attribute *ma = im->instance_matrix;
  if (!ma || ma->type != T3_FLOAT32 || ma->item_size != 16 || !ma->array || inter_disabled()) return false;
  struct vbuf *mv = ma->_wgpu;
  if (!mv) {   /* (the record beside the attribute's vbuf: a draw's check reads one place less) */
    struct both { struct vbuf v; struct irec r; } *b = calloc(1, sizeof *b);
    T3_CHECK_ALLOC(b);
    mv = &b->v; mv->rec = &b->r; b->r.beside = true;
    ma->_wgpu = mv;
  }
  struct irec *R = mv->rec;
  if (!R) { R = calloc(1, sizeof *R); T3_CHECK_ALLOC(R); mv->rec = R; }
  /* A second part may need different colours or named instance columns.
   * Never repack another part's record: cached draw plans still refer to
   * its layout and buffer. Keep up to four layouts per matrix attribute,
   * then use separate attribute buffers for any further combinations. */
  const t3_attribute *ca = im->instance_color;
  for (int i = 1; R->made; i++) {
    if (R->color == ca && (!ca || R->cser == ca->id || t3_wgpu_by_address()) && irec_geometry_ok(R, g)) break;
    if (i >= 4) return false;
    if (!R->next) { R->next = calloc(1, sizeof *R); T3_CHECK_ALLOC(R->next); }
    R = R->next;
  }
  if (R->off_for_good) return false;
  if (R->made && R->m_w == w && R->m_epoch == memo_epoch && R->m_moves == buf_moves &&
      irec_color_ok(R, ca) && !inter_memo_off()) {
    out->buf = R->m_buf;   /* (found earlier in this render, nothing moved since) */
    goto answer;
  }
  struct rarena *A = R->own ? NULL : R->w == w ? arena_by_gen(w, R->gen) : NULL;
  bool current = R->made && (R->own ? R->vb && R->vb->current && R->w == w : A != NULL) && irec_geometry_ok(R, g) &&
                 irec_color_ok(R, ca) && R->mver == ma->version;
  for (int k = 0; k < R->nn && current; k++) current = R->named[k]->version == R->nver[k];
  if (!current) {
    /* the inputs: the matrices, the colours (an instance colour attribute of rgb float32), the geometry's float32
     * per-instance attributes of one to four floats (at most T3_WGPU_IREC_NAMED) */
    bool same_inputs = R->made && irec_geometry_ok(R, g) && irec_color_ok(R, ca) && R->mver == ma->version;
    for (int k = 0; k < R->nn && same_inputs; k++) same_inputs = R->named[k]->version == R->nver[k];
    if (R->made && (same_inputs || R->w != w)) buf_moves++;
    bool changed = R->made && R->w == w && !same_inputs;   /* (not its first making, nor an arena replaced: its inputs changed) */
    /* the record before (its columns are kept for inputs whose version did not move) */
    float *m0 = R->made ? R->mirror : NULL;
    int n0 = R->n, fl0 = R->stride;
    uint8_t offc0 = m0 && ca && R->color && R->cser == ca->id ? R->off_color : 255;
    uint32_t mver0 = R->mver, cver0 = R->cver, nn0 = R->nn, nser0[T3_WGPU_IREC_NAMED], nver0[T3_WGPU_IREC_NAMED];
    uint8_t offn0[T3_WGPU_IREC_NAMED];
    for (uint32_t k = 0; k < nn0; k++) { nser0[k] = R->nser[k]; nver0[k] = R->nver[k]; offn0[k] = R->off_named[k]; }
    int n = ma->count, fl = 16;
    /* where the record before sits (its arena slot, or its own buffer's store), and whether it still holds it, so a
     * record made again in place at the same size writes only its changed rows there */
    bool was_own = R->own;
    uint32_t gen0 = R->gen, base0 = R->base;
    bool slot0 = R->made && R->w == w && (was_own ? R->vb && R->vb->current : gen0 && arena_by_gen(w, gen0) != NULL);
    /* (the arena's buffer bound by a draw recorded since the last submit: a draw kept with its plan reads the slot
     * without asking for the record, so the buffer's own uses say it) */
    struct rarena *A0 = slot0 && !was_own ? arena_by_gen(w, gen0) : NULL;
    bool used_now = A0 && A0->vb->current && vb_busy(A0->vb->current);
    struct vbstore *store0 = was_own && R->vb ? R->vb->current : NULL;
    t3_wgpu *w0 = R->w;
    R->w = w;
    R->g = g; R->gid = g->id; R->gver = g->version; R->color = ca; R->nn = 0;
    if (ca) {
      if (ca->type != T3_FLOAT32 || ca->item_size != 3 || !ca->array) { R->off_for_good = true; return false; }
      R->off_color = (uint8_t)fl; fl += 3;
      R->cser = ca->id;
      if (ca->count < n) n = ca->count;
    } else R->off_color = 255;
    for (int i = 0; i < g->named_count; i++) {
      const t3_attribute *a = g->named[i].attribute;
      if (!a || a->mesh_per_attribute != 1 || a->type != T3_FLOAT32 || a->item_size < 1 || a->item_size > 4 || !a->array) continue;
      if (R->nn == T3_WGPU_IREC_NAMED) break;
      int k = R->nn++;
      R->named[k] = a; R->off_named[k] = (uint8_t)fl; fl += a->item_size;
      R->nser[k] = a->id;
      if (a->count < n) n = a->count;
    }
    if (changed && ++R->remakes > ARENA_REMAKES) R->own = true;
    if (arenas_off()) R->own = true;
    if (n < 0) n = 0;
    uint32_t recs = n > 0 ? (uint32_t)n : 1;
    size_t bytes = (size_t)recs * (size_t)fl * 4;
    /* (each column at the place it had in the record before, with the same stride: that record's rows copied whole, then
     * each column's new rows and the rows its version moved; else column by column, row by row) */
    bool in_place = m0 && fl == fl0 && n > 0 && !irec_whole_off() && (!ca || offc0 == R->off_color);
    uint8_t ok0[T3_WGPU_IREC_NAMED];
    uint32_t okv[T3_WGPU_IREC_NAMED];
    for (int k = 0; k < R->nn; k++) {
      ok0[k] = 255; okv[k] = 0;
      for (uint32_t j = 0; m0 && j < nn0; j++) if (nser0[j] == R->nser[k]) { ok0[k] = offn0[j]; okv[k] = nver0[j]; }
      in_place &= ok0[k] == R->off_named[k];
    }
    /* (in place into the record before's own allocation when it holds the new one: its first rows are the kept rows
     * already, nothing copied; else a new one) */
    bool reuse = in_place && R->mirror_bytes >= bytes;
    float *data = reuse ? m0 : in_place ? malloc(bytes) : calloc(1, bytes);
    T3_CHECK_ALLOC(data);
    int dlo = INT32_MAX, dhi = -1;
    if (in_place) {
      int kept = n < n0 ? n : n0;
      if (kept && !reuse) memcpy(data, m0, (size_t)kept * (size_t)fl * 4);
      irec_column_in_place(data, n, fl, 0, ma, n0, mver0, &dlo, &dhi);
      if (ca) irec_column_in_place(data, n, fl, R->off_color, ca, n0, cver0, &dlo, &dhi);
      for (int k = 0; k < R->nn; k++) irec_column_in_place(data, n, fl, R->off_named[k], R->named[k], n0, okv[k], &dlo, &dhi);
    } else {
      irec_column(data, n, fl, 0, ma, m0, n0, fl0, m0 ? 0 : 255, mver0);
      if (ca) irec_column(data, n, fl, R->off_color, ca, m0, n0, fl0, offc0, cver0);
      for (int k = 0; k < R->nn; k++) irec_column(data, n, fl, R->off_named[k], R->named[k], m0, n0, fl0, ok0[k], okv[k]);
    }
    R->stride = (uint8_t)fl;
    R->n = n;
    R->mver = ma->version; R->cver = ca ? ca->version : 0;
    for (int k = 0; k < R->nn; k++) R->nver[k] = R->named[k]->version;
    if (data != R->mirror) {
      free(R->mirror);
      R->mirror = data;
      R->mirror_bytes = bytes;
    }
    /* the same place and size, every column in place in the record before's mirror: only the rows written (dlo, dhi)
     * go up, where they were (T3_TEST_IREC_ROWS=0: the whole record written to a place taken again, as before, a
     * reference; =2: nothing written, =3: written in place even into a slot a draw since the last submit reads, both a
     * test's controls that must draw a different picture). A slot a draw recorded since the last submit reads keeps its
     * rows for that draw: the record takes a new one, written whole, as before */
    static int rows_mode = -1;
    if (rows_mode < 0) { const char *e = getenv("T3_TEST_IREC_ROWS"); rows_mode = e ? atoi(e) : 1; }
    bool partial = rows_mode && slot0 && in_place && reuse && n == n0 && fl == fl0 && R->own == was_own;
    if (partial && !was_own && (!used_now || rows_mode == 3)) {
      R->gen = gen0, R->base = base0;
      A = arena_by_gen(w, gen0);
      if (dlo < dhi && rows_mode == 1)
        t3_write_buffer(w->q, A->vb->current->b, ((uint64_t)base0 + (uint64_t)dlo) * fl * 4, data + (size_t)dlo * fl,
                             (size_t)(dhi - dlo) * fl * 4);
      R->made = true;
      partial_writes++;
      goto made;
    }
    if (partial && was_own && rows_mode != 3) {
      struct vbstore *b = vb_select(w, R->vb, bytes, bytes, WGPUBufferUsage_Vertex);
      if (b == store0) {
        if (dlo < dhi && rows_mode == 1)
          t3_write_buffer(w->q, b->b, (uint64_t)dlo * fl * 4, data + (size_t)dlo * fl, (size_t)(dhi - dlo) * fl * 4);
        R->made = true;
        partial_writes++;
        goto made;
      }
      t3_write_buffer(w->q, b->b, 0, data, bytes);   /* (another store: all of it) */
      R->made = true;
      goto made;
    }
    if (gen0) {   /* (the record before's slot given up: its place, size and device) */
      int nn = R->n;
      R->n = n0, R->gen = gen0, R->w = w0;
      irec_leave(R);
      R->n = nn, R->w = w;
    }
    A = R->own ? NULL : arena_of(w, (uint32_t)R->stride * 4, false);
    uint32_t at = A ? arena_take(w, A, recs) : 0;
    if (at == UINT32_MAX) A = NULL;   /* (past the device's buffer size: its own) */
    if (A) {
      R->gen = A->gen; R->base = (uint32_t)at;
      t3_write_buffer(w->q, A->vb->current->b, (uint64_t)at * fl * 4, data, bytes);
    } else {
      R->own = true;
      if (!R->vb) { R->vb = calloc(1, sizeof *R->vb); T3_CHECK_ALLOC(R->vb); }
      struct vbstore *b = vb_select(w, R->vb, bytes, bytes, WGPUBufferUsage_Vertex);
      t3_write_buffer(w->q, b->b, 0, data, bytes);
    }
    R->made = true;
  made:
    if (!R->own) A = arena_by_gen(w, R->gen);
  }
  out->buf = R->own ? R->vb->current->b : A->vb->current->b;
  R->m_w = w; R->m_epoch = memo_epoch; R->m_moves = buf_moves; R->m_buf = out->buf;
answer:
  out->base = R->own ? 0 : R->base;
  out->stride = R->stride;
  out->off_color = R->off_color;
  out->nn = R->nn;
  for (int k = 0; k < R->nn; k++) { out->named[k] = R->named[k]; out->off_named[k] = R->off_named[k]; }
  out->n = R->n;
  return true;
}
struct tex { WGPUTexture t; WGPUTextureView v, v0; uint32_t version; int w, h; WGPUTextureFormat fmt; uint32_t levels, layers; bool is3d, bc_array;
             bool borrowed_t, borrowed_v; /* t3_texture_adopt_wgpu: the embedder's texture / view, not released here */ };
/* GPUTextureFormat of an integer format and type (WebGPUTextureUtils.getFormat), 0 for none */
static WGPUTextureFormat integer_format(const t3_texture *t) {
  static const WGPUTextureFormat u[3][3] = {
    { WGPUTextureFormat_R8Uint, WGPUTextureFormat_R16Uint, WGPUTextureFormat_R32Uint },
    { WGPUTextureFormat_RG8Uint, WGPUTextureFormat_RG16Uint, WGPUTextureFormat_RG32Uint },
    { WGPUTextureFormat_RGBA8Uint, WGPUTextureFormat_RGBA16Uint, WGPUTextureFormat_RGBA32Uint } };
  static const WGPUTextureFormat i[3][3] = {
    { WGPUTextureFormat_R8Sint, WGPUTextureFormat_R16Sint, WGPUTextureFormat_R32Sint },
    { WGPUTextureFormat_RG8Sint, WGPUTextureFormat_RG16Sint, WGPUTextureFormat_RG32Sint },
    { WGPUTextureFormat_RGBA8Sint, WGPUTextureFormat_RGBA16Sint, WGPUTextureFormat_RGBA32Sint } };
  int c = t->format == T3_RED_INTEGER_FORMAT ? 0 : t->format == T3_RG_INTEGER_FORMAT ? 1 : 2;
  int z = t->type == T3_UNSIGNED_BYTE_TYPE || t->type == T3_BYTE_TYPE ? 0 : t->type == T3_UNSIGNED_SHORT_TYPE || t->type == T3_SHORT_TYPE ? 1
        : t->type == T3_UNSIGNED_INT_TYPE || t->type == T3_INT_TYPE ? 2 : -1;
  if (z < 0) return (WGPUTextureFormat)0;
  bool sign = t->type == T3_BYTE_TYPE || t->type == T3_SHORT_TYPE || t->type == T3_INT_TYPE;
  return sign ? i[c][z] : u[c][z];
}
/* An 8-bit 2D texture three.c uploaded whose pixels an onUpdate dropped, and whose colour space then changed (sRGB
 * to none or back): its texels are copied on the GPU into a texture of the other format (copy-compatible formats:
 * the bytes stay, only their decoding changes, as an upload of the same pixels in the new colour space would give),
 * and its mip chain is made again from them. With its pixels kept such a texture keeps its format until a new
 * version, as three.js does. */
static void tex_recolor(t3_wgpu *w, t3_texture *t, struct tex *x, WGPUTextureFormat fmt) {
  WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc | (x->levels > 1 ? WGPUTextureUsage_RenderAttachment : 0),
    .dimension = WGPUTextureDimension_2D, .size = { (uint32_t)x->w, (uint32_t)x->h, 1 }, .format = fmt, .mipLevelCount = x->levels, .sampleCount = 1 };
  WGPUTexture nt = wgpuDeviceCreateTexture(w->dev, &d);
  WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(w->dev, NULL);
  WGPUTexelCopyTextureInfo src = { .texture = x->t, .mipLevel = 0, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyTextureInfo dst = { .texture = nt, .mipLevel = 0, .aspect = WGPUTextureAspect_All };
  WGPUExtent3D ext = { (uint32_t)x->w, (uint32_t)x->h, 1 };
  wgpuCommandEncoderCopyTextureToTexture(enc, &src, &dst, &ext);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
  wgpuQueueSubmit(w->q, 1, &cb);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(enc);
  if (x->levels > 1) generate_mipmaps_layers(w, nt, fmt, x->levels, 1, false);
  wgpuTextureViewRelease(x->v);
  wgpuTextureRelease(x->t);
  view_epoch++;
  WGPUTextureViewDescriptor vd = { .format = fmt, .dimension = WGPUTextureViewDimension_2D, .mipLevelCount = x->levels, .arrayLayerCount = 1,
                                   .aspect = WGPUTextureAspect_All };
  x->t = nt;
  x->v = wgpuTextureCreateView(nt, &vd);
  x->fmt = fmt;
  (void)t;
}
/* CompressedTexture and CompressedArrayTexture share the mip data layout.
 * A single-layer array still needs a different binding from a 2D texture. */
static WGPUTextureFormat bc_format(const t3_texture *t, bool srgb) {
  return t->format == T3_RGBA_BPTC_FORMAT ? (srgb ? WGPUTextureFormat_BC7RGBAUnormSrgb : WGPUTextureFormat_BC7RGBAUnorm)
       : t->format == T3_RGBA_S3TC_DXT5_FORMAT ? (srgb ? WGPUTextureFormat_BC3RGBAUnormSrgb : WGPUTextureFormat_BC3RGBAUnorm)
       : t->format == T3_RED_RGTC1_FORMAT ? WGPUTextureFormat_BC4RUnorm : WGPUTextureFormat_BC5RGUnorm;
}

static void bc_view(struct tex *x, WGPUTextureFormat fmt) {
  if (x->v) { wgpuTextureViewRelease(x->v); view_epoch++; }
  WGPUTextureViewDescriptor vd = { .format = fmt,
    .dimension = x->bc_array ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D,
    .mipLevelCount = x->levels, .arrayLayerCount = x->layers, .aspect = WGPUTextureAspect_All };
  x->v = wgpuTextureCreateView(x->t, &vd);
  x->fmt = fmt;
}

static WGPUTextureView compressed_texture(t3_wgpu *w, t3_texture *t, struct tex *x) {
  bool srgb = t->color_space == T3_SRGB_COLOR_SPACE, array = t->depth > 0;
  WGPUTextureFormat fmt = bc_format(t, srgb), alt = bc_format(t, !srgb);
  uint32_t levels = (uint32_t)t->compressed_levels, layers = array ? (uint32_t)t->depth : 1;
  if (!x || x->w != t->width || x->h != t->height || x->fmt != fmt || x->levels != levels || x->layers != layers || x->bc_array != array) {
    if (!x) { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); t->_wgpu = x; }
    else { wgpuTextureRelease(x->t); }
    WGPUTextureBindingViewDimension bvd = { .chain = { .sType = WGPUSType_TextureBindingViewDimension },
      .textureBindingViewDimension = array ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D };
    WGPUTextureDescriptor d = { .nextInChain = &bvd.chain, .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
      .dimension = WGPUTextureDimension_2D, .size = { (uint32_t)t->width, (uint32_t)t->height, layers }, .format = fmt,
      .mipLevelCount = levels, .sampleCount = 1 };
    if (!array && alt != fmt && !t3_wgpu_compat(w)) { d.viewFormatCount = 1; d.viewFormats = &alt; }
    x->t = wgpuDeviceCreateTexture(w->dev, &d);
    x->w = t->width; x->h = t->height; x->levels = levels; x->layers = layers; x->is3d = false; x->bc_array = array;
    bc_view(x, fmt);
  }
  size_t bb = t3_texture_block_bytes(t->format), off = 0;
  const uint32_t bs = 4;
  for (uint32_t l = 0; l < levels; l++) {
    uint32_t lw = (uint32_t)t->width >> l, lh = (uint32_t)t->height >> l;
    lw = lw ? lw : 1, lh = lh ? lh : 1;
    uint32_t bw = (lw + bs - 1) / bs, bh = (lh + bs - 1) / bs;
    WGPUTexelCopyTextureInfo dst = { .texture = x->t, .mipLevel = l, .aspect = WGPUTextureAspect_All };
    WGPUTexelCopyBufferLayout lay = { .offset = 0, .bytesPerRow = bw * (uint32_t)bb, .rowsPerImage = bh };
    WGPUExtent3D ext = { bw * bs, bh * bs, layers };   /* (the level's physical size, whole blocks) */
    size_t n = (size_t)bw * bh * bb * layers;
    wgpuQueueWriteTexture(w->q, &dst, t->pixels + off, n, &lay, &ext);
    off += n;
  }
  x->version = t->version;
  if (t->on_update) t->on_update(t);
  return x->v;
}
WGPUTexture t3_wgpu_texture_handle(const t3_texture *t) {
  const struct tex *x = t->_wgpu;
  return x ? x->t : NULL;
}
WGPUTextureView t3_wgpu_texture(t3_wgpu *w, t3_texture *t) {
  struct tex *x = t->_wgpu;
  /* (a new version with no pixels to upload, the needsUpdate that follows a colour space change on a texture whose
   * onUpdate dropped them, is the same texture: its colour space is followed below, as GL does, and the version taken) */
  if (x && (x->version == t->version || !t->pixels)) {
    x->version = t->version;
    /* (an uploaded texture's pixels dropped by its onUpdate: a colour space change is followed on the GPU) */
    if (t->compressed_levels && !t->depth && !t->pixels) {
      WGPUTextureFormat want = bc_format(t, t->color_space == T3_SRGB_COLOR_SPACE);
      if (want != x->fmt && !t3_wgpu_compat(w)) bc_view(x, want);
    }
    bool rgba8 = x->fmt == WGPUTextureFormat_RGBA8Unorm || x->fmt == WGPUTextureFormat_RGBA8UnormSrgb;
    if (rgba8 && !t->pixels && !t->is_cube && t->depth == 0 && x->layers == 1 && !x->borrowed_t) {
      WGPUTextureFormat want = t->color_space == T3_SRGB_COLOR_SPACE ? WGPUTextureFormat_RGBA8UnormSrgb : WGPUTextureFormat_RGBA8Unorm;
      if (want != x->fmt) tex_recolor(w, t, x, want);
    }
    return x->v;
  }
  if (!t->pixels) return x ? x->v : NULL;
  if (t->compressed_levels > 0) return compressed_texture(w, t, x);
  bool srgb = t->color_space == T3_SRGB_COLOR_SPACE;
  bool half = t->type == T3_HALF_FLOAT_TYPE, flt = t->type == T3_FLOAT_TYPE;
  bool integer = t->format == T3_RED_INTEGER_FORMAT || t->format == T3_RG_INTEGER_FORMAT || t->format == T3_RGBA_INTEGER_FORMAT;
  WGPUTextureFormat fmt = integer ? integer_format(t) : flt ? WGPUTextureFormat_RGBA32Float : half ? WGPUTextureFormat_RGBA16Float
                        : srgb ? WGPUTextureFormat_RGBA8UnormSrgb : WGPUTextureFormat_RGBA8Unorm;
  if (!fmt) return NULL;
  /* Textures.needsMipmaps / getMipLevels: generateMipmaps alone decides (an
   * integer texture has none: it cannot be filtered or rendered to here) */
  uint32_t levels = 1;
  if (t->generate_mipmaps && !integer) for (int m = t->width > t->height ? t->width : t->height; m > 1; m >>= 1) levels++;
  /* a DataArrayTexture's layers, a Data3DTexture's slices, a cube's six faces */
  bool is3d = t->is_3d && !t->is_cube;
  uint32_t layers = t->is_cube ? 6 : t->depth > 0 ? (uint32_t)t->depth : 1;
  /* a cube's mip chain is made on the CPU (a 2 x 2 box, in linear for sRGB):
   * compatibility mode samples a cube only as a whole cube, so the GPU pass
   * that reads one face per level cannot run there; 8-bit cubes only */
  if (t->is_cube && (flt || half)) levels = 1;
  /* a 32-bit float texture the device cannot filter is read nearest (t3_wgpu_format_unfilterable): no mipmaps (the
   * generator's linear pass could not read it); a volume has none (three.js makes a Data3DTexture without) */
  if (t3_wgpu_format_unfilterable(w, fmt) || is3d) levels = 1;
  bool rgba8_2d = (fmt == WGPUTextureFormat_RGBA8Unorm || fmt == WGPUTextureFormat_RGBA8UnormSrgb) && !t->is_cube && t->depth == 0 && !is3d;
  bool fresh = !x || x->w != t->width || x->h != t->height || x->fmt != fmt || x->levels != levels || x->layers != layers || x->is3d != is3d;
  /* texture.updateRanges: the texels they cover alone, into the texture as it is (a 2D one, not flipped) */
  int rects[3 * T3_TEXTURE_UPDATE_RANGES][4], nr = 0;
  if (!fresh && (t->update_range_n || t->update_rect_n) && !t->flip_y && !t->is_cube && t->depth == 0 && !is3d && !t3__tex_ranges_off())
    nr = t3__texture_range_rects(t, t3__texture_channels(t), rects, 3 * T3_TEXTURE_UPDATE_RANGES);
  t3_texture_clear_update_ranges(t);
  if (nr) {
    size_t tb = t3_texture_texel_bytes(t->format, t->type), row = (size_t)t->width * tb;
    for (int k = 0; k < nr; k++) {
      WGPUTexelCopyTextureInfo dst = { .texture = x->t, .mipLevel = 0, .origin = { (uint32_t)rects[k][0], (uint32_t)rects[k][1], 0 }, .aspect = WGPUTextureAspect_All };
      WGPUTexelCopyBufferLayout lay = { .offset = 0, .bytesPerRow = (uint32_t)row, .rowsPerImage = (uint32_t)rects[k][3] };
      WGPUExtent3D ext = { (uint32_t)rects[k][2], (uint32_t)rects[k][3], 1 };
      const uint8_t *src = t->pixels + (size_t)rects[k][1] * row + (size_t)rects[k][0] * tb;
      wgpuQueueWriteTexture(w->q, &dst, src, row * (size_t)(rects[k][3] - 1) + (size_t)rects[k][2] * tb, &lay, &ext);
    }
    t3__tex_range_uploads += (unsigned)nr;
    if (levels > 1) generate_mipmaps_layers(w, x->t, fmt, levels, layers, false);
    x->version = t->version;
    if (t->on_update) t->on_update(t);
    return x->v;
  }
  if (fresh) {
    if (!x) { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); t->_wgpu = x; }
    else { wgpuTextureViewRelease(x->v); wgpuTextureRelease(x->t); view_epoch++; }
    /* (compatibility mode: a texture is bound with one view dimension, named at creation) */
    WGPUTextureBindingViewDimension bvd = { .chain = { .sType = WGPUSType_TextureBindingViewDimension },
                                            .textureBindingViewDimension = t->is_cube ? WGPUTextureViewDimension_Cube
                                                                         : is3d ? WGPUTextureViewDimension_3D : WGPUTextureViewDimension_2DArray };
    WGPUTextureDescriptor d = { .nextInChain = t->is_cube || t->depth > 0 ? &bvd.chain : NULL,
      .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | (levels > 1 && !t->is_cube ? WGPUTextureUsage_RenderAttachment : 0)
               | (rgba8_2d ? WGPUTextureUsage_CopySrc : 0),   /* (the source of a colour space change: tex_recolor) */
      .dimension = is3d ? WGPUTextureDimension_3D : WGPUTextureDimension_2D,
      .size = { (uint32_t)t->width, (uint32_t)t->height, layers }, .format = fmt, .mipLevelCount = levels, .sampleCount = 1 };
    x->t = wgpuDeviceCreateTexture(w->dev, &d);
    WGPUTextureViewDescriptor vd = { .format = fmt, .dimension = t->is_cube ? WGPUTextureViewDimension_Cube
                                                              : is3d ? WGPUTextureViewDimension_3D
                                                              : t->depth > 0 ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D,
                                     .mipLevelCount = levels, .arrayLayerCount = is3d ? 1 : layers, .aspect = WGPUTextureAspect_All };
    x->v = wgpuTextureCreateView(x->t, &vd);
    x->w = t->width; x->h = t->height; x->fmt = fmt; x->levels = levels; x->layers = layers; x->is3d = is3d;
  }
  size_t texel = t3_texture_texel_bytes(t->format, t->type), row = (size_t)t->width * texel;
  /* t3 rows run top to bottom; r187 uploads a flipY texture flipped (GL
   * convention: v = 0 at the bottom), so row 0 of the GPU texture is the
   * image's bottom row then */
  uint8_t *rows = NULL;
  const uint8_t *src = t->pixels;
  if (t->flip_y && t->depth == 0) {   /* (a DataArrayTexture is never flipped: three.js leaves flipY false) */
    rows = malloc(row * (size_t)t->height);
    T3_CHECK_ALLOC(rows);
    for (int y = 0; y < t->height; y++) memcpy(rows + row * (size_t)y, t->pixels + row * (size_t)(t->height - 1 - y), row);
    src = rows;
  }
  WGPUTexelCopyTextureInfo dst = { .texture = x->t, .mipLevel = 0, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyBufferLayout lay = { .offset = 0, .bytesPerRow = (uint32_t)row, .rowsPerImage = (uint32_t)t->height };
  WGPUExtent3D ext = { (uint32_t)t->width, (uint32_t)t->height, layers };   /* (a cube's six faces follow one another) */
  wgpuQueueWriteTexture(w->q, &dst, src, row * (size_t)t->height * layers, &lay, &ext);
  /* (a cube's mip chain is made from the rows just written, so they are freed after it) */
  if (levels > 1 && t->is_cube) cube_mips_cpu(w, x->t, src, t->width, t->height, levels, srgb);
  else if (levels > 1) generate_mipmaps_layers(w, x->t, fmt, levels, layers, t->depth > 0);
  free(rows);
  x->version = t->version;
  /* texture.onUpdate: the queue took its copy of the texels at the write, so pixels may go now */
  if (t->on_update) t->on_update(t);
  return x->v;
}
/* ── render targets ─────────────────────────────────────────────────── */
struct rtx { WGPUTexture msaa_c, depth; WGPUTextureView msaa_cv, msaa_dv, depth_v; int w, h;
             WGPUTextureFormat df; const t3_texture *depth_texture;
             WGPUTextureView *faces; uint32_t n_faces; };   /* a cube target: an attachment view per face and level */

/* WebGPUTextureUtils.getFormat for a render target's textures */
static WGPUTextureFormat rt_color_format(const t3_texture *t) {
  if (t->type == T3_FLOAT_TYPE) return WGPUTextureFormat_RGBA32Float;
  if (t->type == T3_HALF_FLOAT_TYPE) return WGPUTextureFormat_RGBA16Float;
  return t->color_space == T3_SRGB_COLOR_SPACE ? WGPUTextureFormat_RGBA8UnormSrgb : WGPUTextureFormat_RGBA8Unorm;
}
static WGPUTextureFormat rt_depth_format(const t3_render_target *rt, bool reversed) {
  const t3_texture *d = rt->depth_texture;
  if (!d) return rt->stencil_buffer ? WGPUTextureFormat_Depth24PlusStencil8 : reversed ? WGPUTextureFormat_Depth32Float : WGPUTextureFormat_Depth24Plus;
  if (d->format == T3_DEPTH_STENCIL_FORMAT || d->type == T3_UNSIGNED_INT_248_TYPE) return WGPUTextureFormat_Depth24PlusStencil8;
  if (d->type == T3_FLOAT_TYPE) return WGPUTextureFormat_Depth32Float;
  if (d->type == T3_UNSIGNED_SHORT_TYPE) return WGPUTextureFormat_Depth16Unorm;
  return WGPUTextureFormat_Depth24Plus;
}
static WGPUTexture make_tex(t3_wgpu *w, int width, int height, WGPUTextureFormat fmt, uint32_t levels, uint32_t samples, WGPUTextureUsage usage) {
  /* (a mipmapped one is a copy's destination too: its small levels come through a scratch target, generate_mipmaps_layers) */
  WGPUTextureDescriptor d = { .usage = usage | (levels > 1 ? WGPUTextureUsage_CopyDst : 0), .dimension = WGPUTextureDimension_2D, .size = { (uint32_t)width, (uint32_t)height, 1 },
                              .format = fmt, .mipLevelCount = levels, .sampleCount = samples };
  return wgpuDeviceCreateTexture(w->dev, &d);
}
static WGPUTextureView level_view(WGPUTexture t, WGPUTextureFormat fmt, uint32_t level, uint32_t count) {
  WGPUTextureViewDescriptor v = { .format = fmt, .dimension = WGPUTextureViewDimension_2D, .baseMipLevel = level, .mipLevelCount = count,
                                  .baseArrayLayer = 0, .arrayLayerCount = 1, .aspect = WGPUTextureAspect_All };
  return wgpuTextureCreateView(t, &v);
}
static void tex_drop(struct tex *x) {
  if (!x) return;
  if (x->v0) wgpuTextureViewRelease(x->v0);
  if (x->v && !x->borrowed_v) wgpuTextureViewRelease(x->v);
  if (x->t && !x->borrowed_t) wgpuTextureRelease(x->t);
  memset(x, 0, sizeof *x);
  view_epoch++;
}

/* an embedder's texture as a t3_texture's image */
void t3_wgpu_adopt(t3_texture *t, WGPUTexture tex, WGPUTextureView view, int levels, bool owns) {
  struct tex *x = t->_wgpu;
  if (x) tex_drop(x);
  else { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); t->_wgpu = x; }
  x->t = tex;
  x->borrowed_t = !owns;
  if (view) { x->v = view; x->borrowed_v = !owns; }
  else {
    WGPUTextureViewDescriptor vd = { .format = WGPUTextureFormat_Undefined, .dimension = t->is_cube ? WGPUTextureViewDimension_Cube : WGPUTextureViewDimension_2D,
                                     .mipLevelCount = (uint32_t)(levels > 0 ? levels : 1), .arrayLayerCount = t->is_cube ? 6 : 1, .aspect = WGPUTextureAspect_All };
    x->v = wgpuTextureCreateView(tex, &vd);
  }
  x->version = t->version;
  x->w = t->width; x->h = t->height; x->levels = (uint32_t)(levels > 0 ? levels : 1);
}
/* (an adopted texture's format is the embedder's business: three.c binds it as its program declares) */
bool t3_wgpu_texture_unfilterable(const t3_wgpu *w, const t3_texture *t) {
  const struct tex *x = t ? t->_wgpu : NULL;
  return x && t3_wgpu_format_unfilterable(w, x->fmt);
}

/* the WebGPU objects of a three.c object being freed (t3__wgpu_release) */
void t3_wgpu_release(uint32_t kind, void *thing) {
  switch (kind) {
  case T3_KIND_TEXTURE: {
    t3_texture *t = thing;
    tex_drop(t->_wgpu);
    free(t->_wgpu);
    t->_wgpu = NULL;
    break;
  }
  case T3_KIND_ATTRIBUTE: {
    t3_attribute *a = thing;
    vb_drop(a->_wgpu);
    a->_wgpu = NULL;
    break;
  }
  case T3_KIND_RENDER_TARGET:
    t3_wgpu_render_target_free(thing);   /* (its texture goes with the texture) */
    break;
  case T3_KIND_GEOMETRY: {
    t3_geometry *g = thing;
    struct gpriv *gp = g->_wgpu;
    struct dmap *x = gp ? gp->morph : NULL;   /* the morph texture */
    if (gp) iset_unref(gp->set);
    free(gp);
    if (x) {
      if (x->sample) wgpuTextureViewRelease(x->sample);
      if (x->t) wgpuTextureRelease(x->t);
      free(x);
      view_epoch++;
    }
    g->_wgpu = NULL;
    break;
  }
  default: break;
  }
}
void t3_wgpu_render_target_free(t3_render_target *rt) {
  struct rtx *x = rt->_wgpu;
  if (!x) return;
  if (x->msaa_cv) wgpuTextureViewRelease(x->msaa_cv);
  if (x->msaa_c) wgpuTextureRelease(x->msaa_c);
  if (x->msaa_dv) wgpuTextureViewRelease(x->msaa_dv);
  if (x->depth_v) wgpuTextureViewRelease(x->depth_v);
  if (x->depth) wgpuTextureRelease(x->depth);
  for (uint32_t i = 0; i < x->n_faces; i++) wgpuTextureViewRelease(x->faces[i]);
  free(x->faces);
  free(x);
  rt->_wgpu = NULL;
  view_epoch++;
}
void t3_wgpu_render_target(t3_wgpu *w, t3_render_target *rt, t3_wgpu_rt *out) {
  t3_texture *t = rt->texture;
  WGPUTextureFormat cf = rt_color_format(t), df = rt_depth_format(rt, w->reversed);
  uint32_t levels = 1;
  if (t->mip_levels > 0) levels = (uint32_t)t->mip_levels;
  else if (t->generate_mipmaps && !t3_wgpu_format_unfilterable(w, cf))   /* (the generator's linear pass cannot read it) */
    for (int m = rt->width > rt->height ? rt->width : rt->height; m > 1; m >>= 1) levels++;
  /* A multisampled target also needs resolve support. Keep the requested precision and use a single
   * sample when the device cannot resolve this format. The pass and its pipelines use out->samples. */
  int samples = rt->samples > 1 ? 4 : 1;
  if (samples > 1 && (cf == WGPUTextureFormat_RGBA32Float || (cf == WGPUTextureFormat_RGBA16Float && t3_wgpu_compat(w))))
    samples = 1;
  struct tex *tx = t->_wgpu;
  struct rtx *x = rt->_wgpu;
  if (rt->depth_only) {
    /* no colour: the depth texture is the whole target */
    t3_texture *dt = rt->depth_texture;
    struct tex *dx = dt->_wgpu;
    if (!dx || dx->w != rt->width || dx->h != rt->height || dx->fmt != df) {
      if (!dx) { dx = calloc(1, sizeof *dx); T3_CHECK_ALLOC(dx); dt->_wgpu = dx; }
      else tex_drop(dx);
      dt->width = rt->width; dt->height = rt->height;
      dx->t = make_tex(w, rt->width, rt->height, df, 1, 1, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc);
      WGPUTextureViewDescriptor dv = { .dimension = WGPUTextureViewDimension_2D, .mipLevelCount = 1, .arrayLayerCount = 1,
                                       .aspect = WGPUTextureAspect_DepthOnly };
      dx->v = wgpuTextureCreateView(dx->t, &dv);
      dx->v0 = wgpuTextureCreateView(dx->t, NULL);
      dx->w = rt->width; dx->h = rt->height; dx->fmt = df; dx->levels = 1; dx->version = dt->version;
    }
    memset(out, 0, sizeof *out);
    out->samples = 1;
    out->depth_format = df;
    out->depth = dx->v0;
    return;
  }
  if (!x || x->w != rt->width || x->h != rt->height || !tx || tx->fmt != cf || tx->levels != levels ||
      x->df != df || x->depth_texture != rt->depth_texture ||
      (x->msaa_cv != NULL) != (samples > 1)) {
    t3_wgpu_render_target_free(rt);
    x = calloc(1, sizeof *x);
    T3_CHECK_ALLOC(x);
    rt->_wgpu = x;
    x->w = rt->width; x->h = rt->height;
    x->df = df; x->depth_texture = rt->depth_texture;
    if (!tx) { tx = calloc(1, sizeof *tx); T3_CHECK_ALLOC(tx); t->_wgpu = tx; }
    else tex_drop(tx);
    if (rt->is_cube) {
      /* (compatibility mode: a texture is bound with one view dimension, named at creation) */
      WGPUTextureBindingViewDimension bvd = { .chain = { .sType = WGPUSType_TextureBindingViewDimension },
                                              .textureBindingViewDimension = WGPUTextureViewDimension_Cube };
      WGPUTextureDescriptor d = { .nextInChain = &bvd.chain, .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                                  WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst, .dimension = WGPUTextureDimension_2D,
                                  .size = { (uint32_t)rt->width, (uint32_t)rt->height, 6 }, .format = cf, .mipLevelCount = levels, .sampleCount = 1 };
      tx->t = wgpuDeviceCreateTexture(w->dev, &d);
      WGPUTextureViewDescriptor vd = { .format = cf, .dimension = WGPUTextureViewDimension_Cube, .mipLevelCount = levels, .arrayLayerCount = 6,
                                       .aspect = WGPUTextureAspect_All };
      tx->v = wgpuTextureCreateView(tx->t, &vd);
      x->n_faces = 6 * levels;
      x->faces = calloc(x->n_faces, sizeof *x->faces);
      T3_CHECK_ALLOC(x->faces);
      for (uint32_t i = 0; i < x->n_faces; i++) {
        WGPUTextureViewDescriptor fv = { .format = cf, .dimension = WGPUTextureViewDimension_2D, .baseMipLevel = i / 6, .mipLevelCount = 1,
                                         .baseArrayLayer = i % 6, .arrayLayerCount = 1, .aspect = WGPUTextureAspect_All };
        x->faces[i] = wgpuTextureCreateView(tx->t, &fv);
      }
    } else {
      tx->t = make_tex(w, rt->width, rt->height, cf, levels, 1, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                       WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst);
      tx->v = wgpuTextureCreateView(tx->t, NULL);
      tx->v0 = level_view(tx->t, cf, 0, 1);
    }
    tx->w = rt->width; tx->h = rt->height; tx->fmt = cf; tx->levels = levels; tx->version = t->version;
    if (samples > 1) {
      x->msaa_c = make_tex(w, rt->width, rt->height, cf, 1, 4, WGPUTextureUsage_RenderAttachment);
      x->msaa_cv = wgpuTextureCreateView(x->msaa_c, NULL);
    }
    if (rt->depth_buffer) {
      t3_texture *dt = rt->depth_texture;
      if (dt) {
        struct tex *dx = dt->_wgpu;
        if (!dx) { dx = calloc(1, sizeof *dx); T3_CHECK_ALLOC(dx); dt->_wgpu = dx; }
        else tex_drop(dx);
        dt->width = rt->width; dt->height = rt->height;
        dx->t = make_tex(w, rt->width, rt->height, df, 1, 1, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc);
        WGPUTextureViewDescriptor dv = { .dimension = WGPUTextureViewDimension_2D, .mipLevelCount = 1, .arrayLayerCount = 1,
                                         .aspect = WGPUTextureAspect_DepthOnly };
        dx->v = wgpuTextureCreateView(dx->t, &dv);
        dx->v0 = wgpuTextureCreateView(dx->t, NULL);
        dx->w = rt->width; dx->h = rt->height; dx->fmt = df; dx->levels = 1; dx->version = dt->version;
      }
      if (!dt || samples > 1) {
        WGPUTextureUsage usage = WGPUTextureUsage_RenderAttachment;
        if (dt) usage |= WGPUTextureUsage_TextureBinding;
        x->depth = make_tex(w, rt->width, rt->height, df, 1, (uint32_t)samples, usage);
        x->depth_v = wgpuTextureCreateView(x->depth, NULL);
        if (dt) {
          WGPUTextureViewDescriptor view = { .dimension = WGPUTextureViewDimension_2D, .mipLevelCount = 1,
            .arrayLayerCount = 1, .aspect = WGPUTextureAspect_DepthOnly };
          x->msaa_dv = wgpuTextureCreateView(x->depth, &view);
        }
      }
    }
  }
  out->samples = samples;
  out->color_format = cf;
  out->depth_format = rt->depth_buffer ? df : WGPUTextureFormat_Undefined;
  out->color = rt->is_cube ? x->faces[6 * (uint32_t)rt->active_mip + (uint32_t)rt->active_face] : samples > 1 ? x->msaa_cv : tx->v0;
  out->resolve = samples > 1 ? tx->v0 : NULL;
  out->depth = !rt->depth_buffer ? NULL : x->depth_v ? x->depth_v : ((struct tex *)rt->depth_texture->_wgpu)->v0;
}
/* WebGPU only resolves colour attachments. A multisampled target with
 * an explicit depth texture also has a single-sample destination for
 * later passes. Keep the nearest covered sample at silhouettes: averaging
 * the four depths would invent a surface between foreground and sky. */
static const char resolve_depth_wgsl[] =
  "@group(0) @binding(0) var src: texture_depth_multisampled_2d;\n"
  "@vertex fn vert(@builtin(vertex_index) i:u32) -> @builtin(position) vec4f {\n"
  "  return vec4f(f32((i << 1u) & 2u)*2.0-1.0, f32(i & 2u)*2.0-1.0, 0.0, 1.0);\n"
  "}\n"
  "fn samples(pos: vec4f) -> vec4f {\n"
  "  let p = vec2i(pos.xy);\n"
  "  return vec4f(textureLoad(src,p,0), textureLoad(src,p,1), textureLoad(src,p,2), textureLoad(src,p,3));\n"
  "}\n"
  "@fragment fn normal(@builtin(position) pos:vec4f) -> @builtin(frag_depth) f32 {\n"
  "  let z = samples(pos); return min(min(z.x,z.y),min(z.z,z.w));\n"
  "}\n"
  "@fragment fn reversed(@builtin(position) pos:vec4f) -> @builtin(frag_depth) f32 {\n"
  "  let z = samples(pos); return max(max(z.x,z.y),max(z.z,z.w));\n"
  "}\n";

static WGPURenderPipeline resolve_depth_pipeline(t3_wgpu *w, WGPUTextureFormat fmt) {
  /* Four target formats, each with the two depth conventions. */
  int i = fmt == WGPUTextureFormat_Depth16Unorm ? 0 : fmt == WGPUTextureFormat_Depth24Plus ? 2
          : fmt == WGPUTextureFormat_Depth24PlusStencil8 ? 4 : 6;
  if (w->reversed) i++;
  if (w->depth_resolves[i]) return w->depth_resolves[i];
  WGPUShaderModule m = module(w, resolve_depth_wgsl);
  WGPUStencilFaceState keep = { .compare = WGPUCompareFunction_Always, .failOp = WGPUStencilOperation_Keep,
    .depthFailOp = WGPUStencilOperation_Keep, .passOp = WGPUStencilOperation_Keep };
  WGPUDepthStencilState ds = { .format = fmt, .depthWriteEnabled = WGPUOptionalBool_True,
    .depthCompare = WGPUCompareFunction_Always, .stencilFront = keep, .stencilBack = keep };
  WGPUFragmentState fs = { .module = m, .entryPoint = SV(w->reversed ? "reversed" : "normal") };
  WGPURenderPipelineDescriptor desc = {
    .vertex = { .module = m, .entryPoint = SV("vert") },
    .primitive = { .topology = WGPUPrimitiveTopology_TriangleList, .cullMode = WGPUCullMode_None, .frontFace = WGPUFrontFace_CCW },
    .depthStencil = &ds, .multisample = { .count = 1, .mask = 0xFFFFFFFF }, .fragment = &fs };
  WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(w->dev, &desc);
  wgpuShaderModuleRelease(m);
  w->depth_resolves[i] = pipeline;
  return pipeline;
}

void t3_wgpu_resolve_depth(t3_wgpu *w, t3_render_target *rt) {
  struct rtx *x = rt ? rt->_wgpu : NULL;
  if (!x || !x->msaa_dv) return;
  struct tex *dst = rt->depth_texture->_wgpu;
  WGPURenderPipeline p = resolve_depth_pipeline(w, dst->fmt);
  WGPUBindGroupLayout layout = wgpuRenderPipelineGetBindGroupLayout(p, 0);
  WGPUBindGroupEntry entry = { .binding = 0, .textureView = x->msaa_dv };
  WGPUBindGroupDescriptor bd = { .layout = layout, .entryCount = 1, .entries = &entry };
  WGPUBindGroup bg = wgpuDeviceCreateBindGroup(w->dev, &bd);
  wgpuBindGroupLayoutRelease(layout);
  WGPURenderPassDepthStencilAttachment da = { .view = dst->v0, .depthLoadOp = WGPULoadOp_Clear,
    .depthStoreOp = WGPUStoreOp_Store, .depthClearValue = w->reversed ? 0.0f : 1.0f,
    .stencilReadOnly = dst->fmt == WGPUTextureFormat_Depth24PlusStencil8 };
  WGPURenderPassDescriptor pass = { .depthStencilAttachment = &da };
  WGPURenderPassEncoder enc = wgpuCommandEncoderBeginRenderPass(w->enc, &pass);
  wgpuRenderPassEncoderSetPipeline(enc, p);
  wgpuRenderPassEncoderSetBindGroup(enc, 0, bg, 0, NULL);
  wgpuRenderPassEncoderDraw(enc, 3, 1, 0, 0);
  wgpuRenderPassEncoderEnd(enc);
  wgpuRenderPassEncoderRelease(enc);
  wgpuBindGroupRelease(bg);
}

bool t3_wgpu_copy_rects(t3_wgpu *w, t3_render_target *src, t3_render_target *dst, const t3_copy_rect *rects, int count) {
  t3_wgpu_begin_frame(w, 0);
  t3_wgpu_rt made;
  t3_wgpu_render_target(w, src, &made);
  t3_wgpu_render_target(w, dst, &made);
  struct tex *a = src->texture->_wgpu, *b = dst->texture->_wgpu;
  bool ok = a && b && a->t && b->t && w->enc && !w->pass;
  if (ok) for (int i = 0; i < count; i++) {
    const t3_copy_rect *q = rects + i;
    WGPUTexelCopyTextureInfo from = { .texture = a->t, .origin = { (uint32_t)q->sx, (uint32_t)q->sy, 0 }, .aspect = WGPUTextureAspect_All };
    WGPUTexelCopyTextureInfo to = { .texture = b->t, .origin = { (uint32_t)q->dx, (uint32_t)q->dy, 0 }, .aspect = WGPUTextureAspect_All };
    WGPUExtent3D extent = { (uint32_t)q->width, (uint32_t)q->height, 1 };
    wgpuCommandEncoderCopyTextureToTexture(w->enc, &from, &to, &extent);
  }
  t3_wgpu_end_frame(w);
  return ok;
}

/* a size x size square of one render target's colour texture (array layer, level, origin from the top left) into
 * another's, on the open frame's encoder outside any pass (the PMREM's atlas into its cube) */
void t3_wgpu_copy_target(t3_wgpu *w, t3_render_target *src, int sx, int sy, int slayer, int smip, t3_render_target *dst, int dlayer, int dmip, int size) {
  /* (made now when nothing has drawn into them yet: a PMREM's levels are only ever copied in) */
  t3_wgpu_rt made;
  if (src && !src->_wgpu) t3_wgpu_render_target(w, src, &made);
  if (dst && !dst->_wgpu) t3_wgpu_render_target(w, dst, &made);
  struct tex *a = src && src->texture ? src->texture->_wgpu : NULL, *b = dst && dst->texture ? dst->texture->_wgpu : NULL;
  if (!a || !b || !a->t || !b->t || !w->enc || w->pass || size <= 0) return;
  WGPUTexelCopyTextureInfo from = { .texture = a->t, .mipLevel = (uint32_t)smip, .origin = { (uint32_t)sx, (uint32_t)sy, (uint32_t)slayer }, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyTextureInfo to = { .texture = b->t, .mipLevel = (uint32_t)dmip, .origin = { 0, 0, (uint32_t)dlayer }, .aspect = WGPUTextureAspect_All };
  WGPUExtent3D ext = { (uint32_t)size, (uint32_t)size, 1 };
  wgpuCommandEncoderCopyTextureToTexture(w->enc, &from, &to, &ext);
}
void t3_wgpu_render_target_done(t3_wgpu *w, t3_render_target *rt) {
  struct tex *tx = rt->texture->_wgpu;
  if (rt->is_cube) {
    /* (CubeCamera.update: when the last face has been drawn; a PMREM's levels are its own passes') */
    if (tx && tx->levels > 1 && !rt->texture->mip_levels && rt->active_face == 5 && rt->active_mip == 0)
      generate_cube_mipmaps(w, tx->t, tx->v, tx->fmt, rt->width, tx->levels);
    return;
  }
  if (tx && tx->levels > 1) generate_mipmaps(w, tx->t, tx->fmt, tx->levels);
}

/* ── shadow maps and morph arrays ────────────────────────────────────── */
WGPUTextureView t3_wgpu_depth_map(t3_wgpu *w, void **slot, int width, int height, bool cube, WGPUTextureView *face_views) {
  struct dmap *x = *slot;
  if (!x || x->w != width || x->h != height || x->cube != cube) {
    if (x) {
      wgpuTextureViewRelease(x->sample);
      for (int f = 0; f < (x->cube ? 6 : 1); f++) wgpuTextureViewRelease(x->faces[f]);
      wgpuTextureRelease(x->t);
      view_epoch++;   /* (a shadow map at a new size: its new view may reuse the old one's address) */
    } else { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); *slot = x; }
    WGPUTextureBindingViewDimension bvd = { .chain = { .sType = WGPUSType_TextureBindingViewDimension },
                                            .textureBindingViewDimension = WGPUTextureViewDimension_Cube };
    WGPUTextureDescriptor d = { .nextInChain = cube ? &bvd.chain : NULL, .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding,
      .dimension = WGPUTextureDimension_2D,
      .size = { (uint32_t)width, (uint32_t)height, cube ? 6u : 1u }, .format = SHADOW_FMT(w), .mipLevelCount = 1, .sampleCount = 1 };
    x->t = wgpuDeviceCreateTexture(w->dev, &d);
    WGPUTextureViewDescriptor sv = { .format = SHADOW_FMT(w), .dimension = cube ? WGPUTextureViewDimension_Cube : WGPUTextureViewDimension_2D,
      .mipLevelCount = 1, .arrayLayerCount = cube ? 6 : 1, .aspect = WGPUTextureAspect_DepthOnly };
    x->sample = wgpuTextureCreateView(x->t, &sv);
    for (int f = 0; f < (cube ? 6 : 1); f++) {
      WGPUTextureViewDescriptor fv = { .format = SHADOW_FMT(w), .dimension = WGPUTextureViewDimension_2D, .mipLevelCount = 1,
        .baseArrayLayer = (uint32_t)f, .arrayLayerCount = 1, .aspect = WGPUTextureAspect_All };
      x->faces[f] = wgpuTextureCreateView(x->t, &fv);
    }
    x->w = width; x->h = height; x->cube = cube;
  }
  if (face_views) for (int f = 0; f < (cube ? 6 : 1); f++) face_views[f] = x->faces[f];
  return x->sample;
}
WGPUSampler t3_wgpu_compare_sampler(t3_wgpu *w, bool linear) {
  uint32_t key = 0x80000000u | (uint32_t)linear | (uint32_t)SHADOW_REV(w) << 1;
  for (int i = 0; i < w->n_samplers; i++) if (w->samplers[i].key == key) return w->samplers[i].s;
  WGPUFilterMode fm = linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
  WGPUSamplerDescriptor d = { .addressModeU = WGPUAddressMode_ClampToEdge, .addressModeV = WGPUAddressMode_ClampToEdge, .addressModeW = WGPUAddressMode_ClampToEdge,
    .magFilter = fm, .minFilter = fm, .mipmapFilter = WGPUMipmapFilterMode_Nearest, .lodMinClamp = 0, .lodMaxClamp = 32,
    .compare = SHADOW_REV(w) ? WGPUCompareFunction_GreaterEqual : WGPUCompareFunction_LessEqual, .maxAnisotropy = 1 };
  WGPUSampler s = wgpuDeviceCreateSampler(w->dev, &d);
  if (w->n_samplers < 64) w->samplers[w->n_samplers++] = (struct sampler_entry){ key, s };
  return s;
}
WGPUTextureView t3_wgpu_array_current(void *slot, uint32_t version) {
  struct dmap *x = slot;
  return x && x->version == version ? x->sample : NULL;
}
WGPUTextureView t3_wgpu_array_texture(t3_wgpu *w, void **slot, uint32_t version, int width, int height, int layers, const float *data) {
  struct dmap *x = *slot;
  if (x && x->version == version && x->w == width && x->h == height) return x->sample;
  if (x) { wgpuTextureViewRelease(x->sample); wgpuTextureRelease(x->t); view_epoch++; }
  else { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); *slot = x; }
  /* compatibility mode binds a texture with the view dimension named at creation: a one-layer
   * array (a mesh with one morph target) would default to 2D and fail its 2D-array binding */
  WGPUTextureBindingViewDimension bvd = { .chain = { .sType = WGPUSType_TextureBindingViewDimension },
                                          .textureBindingViewDimension = WGPUTextureViewDimension_2DArray };
  WGPUTextureDescriptor d = { .nextInChain = &bvd.chain, .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, .dimension = WGPUTextureDimension_2D,
    .size = { (uint32_t)width, (uint32_t)height, (uint32_t)layers }, .format = WGPUTextureFormat_RGBA32Float, .mipLevelCount = 1, .sampleCount = 1 };
  x->t = wgpuDeviceCreateTexture(w->dev, &d);
  WGPUTextureViewDescriptor v = { .format = WGPUTextureFormat_RGBA32Float, .dimension = WGPUTextureViewDimension_2DArray,
    .mipLevelCount = 1, .arrayLayerCount = (uint32_t)layers, .aspect = WGPUTextureAspect_All };
  x->sample = wgpuTextureCreateView(x->t, &v);
  WGPUTexelCopyTextureInfo dst = { .texture = x->t, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyBufferLayout lay = { .bytesPerRow = (uint32_t)width * 16, .rowsPerImage = (uint32_t)height };
  WGPUExtent3D ext = { (uint32_t)width, (uint32_t)height, (uint32_t)layers };
  wgpuQueueWriteTexture(w->q, &dst, data, (size_t)width * height * layers * 16, &lay, &ext);
  x->w = width; x->h = height; x->version = version;
  return x->sample;
}

WGPUTextureView t3_wgpu_data_texture(t3_wgpu *w, void **slot, int width, int height, WGPUTextureFormat fmt, const void *data, uint32_t bpr) {
  struct tex *x = *slot;
  if (x) return x->v;
  x = calloc(1, sizeof *x);
  T3_CHECK_ALLOC(x);
  *slot = x;
  WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, .dimension = WGPUTextureDimension_2D,
    .size = { (uint32_t)width, (uint32_t)height, 1 }, .format = fmt, .mipLevelCount = 1, .sampleCount = 1 };
  x->t = wgpuDeviceCreateTexture(w->dev, &d);
  x->v = wgpuTextureCreateView(x->t, NULL);
  WGPUTexelCopyTextureInfo dst = { .texture = x->t, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyBufferLayout lay = { .bytesPerRow = bpr, .rowsPerImage = (uint32_t)height };
  WGPUExtent3D ext = { (uint32_t)width, (uint32_t)height, 1 };
  wgpuQueueWriteTexture(w->q, &dst, data, (size_t)bpr * (size_t)height, &lay, &ext);
  return x->v;
}
static WGPUSampler sampler_of(t3_wgpu *w, const t3_texture *t, bool cmp, bool nearest);
WGPUSampler t3_wgpu_sampler(t3_wgpu *w, const t3_texture *t, bool cmp) { return sampler_of(w, t, cmp, false); }
WGPUSampler t3_wgpu_sampler_nearest(t3_wgpu *w, const t3_texture *t) { return sampler_of(w, t, false, true); }
static WGPUSampler sampler_of(t3_wgpu *w, const t3_texture *t, bool cmp, bool nearest) {
  int ws = t ? t->wrap_s : T3_CLAMP_TO_EDGE, wt = t ? t->wrap_t : T3_CLAMP_TO_EDGE;
  int wr = t && t->wrap_r ? t->wrap_r : T3_CLAMP_TO_EDGE;   /* (a Data3DTexture's wrapR: addressModeW) */
  int mag = t ? t->mag_filter : T3_LINEAR, min = t ? t->min_filter : T3_LINEAR;
  if (nearest) { mag = T3_NEAREST; min = T3_NEAREST; }
  static const WGPUAddressMode am[3] = { WGPUAddressMode_Repeat, WGPUAddressMode_ClampToEdge, WGPUAddressMode_MirrorRepeat };
  bool mag_lin = mag != T3_NEAREST, min_lin = min == T3_LINEAR || min == T3_LINEAR_MIPMAP_NEAREST || min == T3_LINEAR_MIPMAP_LINEAR;
  bool mip_lin = min == T3_NEAREST_MIPMAP_LINEAR || min == T3_LINEAR_MIPMAP_LINEAR;
  /* r187 WebGPUTextureUtils: texture.anisotropy when every filter is linear
   * (WebGPU allows no other); the device clamps it to what it supports, as
   * the GL backend's min(anisotropy, MAX_TEXTURE_MAX_ANISOTROPY) */
  uint32_t aniso = 1;
  if (t && !cmp && mag_lin && min_lin && mip_lin && t->anisotropy > 1) aniso = t->anisotropy >= 16 ? 16 : (uint32_t)t->anisotropy;
  uint32_t key = (uint32_t)(ws - 1000) | (uint32_t)(wt - 1000) << 2 | (uint32_t)(mag - 1003) << 4 | (uint32_t)(min - 1003) << 7 | (uint32_t)cmp << 10
               | (aniso - 1) << 11 | (uint32_t)(wr - 1000) << 15;
  for (int i = 0; i < w->n_samplers; i++) if (w->samplers[i].key == key) return w->samplers[i].s;
  WGPUSamplerDescriptor d = { .addressModeU = am[(ws - 1000) % 3], .addressModeV = am[(wt - 1000) % 3], .addressModeW = am[(wr - 1000) % 3],
    .magFilter = mag_lin ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest, .minFilter = min_lin ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest,
    .mipmapFilter = mip_lin ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest, .lodMinClamp = 0, .lodMaxClamp = 32,
    .compare = cmp ? WGPUCompareFunction_LessEqual : WGPUCompareFunction_Undefined, .maxAnisotropy = (uint16_t)aniso };
  WGPUSampler s = wgpuDeviceCreateSampler(w->dev, &d);
  if (w->n_samplers < 64) w->samplers[w->n_samplers++] = (struct sampler_entry){ key, s };
  return s;
}
/* r187 ViewportTextureNode (transmission): a mipmapped copy of src, a view of
 * the colour attachment just drawn into (no pass open), at its format.
 * Level 0 is a same-size blit with the mipmap pipeline, then the chain. */
struct vpcopy { WGPUTexture t; WGPUTextureView v; int w, h; WGPUTextureFormat fmt; uint32_t levels; };
WGPUTextureView t3_wgpu_viewport_copy(t3_wgpu *w, void **slot, WGPUTextureView src, WGPUTextureFormat fmt, int width, int height, bool flip) {
  struct vpcopy *x = *slot;
  if (!x || x->w != width || x->h != height || x->fmt != fmt) {
    if (x) { wgpuTextureViewRelease(x->v); wgpuTextureRelease(x->t); view_epoch++; }
    else { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); *slot = x; }
    uint32_t levels = 1;
    for (int m = width > height ? width : height; m > 1; m >>= 1) levels++;
    WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopyDst,
      .dimension = WGPUTextureDimension_2D, .size = { (uint32_t)width, (uint32_t)height, 1 }, .format = fmt, .mipLevelCount = levels, .sampleCount = 1 };
    x->t = wgpuDeviceCreateTexture(w->dev, &d);
    x->v = wgpuTextureCreateView(x->t, NULL);
    x->w = width; x->h = height; x->fmt = fmt; x->levels = levels;
  }
  WGPURenderPipeline p = mip_pipeline(w, fmt, false);
  WGPUBindGroupLayout bgl = wgpuRenderPipelineGetBindGroupLayout(p, 0);
  WGPUTextureViewDescriptor dv = { .format = fmt, .dimension = WGPUTextureViewDimension_2D, .baseMipLevel = 0, .mipLevelCount = 1,
                                   .baseArrayLayer = 0, .arrayLayerCount = 1, .aspect = WGPUTextureAspect_All };
  WGPUTextureView dst = wgpuTextureCreateView(x->t, &dv);
  WGPUBindGroupEntry e[3] = { { .binding = 0, .sampler = w->mip_sampler }, { .binding = 1, .textureView = src },
                              { .binding = 2, .buffer = flip ? w->mip_flip : w->mip_noflip, .size = 4 } };
  WGPUBindGroupDescriptor bd = { .layout = bgl, .entryCount = 3, .entries = e };
  WGPUBindGroup bg = wgpuDeviceCreateBindGroup(w->dev, &bd);
  WGPURenderPassColorAttachment ca = { .view = dst, .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store };
  WGPURenderPassDescriptor pd = { .colorAttachmentCount = 1, .colorAttachments = &ca };
  WGPURenderPassEncoder pe = wgpuCommandEncoderBeginRenderPass(w->enc, &pd);
  wgpuRenderPassEncoderSetPipeline(pe, p);
  wgpuRenderPassEncoderSetBindGroup(pe, 0, bg, 0, NULL);
  wgpuRenderPassEncoderDraw(pe, 3, 1, 0, 0);
  wgpuRenderPassEncoderEnd(pe);
  wgpuRenderPassEncoderRelease(pe);
  wgpuBindGroupRelease(bg);
  wgpuTextureViewRelease(dst);
  wgpuBindGroupLayoutRelease(bgl);
  if (x->levels > 1) generate_mipmaps(w, x->t, fmt, x->levels);
  return x->v;
}
WGPUTextureView t3_wgpu_target(t3_wgpu *w, void **slot, int width, int height, WGPUTextureFormat fmt, bool sampled) {
  struct target *x = *slot;
  if (x && x->w == width && x->h == height && x->fmt == fmt) return x->view;
  if (!x) { x = calloc(1, sizeof *x); T3_CHECK_ALLOC(x); *slot = x; }
  else { wgpuTextureViewRelease(x->view); wgpuTextureRelease(x->tex); view_epoch++; }
  WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc | (sampled ? WGPUTextureUsage_TextureBinding : 0),
    .dimension = WGPUTextureDimension_2D, .size = { (uint32_t)width, (uint32_t)height, 1 }, .format = fmt, .mipLevelCount = 1, .sampleCount = 1 };
  x->tex = wgpuDeviceCreateTexture(w->dev, &d);
  x->view = wgpuTextureCreateView(x->tex, NULL);
  x->w = width; x->h = height; x->fmt = fmt;
  return x->view;
}

static void map_done(WGPUMapAsyncStatus status, WGPUStringView msg, void *u1, void *u2) {
  (void)msg; (void)u2;
  *(int *)u1 = status == WGPUMapAsyncStatus_Success ? 1 : -1;
}
bool t3_wgpu_read_rgba8(t3_wgpu *w, void *slot, int width, int height, uint8_t *out) {
  struct target *x = slot;
  if (!x) return false;
#if defined(__EMSCRIPTEN__) || defined(T3_WASMCART)
  (void)width; (void)height; (void)out;
  return false;   /* (a cart cannot block on mapAsync) */
#else
  t3_wgpu_flush(w);
  uint32_t bpr = ((uint32_t)width * 4 + 255) & ~255u;
  WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = (uint64_t)bpr * (uint64_t)height };
  WGPUBuffer buf = wgpuDeviceCreateBuffer(w->dev, &bd);
  WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(w->dev, NULL);
  WGPUTexelCopyTextureInfo src = { .texture = x->tex, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyBufferInfo dst = { .layout = { .bytesPerRow = bpr, .rowsPerImage = (uint32_t)height }, .buffer = buf };
  WGPUExtent3D ext = { (uint32_t)width, (uint32_t)height, 1 };
  wgpuCommandEncoderCopyTextureToBuffer(enc, &src, &dst, &ext);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
  wgpuQueueSubmit(w->q, 1, &cb);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(enc);
  int done = 0;
  WGPUBufferMapCallbackInfo ci = { .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_done, .userdata1 = &done };
  wgpuBufferMapAsync(buf, WGPUMapMode_Read, 0, (size_t)bpr * (size_t)height, ci);
  WGPUInstance inst = wgpuAdapterGetInstance(wgpuDeviceGetAdapter(w->dev));
  while (!done) wgpuInstanceProcessEvents(inst);
  if (done > 0) {
    const uint8_t *p = wgpuBufferGetConstMappedRange(buf, 0, (size_t)bpr * (size_t)height);
    for (int y = 0; y < height; y++) memcpy(out + (size_t)y * (size_t)width * 4, p + (size_t)y * bpr, (size_t)width * 4);
    wgpuBufferUnmap(buf);
  }
  wgpuBufferRelease(buf);
  return done > 0;
#endif
}
#include "gen_wgpu_cull.inc"
#endif
