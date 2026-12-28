/* Reference counting, Object3D and its subclasses, materials, textures. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "internal.h"

void (*t3__gl_release)(uint32_t kind, void *thing);
void (*t3__wgpu_release)(uint32_t kind, void *thing);

/* ── the allocator (t3_set_allocator) ─────────────────────────────── */
static void *(*g_malloc)(size_t);
static void *(*g_realloc)(void *, size_t);
static void (*g_free)(void *);

void t3_set_allocator(void *(*malloc_fn)(size_t), void *(*realloc_fn)(void *, size_t), void (*free_fn)(void *)) {
  g_malloc = malloc_fn;
  g_realloc = realloc_fn;
  g_free = free_fn;
}
/* the parenthesised names are libc's (the macros in internal.h are
 * function-like, so they do not expand here) */
void *t3__malloc(size_t n) { return g_malloc ? g_malloc(n) : (malloc)(n); }
void *t3__realloc(void *p, size_t n) { return g_realloc ? g_realloc(p, n) : (realloc)(p, n); }
void t3__free(void *p) {
  if (!p) return;
  if (g_free) g_free(p);
  else (free)(p);
}
void *t3__calloc(size_t n, size_t size) {
  if (!g_malloc) return (calloc)(n, size);
  if (size && n > (size_t)-1 / size) return NULL;
  void *p = g_malloc(n * size);
  if (p) memset(p, 0, n * size);
  return p;
}
void *t3_malloc(size_t n) { return t3__malloc(n); }
void t3_free(void *p) { t3__free(p); }

static uint32_t g_next_id = 1;
uint32_t t3__next_id(void) { return __atomic_fetch_add(&g_next_id, 1, __ATOMIC_RELAXED); }   /* (geometries may be made on loading threads) */

void t3__fatal(const char *what) {
  fprintf(stderr, "three.c: %s\n", what);
  abort();
}

void *t3__alloc(size_t size, uint32_t kind) {
  uint32_t *p = calloc(1, size);
  T3_CHECK_ALLOC(p);
  p[0] = kind;
  ((int *)p)[1] = 1;
  return p;
}

typedef struct { uint32_t kind; int refs; } header;

void *t3_retain(void *thing) {
  if (thing) ((header *)thing)->refs++;
  return thing;
}

static void object_free(t3_object *o);
static void geometry_free(t3_geometry *g);

static t3_texture **material_map(t3_material *m, t3_map_slot slot) {
  switch (slot) {
  case T3_MAP: return &m->map;
  case T3_NORMAL_MAP: return &m->normal_map;
  case T3_AO_MAP: return &m->ao_map;
  case T3_EMISSIVE_MAP: return &m->emissive_map;
  case T3_ROUGHNESS_MAP: return &m->roughness_map;
  case T3_METALNESS_MAP: return &m->metalness_map;
  case T3_ENV_MAP: return &m->env_map;
  case T3_LIGHT_MAP: return &m->light_map;
  case T3_CLEARCOAT_NORMAL_MAP: return &m->clearcoat_normal_map;
  case T3_GRADIENT_MAP: return &m->gradient_map;
  case T3_SPECULAR_MAP: return &m->specular_map;
  case T3_CLEARCOAT_MAP: return &m->clearcoat_map;
  case T3_CLEARCOAT_ROUGHNESS_MAP: return &m->clearcoat_roughness_map;
  case T3_SHEEN_COLOR_MAP: return &m->sheen_color_map;
  case T3_SHEEN_ROUGHNESS_MAP: return &m->sheen_roughness_map;
  case T3_IRIDESCENCE_MAP: return &m->iridescence_map;
  case T3_IRIDESCENCE_THICKNESS_MAP: return &m->iridescence_thickness_map;
  case T3_ANISOTROPY_MAP: return &m->anisotropy_map;
  case T3_TRANSMISSION_MAP: return &m->transmission_map;
  case T3_THICKNESS_MAP: return &m->thickness_map;
  case T3_SPECULAR_INTENSITY_MAP: return &m->specular_intensity_map;
  case T3_SPECULAR_COLOR_MAP: return &m->specular_color_map;
  case T3_DIFFUSE_ROUGHNESS_MAP: return &m->diffuse_roughness_map;
  case T3_ALPHA_MAP: break;
  }
  return &m->alpha_map;
}

void t3_release(void *thing) {
  header *h = thing;
  if (!h || --h->refs > 0) return;
  switch (h->kind) {
  case T3_KIND_OBJECT: object_free(thing); break;
  case T3_KIND_GEOMETRY: t3__ahead_settle(); geometry_free(thing); break;   /* (a cull-ahead run may read its bounds) */
  case T3_KIND_MATERIAL: {
    t3_material *m = thing;
    t3_release(m->map);
    t3_release(m->normal_map); t3_release(m->ao_map); t3_release(m->emissive_map);
    t3_release(m->roughness_map); t3_release(m->metalness_map); t3_release(m->alpha_map);
    t3_release(m->env_map);
    t3_release(m->light_map);
    t3_release(m->clearcoat_normal_map);
    t3_release(m->gradient_map);
    for (int s = T3_SPECULAR_MAP; s <= T3_DIFFUSE_ROUGHNESS_MAP; s++) t3_release(*material_map(m, (t3_map_slot)s));
    free(m);
    break;
  }
  case T3_KIND_TEXTURE: {
    t3_texture *t = thing;
    if (t3__gl_release && t->_gl) t3__gl_release(T3_KIND_TEXTURE, t);
    if (t3__wgpu_release && t->_wgpu) t3__wgpu_release(T3_KIND_TEXTURE, t);
    free(t->pixels);
    free(t);
    break;
  }
  case T3_KIND_ATTRIBUTE: {
    t3_attribute *a = thing;
    t3__ahead_settle();   /* (a cull-ahead run may be reading an instance matrix array) */
    if (t3__gl_release && a->_gl) t3__gl_release(T3_KIND_ATTRIBUTE, a);
    if (t3__wgpu_release && a->_wgpu) t3__wgpu_release(T3_KIND_ATTRIBUTE, a);
    free(a->array);
    free(a);
    break;
  }
  case T3_KIND_RENDER_TARGET: {
    t3_render_target *rt = thing;
    if (t3__gl_release && rt->_gl) t3__gl_release(T3_KIND_RENDER_TARGET, rt);
    if (t3__wgpu_release && rt->_wgpu) t3__wgpu_release(T3_KIND_RENDER_TARGET, rt);
    t3_release(rt->texture);
    t3_release(rt->depth_texture);
    free(rt);
    break;
  }
  case T3_KIND_CURVE: {
    t3_curve *c = thing;
    free(c->points);
    free(c->lengths);
    free(c);
    break;
  }
  case T3_KIND_MISC: {
    /* header, refs, then a destructor the subsystem set */
    struct { uint32_t k; int r; void (*destroy)(void *); } *m = thing;
    if (m->destroy) m->destroy(thing);
    free(thing);
    break;
  }
  default: t3__fatal("t3_release: not a three.c object");
  }
}

/* ── attributes ──────────────────────────────────────────────────── */
static size_t attr_elem_size(t3_attr_type t) { return t == T3_UINT16 ? 2 : 4; }

t3_attribute *t3_attribute_new(t3_attr_type type, const void *data, int count, int item_size) {
  t3_attribute *a = t3__alloc(sizeof *a, T3_KIND_ATTRIBUTE);
  a->id = t3__next_id();
  a->type = type;
  a->count = count;
  a->item_size = item_size;
  a->usage = T3_STATIC_DRAW;
  size_t n = (size_t)count * item_size * attr_elem_size(type);
  a->array = calloc(1, n ? n : 1);
  T3_CHECK_ALLOC(a->array);
  if (data) memcpy(a->array, data, n);
  return a;
}

t3_attribute *t3_instanced_buffer_attribute_new(t3_attr_type type, const void *data, int count, int item_size) {
  t3_attribute *a = t3_attribute_new(type, data, count, item_size);
  a->mesh_per_attribute = 1;
  return a;
}

bool t3_texture_add_update_rect(t3_texture *t, int x, int y, int width, int height) {
  if (!t || x < 0 || y < 0 || width <= 0 || height <= 0 || x > t->width || y > t->height ||
      width > t->width - x || height > t->height - y) return false;
  if (t->update_rect_n >= T3_TEXTURE_UPDATE_RANGES) {
    t->update_rect_n = T3_TEXTURE_UPDATE_RANGES + 1;
    return true;
  }
  int *rect = t->update_rects[t->update_rect_n++];
  rect[0] = x; rect[1] = y; rect[2] = width; rect[3] = height;
  return true;
}

void t3_texture_add_update_range(t3_texture *t, int start, int count) {
  if (!t || count <= 0 || start < 0) return;
  int n = t->update_range_n;
  if (n == T3_TEXTURE_UPDATE_RANGES) {   /* (full: the last range grows to cover it) */
    int s = t->update_ranges[n - 1].start, e = s + t->update_ranges[n - 1].count;
    if (start < s) s = start;
    if (start + count > e) e = start + count;
    t->update_ranges[n - 1].start = s, t->update_ranges[n - 1].count = e - s;
    return;
  }
  t->update_ranges[n].start = start, t->update_ranges[n].count = count;
  t->update_range_n = n + 1;
}
/* the texture's update ranges as rectangles of texels to send (x, y, w, h each, at most 3 a range), merged and in
 * order; 0 when the whole texture goes (no range, or one that leaves it); the ranges are not cleared here */
unsigned t3__tex_range_uploads;
int t3__texture_channels(const t3_texture *t) {
  return t->format == T3_RED_INTEGER_FORMAT ? 1 : t->format == T3_RG_INTEGER_FORMAT ? 2 : 4;
}
int t3__texture_range_rects(const t3_texture *t, int comps, int (*rect)[4], int cap) {
  int n = t->update_range_n;
  if (t->update_rect_n > T3_TEXTURE_UPDATE_RANGES || t->update_rect_n > cap ||
      comps <= 0 || t->width <= 0) return 0;
  for (int i = 0; i < t->update_rect_n; i++) {
    const int *q = t->update_rects[i];
    if (q[0] > t->width - q[2] || q[1] > t->height - q[3]) return 0;
    memcpy(rect[i],q,sizeof t->update_rects[i]);
  }
  if (!n) return t->update_rect_n;
  struct { long s, e; } r[T3_TEXTURE_UPDATE_RANGES];
  long total = (long)t->width * t->height * comps;
  for (int i = 0; i < n; i++) {
    long s = t->update_ranges[i].start, e = s + t->update_ranges[i].count;
    if (e > total) e = total;
    r[i].s = s / comps, r[i].e = (e + comps - 1) / comps;   /* (in texels) */
  }
  for (int i = 1; i < n; i++)   /* (sorted by start: a handful of ranges) */
    for (int j = i; j > 0 && r[j - 1].s > r[j].s; j--) { long a = r[j].s, b = r[j].e; r[j] = r[j - 1]; r[j - 1].s = a, r[j - 1].e = b; }
  int m = 0;
  for (int i = 0; i < n; i++) {
    if (r[i].e <= r[i].s) continue;
    if (m && r[i].s <= r[m - 1].e) { if (r[i].e > r[m - 1].e) r[m - 1].e = r[i].e; }
    else r[m++] = r[i];
  }
  int k = t->update_rect_n;
  long W = t->width;
  for (int i = 0; i < m; i++) {
    long s = r[i].s, e = r[i].e;
    while (s < e) {
      if (k == cap) return 0;
      long y = s / W, x = s % W;
      if (x || e - s < W) {   /* (a row's part) */
        long w = W - x < e - s ? W - x : e - s;
        rect[k][0] = (int)x, rect[k][1] = (int)y, rect[k][2] = (int)w, rect[k][3] = 1;
        s += w;
      } else {                /* (whole rows) */
        long h = (e - s) / W;
        rect[k][0] = 0, rect[k][1] = (int)y, rect[k][2] = (int)W, rect[k][3] = (int)h;
        s += h * W;
      }
      k++;
    }
  }
  return k;
}

void t3_attribute_add_update_range(t3_attribute *a, int start, int count) {
  if (start < 0) count += start, start = 0;
  if (start + count > a->count) count = a->count - start;
  if (count <= 0) return;
  if (a->update_count > 0) {
    int end = a->update_start + a->update_count > start + count ? a->update_start + a->update_count : start + count;
    if (a->update_start < start) start = a->update_start;
    count = end - start;
  }
  a->update_start = start;
  a->update_count = count;
}

/* ── textures ────────────────────────────────────────────────────── */
t3_texture *t3_texture_new(int w, int h, const uint8_t *rgba) {
  t3_texture *t = t3__alloc(sizeof *t, T3_KIND_TEXTURE);
  t->id = t3__next_id();
  t->width = w;
  t->height = h;
  t->pixels = malloc((size_t)w * h * 4);
  T3_CHECK_ALLOC(t->pixels);
  if (rgba) memcpy(t->pixels, rgba, (size_t)w * h * 4);
  else memset(t->pixels, 255, (size_t)w * h * 4);
  t->wrap_s = t->wrap_t = t->wrap_r = T3_CLAMP_TO_EDGE;
  t->mag_filter = T3_LINEAR;
  t->min_filter = T3_LINEAR_MIPMAP_LINEAR;
  t->generate_mipmaps = true;
  t->flip_y = true;
  t->unpack_alignment = 4;
  t->anisotropy = 1;
  t->color_space = T3_NO_COLOR_SPACE;
  t->repeat.x = t->repeat.y = 1;
  t->type = T3_UNSIGNED_BYTE_TYPE;
  t->format = T3_RGBA_FORMAT;
  t->mapping = T3_UV_MAPPING;
  t->version = 1;
  return t;
}

t3_texture *t3_cube_texture_new(int size, const uint8_t *const faces[6]) {
  t3_texture *t = t3_texture_new(size, size, NULL);
  size_t face = (size_t)size * size * 4;
  free(t->pixels);
  t->pixels = malloc(face * 6);
  T3_CHECK_ALLOC(t->pixels);
  for (int i = 0; i < 6; i++) {
    if (faces && faces[i]) memcpy(t->pixels + face * i, faces[i], face);
    else memset(t->pixels + face * i, 255, face);
  }
  t->is_cube = true;
  t->needs_flip_env_map = true;
  t->flip_y = false;
  t->mapping = T3_CUBE_REFLECTION_MAPPING;
  return t;
}

static size_t texel_bytes(t3_texture_type type) {
  return type == T3_FLOAT_TYPE ? 16 : type == T3_HALF_FLOAT_TYPE ? 8 : 4;
}
size_t t3_texture_texel_bytes(t3_texture_format format, t3_texture_type type) {
  if (format == T3_RGBA_FORMAT) return texel_bytes(type);
  size_t channels = format == T3_RED_INTEGER_FORMAT ? 1 : format == T3_RG_INTEGER_FORMAT ? 2 : 4;
  size_t bytes = type == T3_UNSIGNED_BYTE_TYPE || type == T3_BYTE_TYPE ? 1
               : type == T3_UNSIGNED_SHORT_TYPE || type == T3_SHORT_TYPE || type == T3_HALF_FLOAT_TYPE ? 2 : 4;
  return channels * bytes;
}

t3_texture *t3_data_texture_new_typed(int w, int h, const void *rgba, t3_texture_type type) {
  t3_texture *t = t3_data_texture_new(w, h, NULL);
  t->type = type;
  size_t n = (size_t)w * h * texel_bytes(type);
  free(t->pixels);
  t->pixels = calloc(1, n ? n : 1);
  T3_CHECK_ALLOC(t->pixels);
  if (rgba) memcpy(t->pixels, rgba, n);
  return t;
}

t3_texture *t3_data_texture_new_format(int w, int h, const void *data, t3_texture_format format, t3_texture_type type) {
  return t3_data_array_texture_new(w, h, 0, data, format, type);
}
t3_texture *t3_data_array_texture_new(int w, int h, int depth, const void *data, t3_texture_format format, t3_texture_type type) {
  t3_texture *t = t3_data_texture_new(w, h, NULL);
  t->format = format;
  t->type = type;
  t->depth = depth > 0 ? depth : 0;
  size_t n = (size_t)w * h * (depth > 0 ? (size_t)depth : 1) * t3_texture_texel_bytes(format, type);
  free(t->pixels);
  t->pixels = calloc(1, n ? n : 1);
  T3_CHECK_ALLOC(t->pixels);
  if (data) memcpy(t->pixels, data, n);
  return t;
}

size_t t3_texture_block_bytes(t3_texture_format format) {
  switch (format) {
  case T3_RGBA_S3TC_DXT5_FORMAT: case T3_RGBA_BPTC_FORMAT: case T3_RED_GREEN_RGTC2_FORMAT: return 16;
  case T3_RED_RGTC1_FORMAT: return 8;
  default: return 0;
  }
}
t3_texture *t3_compressed_texture_new(int w, int h, t3_texture_format format, int levels, const void *data, size_t bytes) {
  t3_texture *t = t3_compressed_array_texture_new(w, h, 1, format, levels, data, bytes);
  if (t) t->depth = 0;
  return t;
}
t3_texture *t3_compressed_array_texture_new(int w, int h, int depth, t3_texture_format format, int levels, const void *data, size_t bytes) {
  size_t block = t3_texture_block_bytes(format);
  if (!block || w <= 0 || h <= 0 || w % 4 || h % 4 || depth <= 0 || levels <= 0) return NULL;
  size_t left = bytes;
  for (int l = 0, x = w, y = h; l < levels; l++) {
    size_t cols = ((size_t)x + 3) / 4, rows = ((size_t)y + 3) / 4;
    if (left / block / cols / rows < (size_t)depth) return NULL;
    left -= block * cols * rows * (size_t)depth;
    if (x == 1 && y == 1 && l + 1 < levels) return NULL;
    x = x > 1 ? x / 2 : 1;
    y = y > 1 ? y / 2 : 1;
  }
  t3_texture *t = t3_data_texture_new(1, 1, NULL);
  t->width = w;
  t->height = h;
  t->format = format;
  t->depth = depth;
  t->compressed_levels = levels;
  t->generate_mipmaps = false;
  t->mag_filter = T3_LINEAR;
  t->min_filter = levels > 1 ? T3_LINEAR_MIPMAP_LINEAR : T3_LINEAR;
  free(t->pixels);
  t->pixels = calloc(1, bytes - left);
  T3_CHECK_ALLOC(t->pixels);
  if (data) memcpy(t->pixels, data, bytes - left);
  return t;
}

t3_texture *t3_data3d_texture_new(int w, int h, int depth, const void *data, t3_texture_format format, t3_texture_type type) {
  t3_texture *t = t3_data_array_texture_new(w, h, depth > 0 ? depth : 1, data, format, type);
  t->is_3d = true;
  t->wrap_r = T3_CLAMP_TO_EDGE;
  return t;
}

/* a texture whose texels the GPU writes: no pixels, never uploaded */
static t3_texture *gpu_texture_new(int w, int h) {
  t3_texture *t = t3_texture_new(1, 1, NULL);
  free(t->pixels);
  t->pixels = NULL;
  t->width = w;
  t->height = h;
  t->gpu_made = true;
  return t;
}

t3_texture *t3_depth_texture_new(int w, int h, t3_texture_type type) {
  t3_texture *t = gpu_texture_new(w, h);
  t->format = type == T3_UNSIGNED_INT_248_TYPE ? T3_DEPTH_STENCIL_FORMAT : T3_DEPTH_FORMAT;
  t->type = type ? type : T3_UNSIGNED_INT_TYPE;
  t->mag_filter = t->min_filter = T3_NEAREST;
  t->flip_y = false;
  t->generate_mipmaps = false;
  return t;
}

t3_render_target_options t3_render_target_options_default(void) {
  t3_render_target_options o;
  memset(&o, 0, sizeof o);
  o.wrap_s = o.wrap_t = T3_CLAMP_TO_EDGE;
  o.mag_filter = o.min_filter = T3_LINEAR;
  o.format = T3_RGBA_FORMAT;
  o.type = T3_UNSIGNED_BYTE_TYPE;
  o.anisotropy = 1;
  o.color_space = T3_NO_COLOR_SPACE;
  o.depth_buffer = true;
  return o;
}

t3_render_target *t3_render_target_new(int w, int h, const t3_render_target_options *opt) {
  t3_render_target_options d = t3_render_target_options_default();
  if (!opt) opt = &d;
  t3_render_target *rt = t3__alloc(sizeof *rt, T3_KIND_RENDER_TARGET);
  rt->width = w;
  rt->height = h;
  t3_texture *t = gpu_texture_new(w, h);
  t->wrap_s = opt->wrap_s; t->wrap_t = opt->wrap_t;
  t->mag_filter = opt->mag_filter; t->min_filter = opt->min_filter;
  t->format = opt->format;
  t->type = opt->type;
  t->anisotropy = opt->anisotropy;
  t->color_space = opt->color_space;
  t->generate_mipmaps = opt->generate_mipmaps;
  rt->texture = t;
  rt->depth_buffer = opt->depth_buffer;
  rt->stencil_buffer = opt->stencil_buffer;
  rt->depth_texture = t3_retain(opt->depth_texture);
  rt->samples = opt->samples;
  rt->depth_only = opt->depth_only && opt->depth_texture;
  rt->viewport[2] = rt->scissor[2] = w;
  rt->viewport[3] = rt->scissor[3] = h;
  return rt;
}

t3_render_target *t3_cube_render_target_new(int size, const t3_render_target_options *opt) {
  t3_render_target *rt = t3_render_target_new(size, size, opt);
  rt->is_cube = true;
  rt->texture->is_cube = true;
  rt->texture->mapping = T3_CUBE_REFLECTION_MAPPING;
  rt->samples = 0;
  return rt;
}

void t3_render_target_set_size(t3_render_target *rt, int w, int h) {
  if (rt->width != w || rt->height != h) {
    rt->width = w;
    rt->height = h;
    rt->texture->width = w;
    rt->texture->height = h;
    if (t3__gl_release && rt->_gl) t3__gl_release(T3_KIND_RENDER_TARGET, rt); /* dispose() */
  }
  rt->viewport[0] = rt->viewport[1] = rt->scissor[0] = rt->scissor[1] = 0;
  rt->viewport[2] = rt->scissor[2] = w;
  rt->viewport[3] = rt->scissor[3] = h;
}

t3_texture *t3_data_texture_new(int w, int h, const uint8_t *rgba) {
  t3_texture *t = t3_texture_new(w, h, rgba);
  t->mag_filter = T3_NEAREST;
  t->min_filter = T3_NEAREST;
  t->generate_mipmaps = false;
  t->flip_y = false;
  t->unpack_alignment = 1;
  return t;
}

/* ── materials ───────────────────────────────────────────────────── */
t3_material *t3_material_new(t3_material_type type) {
  t3_material *m = t3__alloc(sizeof *m, T3_KIND_MATERIAL);
  m->id = t3__next_id();
  m->type = type;
  m->color = t3_color_hex(0xffffff);
  m->emissive = t3_color_hex(0x000000);
  m->specular = t3_color_hex(0x111111);
  m->opacity = 1;
  m->shininess = 30;
  m->roughness = 1;
  m->metalness = 0;
  m->emissive_intensity = 1;
  m->depth_test = m->depth_write = m->visible = m->fog = m->tone_mapped = true;
  m->blending = 1;
  m->blend_src = 204; m->blend_dst = 205; m->blend_equation = 100;
  m->blend_src_alpha = m->blend_dst_alpha = m->blend_equation_alpha = -1;
  m->depth_func = 3;
  m->color_write = true;
  m->size = 1;
  m->env_map_intensity = 1;
  m->reflectivity = 1;
  m->refraction_ratio = 0.98f;
  m->size_attenuation = true;
  m->shadow_side = -1;
  m->normal_scale.x = m->normal_scale.y = 1;
  m->ao_map_intensity = 1;
  m->light_map_intensity = 1;
  m->ior = 1.5f;
  m->specular_intensity = 1;
  m->specular_color = (t3_color){ 1, 1, 1 };
  m->clearcoat_normal_scale.x = m->clearcoat_normal_scale.y = 1;
  m->sheen_roughness = 1;
  m->iridescence_ior = 1.3f;
  m->iridescence_thickness_range[0] = 100; m->iridescence_thickness_range[1] = 400;
  m->attenuation_distance = INFINITY;
  m->attenuation_color = (t3_color){ 1, 1, 1 };
  m->version = 1;
  return m;
}

static t3_material *colored(t3_material_type type, uint32_t hex) {
  t3_material *m = t3_material_new(type);
  m->color = t3_color_hex(hex);
  return m;
}
t3_material *t3_mesh_basic_material_new(uint32_t c) { return colored(T3_MESH_BASIC_MATERIAL, c); }
t3_material *t3_line_basic_material_new(uint32_t c) { return colored(T3_LINE_BASIC_MATERIAL, c); }
t3_material *t3_mesh_lambert_material_new(uint32_t c) { return colored(T3_MESH_LAMBERT_MATERIAL, c); }
t3_material *t3_mesh_phong_material_new(uint32_t c) { return colored(T3_MESH_PHONG_MATERIAL, c); }
t3_material *t3_mesh_standard_material_new(uint32_t c) { return colored(T3_MESH_STANDARD_MATERIAL, c); }
t3_material *t3_mesh_physical_material_new(uint32_t c) { return colored(T3_MESH_PHYSICAL_MATERIAL, c); }
t3_material *t3_mesh_toon_material_new(uint32_t c) { return colored(T3_MESH_TOON_MATERIAL, c); }
t3_material *t3_mesh_normal_material_new(void) { return t3_material_new(T3_MESH_NORMAL_MATERIAL); }
/* extension names, interned for the life of the process: a material keys
 * its program on the id (here, not with the programs: a tool that links
 * three.c without GL still sets a material's extension) */
#define T3_MAX_EXTENSIONS 4096   /* names; the list grows as they are first used */
#define T3_EXTENSION_NAME_MAX 63
static char **ext_names;           /* each name its own allocation: a returned name stays put */
static int n_ext_names, cap_ext_names;
/* the names' ids by hash (open addressing, 0 = empty): a hook set by name each frame finds its id without a
 * comparison with every name met so far */
#define T3_EXT_HASH (T3_MAX_EXTENSIONS * 2)
static uint16_t ext_hash[T3_EXT_HASH];
static uint32_t ext_name_hash(const char *s, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
  return h;
}
uint16_t t3__extension_id(const char *name) {
  if (!name) return 0;
  size_t n = strlen(name);
  if (!n || n > T3_EXTENSION_NAME_MAX) return 0;
  for (size_t i = 0; i < n; i++)
    if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_')) return 0;
  uint32_t h = ext_name_hash(name, n) & (T3_EXT_HASH - 1);
  for (; ext_hash[h]; h = (h + 1) & (T3_EXT_HASH - 1))
    if (!strcmp(ext_names[ext_hash[h] - 1], name)) return ext_hash[h];
  if (n_ext_names == T3_MAX_EXTENSIONS) return 0;
  if (n_ext_names == cap_ext_names) {
    int cap = cap_ext_names ? cap_ext_names * 2 : 64;
    char **grown = realloc(ext_names, (size_t)cap * sizeof *grown);
    if (!grown) return 0;
    ext_names = grown, cap_ext_names = cap;
  }
  char *copy = malloc(n + 1);
  if (!copy) return 0;
  memcpy(copy, name, n + 1);
  ext_names[n_ext_names] = copy;
  ext_hash[h] = (uint16_t)++n_ext_names;
  return (uint16_t)n_ext_names;
}
const char *t3__extension_name(uint16_t id) { return id >= 1 && id <= n_ext_names ? ext_names[id - 1] : NULL; }

bool t3_material_set_extension(t3_material *m, const char *name) {
  uint16_t id = t3__extension_id(name);
  if (name && !id) return false;
  if (m->extension != id) { m->extension = id; m->version++; }
  return true;
}
const char *t3_material_get_extension(const t3_material *m) { return t3__extension_name(m->extension); }

void t3_material_set_map(t3_material *m, t3_texture *map) { t3_material_set_texture(m, T3_MAP, map); }

t3_texture *t3_material_get_texture(const t3_material *m, t3_map_slot slot) { return *material_map((t3_material *)m, slot); }

void t3_material_set_texture(t3_material *m, t3_map_slot slot, t3_texture *t) {
  t3_texture **p = material_map(m, slot);
  t3_retain(t);
  t3_release(*p);
  *p = t;
  m->version++;
}

t3_material *t3_material_clone(const t3_material *src) {
  t3_material *m = t3_material_new(src->type);
  uint32_t id = m->id;
  memcpy((char *)m + 2 * sizeof(int), (const char *)src + 2 * sizeof(int), sizeof *m - 2 * sizeof(int));
  m->id = id;
  m->version = 1;
  m->_sig_epoch = 0;
  t3_retain(m->map); t3_retain(m->normal_map); t3_retain(m->ao_map); t3_retain(m->emissive_map);
  t3_retain(m->roughness_map); t3_retain(m->metalness_map); t3_retain(m->alpha_map);
  t3_retain(m->env_map);
  t3_retain(m->light_map);
  t3_retain(m->clearcoat_normal_map);
  t3_retain(m->gradient_map);
  for (int s = T3_SPECULAR_MAP; s <= T3_DIFFUSE_ROUGHNESS_MAP; s++) t3_retain(*material_map(m, (t3_map_slot)s));
  m->version = 1;
  return m;
}


bool t3_string_replace(char **s, const char *find, const char *with) {
  char *at = *s && *find ? strstr(*s, find) : NULL;
  if (!at) return false;
  size_t a = (size_t)(at - *s), fl = strlen(find), wl = strlen(with), rest = strlen(at + fl);
  char *d = malloc(a + wl + rest + 1);
  T3_CHECK_ALLOC(d);
  memcpy(d, *s, a);
  memcpy(d + a, with, wl);
  memcpy(d + a + wl, at + fl, rest + 1);
  free(*s);
  *s = d;
  return true;
}

/* ── Object3D ────────────────────────────────────────────────────── */
static void object_init(t3_object *o, t3_object_type type) {
  o->id = t3__next_id();
  o->type = type;
  o->scale = t3_v3(1, 1, 1);
  o->up = t3_v3(0, 1, 0);
  o->rotation.order = T3_XYZ;
  o->quaternion = t3_quat_identity();
  t3_mat4_identity(&o->matrix);
  t3_mat4_identity(&o->matrix_world);
  o->matrix_auto_update = true;
  o->visible = true;
  o->frustum_culled = true;
  o->layers = 1;
  o->_md[0] = o->_md[5] = o->_md[10] = o->_md[15] = 1;
  o->_mwd[0] = o->_mwd[5] = o->_mwd[10] = o->_mwd[15] = 1;
  if (type == T3_PERSPECTIVE_CAMERA || type == T3_ORTHOGRAPHIC_CAMERA) {
    double *wi = ((t3_camera *)o)->_mwid;
    wi[0] = wi[5] = wi[10] = wi[15] = 1;
  }
}

static void *object_alloc(size_t size, t3_object_type type) {
  t3_object *o = t3__alloc(size, T3_KIND_OBJECT);
  object_init(o, type);
  return o;
}

t3_object *t3_object_new(void) { return object_alloc(sizeof(t3_object), T3_OBJECT3D); }
t3_object *t3_group_new(void) { return object_alloc(sizeof(t3_object), T3_GROUP); }

void t3_scene_set_background_texture(t3_scene *s, t3_texture *t) {
  t3_retain(t);
  t3_release(s->background_texture);
  s->background_texture = t;
}
void t3_scene_set_environment(t3_scene *s, t3_texture *t) {
  t3_retain(t);
  t3_release(s->environment);
  s->environment = t;
}

t3_scene *t3_scene_new(void) {
  t3_scene *s = object_alloc(sizeof *s, T3_SCENE);
  s->auto_update = true;
  s->background_intensity = s->environment_intensity = 1;
  return s;
}

t3_mesh *t3_mesh_new_multi(t3_geometry *g, t3_material **ms, int count) {
  t3_mesh *m = object_alloc(sizeof *m, T3_MESH);
  m->geometry = t3_retain(g);
  m->materials = calloc(count ? count : 1, sizeof *m->materials);
  T3_CHECK_ALLOC(m->materials);
  for (int i = 0; i < count; i++) m->materials[i] = t3_retain(ms[i]);
  m->material_count = count;
  return m;
}

t3_mesh *t3_mesh_new(t3_geometry *g, t3_material *mat) { return t3_mesh_new_multi(g, &mat, 1); }

void t3_mesh_set_materials(t3_mesh *m, t3_material *const *ms, int count) {
  if (!m || count < 0) return;
  t3_material **now = calloc(count ? count : 1, sizeof *now);
  T3_CHECK_ALLOC(now);
  for (int i = 0; i < count; i++) now[i] = t3_retain(ms[i]);   /* (before the old ones go: they may be the same) */
  for (int i = 0; i < m->material_count; i++) t3_release(m->materials[i]);
  free(m->materials);
  m->materials = now;
  m->material_count = count;
}

void t3_mesh_set_shadow_geometry(t3_mesh *m, t3_geometry *g) {
  if (!m || m->shadow_geometry == g) return;
  t3_retain(g);
  t3_release(m->shadow_geometry);
  m->shadow_geometry = g;
}

static t3_mesh *line_new(t3_geometry *g, t3_material *mat, t3_object_type type) {
  t3_mesh *m = t3_mesh_new_multi(g, &mat, 1);
  m->base.type = type;
  return m;
}
t3_mesh *t3_line_new(t3_geometry *g, t3_material *m) { return line_new(g, m, T3_LINE); }
t3_mesh *t3_line_segments_new(t3_geometry *g, t3_material *m) { return line_new(g, m, T3_LINE_SEGMENTS); }
t3_mesh *t3_line_loop_new(t3_geometry *g, t3_material *m) { return line_new(g, m, T3_LINE_LOOP); }
t3_mesh *t3_points_new(t3_geometry *g, t3_material *m) { return line_new(g, m, T3_POINTS); }

t3_material *t3_points_material_new(uint32_t c) { return colored(T3_POINTS_MATERIAL, c); }
t3_material *t3_sprite_material_new(uint32_t c) {
  t3_material *m = colored(T3_SPRITE_MATERIAL, c);
  m->transparent = true;
  return m;
}

/* Sprite's module-level quad: position + uv, indexed (made once, kept) */
static t3_geometry *sprite_geometry(void) {
  static t3_geometry *g;
  if (g) return g;
  static const float pos[12] = { -0.5f, -0.5f, 0, 0.5f, -0.5f, 0, 0.5f, 0.5f, 0, -0.5f, 0.5f, 0 };
  static const float uv[8] = { 0, 0, 1, 0, 1, 1, 0, 1 };
  static const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
  g = t3_geometry_new();
  t3_attribute *p = t3_attribute_new(T3_FLOAT32, pos, 4, 3), *u = t3_attribute_new(T3_FLOAT32, uv, 4, 2);
  t3_attribute *i = t3_attribute_new(T3_UINT16, idx, 6, 1);
  t3_geometry_set_attribute(g, T3_ATTR_POSITION, p);
  t3_geometry_set_attribute(g, T3_ATTR_UV, u);
  t3_geometry_set_index(g, i);
  t3_release(p); t3_release(u); t3_release(i);
  return g;
}

t3_sprite *t3_sprite_new(t3_material *mat) {
  t3_sprite *sp = object_alloc(sizeof *sp, T3_SPRITE);
  sp->mesh.geometry = t3_retain(sprite_geometry());
  sp->mesh.materials = calloc(1, sizeof *sp->mesh.materials);
  T3_CHECK_ALLOC(sp->mesh.materials);
  sp->mesh.materials[0] = mat ? t3_retain(mat) : t3_sprite_material_new(0xffffff);
  sp->mesh.material_count = 1;
  sp->center.x = sp->center.y = 0.5f;
  return sp;
}

static void lod_destroy(t3_object *o) { free(((t3_lod *)o)->levels); }

t3_lod *t3_lod_new(void) {
  t3_lod *l = object_alloc(sizeof *l, T3_LOD);
  l->auto_update = true;
  l->base.on_destroy = lod_destroy;
  return l;
}

void t3_lod_add_level(t3_lod *lod, void *object, float distance) {
  distance = fabsf(distance);
  int at = 0;
  while (at < lod->level_count && !(distance < lod->levels[at].distance)) at++;
  if (lod->level_count == lod->_level_cap) {
    lod->_level_cap = lod->_level_cap ? lod->_level_cap * 2 : 4;
    lod->levels = realloc(lod->levels, (size_t)lod->_level_cap * sizeof *lod->levels);
    T3_CHECK_ALLOC(lod->levels);
  }
  memmove(lod->levels + at + 1, lod->levels + at, (size_t)(lod->level_count - at) * sizeof *lod->levels);
  lod->levels[at].object = object;
  lod->levels[at].distance = distance;
  lod->levels[at].error = 0;
  lod->screen_error = false;
  lod->error_px = 0;
  lod->level_count++;
  t3_object_add(&lod->base, object);
}

t3_object *t3_lod_get_object_for_distance(const t3_lod *lod, float distance) {
  if (!lod->level_count) return NULL;
  int i = 1;
  for (; i < lod->level_count; i++)
    if (distance < lod->levels[i].distance) break;
  return lod->levels[i - 1].object;
}

void t3_lod_update(t3_lod *lod, const t3_camera *camera) {
  lod->error_px = 0;
  int n = lod->level_count;
  if (n <= 1) return;
  t3_vec3 a = t3_mat4_get_position(&camera->base.matrix_world), b = t3_mat4_get_position(&lod->base.matrix_world);
  float distance = t3_vec3_distance(a, b) / camera->zoom;
  lod->levels[0].object->visible = true;
  int i = 1;
  for (; i < n; i++) {
    if (distance >= lod->levels[i].distance) {
      lod->levels[i - 1].object->visible = false;
      lod->levels[i].object->visible = true;
    } else {
      break;
    }
  }
  lod->current_level = i - 1;
  for (; i < n; i++) lod->levels[i].object->visible = false;
}

t3_lod_projection t3_lod_lens(const t3_camera *camera, float height) {
  const float *m = camera->base.matrix_world.e;
  return (t3_lod_projection){
    fabsf(camera->projection_matrix.e[5]) * height * 0.5f,
    t3_vec3_normalize((t3_vec3){ -m[8], -m[9], -m[10] }),
    camera->base.type == T3_ORTHOGRAPHIC_CAMERA
  };
}

float t3_lod_pixels(const t3_lod_projection *lens, t3_vec3 d, float radius, float distance) {
  if (lens->ortho) return lens->pixels;
  /* The largest singular value of the perspective divide's derivative
   * is length(position) / depth^2. Bound both terms over the sphere. */
  float z = t3_vec3_dot(d, lens->forward) - radius;
  if (!(z > 0)) return INFINITY;
  return lens->pixels * fmaxf(distance + radius, z) / (z * z);
}

bool t3_lod_set_errors(t3_lod *lod, t3_sphere bounds, const float *errors, int count, float budget) {
  if (!lod) return false;
  if (!errors) {
    lod->screen_error = false;
    lod->error_px = 0;
    return true;
  }
  if (count < 1 || count != lod->level_count || errors[0] != 0 ||
      !isfinite(bounds.radius) || bounds.radius < 0 || !isfinite(budget) || budget < 0 ||
      !isfinite(bounds.center.x) || !isfinite(bounds.center.y) || !isfinite(bounds.center.z)) return false;
  for (int i = 1; i < count; i++) if (!isfinite(errors[i]) || errors[i] < errors[i-1]) return false;
  for (int i = 0; i < count; i++) lod->levels[i].error = errors[i];
  lod->bounds = bounds;
  lod->budget_px = budget;
  lod->error_px = 0;
  lod->screen_error = true;
  return true;
}

/* A bound on the largest singular value, exact for orthogonal axes.
 * Parent scale followed by child rotation can shear a world matrix. */
static float lod_scale(const float *m) {
  float peak = 0;
  for (int i = 0; i < 3; i++) {
    float sum = 0;
    for (int j = 0; j < 3; j++)
      sum += fabsf(m[4*i]*m[4*j] + m[4*i+1]*m[4*j+1] + m[4*i+2]*m[4*j+2]);
    peak = fmaxf(peak, sum);
  }
  return sqrtf(peak);
}

void t3_lod_update_view(t3_lod *lod, const t3_camera *camera, float height) {
  if (!lod->screen_error) { t3_lod_update(lod, camera); return; }
  const t3_mat4 *world = &lod->base.matrix_world;
  float scale = lod_scale(world->e);
  t3_vec3 delta = t3_vec3_sub(t3_vec3_apply_mat4(lod->bounds.center, world),
                              t3_mat4_get_position(&camera->base.matrix_world));
  t3_lod_projection lens = t3_lod_lens(camera, height);
  float px = scale * t3_lod_pixels(&lens, delta, lod->bounds.radius * scale, t3_vec3_length(delta));
  int selected = 0;
  if (height > 0 && isfinite(px)) {
    for (int i = 1; i < lod->level_count && lod->levels[i].error * px <= lod->budget_px; i++) selected = i;
  }
  lod->current_level = selected;
  lod->error_px = selected ? lod->levels[selected].error * px : 0;
  for (int i = 0; i < lod->level_count; i++) lod->levels[i].object->visible = i == selected;
}

/* ── SkeletonHelper ──────────────────────────────────────────────── */
typedef struct {
  t3_mesh mesh;
  t3_object *root;          /* not retained, as three.js */
  t3_object **bones; int bone_count;
} skeleton_helper;

static void bone_list(t3_object *o, t3_object ***list, int *n, int *cap) {
  if (o->type == T3_BONE) {
    if (*n == *cap) {
      *cap = *cap ? *cap * 2 : 32;
      *list = realloc(*list, (size_t)*cap * sizeof **list);
      T3_CHECK_ALLOC(*list);
    }
    (*list)[(*n)++] = o;
  }
  for (int i = 0; i < o->child_count; i++) bone_list(o->children[i], list, n, cap);
}

static void skeleton_helper_update(t3_object *o) {
  skeleton_helper *h = (skeleton_helper *)o;
  t3_attribute *position = h->mesh.geometry->attributes[T3_ATTR_POSITION];
  float *p = position->array;
  t3_mat4 inv, m;
  t3_mat4_invert(&inv, &h->root->matrix_world);
  for (int i = 0, j = 0; i < h->bone_count; i++) {
    t3_object *bone = h->bones[i];
    if (!bone->parent || bone->parent->type != T3_BONE) continue;
    t3_mat4_multiply(&m, &inv, &bone->matrix_world);
    t3_vec3 v = t3_mat4_get_position(&m);
    p[j * 3] = v.x; p[j * 3 + 1] = v.y; p[j * 3 + 2] = v.z;
    t3_mat4_multiply(&m, &inv, &bone->parent->matrix_world);
    v = t3_mat4_get_position(&m);
    p[j * 3 + 3] = v.x; p[j * 3 + 4] = v.y; p[j * 3 + 5] = v.z;
    j += 2;
  }
  position->version++;
}

static void skeleton_helper_destroy(t3_object *o) { free(((skeleton_helper *)o)->bones); }

t3_mesh *t3_skeleton_helper_new(t3_object *object) {
  skeleton_helper *h = object_alloc(sizeof *h, T3_LINE_SEGMENTS);
  int cap = 0, pairs = 0;
  bone_list(object, &h->bones, &h->bone_count, &cap);
  for (int i = 0; i < h->bone_count; i++)
    if (h->bones[i]->parent && h->bones[i]->parent->type == T3_BONE) pairs++;
  t3_attribute *pos = t3_attribute_new(T3_FLOAT32, NULL, pairs * 2, 3), *col = t3_attribute_new(T3_FLOAT32, NULL, pairs * 2, 3);
  memset(pos->array, 0, (size_t)pairs * 6 * sizeof(float));
  float *c = col->array;
  for (int i = 0; i < pairs; i++) {
    const float cc[6] = { 0, 0, 1, 0, 1, 0 }; /* color1 (0, 0, 1), color2 (0, 1, 0) */
    memcpy(c + i * 6, cc, sizeof cc);
  }
  t3_geometry *g = t3_geometry_new();
  t3_geometry_set_attribute(g, T3_ATTR_POSITION, pos);
  t3_geometry_set_attribute(g, T3_ATTR_COLOR, col);
  t3_release(pos); t3_release(col);
  t3_material *m = t3_line_basic_material_new(0xffffff);
  m->vertex_colors = true;
  m->depth_test = m->depth_write = false;
  m->transparent = true;
  h->mesh.geometry = g;
  h->mesh.materials = calloc(1, sizeof *h->mesh.materials);
  T3_CHECK_ALLOC(h->mesh.materials);
  h->mesh.materials[0] = m;
  h->mesh.material_count = 1;
  h->root = object;
  /* this.matrix = object.matrixWorld; matrixAutoUpdate = false */
  h->mesh.base.matrix = object->matrix_world;
  h->mesh.base.matrix_auto_update = false;
  h->mesh.base.on_update_matrix_world = skeleton_helper_update;
  h->mesh.base.on_destroy = skeleton_helper_destroy;
  return &h->mesh;
}

t3_mesh *t3_grid_helper_new(float size, int divisions, uint32_t color1, uint32_t color2) {
  t3_color c1 = t3_color_hex(color1), c2 = t3_color_hex(color2);
  float center = divisions / 2.0f, step = size / divisions, half = size / 2;
  int n = (divisions + 1) * 4;
  t3_attribute *pos = t3_attribute_new(T3_FLOAT32, NULL, n, 3), *col = t3_attribute_new(T3_FLOAT32, NULL, n, 3);
  float *v = pos->array, *c = col->array;
  float k = -half;
  for (int i = 0; i <= divisions; i++, k += step) {
    const float p[12] = { -half, 0, k, half, 0, k, k, 0, -half, k, 0, half };
    memcpy(v + i * 12, p, sizeof p);
    t3_color cc = i == center ? c1 : c2;
    for (int j = 0; j < 4; j++) { c[i * 12 + j * 3] = cc.r; c[i * 12 + j * 3 + 1] = cc.g; c[i * 12 + j * 3 + 2] = cc.b; }
  }
  t3_geometry *g = t3_geometry_new();
  t3_geometry_set_attribute(g, T3_ATTR_POSITION, pos);
  t3_geometry_set_attribute(g, T3_ATTR_COLOR, col);
  t3_release(pos); t3_release(col);
  t3_material *m = t3_line_basic_material_new(0xffffff);
  m->vertex_colors = true;
  t3_mesh *grid = t3_line_segments_new(g, m);
  t3_release(g); t3_release(m);
  return grid;
}

t3_instanced_mesh *t3_instanced_mesh_new(t3_geometry *g, t3_material *mat, int count) {
  t3_instanced_mesh *im = object_alloc(sizeof *im, T3_INSTANCED_MESH);
  im->mesh.geometry = t3_retain(g);
  im->mesh.materials = calloc(1, sizeof *im->mesh.materials);
  T3_CHECK_ALLOC(im->mesh.materials);
  im->mesh.materials[0] = t3_retain(mat);
  im->mesh.material_count = 1;
  im->count = count;
  im->instance_matrix = t3_attribute_new(T3_FLOAT32, NULL, count, 16);
  im->instance_matrix->usage = T3_DYNAMIC_DRAW;
  t3_mat4 id;
  t3_mat4_identity(&id);
  for (int i = 0; i < count; i++) memcpy((float *)im->instance_matrix->array + i * 16, id.e, sizeof id.e);
  /* frustumCulled stays true (r187): culling tests the instances' bounding
   * sphere (t3__world_sphere), not the geometry's */
  im->_isph_count = -1;
  return im;
}

void t3_instanced_mesh_set_bounding_sphere(t3_instanced_mesh *im, const t3_sphere *s) {
  im->_isph_fixed = s != NULL;
  if (s) { im->_isph[0] = s->center.x; im->_isph[1] = s->center.y; im->_isph[2] = s->center.z; im->_isph[3] = s->radius; }
  else im->_isph_count = -1; /* computed again at the next use */
  im->mesh.base._ws_world = im->mesh.base._world_version - 1; /* the cached world sphere is stale */
}

void t3_instanced_mesh_set_matrix_at(t3_instanced_mesh *im, int i, const t3_mat4 *m) {
  memcpy((float *)im->instance_matrix->array + i * 16, m->e, sizeof m->e);
}

void t3_instanced_mesh_get_matrix_at(t3_instanced_mesh *im, int i, t3_mat4 *m) {
  memcpy(m->e, (float *)im->instance_matrix->array + i * 16, sizeof m->e);
}

void t3_instanced_mesh_set_color_at(t3_instanced_mesh *im, int i, t3_color c) {
  if (!im->instance_color) {
    im->instance_color = t3_attribute_new(T3_FLOAT32, NULL, im->instance_matrix->count, 3);
    im->instance_color->usage = T3_DYNAMIC_DRAW;
  }
  float *p = (float *)im->instance_color->array + i * 3;
  p[0] = c.r; p[1] = c.g; p[2] = c.b;
}

t3_skinned_mesh *t3_skinned_mesh_new(t3_geometry *g, t3_material *mat) {
  t3_skinned_mesh *sm = object_alloc(sizeof *sm, T3_SKINNED_MESH);
  sm->mesh.geometry = t3_retain(g);
  sm->mesh.materials = calloc(1, sizeof *sm->mesh.materials);
  T3_CHECK_ALLOC(sm->mesh.materials);
  sm->mesh.materials[0] = t3_retain(mat);
  sm->mesh.material_count = 1;
  t3_mat4_identity(&sm->bind_matrix);
  t3_mat4_identity(&sm->bind_matrix_inverse);
  return sm;
}

t3_object *t3_bone_new(void) { return object_alloc(sizeof(t3_object), T3_BONE); }

static void skeleton_destroy(void *p) {
  t3_skeleton *sk = p;
  if (t3__gl_release && sk->_gl) t3__gl_release(T3_KIND_MISC, sk);
  for (int i = 0; i < sk->bone_count; i++) t3_release(sk->bones[i]);
  free(sk->bones);
  free(sk->bone_inverses);
  free(sk->bone_matrices);
  free(sk->_kept_wv);
  free(sk->_kept_bone);
}

t3_skeleton *t3_skeleton_new(t3_object *const *bones, int n, const t3_mat4 *inverses) {
  t3_skeleton *sk = t3__alloc(sizeof *sk, T3_KIND_MISC);
  sk->_destroy = skeleton_destroy;
  sk->bones = calloc((size_t)(n ? n : 1), sizeof *sk->bones);
  sk->bone_inverses = calloc((size_t)(n ? n : 1), sizeof *sk->bone_inverses);
  T3_CHECK_ALLOC(sk->bones);
  T3_CHECK_ALLOC(sk->bone_inverses);
  for (int i = 0; i < n; i++) {
    sk->bones[i] = t3_retain(bones[i]);
    if (inverses) sk->bone_inverses[i] = inverses[i];
    else if (bones[i]) t3_mat4_invert(&sk->bone_inverses[i], &bones[i]->matrix_world);
    else t3_mat4_identity(&sk->bone_inverses[i]);
  }
  sk->bone_count = n;
  /* Skeleton.computeBoneTexture: a power-of-two square, at least 4x4 */
  float size = sqrtf((float)n * 4);
  int s2 = 1;
  while (s2 < size) s2 <<= 1;
  if (s2 < 4) s2 = 4;
  sk->bone_texture_size = s2;
  sk->bone_matrices = calloc((size_t)s2 * s2 * 4, sizeof(float));
  T3_CHECK_ALLOC(sk->bone_matrices);
  sk->frame = (unsigned)-1;
  return sk;
}

void t3_skeleton_update(t3_skeleton *sk) {
  for (int i = 0; i < sk->bone_count; i++) {
    t3_mat4 m;
    if (sk->bones[i]) t3_mat4_multiply(&m, &sk->bones[i]->matrix_world, &sk->bone_inverses[i]);
    else m = sk->bone_inverses[i];
    memcpy(sk->bone_matrices + i * 16, m.e, sizeof m.e);
  }
  sk->version++;
}

void t3_skinned_mesh_bind(t3_skinned_mesh *sm, t3_skeleton *sk, const t3_mat4 *bind_matrix) {
  t3_retain(sk);
  t3_release(sm->skeleton);
  sm->skeleton = sk;
  if (!bind_matrix) {
    t3_object_update_matrix_world(sm, true);
    sm->bind_matrix = sm->mesh.base.matrix_world;
  } else {
    sm->bind_matrix = *bind_matrix;
  }
  t3_mat4_invert(&sm->bind_matrix_inverse, &sm->bind_matrix);
}

void t3_mesh_update_morph_targets(t3_mesh *m) {
  int n = m->geometry ? m->geometry->morph_count : 0;
  if (n == m->morph_influence_count) return;
  m->morph_influences = realloc(m->morph_influences, (size_t)(n ? n : 1) * sizeof *m->morph_influences);
  T3_CHECK_ALLOC(m->morph_influences);
  for (int i = m->morph_influence_count; i < n; i++) m->morph_influences[i] = 0;
  m->morph_influence_count = n;
}

int t3_mesh_get_morph_target_index(const t3_mesh *m, const char *name) {
  if (!m || !name || !m->morph_target_names) return -1;
  for (int i = 0; i < m->morph_influence_count; i++)
    if (m->morph_target_names[i] && !strcmp(m->morph_target_names[i], name)) return i;
  return -1;
}

t3_object *t3_object_get_by_name(t3_object *o, const char *name) {
  if (o->name && !strcmp(o->name, name)) return o;
  for (int i = 0; i < o->child_count; i++) {
    t3_object *f = t3_object_get_by_name(o->children[i], name);
    if (f) return f;
  }
  return NULL;
}

t3_camera *t3_perspective_camera_new(float fov, float aspect, float near, float far) {
  t3_camera *c = object_alloc(sizeof *c, T3_PERSPECTIVE_CAMERA);
  c->fov = fov; c->aspect = aspect; c->near = near; c->far = far; c->zoom = 1;
  t3_mat4_identity(&c->matrix_world_inverse);
  t3_camera_update_projection_matrix(c);
  return c;
}

t3_array_camera *t3_array_camera_new(void) {
  t3_array_camera *a = object_alloc(sizeof *a, T3_ARRAY_CAMERA);
  a->base.fov = 50; a->base.aspect = 1; a->base.near = 0.1f; a->base.far = 2000; a->base.zoom = 1;
  t3_mat4_identity(&a->base.matrix_world_inverse);
  t3_mat4_identity(&a->base.projection_matrix);
  t3_mat4_identity(&a->base.projection_matrix_inverse);
  return a;
}
bool t3_array_camera_add(t3_array_camera *a, t3_camera *camera, int x, int y, int w, int h) {
  if (!camera || a->count >= T3_ARRAY_CAMERA_MAX) return false;
  a->cameras[a->count] = t3_retain(camera);
  a->viewports[a->count][0] = x; a->viewports[a->count][1] = y; a->viewports[a->count][2] = w; a->viewports[a->count][3] = h;
  a->count++;
  return true;
}

t3_camera *t3_orthographic_camera_new(float left, float right, float top, float bottom, float near, float far) {
  t3_camera *c = object_alloc(sizeof *c, T3_ORTHOGRAPHIC_CAMERA);
  c->left = left; c->right = right; c->top = top; c->bottom = bottom;
  c->near = near; c->far = far; c->zoom = 1;
  t3_mat4_identity(&c->matrix_world_inverse);
  t3_camera_update_projection_matrix(c);
  return c;
}

void t3_camera_update_projection_matrix(t3_camera *c) {
  if (c->base.type == T3_PERSPECTIVE_CAMERA) {
    /* (in double, as three.js; one rounding per element) */
    double top = c->near * tan(3.141592653589793 / 180 * 0.5 * c->fov) / c->zoom;
    double height = 2 * top, width = c->aspect * height, left = -0.5 * width;
    double n = c->near, f = c->far, r = left + width, bt = top - height;
    float *te = c->projection_matrix.e;
    memset(te, 0, 64);
    te[0] = (float)(2 * n / (r - left)); te[8] = (float)((r + left) / (r - left));
    te[5] = (float)(2 * n / (top - bt)); te[9] = (float)((top + bt) / (top - bt));
    te[10] = (float)(-(f + n) / (f - n)); te[14] = (float)(-2 * f * n / (f - n)); te[11] = -1;
  } else {
    float dx = (c->right - c->left) / (2 * c->zoom), dy = (c->top - c->bottom) / (2 * c->zoom);
    float cx = (c->right + c->left) / 2, cy = (c->top + c->bottom) / 2;
    t3_mat4_make_orthographic(&c->projection_matrix, cx - dx, cx + dx, cy + dy, cy - dy, c->near, c->far);
  }
  t3_mat4_invert(&c->projection_matrix_inverse, &c->projection_matrix);
}

static t3_light *light_new(t3_object_type type, uint32_t color, float intensity) {
  t3_light *l = object_alloc(sizeof *l, type);
  l->color = t3_color_hex(color);
  l->intensity = intensity;
  return l;
}

static t3_light_shadow *shadow_new(t3_camera *cam) {
  t3_light_shadow *s = calloc(1, sizeof *s);
  T3_CHECK_ALLOC(s);
  s->camera = cam;
  s->map_width = s->map_height = 512;
  s->radius = 1;
  s->focus = 1;
  s->intensity = 1;
  return s;
}

t3_light *t3_ambient_light_new(uint32_t color, float intensity) { return light_new(T3_AMBIENT_LIGHT, color, intensity); }

t3_light *t3_hemisphere_light_new(uint32_t sky, uint32_t ground, float intensity) {
  t3_light *l = light_new(T3_HEMISPHERE_LIGHT, sky, intensity);
  l->ground_color = t3_color_hex(ground);
  l->base.position = t3_v3(0, 1, 0); /* Object3D.DefaultUp */
  t3_object_update_matrix(l);
  return l;
}

t3_light *t3_directional_light_new(uint32_t color, float intensity) {
  t3_light *l = light_new(T3_DIRECTIONAL_LIGHT, color, intensity);
  l->base.position = t3_v3(0, 1, 0);
  t3_object_update_matrix(l);
  l->target = t3_object_new();
  l->shadow = shadow_new(t3_orthographic_camera_new(-5, 5, 5, -5, 0.5f, 500));
  return l;
}

t3_light *t3_point_light_new(uint32_t color, float intensity, float distance, float decay) {
  t3_light *l = light_new(T3_POINT_LIGHT, color, intensity);
  l->distance = distance;
  l->decay = decay;
  l->shadow = shadow_new(t3_perspective_camera_new(90, 1, 0.5f, 500));
  return l;
}

t3_light *t3_ies_spot_light_new(uint32_t color, float intensity, float distance, float angle, float penumbra, float decay) {
  return t3_spot_light_new(color, intensity, distance, angle, penumbra, decay);
}
void t3_light_set_ies_map(t3_light *l, t3_texture *map) {
  t3_retain(map);
  t3_release(l->ies_map);
  l->ies_map = map;
}

t3_light *t3_spot_light_new(uint32_t color, float intensity, float distance, float angle, float penumbra, float decay) {
  t3_light *l = light_new(T3_SPOT_LIGHT, color, intensity);
  l->distance = distance;
  l->angle = angle;
  l->penumbra = penumbra;
  l->decay = decay;
  l->base.position = t3_v3(0, 1, 0);
  t3_object_update_matrix(l);
  l->target = t3_object_new();
  l->shadow = shadow_new(t3_perspective_camera_new(50, 1, 0.5f, 500));
  return l;
}

static void batched_free(t3_batched_mesh *b);
static void object_free(t3_object *o) {
  if (o->on_destroy) o->on_destroy(o);
  /* its children leave it, as t3_object_remove's do: what was kept of its graph (the renderer's flattened scene, a
   * raycaster's list) is known by its address, which the next object made may get */
  if (o->child_count) { t3__ahead_settle(); t3__graph_epoch++; }
  for (int i = 0; i < o->child_count; i++) {
    o->children[i]->parent = NULL;
    t3_release(o->children[i]);
  }
  free(o->children);
  switch (o->type) {
  case T3_SKINNED_MESH: case T3_INSTANCED_MESH: case T3_BATCHED_MESH:
  case T3_MESH: case T3_LINE: case T3_LINE_SEGMENTS: case T3_LINE_LOOP: case T3_POINTS: case T3_SPRITE: {
    /* a SkinnedMesh is not an InstancedMesh: each frees only its own fields */
    if (o->type == T3_BATCHED_MESH) batched_free((t3_batched_mesh *)o);
    if (o->type == T3_SKINNED_MESH) t3_release(((t3_skinned_mesh *)o)->skeleton);
    if (o->type == T3_INSTANCED_MESH) {
      t3_instanced_mesh *im = (t3_instanced_mesh *)o;
      if (t3__gl_release && (im->_gl || im->_cull)) t3__gl_release(T3_KIND_OBJECT, im);
      t3_release(im->instance_matrix);
      t3_release(im->instance_color);
      free(im->_iblk);
      free(im->_iblkw);
      free(im->_iruns);
    }
    t3_mesh *m = (t3_mesh *)o;
    t3_release(m->geometry);
    t3_release(m->shadow_geometry);
    for (int i = 0; i < m->material_count; i++) t3_release(m->materials[i]);
    free(m->materials);
    free(m->morph_influences);
    break;
  }
  case T3_AMBIENT_LIGHT: case T3_HEMISPHERE_LIGHT: case T3_DIRECTIONAL_LIGHT:
  case T3_POINT_LIGHT: case T3_SPOT_LIGHT: {
    t3_light *l = (t3_light *)o;
    t3_release(l->target);
    t3_release(l->ies_map);
    if (l->shadow) {
      if (t3__gl_release && l->shadow->_gl) t3__gl_release(0, l->shadow);
      t3_release(l->shadow->camera);
      free(l->shadow);
    }
    break;
  }
  case T3_ARRAY_CAMERA:
    for (int i = 0; i < ((t3_array_camera *)o)->count; i++) t3_release(((t3_array_camera *)o)->cameras[i]);
    break;
  case T3_SCENE:
    t3_release(((t3_scene *)o)->background_texture);
    t3_release(((t3_scene *)o)->environment);
    break;
  default: break;
  }
  free(o);
}

void t3_object_remove(t3_object *parent, void *child) {
  t3_object *c = child;
  t3__ahead_settle();
  for (int i = 0; i < parent->child_count; i++) {
    if (parent->children[i] != c) continue;
    memmove(parent->children + i, parent->children + i + 1, (parent->child_count - i - 1) * sizeof c);
    parent->child_count--;
    c->parent = NULL;
    c->_world_computed = false;
    c->matrix_world_needs_update = true; /* its world no longer includes the parent */
    t3__world_epoch++;
    t3__graph_epoch++;
    t3_release(c);
    return;
  }
}

void t3_object_add(t3_object *parent, void *child) {
  t3_object *c = child;
  if (c == parent) return;
  t3__ahead_settle();
  t3_retain(c);
  if (c->parent) t3_object_remove(c->parent, c);
  if (parent->child_count == parent->_child_cap) {
    parent->_child_cap = parent->_child_cap ? parent->_child_cap * 2 : 4;
    parent->children = realloc(parent->children, parent->_child_cap * sizeof c);
    T3_CHECK_ALLOC(parent->children);
  }
  parent->children[parent->child_count++] = c;
  c->parent = parent;
  c->_world_computed = false;
  c->matrix_world_needs_update = true; /* its world now includes the parent */
  t3__world_epoch++;
  t3__graph_epoch++;
}

void t3_object_set_position(void *p, float x, float y, float z) { T3_OBJ(p)->position = t3_v3(x, y, z); }

void t3_object_set_rotation(void *p, float x, float y, float z) {
  t3_object *o = p;
  o->rotation.x = x; o->rotation.y = y; o->rotation.z = z;
  o->quaternion = t3_quat_from_euler(o->rotation);
}

void t3_object_rotation_changed(void *p) {
  t3_object *o = p;
  o->quaternion = t3_quat_from_euler(o->rotation);
}

void t3_object_set_quaternion(void *p, t3_quat q) {
  t3_object *o = p;
  o->quaternion = q;
  o->rotation = t3_euler_from_quat(q, o->rotation.order);
}

void t3_object_set_scale(void *p, float x, float y, float z) { T3_OBJ(p)->scale = t3_v3(x, y, z); }
/* layers and the raycast override decide what a raycast's candidate list
 * holds, so a change invalidates it */
void t3_object_set_layers(void *p, uint32_t mask) {
  if (T3_OBJ(p)->layers == mask) return;
  T3_OBJ(p)->layers = mask;
  t3__graph_epoch++;
}
void t3_object_set_raycast_custom(void *p, bool custom) {
  if (T3_OBJ(p)->raycast_custom == custom) return;
  T3_OBJ(p)->raycast_custom = custom;
  t3__graph_epoch++;
}

static bool is_camera_or_light(const t3_object *o) {
  return o->type == T3_PERSPECTIVE_CAMERA || o->type == T3_ORTHOGRAPHIC_CAMERA ||
         o->type == T3_DIRECTIONAL_LIGHT || o->type == T3_SPOT_LIGHT || o->type == T3_POINT_LIGHT ||
         o->type == T3_AMBIENT_LIGHT || o->type == T3_HEMISPHERE_LIGHT;
}

/* Object3D.lookAt */
void t3_object_look_at(void *p, float x, float y, float z) {
  t3_object *o = p;
  t3_vec3 target = t3_v3(x, y, z);
  t3_object_update_world_matrix(o, true, false);
  t3_vec3 pos = t3_mat4_get_position(&o->matrix_world);
  t3_mat4 m;
  t3_mat4_identity(&m);
  if (is_camera_or_light(o)) t3_mat4_look_at(&m, pos, target, o->up);
  else t3_mat4_look_at(&m, target, pos, o->up);
  t3_quat q = t3_quat_from_rotation_matrix(&m);
  if (o->parent) {
    t3_quat pq;
    t3_mat4_decompose(&o->parent->matrix_world, NULL, &pq, NULL);
    pq.x = -pq.x; pq.y = -pq.y; pq.z = -pq.z; /* invert (unit) */
    q = t3_quat_multiply(pq, q);
  }
  t3_object_set_quaternion(o, q);
}

#ifdef T3_F64_MATH
static void round16(float *f, const double *d) { for (int i = 0; i < 16; i++) f[i] = (float)d[i]; }
#endif

void t3_object_update_matrix(void *p) {
  t3_object *o = p;
#ifdef T3_F64_MATH
  double pos[3] = { o->position.x, o->position.y, o->position.z };
  double q[4] = { o->quaternion.x, o->quaternion.y, o->quaternion.z, o->quaternion.w };
  double s[3] = { o->scale.x, o->scale.y, o->scale.z };
  t3_mat4d_compose(o->_md, pos, q, s);
  round16(o->matrix.e, o->_md);
#else
  t3_mat4_compose(&o->matrix, o->position, o->quaternion, o->scale);
#endif
  o->matrix_world_needs_update = true;
}

#ifdef T3_F64_MATH
/* the double local matrix, re-derived when the float one was written
 * directly (it no longer rounds to it) */
static const double *local_d(t3_object *o) {
  for (int i = 0; i < 16; i++)
    if ((float)o->_md[i] != o->matrix.e[i]) {
      for (int k = 0; k < 16; k++) o->_md[k] = o->matrix.e[k];
      break;
    }
  return o->_md;
}
/* matrixWorld in double from the parent's, and its float rounding */
static void world_d(t3_object *o, double out[16]) {
  const double *m = local_d(o);
  if (!o->parent) memcpy(out, m, sizeof o->_md);
  else t3_mat4d_multiply(out, o->parent->_mwd, m);
}
#endif

static void camera_world_changed(t3_object *o) {
  if (o->type == T3_SKINNED_MESH) {
    t3_skinned_mesh *sm = (t3_skinned_mesh *)o;
    if (sm->bind_mode == T3_BIND_ATTACHED) t3_mat4_invert(&sm->bind_matrix_inverse, &o->matrix_world);
    else t3_mat4_invert(&sm->bind_matrix_inverse, &sm->bind_matrix);
    return;
  }
  if (o->type == T3_PERSPECTIVE_CAMERA || o->type == T3_ORTHOGRAPHIC_CAMERA) {
    t3_camera *c = (t3_camera *)o;
#ifdef T3_F64_MATH
    t3_mat4d_invert(c->_mwid, o->_mwd);
    round16(c->matrix_world_inverse.e, c->_mwid);
#else
    t3_mat4_invert(&c->matrix_world_inverse, &o->matrix_world);
#endif
  }
}

static bool mat4_is_identity(const t3_mat4 *m) {
  static const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
  return !memcmp(m->e, id, sizeof id);
}

/* Object3D.updateMatrixWorld. A parent whose world matrix is exactly the
 * identity (a scene, an untransformed group) passes its children's local
 * matrices through as their world matrices: identity * M is M bit for bit,
 * so skipping the multiply changes nothing but the cost. */
uint32_t t3__world_epoch = 1, t3__bounds_epoch = 1, t3__graph_epoch = 1;
uint32_t t3__flat_gen = 1;
volatile int t3__ahead_pending;
void (*t3__ahead_settle_fn)(const char *why);
uint32_t t3__frame_mark;
int32_t t3__flat_moved_i[T3__FLAT_MOVED_MAX];
int t3__flat_moved_n;
/* bumped for every world matrix recomputed, cameras included: an embedder
 * keeping copies of world matrices knows from it whether any changed */
uint32_t t3__world_recomputes = 0;
uint32_t t3_world_recompute_count(void) { return t3__world_recomputes; }
uint32_t t3_graph_version(void) { return t3__graph_epoch; }

/* Sphere.expandByPoint */
static void sphere_expand(float s[4], float x, float y, float z) {
  if (s[3] < 0) { s[0] = x; s[1] = y; s[2] = z; s[3] = 0; return; }
  float dx = x - s[0], dy = y - s[1], dz = z - s[2], l2 = dx * dx + dy * dy + dz * dz;
  if (l2 > s[3] * s[3]) {
    float l = sqrtf(l2), d = (l - s[3]) * 0.5f;
    s[0] += dx * (d / l); s[1] += dy * (d / l); s[2] += dz * (d / l);
    s[3] += d;
  }
}

/* r187 InstancedMesh.computeBoundingSphere: Sphere.union of the geometry's
 * sphere through each instance matrix (an empty sphere has radius -1) */
/* T3_TEST_FREED_BOUNDS=1 (a test's control): bounds kept by a geometry's address past its freeing and by an instance
 * matrix attribute's version alone, as before 0.187.70 */
static bool bounds_old(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_FREED_BOUNDS") != NULL;
  return v;
}
static inline uint32_t matrix_id(const t3_instanced_mesh *im) { return bounds_old() ? 0 : im->instance_matrix->id; }
static bool instanced_sphere_valid(const t3_instanced_mesh *im, const t3_geometry *g) {
  if (im->_isph_fixed) return true;
  return im->_isph_ver == im->instance_matrix->version && im->_isph_matrix == matrix_id(im) && im->_isph_count == im->count && im->_isph_geometry == g &&
         im->_isph_bounds == t3__bounds_epoch;
}
static void instanced_sphere(t3_instanced_mesh *im, const t3_geometry *g) {
  float *s = im->_isph;
  s[0] = s[1] = s[2] = 0; s[3] = -1;
  const t3_vec3 c = g->bounding_sphere.center;
  const float *e = (const float *)im->instance_matrix->array;
  for (int i = 0; i < im->count && i < im->instance_matrix->count; i++, e += 16) {
    if (g->bounding_sphere.radius < 0) break;
    float x = e[0] * c.x + e[4] * c.y + e[8] * c.z + e[12];
    float y = e[1] * c.x + e[5] * c.y + e[9] * c.z + e[13];
    float z = e[2] * c.x + e[6] * c.y + e[10] * c.z + e[14];
    float r = g->bounding_sphere.radius * t3_mat4_max_scale_on_axis((const t3_mat4 *)e);
    if (s[3] < 0) { s[0] = x; s[1] = y; s[2] = z; s[3] = r; continue; }
    if (s[0] == x && s[1] == y && s[2] == z) { if (r > s[3]) s[3] = r; continue; }
    /* Sphere.union: the far points of the other sphere along the centre line */
    float dx = x - s[0], dy = y - s[1], dz = z - s[2], l = sqrtf(dx * dx + dy * dy + dz * dz), k = r / l;
    sphere_expand(s, x + dx * k, y + dy * k, z + dz * k);
    sphere_expand(s, x - dx * k, y - dy * k, z - dz * k);
  }
  im->_isph_ver = im->instance_matrix->version;
  im->_isph_matrix = matrix_id(im);
  im->_isph_count = im->count;
  im->_isph_geometry = g;
  im->_isph_bounds = t3__bounds_epoch;
}

/* an InstancedMesh's instances in blocks of consecutive ones (one when the mesh holds few): the spheres of
 * each block's instances (the geometry's sphere through each instance matrix) bounded by one sphere, in the
 * mesh's space, kept until instance_matrix's version, the count, the geometry or bounds change */
static int iblock_size(int n) { return n < 128 ? 1 : n < 2048 ? 8 : 32; }
int t3__iblock_size(int n) { return iblock_size(n); }
/* the blocks' spheres of n instances (nb * 4 floats into out, in the mesh's space): what instance_blocks keeps */
void t3__iblk_local(const t3_instanced_mesh *im, const t3_geometry *g, int n, float *out) {
  int B = iblock_size(n), nb = (n + B - 1) / B;
  const t3_vec3 c = g->bounding_sphere.center;
  const float R = g->bounding_sphere.radius;
  const float *M = (const float *)im->instance_matrix->array;
  for (int b = 0; b < nb; b++) {
    int i0 = b * B, i1 = i0 + B < n ? i0 + B : n;
    float lo[3] = { INFINITY, INFINITY, INFINITY }, hi[3] = { -INFINITY, -INFINITY, -INFINITY };
    float cs[32][4];
    for (int i = i0; i < i1; i++) {
      const float *e = M + 16 * (size_t)i;
      float *q = cs[i - i0];
      q[0] = e[0] * c.x + e[4] * c.y + e[8] * c.z + e[12];
      q[1] = e[1] * c.x + e[5] * c.y + e[9] * c.z + e[13];
      q[2] = e[2] * c.x + e[6] * c.y + e[10] * c.z + e[14];
      q[3] = R * t3_mat4_max_scale_on_axis((const t3_mat4 *)e);
      for (int k = 0; k < 3; k++) { if (q[k] - q[3] < lo[k]) lo[k] = q[k] - q[3]; if (q[k] + q[3] > hi[k]) hi[k] = q[k] + q[3]; }
    }
    float *o = out + 4 * b, rad = 0;
    for (int k = 0; k < 3; k++) o[k] = (lo[k] + hi[k]) * 0.5f;
    for (int i = i0; i < i1; i++) {
      const float *q = cs[i - i0];
      float dx = q[0] - o[0], dy = q[1] - o[1], dz = q[2] - o[2], d = sqrtf(dx * dx + dy * dy + dz * dz) + q[3];
      if (d > rad) rad = d;
    }
    o[3] = rad;
  }
}
static void instance_blocks(t3_instanced_mesh *im, const t3_geometry *g, int n) {
  int B = iblock_size(n), nb = (n + B - 1) / B;
  if (im->_iblk && im->_iblk_ver == im->instance_matrix->version && im->_iblk_matrix == matrix_id(im) && im->_iblk_count == n && im->_iblk_geometry == g &&
      im->_iblk_bounds == t3__bounds_epoch)
    return;
  if (im->_iblk_n < nb) {
    free(im->_iblk);
    im->_iblk = malloc(sizeof(float) * 4 * (size_t)nb);
    T3_CHECK_ALLOC(im->_iblk);
    im->_iblk_n = nb;
  }
  t3__iblk_local(im, g, n, im->_iblk);
  im->_iblk_ver = im->instance_matrix->version;
  im->_iblk_matrix = matrix_id(im);
  im->_iblk_count = n;
  im->_iblk_geometry = g;
  im->_iblk_bounds = t3__bounds_epoch;
}
/* T3_TEST_INSTANCE_RUNS=0: every instance drawn (a test's reference); =2: the blocks' spheres shrunk to a third, so
 * instances in view are left out (the control a test must see fail) */
static int instance_runs_m = -1;
static int instance_runs_mode(void) {
  if (instance_runs_m < 0) { const char *e = getenv("T3_TEST_INSTANCE_RUNS"); instance_runs_m = e ? atoi(e) : 1; }
  return instance_runs_m;
}
void t3__instance_runs_test(int mode) { instance_runs_m = mode; }
int t3__instance_runs_mode(void) { return instance_runs_mode(); }
#define T3__IRUNS_MAX 32
#define IRUNS_GROW T3__IRUNS_GROW    /* a block's sphere grown by this in the tests (see below) */
#define IRUNS_SUPER T3__IRUNS_SUPER  /* blocks a super-block bounds */
#define IRUNS_SUPERS(nb) (((nb) + IRUNS_SUPER - 1) / IRUNS_SUPER)
#define T3__IRUNS_SPLIT 32768.0   /* triangles: a run is split only around more than this many out of view */
/* T3_TEST_IRUNS_KEY_OLD=1 (a control): a shadow pass leaves the kept runs' key standing, as 0.187.54 did (renderer_wgpu.inc
 * iruns_key) */
static bool iruns_old(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_IRUNS_KEY_OLD") != NULL;
  return v;
}
/* the blocks' spheres (nb of them, in the mesh's space) through o's world matrix into w, then after them each run of
 * IRUNS_SUPER blocks' grown spheres bounded by one (a margin over rounding), so a run wholly out of view, wholly in view,
 * or hidden by the occlusion depth is decided once for its blocks: (nb + IRUNS_SUPERS(nb)) * 4 floats */
int t3__iblk_world_floats(int nb) { return (nb + IRUNS_SUPERS(nb)) * 4; }
void t3__iblk_world(const t3_object *o, const float *blk, int nb, float *W) {
  const float *e = o->matrix_world.e;
  float sc = t3_mat4_max_scale_on_axis(&o->matrix_world);
  for (int b = 0; b < nb; b++) {
    const float *q = blk + 4 * b;
    float *w = W + 4 * b;
    w[0] = e[0] * q[0] + e[4] * q[1] + e[8] * q[2] + e[12];
    w[1] = e[1] * q[0] + e[5] * q[1] + e[9] * q[2] + e[13];
    w[2] = e[2] * q[0] + e[6] * q[1] + e[10] * q[2] + e[14];
    w[3] = q[3] * sc;
  }
  float *S = W + 4 * nb;
  for (int b0 = 0; b0 < nb; b0 += IRUNS_SUPER) {
    int b1 = b0 + IRUNS_SUPER < nb ? b0 + IRUNS_SUPER : nb;
    float lo[3] = { INFINITY, INFINITY, INFINITY }, hi[3] = { -INFINITY, -INFINITY, -INFINITY };
    for (int b = b0; b < b1; b++) {
      const float *w = W + 4 * b;
      float rr = w[3] * IRUNS_GROW;
      for (int k = 0; k < 3; k++) { if (w[k] - rr < lo[k]) lo[k] = w[k] - rr; if (w[k] + rr > hi[k]) hi[k] = w[k] + rr; }
    }
    float *u = S + 4 * (b0 / IRUNS_SUPER), rad = 0;
    for (int k = 0; k < 3; k++) u[k] = (lo[k] + hi[k]) * 0.5f;
    for (int b = b0; b < b1; b++) {
      const float *w = W + 4 * b;
      float dx = w[0] - u[0], dy = w[1] - u[1], dz = w[2] - u[2], d = sqrtf(dx * dx + dy * dy + dz * dz) + w[3] * IRUNS_GROW;
      if (d > rad) rad = d;
    }
    u[3] = rad * 1.0001f + 1e-5f * (fabsf(u[0]) + fabsf(u[1]) + fabsf(u[2]) + rad) + 1e-4f;
  }
}
int t3__instance_runs(t3_instanced_mesh *im, t3_geometry *g, const t3_frustum *f,
                      bool (*hidden)(void *user, const t3_instanced_mesh *im, int idx, const float c[3], float rad),
                      void *user, uint32_t key, int tris, const int **runs) {
  int mode = instance_runs_mode();
  t3_object *o = &im->mesh.base;
  int n = im->count < im->instance_matrix->count ? im->count : im->instance_matrix->count;
  if (!mode || !f || !o->frustum_culled || im->_isph_fixed || n < 2) return -1;
  if (!g->has_bounding_sphere) t3_geometry_compute_bounding_sphere(g);
  if (g->bounding_sphere.radius < 0) return -1;
  /* the same view again (the prepass and the colour pass of one render, a mesh's groups): the runs found for it */
  if (key && im->_iruns_key == key && im->_iruns_geometry == g && im->_iruns_count == n && im->_iruns_world == o->_world_version &&
      im->_iruns_ver == im->instance_matrix->version && im->_iruns_matrix == matrix_id(im)) {
    *runs = im->_iruns;
    return im->_iruns_nr;
  }
  /* the whole mesh in view: every instance */
  const float *ws = t3__world_sphere(o, g);
  bool inside = true;
  for (int k = 0; k < 6 && inside; k++) {
    const t3_plane *p = &f->planes[k];
    inside = p->normal.x * ws[0] + p->normal.y * ws[1] + p->normal.z * ws[2] + p->constant >= ws[3];
  }
  /* (the occlusion depth tests blocks of many instances only: a mesh of few is tested whole, by the renderer's walk) */
  if (iblock_size(n) == 1) hidden = NULL;
  int nr = -1;
  if (!inside || hidden) {
    instance_blocks(im, g, n);
    int B = iblock_size(n), nb = (n + B - 1) / B;
    nr = 0;
    /* the blocks' spheres in the world, kept while the mesh's world matrix and the blocks are the same */
    if (im->_iblkw_n < nb || im->_iblkw_world != o->_world_version || im->_iblkw_ver != im->_iblk_ver || im->_iblkw_matrix != im->_iblk_matrix || im->_iblkw_count != n ||
        im->_iblkw_geometry != g || im->_iblkw_bounds != im->_iblk_bounds || !o->_world_version) {
      if (im->_iblkw_n < nb) {
        free(im->_iblkw);
        im->_iblkw = malloc(sizeof(float) * 4 * (size_t)(nb + IRUNS_SUPERS(nb)));
        T3_CHECK_ALLOC(im->_iblkw);
        im->_iblkw_n = nb;
      }
      t3__iblk_world(o, im->_iblk, nb, im->_iblkw);
      im->_iblkw_world = o->_world_version, im->_iblkw_ver = im->_iblk_ver, im->_iblkw_count = n, im->_iblkw_geometry = g;
      im->_iblkw_bounds = im->_iblk_bounds, im->_iblkw_matrix = im->_iblk_matrix;
    }
    if (!im->_iruns) { im->_iruns = malloc(sizeof(int) * 2 * T3__IRUNS_MAX); T3_CHECK_ALLOC(im->_iruns); }
    int *R = im->_iruns;
    /* the sphere grows by a tenth: a vertex program may move its vertices a little past the geometry's own bounds
     * (wind in foliage), as it may past the mesh's sphere when the mesh is culled as a whole */
    float grow = mode == 2 ? 0.33f : IRUNS_GROW;
    /* (T3_TEST_IRUNS_FLAT=1: every block tested on its own, a test's reference) */
    static int flat = -1;
    if (flat < 0) flat = getenv("T3_TEST_IRUNS_FLAT") != NULL;
    bool sup = mode == 1 && !flat && nb > IRUNS_SUPER;
    const float *S = im->_iblkw + 4 * nb;
    bool sin = inside;   /* the current run of blocks wholly in view */
    for (int b = 0; b < nb; b++) {
      if (sup && b % IRUNS_SUPER == 0) {
        const float *u = S + 4 * (b / IRUNS_SUPER);
        sin = inside;
        if (!inside) {
          /* wholly outside a plane: none of its blocks is in view; inside every one: each is */
          bool out = false, all = true;
          for (int k = 0; k < 6; k++) {
            const t3_plane *p = &f->planes[k];
            float d = p->normal.x * u[0] + p->normal.y * u[1] + p->normal.z * u[2] + p->constant;
            if (d < -u[3]) { out = true; break; }
            if (d < u[3]) all = false;
          }
          if (out) { b += IRUNS_SUPER - 1; continue; }
          sin = all;
        }
        /* hidden whole: each of its blocks is (its rectangle within the run's, no nearer) */
        if (hidden && hidden(user, im, nb + b / IRUNS_SUPER, u, u[3])) { b += IRUNS_SUPER - 1; continue; }
      }
      const float *w = im->_iblkw + 4 * b;
      t3_sphere s = { t3_v3(w[0], w[1], w[2]), w[3] * grow };
      if (!sin && !t3_frustum_intersects_sphere(f, s)) continue;
      if (hidden && mode != 2 && hidden(user, im, b, w, s.radius)) continue;
      int i0 = b * B, i1 = i0 + B < n ? i0 + B : n;
      /* instances out of view between two runs are drawn with them unless they hold more triangles than a draw of its
       * own costs (a draw is dear to submit, a cart's above all: the run is split only past T3__IRUNS_SPLIT) */
      if (nr && ((double)(i0 - R[nr * 2 - 2] - R[nr * 2 - 1]) * tris < T3__IRUNS_SPLIT || nr == T3__IRUNS_MAX)) R[nr * 2 - 1] = i1 - R[nr * 2 - 2];
      else { R[nr * 2] = i0; R[nr * 2 + 1] = i1 - i0; nr++; }
    }
    /* nothing left out: one draw */
    if (nr == 1 && R[0] == 0 && R[1] == n) nr = -1;
  }
  if (key) {
    im->_iruns_key = key, im->_iruns_geometry = g, im->_iruns_count = n, im->_iruns_world = o->_world_version;
    im->_iruns_ver = im->instance_matrix->version, im->_iruns_matrix = matrix_id(im), im->_iruns_nr = nr;
  } else if (!iruns_old())
    im->_iruns_key = 0;   /* (a view not kept, a shadow pass's: it wrote over the kept runs) */
  *runs = im->_iruns;
  return nr;
}
const float *t3__world_sphere(t3_object *o, t3_geometry *g) {
  if (!g->has_bounding_sphere) t3_geometry_compute_bounding_sphere(g);
  t3_instanced_mesh *im = o->type == T3_INSTANCED_MESH ? (t3_instanced_mesh *)o : NULL;
  bool inst_ok = !im || instanced_sphere_valid(im, g);
  if (inst_ok && o->_ws_world == o->_world_version && o->_ws_geometry == g && o->_ws_bounds == t3__bounds_epoch && o->_world_version)
    return o->_ws;
  if (!inst_ok) instanced_sphere(im, g);
  const float *e = o->matrix_world.e;
  const t3_vec3 c = im ? t3_v3(im->_isph[0], im->_isph[1], im->_isph[2]) : g->bounding_sphere.center;
  const float rad = im ? im->_isph[3] : g->bounding_sphere.radius;
  o->_ws[0] = e[0] * c.x + e[4] * c.y + e[8] * c.z + e[12];
  o->_ws[1] = e[1] * c.x + e[5] * c.y + e[9] * c.z + e[13];
  o->_ws[2] = e[2] * c.x + e[6] * c.y + e[10] * c.z + e[14];
  o->_ws[3] = rad < 0 ? rad : rad * t3_mat4_max_scale_on_axis(&o->matrix_world);
  o->_ws_world = o->_world_version;
  o->_ws_geometry = g;
  o->_ws_bounds = t3__bounds_epoch;
  return o->_ws;
}

/* updateMatrix, skipped when position, quaternion and scale are bitwise what
 * the last compose used: the same inputs make the same matrix, so nothing
 * below needs recomputing unless a parent moved (force). three.js recomposes
 * every object on every updateMatrixWorld; the results are identical. */
static inline uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline void update_matrix_if_changed(t3_object *o) {
  float in[10] = { o->position.x, o->position.y, o->position.z, o->quaternion.x, o->quaternion.y, o->quaternion.z,
                   o->quaternion.w, o->scale.x, o->scale.y, o->scale.z };
  /* bitwise, inline: a libc memcmp call per object cost more than the compare */
  uint32_t diff = 0;
  for (int i = 0; i < 10; i++) diff |= fbits(in[i]) ^ fbits(o->_composed[i]);
  if (o->_composed_valid && !diff) return;
  for (int i = 0; i < 10; i++) o->_composed[i] = in[i];
  o->_composed_valid = true;
  t3_object_update_matrix(o);
}

/* a mesh's world sphere, computed while its new world matrix is in cache
 * (culling and raycasting read it this frame); others wait for first use */
static void world_sphere_now(t3_object *o) {
  switch (o->type) {
  case T3_MESH: case T3_INSTANCED_MESH: case T3_SKINNED_MESH: case T3_LINE: case T3_LINE_SEGMENTS: case T3_LINE_LOOP:
  case T3_POINTS: case T3_SPRITE: {
    t3_geometry *g = ((t3_mesh *)o)->geometry;
    if (g && g->has_bounding_sphere) t3__world_sphere(o, g);
    break;
  }
  default: break;
  }
}

/* the world matrix changed (whoever computed it): versions, epochs, the
 * cached world sphere, a camera's inverse */
static void world_changed(t3_object *o) {
  o->_world_version++;
  t3__flat_moved(o);
  t3__world_recomputes++;
  world_sphere_now(o);
  if (o->child_count || (o->type != T3_PERSPECTIVE_CAMERA && o->type != T3_ORTHOGRAPHIC_CAMERA)) t3__world_epoch++;
  camera_world_changed(o);
}

static void set_world_external(t3_object *o) {
  o->matrix_world_external = true;
  o->matrix_world_needs_update = false;
  world_changed(o);
  /* children compute from it on the next update */
  for (int i = 0; i < o->child_count; i++) o->children[i]->matrix_world_needs_update = true;
}

void t3_object_set_matrix_world(void *p, const t3_mat4 *m) {
  t3_object *o = p;
  o->matrix_world = *m;
  for (int i = 0; i < 16; i++) o->_mwd[i] = m->e[i];
  set_world_external(o);
}

void t3_object_set_matrix_world_d(void *p, const double e[16]) {
  t3_object *o = p;
  for (int i = 0; i < 16; i++) { o->_mwd[i] = e[i]; o->matrix_world.e[i] = (float)e[i]; }
  set_world_external(o);
}

/* T3_TEST_WORLD_IDENT: 0 (default) a parent's world is checked for the identity only by a child that recomputes its
 * own (the same answer as checking it for every parent first, without reading the matrix of every parent a frame);
 * 1 checked for every parent before its children, as before (a reference); 2 every parent taken as the identity (a
 * test's control that must draw another picture) */
static int ident_mode(void) {
  static int m = -1;
  if (m < 0) { const char *e = getenv("T3_TEST_WORLD_IDENT"); m = e ? atoi(e) : 0; }
  return m;
}
static void update_world(t3_object *o, bool force, bool parent_identity) {
  if (o->on_update_matrix_world) o->on_update_matrix_world(o);
  if (o->matrix_world_external) {
    /* the embedder's: its children recompute only if they (or it, through
     * set_matrix_world) changed */
    o->matrix_world_needs_update = false;
    if (!o->child_count) return;
    bool ident = ident_mode() == 1 && mat4_is_identity(&o->matrix_world);
    for (int i = 0; i < o->child_count; i++) update_world(o->children[i], false, ident);
    return;
  }
  if (o->matrix_auto_update) update_matrix_if_changed(o);
  /* force (three.js recomputes every world matrix below) is skipped where
   * it would compute the same matrix: the local one unchanged
   * (matrix_world_needs_update clear) under an unchanged parent world */
  uint32_t pwv = o->parent ? o->parent->_world_version : 0;
  if (force && !o->matrix_world_needs_update && o->_world_computed && o->_parent_wv == pwv) force = false;
  if (o->matrix_world_needs_update || force) {
    o->_parent_wv = pwv;
    o->_world_computed = true;
#ifdef T3_F64_MATH
    (void)parent_identity;
    world_d(o, o->_mwd);
    round16(o->matrix_world.e, o->_mwd);
#else
    int im = ident_mode();
    if (im == 0) parent_identity = o->parent && mat4_is_identity(&o->parent->matrix_world);
    else if (im == 2) parent_identity = true;
    if (!o->parent || parent_identity) o->matrix_world = o->matrix;
    else t3_mat4_multiply(&o->matrix_world, &o->parent->matrix_world, &o->matrix);
#endif
    o->_world_version++;
    t3__flat_moved(o);
    t3__world_recomputes++;
    world_sphere_now(o);
    /* a camera with nothing attached moves no mesh: caches of world-space
     * bounds (raycasting, culling) stay valid when only the view changes */
    if (o->child_count || (o->type != T3_PERSPECTIVE_CAMERA && o->type != T3_ORTHOGRAPHIC_CAMERA)) t3__world_epoch++;
    camera_world_changed(o);
    o->matrix_world_needs_update = false;
    force = true;
  }
  if (!o->child_count) return;
#ifdef T3_F64_MATH
  bool ident = false;   /* (the double path multiplies regardless) */
#else
  bool ident = ident_mode() == 1 && mat4_is_identity(&o->matrix_world);
#endif
  for (int i = 0; i < o->child_count; i++) update_world(o->children[i], force, ident);
}

void t3_object_update_matrix_world(void *p, bool force) {
  t3_object *o = p;
  update_world(o, force, o->parent && mat4_is_identity(&o->parent->matrix_world));
}

void t3_object_set_trs_d(void *p, const double pos[3], const double q[4], const double s[3]) {
  t3_object *o = p;
  o->position = t3_v3((float)pos[0], (float)pos[1], (float)pos[2]);
  o->quaternion.x = (float)q[0]; o->quaternion.y = (float)q[1]; o->quaternion.z = (float)q[2]; o->quaternion.w = (float)q[3];
  o->scale = t3_v3((float)s[0], (float)s[1], (float)s[2]);
  float in[10] = { o->position.x, o->position.y, o->position.z, o->quaternion.x, o->quaternion.y, o->quaternion.z,
                   o->quaternion.w, o->scale.x, o->scale.y, o->scale.z };
  uint32_t diff = 0;
  for (int i = 0; i < 10; i++) diff |= fbits(in[i]) ^ fbits(o->_composed[i]);
  if (o->_composed_valid && !diff) return;
  for (int i = 0; i < 10; i++) o->_composed[i] = in[i];
  o->_composed_valid = true;
#ifdef T3_F64_MATH
  t3_mat4d_compose(o->_md, pos, q, s);
  round16(o->matrix.e, o->_md);
#else
  t3_mat4_compose_d(&o->matrix, pos, q, s);
#endif
  o->matrix_world_needs_update = true;
}

void t3_object_set_matrix_d(void *p, const double e[16]) {
  t3_object *o = p;
  memcpy(o->_md, e, sizeof o->_md);
  for (int i = 0; i < 16; i++) o->matrix.e[i] = (float)e[i];
  o->matrix_world_needs_update = true;
}

void t3_object_update_world_matrix(void *p, bool update_parents, bool update_children) {
  t3_object *o = p;
  if (update_parents && o->parent) t3_object_update_world_matrix(o->parent, true, false);
  if (o->matrix_world_external) {
    if (update_children)
      for (int i = 0; i < o->child_count; i++) t3_object_update_world_matrix(o->children[i], false, true);
    return;
  }
  /* recomposed only when the transform changed (the same matrix either way,
   * and it keeps one set through t3_object_set_trs_d) */
  if (o->matrix_auto_update) update_matrix_if_changed(o);
#ifdef T3_F64_MATH
  /* the local matrix unchanged (flag clear, and its float copy still the
   * rounding of the double one, so a direct write to matrix is seen) under an
   * unchanged parent world: the world matrix it would compute is the one it
   * has (the forced walk's rule) */
  uint32_t pwv = o->parent ? o->parent->_world_version : 0;
  if (!o->matrix_world_needs_update && o->_world_computed && o->_parent_wv == pwv) {
    bool same = true;
    for (int i = 0; i < 16; i++) same &= (float)o->_md[i] == o->matrix.e[i];
    if (same) {
      if (update_children)
        for (int i = 0; i < o->child_count; i++) t3_object_update_world_matrix(o->children[i], false, true);
      return;
    }
  }
  double wd[16];
  world_d(o, wd);
  bool differs = memcmp(wd, o->_mwd, sizeof wd) != 0;
  t3_mat4 w;
  if (differs) { memcpy(o->_mwd, wd, sizeof wd); round16(w.e, wd); }
#else
  t3_mat4 w;
  if (!o->parent) w = o->matrix;
  else t3_mat4_multiply(&w, &o->parent->matrix_world, &o->matrix);
  bool differs = memcmp(&w, &o->matrix_world, sizeof w) != 0;
#endif
  /* the same matrix as before (the usual case: getWorldPosition on a still
   * object) changes nothing that depends on it */
  o->_parent_wv = o->parent ? o->parent->_world_version : 0;
  o->_world_computed = true;
  if (differs) {
    o->matrix_world = w;
    o->_world_version++;
    t3__flat_moved(o);
    t3__world_recomputes++;
    if (o->child_count || (o->type != T3_PERSPECTIVE_CAMERA && o->type != T3_ORTHOGRAPHIC_CAMERA)) t3__world_epoch++;
    camera_world_changed(o);
  }
  if (update_children)
    for (int i = 0; i < o->child_count; i++) t3_object_update_world_matrix(o->children[i], false, true);
}

t3_vec3 t3_object_get_world_position(void *p) {
  t3_object *o = p;
  t3_object_update_world_matrix(o, true, false);
  return t3_mat4_get_position(&o->matrix_world);
}

void t3_object_traverse(void *p, void (*fn)(t3_object *, void *), void *ctx) {
  t3_object *o = p;
  fn(o, ctx);
  for (int i = 0; i < o->child_count; i++) t3_object_traverse(o->children[i], fn, ctx);
}

/* ── geometry lifetime (builders live in geometry.c) ─────────────── */
static void geometry_free(t3_geometry *g) {
  /* (what keeps a sphere made from this one compares the geometry's address, which another geometry may be given) */
  if (g->has_bounding_sphere && !bounds_old()) t3__bounds_epoch++;
  if (t3__gl_release && g->_gl) t3__gl_release(T3_KIND_GEOMETRY, g);
  if (t3__wgpu_release && g->_wgpu) t3__wgpu_release(T3_KIND_GEOMETRY, g);
  for (int i = 0; i < T3_ATTR_COUNT; i++) t3_release(g->attributes[i]);
  t3_release(g->index);
  for (int i = 0; i < g->morph_count; i++) {
    if (g->morph_position) t3_release(g->morph_position[i]);
    if (g->morph_normal) t3_release(g->morph_normal[i]);
  }
  free(g->morph_position);
  free(g->morph_normal);
  for (int i = 0; i < g->named_count; i++) t3_release(g->named[i].attribute);
  free(g->named);
  free(g->groups);
  t3_release(g->_wireframe);
  free(g);
}

t3_attribute *t3__wireframe_index(t3_geometry *g) {
  const t3_attribute *pos = g->attributes[T3_ATTR_POSITION], *src = g->index ? g->index : pos;
  if (!src || !pos) return NULL;
  if (g->_wireframe && g->_wireframe_src == src->id && g->_wireframe_ver == src->version) return g->_wireframe;
  /* r187: the index's length, else the positions' array length / 3 - 1; Uint32 from 65535 positions; an index read
   * past its end reads 0 (undefined stored in a typed array) */
  int count = g->index ? g->index->count : pos->count * pos->item_size / 3 - 1;
  int n = count > 0 ? (count + 2) / 3 * 6 : 0;
  bool u32 = pos->count >= 65535;
  t3_attribute *w = t3_attribute_new(u32 ? T3_UINT32 : T3_UINT16, NULL, n, 1);
  uint32_t abc[3];
  for (int i = 0, j = 0; i < count; i += 3) {
    for (int k = 0; k < 3; k++) {
      if (!g->index) abc[k] = (uint32_t)(i + k);
      else if (i + k >= g->index->count) abc[k] = 0;
      else abc[k] = g->index->type == T3_UINT16 ? ((const uint16_t *)g->index->array)[i + k] : ((const uint32_t *)g->index->array)[i + k];
    }
    const uint32_t e[6] = { abc[0], abc[1], abc[1], abc[2], abc[2], abc[0] };
    for (int k = 0; k < 6; k++, j++) {
      if (u32) ((uint32_t *)w->array)[j] = e[k];
      else ((uint16_t *)w->array)[j] = (uint16_t)e[k];
    }
  }
  t3_release(g->_wireframe);
  g->_wireframe = w;
  g->_wireframe_src = src->id;
  g->_wireframe_ver = src->version;
  return w;
}

/* ── BatchedMesh ─────────────────────────────────────────────────── */
typedef struct { t3_geometry *g; t3_sphere sphere; } batch_geo;
typedef struct {
  int geo, i0, icount;
  bool visible, active;
  t3_mat4 m;
  float sph[4];   /* its bounding sphere in the mesh's space */
} batch_inst;
typedef struct batch_impl {
  batch_geo *geos; int ngeo, geo_cap;
  batch_inst *inst; int ninst, inst_cap, tex_cap;
  int vcap, icap;        /* items the geometry's arrays hold room for */
  int *runs; int runs_cap, last_runs, last_instances;
  struct batch_order { float z; int id; } *order; int order_cap;
} batch_impl;
static const t3_attr_slot batch_slots[] = { T3_ATTR_POSITION, T3_ATTR_NORMAL, T3_ATTR_UV, T3_ATTR_COLOR, T3_ATTR_TANGENT, T3_ATTR_UV1 };

/* r187 BatchedMesh._initMatricesTexture / _initIndirectTexture: square, the matrices' side a multiple of 4 */
static void batch_textures(t3_batched_mesh *b, int cap) {
  batch_impl *I = b->_impl;
  int ms = (int)ceil(sqrt((double)cap * 4));
  ms = (ms + 3) / 4 * 4;
  if (ms < 4) ms = 4;
  int is = (int)ceil(sqrt((double)cap));
  if (is < 1) is = 1;
  t3_texture *mt = t3_data_texture_new_typed(ms, ms, NULL, T3_FLOAT_TYPE);
  t3_texture *it = t3_data_texture_new_format(is, is, NULL, T3_RED_INTEGER_FORMAT, T3_UNSIGNED_INT_TYPE);
  float *mp = (float *)mt->pixels;
  uint32_t *ip = (uint32_t *)it->pixels;
  /* the indirect texture maps a draw's id to an instance: here the id is the instance's own */
  for (int i = 0; i < is * is; i++) ip[i] = (uint32_t)i;
  for (int i = 0; i < I->ninst; i++) memcpy(mp + (size_t)i * 16, I->inst[i].m.e, sizeof(float) * 16);
  t3_release(b->matrices_texture);
  t3_release(b->indirect_texture);
  b->matrices_texture = mt;
  b->indirect_texture = it;
  I->tex_cap = cap;
}

t3_batched_mesh *t3_batched_mesh_new(int max_instance_count, int max_vertex_count, int max_index_count, t3_material *mat) {
  t3_batched_mesh *b = object_alloc(sizeof *b, T3_BATCHED_MESH);
  b->mesh.geometry = t3_geometry_new();
  b->mesh.materials = calloc(1, sizeof *b->mesh.materials);
  T3_CHECK_ALLOC(b->mesh.materials);
  b->mesh.materials[0] = t3_retain(mat);
  b->mesh.material_count = 1;
  b->mesh.base.frustum_culled = false;   /* (its instances are culled one by one) */
  b->per_object_frustum_culled = b->sort_objects = true;
  batch_impl *I = calloc(1, sizeof *I);
  T3_CHECK_ALLOC(I);
  b->_impl = I;
  I->vcap = max_vertex_count > 0 ? max_vertex_count : 0;
  I->icap = max_index_count > 0 ? max_index_count : 0;
  batch_textures(b, max_instance_count > 0 ? max_instance_count : 1);
  return b;
}

static void batched_free(t3_batched_mesh *b) {
  batch_impl *I = b->_impl;
  for (int i = 0; i < I->ngeo; i++) t3_release(I->geos[i].g);
  free(I->geos); free(I->inst); free(I->runs); free(I->order);
  free(I);
  t3_release(b->matrices_texture);
  t3_release(b->indirect_texture);
}

int t3_batched_mesh_add_geometry(t3_batched_mesh *b, t3_geometry *g) {
  batch_impl *I = b->_impl;
  if (!g || !g->attributes[T3_ATTR_POSITION]) return -1;
  if (I->ngeo) {
    const t3_geometry *first = I->geos[0].g;
    for (size_t s = 0; s < sizeof batch_slots / sizeof batch_slots[0]; s++) {
      const t3_attribute *a = first->attributes[batch_slots[s]], *c = g->attributes[batch_slots[s]];
      if ((a != NULL) != (c != NULL) || (a && (a->item_size != c->item_size || a->type != c->type))) return -1;
    }
  } else {
    for (size_t s = 0; s < sizeof batch_slots / sizeof batch_slots[0]; s++)
      if (g->attributes[batch_slots[s]] && g->attributes[batch_slots[s]]->type != T3_FLOAT32) return -1;
  }
  if (I->ngeo == I->geo_cap) {
    I->geo_cap = I->geo_cap ? I->geo_cap * 2 : 16;
    I->geos = realloc(I->geos, sizeof *I->geos * (size_t)I->geo_cap);
    T3_CHECK_ALLOC(I->geos);
  }
  if (!g->has_bounding_sphere) t3_geometry_compute_bounding_sphere(g);
  I->geos[I->ngeo] = (batch_geo){ t3_retain(g), g->bounding_sphere };
  return I->ngeo++;
}

/* room for n more items of an attribute (made on first use) */
static t3_attribute *batch_attr(t3_batched_mesh *b, t3_attr_slot slot, int item_size, int have, int more, int reserve) {
  t3_geometry *mg = b->mesh.geometry;
  t3_attribute *a = slot == T3_ATTR_COUNT ? mg->index : mg->attributes[slot];
  size_t elem = slot == T3_ATTR_COUNT ? 4 : sizeof(float);
  if (!a) {
    a = t3_attribute_new(slot == T3_ATTR_COUNT ? T3_UINT32 : T3_FLOAT32, NULL, 0, item_size);
    if (slot == T3_ATTR_COUNT) t3_geometry_set_index(mg, a); else t3_geometry_set_attribute(mg, slot, a);
    t3_release(a);
    free(a->array);
    a->array = calloc((size_t)(reserve > 0 ? reserve : 1) * (size_t)item_size, elem);
    T3_CHECK_ALLOC(a->array);
  }
  return a;
  (void)have; (void)more;
}

int t3_batched_mesh_add_instance(t3_batched_mesh *b, int geometry_id) {
  batch_impl *I = b->_impl;
  if (geometry_id < 0 || geometry_id >= I->ngeo) return -1;
  t3_geometry *g = I->geos[geometry_id].g, *mg = b->mesh.geometry;
  int nv = g->attributes[T3_ATTR_POSITION]->count, ni = g->index ? g->index->count : nv;
  int v0 = mg->attributes[T3_ATTR_POSITION] ? mg->attributes[T3_ATTR_POSITION]->count : 0, i0 = mg->index ? mg->index->count : 0;
  int id = I->ninst;
  /* grow the arrays (by half again) when the reservation runs out */
  if (v0 + nv > I->vcap || !mg->attributes[T3_ATTR_POSITION]) {
    int cap = I->vcap;
    while (cap < v0 + nv) cap = cap + cap / 2 + 256;
    for (size_t s = 0; s <= sizeof batch_slots / sizeof batch_slots[0]; s++) {
      t3_attr_slot slot = s < sizeof batch_slots / sizeof batch_slots[0] ? batch_slots[s] : T3_ATTR_BATCH_ID;
      const t3_attribute *src = slot == T3_ATTR_BATCH_ID ? NULL : g->attributes[slot];
      if (slot != T3_ATTR_BATCH_ID && !src) continue;
      t3_attribute *a = batch_attr(b, slot, src ? src->item_size : 1, v0, nv, cap);
      a->array = realloc(a->array, (size_t)cap * (size_t)a->item_size * sizeof(float));
      T3_CHECK_ALLOC(a->array);
    }
    I->vcap = cap;
  }
  if (i0 + ni > I->icap || !mg->index) {
    int cap = I->icap;
    while (cap < i0 + ni) cap = cap + cap / 2 + 768;
    t3_attribute *a = batch_attr(b, T3_ATTR_COUNT, 1, i0, ni, cap);
    a->array = realloc(a->array, (size_t)cap * 4);
    T3_CHECK_ALLOC(a->array);
    I->icap = cap;
  }
  for (size_t s = 0; s < sizeof batch_slots / sizeof batch_slots[0]; s++) {
    const t3_attribute *src = g->attributes[batch_slots[s]];
    t3_attribute *a = mg->attributes[batch_slots[s]];
    if (!src || !a) continue;
    memcpy((float *)a->array + (size_t)v0 * a->item_size, src->array, (size_t)nv * a->item_size * sizeof(float));
    a->count = v0 + nv;
    a->update_start = a->update_count = 0;
    a->version++;
  }
  t3_attribute *ida = mg->attributes[T3_ATTR_BATCH_ID];
  for (int k = 0; k < nv; k++) ((float *)ida->array)[v0 + k] = (float)id;
  ida->count = v0 + nv;
  ida->update_start = ida->update_count = 0;
  ida->version++;
  uint32_t *ix = (uint32_t *)mg->index->array + i0;
  if (!g->index) for (int k = 0; k < ni; k++) ix[k] = (uint32_t)(v0 + k);
  else if (g->index->type == T3_UINT16) for (int k = 0; k < ni; k++) ix[k] = (uint32_t)v0 + ((const uint16_t *)g->index->array)[k];
  else for (int k = 0; k < ni; k++) ix[k] = (uint32_t)v0 + ((const uint32_t *)g->index->array)[k];
  mg->index->count = i0 + ni;
  mg->index->update_start = mg->index->update_count = 0;
  mg->index->version++;
  mg->version++;
  if (I->ninst == I->inst_cap) {
    I->inst_cap = I->inst_cap ? I->inst_cap * 2 : 64;
    I->inst = realloc(I->inst, sizeof *I->inst * (size_t)I->inst_cap);
    T3_CHECK_ALLOC(I->inst);
  }
  batch_inst *in = &I->inst[I->ninst++];
  *in = (batch_inst){ geometry_id, i0, ni, true, true, { { 0 } }, { 0 } };
  t3_mat4_identity(&in->m);
  if (I->ninst > I->tex_cap) batch_textures(b, I->tex_cap * 2 > I->ninst ? I->tex_cap * 2 : I->ninst);
  t3_batched_mesh_set_matrix_at(b, id, &in->m);
  return id;
}

void t3_batched_mesh_set_matrix_at(t3_batched_mesh *b, int id, const t3_mat4 *m) {
  batch_impl *I = b->_impl;
  if (id < 0 || id >= I->ninst) return;
  batch_inst *in = &I->inst[id];
  in->m = *m;
  b->version++;
  memcpy((float *)b->matrices_texture->pixels + (size_t)id * 16, m->e, sizeof(float) * 16);
  b->matrices_texture->version++;
  const t3_sphere *s = &I->geos[in->geo].sphere;
  t3_vec3 c = t3_vec3_apply_mat4(s->center, m);
  in->sph[0] = c.x, in->sph[1] = c.y, in->sph[2] = c.z, in->sph[3] = s->radius * t3_mat4_max_scale_on_axis(m);
}
bool t3_batched_mesh_get_matrix_at(const t3_batched_mesh *b, int id, t3_mat4 *out) {
  const batch_impl *I = b->_impl;
  if (id < 0 || id >= I->ninst) return false;
  *out = I->inst[id].m;
  return true;
}
void t3_batched_mesh_set_visible_at(t3_batched_mesh *b, int id, bool visible) {
  batch_impl *I = b->_impl;
  if (id >= 0 && id < I->ninst && I->inst[id].visible != visible) { I->inst[id].visible = visible; b->version++; }
}
bool t3_batched_mesh_get_visible_at(const t3_batched_mesh *b, int id) {
  const batch_impl *I = b->_impl;
  return id >= 0 && id < I->ninst && I->inst[id].visible && I->inst[id].active;
}
void t3_batched_mesh_delete_instance(t3_batched_mesh *b, int id) {
  batch_impl *I = b->_impl;
  if (id >= 0 && id < I->ninst && I->inst[id].active) { I->inst[id].active = false; b->version++; }
}
int t3_batched_mesh_instance_count(const t3_batched_mesh *b) { return ((const batch_impl *)b->_impl)->ninst; }
void t3_batched_mesh_last_draws(const t3_batched_mesh *b, int *runs, int *instances) {
  const batch_impl *I = b->_impl;
  if (runs) *runs = I->last_runs;
  if (instances) *instances = I->last_instances;
}

static int batch_order_cmp(const void *a, const void *b) {
  const struct batch_order *x = a, *y = b;
  return x->z < y->z ? -1 : x->z > y->z ? 1 : x->id - y->id;   /* back to front: view z ascending */
}
int t3__batched_runs(t3_batched_mesh *b, const t3_frustum *f, const t3_mat4 *sort_view, const int **ranges) {
  batch_impl *I = b->_impl;
  if (I->runs_cap < I->ninst * 2) {
    I->runs_cap = I->ninst * 2 + 16;
    I->runs = realloc(I->runs, sizeof *I->runs * (size_t)I->runs_cap);
    T3_CHECK_ALLOC(I->runs);
  }
  const t3_mat4 *w = &b->mesh.base.matrix_world;
  float ws = t3_mat4_max_scale_on_axis(w);
  bool cull = f && b->per_object_frustum_culled;
  int n = 0, drawn = 0;
  if (sort_view && b->sort_objects) {
    if (I->order_cap < I->ninst) {
      I->order_cap = I->ninst + 16;
      I->order = realloc(I->order, sizeof *I->order * (size_t)I->order_cap);
      T3_CHECK_ALLOC(I->order);
    }
    int k = 0;
    for (int i = 0; i < I->ninst; i++) {
      const batch_inst *in = &I->inst[i];
      if (!in->visible || !in->active) continue;
      t3_vec3 c = t3_vec3_apply_mat4(t3_v3(in->sph[0], in->sph[1], in->sph[2]), w);
      if (cull && !t3_frustum_intersects_sphere(f, (t3_sphere){ c, in->sph[3] * ws })) continue;
      I->order[k++] = (struct batch_order){ t3_vec3_apply_mat4(c, sort_view).z, i };
    }
    qsort(I->order, (size_t)k, sizeof *I->order, batch_order_cmp);
    for (int j = 0; j < k; j++) {
      const batch_inst *in = &I->inst[I->order[j].id];
      if (n && I->runs[n * 2 - 2] + I->runs[n * 2 - 1] == in->i0) I->runs[n * 2 - 1] += in->icount;
      else { I->runs[n * 2] = in->i0; I->runs[n * 2 + 1] = in->icount; n++; }
    }
    drawn = k;
  } else {
    bool open = false;
    int gap = -1;   /* indices of instances out of view since the last run (-1: a hidden or deleted one is among them) */
    for (int i = 0; i < I->ninst; i++) {
      const batch_inst *in = &I->inst[i];
      bool vis = in->visible && in->active;
      if (!vis) { open = false; gap = -1; continue; }
      if (cull) {
        t3_vec3 c = t3_vec3_apply_mat4(t3_v3(in->sph[0], in->sph[1], in->sph[2]), w);
        vis = t3_frustum_intersects_sphere(f, (t3_sphere){ c, in->sph[3] * ws });
      }
      if (!vis) { if (open) gap = 0; open = false; if (gap >= 0) gap += in->icount; continue; }
      if (open) I->runs[n * 2 - 1] += in->icount;   /* (instances sit in the buffer in id order, one after another) */
      else if (n && gap >= 0 && gap <= b->bridge_indices) I->runs[n * 2 - 1] += gap + in->icount;   /* over the gap: its instances are clipped */
      else { I->runs[n * 2] = in->i0; I->runs[n * 2 + 1] = in->icount; n++; }
      open = true;
      gap = -1;
      drawn++;
    }
  }
  I->last_runs = n;
  I->last_instances = drawn;
  *ranges = I->runs;
  return n;
}
