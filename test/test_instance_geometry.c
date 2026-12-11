/* An InstancedMesh draws the geometry and the instance attributes it holds now, whatever it drew before.
 *
 * On GLES its vertex array is kept on the mesh; it was made again only when the version of the geometry drawn differed
 * from the one it was made for, and two geometries are often at the same version, so a mesh whose geometry was swapped
 * (a level of detail) drew the new geometry's index count from the old geometry's buffers: part of a model. Its instance
 * attributes replaced by others were not seen at all. The cases, each against a mesh made that way from the start (the
 * picture byte for byte):
 *   swap       mesh.geometry set to another geometry of the same version
 *   back       ... and back, every frame
 *   shadow     a shadow_geometry of the same version as the geometry: the shadow pass and the colour pass draw one each
 *   matrix     instance_matrix replaced by another attribute of the same version
 *   matrixcul  ... by one that holds the instances in view, where the first one's were out of view
 *   color      instance_color replaced by another attribute of the same version
 *   plain      as reused below, a Mesh
 *   reused     the geometry (its bounds out of view) freed and another made at its address, at its version
 *   reusedcol  the instance colours freed and others made at their address, at their version
 * For the reused cases the test's allocator gives a freed block back to the next allocation of its size.
 *
 * The controls must fail: T3_TEST_INSTANCE_VAO=1 (GLES: the vertex array by the geometry's version alone),
 * T3_TEST_FREED_BOUNDS=1 (bounds kept by a geometry's address past its freeing, and
 * by an instance matrix attribute's version), T3_TEST_IREC_ADDRESS=1 (WebGPU: an
 * instance record kept by its inputs' addresses).
 * GLES (EGL surfaceless) or, built with -DT3_WGPU, WebGPU (exit 77 without an adapter). */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

#define W 160
#define H 120

static int fails;
static void check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

/* ── an allocator that gives the block freed last back to the next allocation of its size ── */
typedef union block { struct { size_t n; union block *next; } h; long double align; } block;
#define CLASSES 4096
static block *freed[CLASSES];
static void *xmalloc(size_t n) {
  size_t c = (n + 15) / 16;
  if (c < CLASSES && freed[c]) { block *b = freed[c]; freed[c] = b->h.next; return b + 1; }
  block *b = malloc(sizeof *b + c * 16);
  if (!b) return NULL;
  b->h.n = c;
  return b + 1;
}
static void xfree(void *p) {
  if (!p) return;
  block *b = (block *)p - 1;
  if (b->h.n >= CLASSES) { free(b); return; }
  b->h.next = freed[b->h.n];
  freed[b->h.n] = b;
}
static void *xrealloc(void *p, size_t n) {
  if (!p) return xmalloc(n);
  size_t old = ((block *)p - 1)->h.n * 16;
  void *q = xmalloc(n);
  if (!q) return NULL;
  memcpy(q, p, old < n ? old : n);
  xfree(p);
  return q;
}

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
static WGPUInstance inst;
static WGPUDevice dev;
static WGPUQueue queue;
static int errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  return 0;
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, px); }
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
static int setup(void) {
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_DEPTH_SIZE, 24, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;
  return 0;
}
static t3_renderer *renderer(void) { return t3_renderer_new(W, H); }
static void read_frame(t3_renderer *r, uint8_t *px) {
  (void)r;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}
#define BACKEND "gles"
#endif

#define VERSION 40   /* every geometry's version here */
static t3_geometry *at_version(t3_geometry *g) { g->version = VERSION; return g; }
static t3_geometry *ball(void) { return at_version(t3_sphere_geometry_new(1.1f, 24, 16)); }
static t3_geometry *box(void) { return at_version(t3_box_geometry_new(1, 1.4f, 1, 1, 1, 1)); }
static t3_geometry *far_box(void) {   /* a box whose own vertices are out of view */
  t3_geometry *g = t3_box_geometry_new(1, 1.4f, 1, 1, 1, 1);
  t3_attribute *p = g->attributes[T3_ATTR_POSITION];
  for (int i = 0; i < p->count; i++) t3_attribute_f32(p)[i * 3] += 500;
  return at_version(g);
}
/* a geometry of g's attributes whose bounds are found when a render first needs them (a builder finds its own) */
static t3_geometry *late(const t3_geometry *g) {
  t3_geometry *l = t3_geometry_new();
  for (int s = 0; s < T3_ATTR_COUNT; s++) if (g->attributes[s]) t3_geometry_set_attribute(l, s, g->attributes[s]);
  t3_geometry_set_index(l, g->index);
  return at_version(l);
}
static t3_attribute *matrices(float y) {
  t3_attribute *a = t3_attribute_new(T3_FLOAT32, NULL, 3, 16);
  for (int i = 0; i < 3; i++) {
    float *m = t3_attribute_f32(a) + i * 16;
    m[0] = m[5] = m[10] = m[15] = 1;
    m[12] = -3.0f + 3.0f * (float)i;
    m[13] = y;
  }
  a->version = VERSION;
  return a;
}
static t3_attribute *colors(float red) {
  t3_attribute *a = t3_attribute_new(T3_FLOAT32, NULL, 3, 3);
  for (int i = 0; i < 3; i++) { t3_attribute_f32(a)[i * 3] = red; t3_attribute_f32(a)[i * 3 + 1] = 1 - red; t3_attribute_f32(a)[i * 3 + 2] = (float)i / 2; }
  a->version = VERSION;
  return a;
}

typedef struct { t3_renderer *r; t3_scene *s; t3_camera *cam; t3_material *m; t3_instanced_mesh *im; } world;

/* g, mx and col (or NULL) are the world's from here */
static void set_geometry(t3_instanced_mesh *im, t3_geometry *g) { t3_retain(g); t3_release(im->mesh.geometry); im->mesh.geometry = g; }
static void set_attr(t3_attribute **slot, t3_attribute *a) { t3_release(*slot); *slot = a; }
static t3_instanced_mesh *add_im(world *w, t3_geometry *g, t3_attribute *mx, t3_attribute *col) {
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, w->m, 3);
  t3_release(g);
  set_attr(&im->instance_matrix, mx);
  if (col) set_attr(&im->instance_color, col);
  im->mesh.base.cast_shadow = true;
  t3_object_add(&w->s->base, im);
  t3_release(im);
  return im;
}
static world world_new(t3_geometry *g, t3_attribute *mx, t3_attribute *col) {
  world w = { .r = renderer(), .s = t3_scene_new(), .m = t3_mesh_standard_material_new(0xffffff) };
  t3_renderer_set_shadow_map(w.r, true, T3_PCF_SHADOW_MAP);
  t3_geometry *pg = t3_plane_geometry_new(20, 20, 1, 1);
  t3_material *pm = t3_mesh_standard_material_new(0xc0c0c0);
  t3_mesh *ground = t3_mesh_new(pg, pm);
  t3_release(pg), t3_release(pm);
  t3_object_set_rotation(ground, -1.5707963f, 0, 0);
  ground->base.receive_shadow = true;
  t3_object_add(&w.s->base, ground);
  t3_release(ground);
  t3_light *sun = t3_directional_light_new(0xffffff, 3);
  sun->base.cast_shadow = true;
  sun->shadow->map_width = sun->shadow->map_height = 512;
  t3_camera *sc = sun->shadow->camera;
  sc->left = sc->bottom = -8, sc->right = sc->top = 8, sc->near = 0.5f, sc->far = 40;
  t3_camera_update_projection_matrix(sc);
  t3_object_set_position(sun, 4, 12, 3);
  t3_object_add(&w.s->base, sun);
  t3_release(sun);
  t3_light *amb = t3_ambient_light_new(0xffffff, 0.3f);
  t3_object_add(&w.s->base, amb);
  t3_release(amb);
  w.cam = t3_perspective_camera_new(50, (float)W / H, 0.5f, 100);
  t3_object_set_position(w.cam, 0, 9, 9);
  t3_object_look_at(w.cam, 0, 0, 0);
  w.im = add_im(&w, g, mx, col);
  return w;
}
static void frame(world *w) {
  t3_renderer_shadow_needs_update(w->r);
  t3_renderer_render(w->r, w->s, w->cam);
}
/* two more frames, the second's picture */
static void finish(world *w, uint8_t *px) {
  frame(w);
  frame(w);
  read_frame(w->r, px);
  t3_release(w->cam);
  t3_release(w->s);
  t3_release(w->m);
  t3_renderer_destroy(w->r);
}
static int differing(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H; i++) n += memcmp(a + i * 4, b + i * 4, 3) != 0;
  return n;
}
static uint8_t px[W * H * 4], ref[W * H * 4], other[W * H * 4];
/* px is ref's picture, and ref's is not other's (the case shows something) */
static void expect(const char *name) {
  char what[160];
  int d = differing(px, ref), s = differing(ref, other);
  snprintf(what, sizeof what, "%s: the picture of a mesh made that way (%d texels differ; the case changes %d)", name, d, s);
  check(d == 0 && s > 100, what);
}

int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  t3_set_allocator(xmalloc, xrealloc, xfree);
  int st = setup();
  if (st == 77) { puts("test_instance_geometry (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  static uint8_t balls[W * H * 4], boxes[W * H * 4];
  world w = world_new(ball(), matrices(1.5f), NULL);
  finish(&w, balls);
  w = world_new(box(), matrices(1.5f), NULL);
  finish(&w, boxes);

  w = world_new(ball(), matrices(1.5f), NULL);
  frame(&w);
  t3_geometry *g = box(), *kept = t3_retain(w.im->mesh.geometry);
  set_geometry(w.im, g);
  finish(&w, px);
  t3_release(g), t3_release(kept);
  memcpy(ref, boxes, sizeof ref), memcpy(other, balls, sizeof other);
  expect("swap");

  t3_geometry *a = ball(), *b = box();
  t3_retain(a);
  w = world_new(a, matrices(1.5f), NULL);
  for (int i = 0; i < 5; i++) { set_geometry(w.im, i & 1 ? b : a); frame(&w); }
  set_geometry(w.im, b);
  frame(&w);
  set_geometry(w.im, a);
  read_frame(w.r, px);   /* (the frame drawn with b) */
  expect("back, the other one");
  finish(&w, px);
  t3_release(a), t3_release(b);
  memcpy(ref, balls, sizeof ref), memcpy(other, boxes, sizeof other);
  expect("back");

  /* the reference of a shadow_geometry: boxes that cast nothing and, on a layer the camera does not see, balls that do */
  w = world_new(box(), matrices(1.5f), NULL);
  w.im->mesh.base.cast_shadow = false;
  t3_instanced_mesh *caster = add_im(&w, ball(), matrices(1.5f), NULL);
  t3_object_set_layers(&caster->mesh.base, 2);
  finish(&w, ref);
  w = world_new(box(), matrices(1.5f), NULL);
  g = ball();
  t3_mesh_set_shadow_geometry(&w.im->mesh, g);
  t3_release(g);
  finish(&w, px);
  memcpy(other, boxes, sizeof other);
  expect("shadow");

  w = world_new(ball(), matrices(1.5f), NULL);
  frame(&w);
  t3_attribute *old = t3_retain(w.im->instance_matrix);
  set_attr(&w.im->instance_matrix, matrices(0.2f));
  finish(&w, px);
  t3_release(old);
  w = world_new(ball(), matrices(0.2f), NULL);
  finish(&w, ref);
  memcpy(other, balls, sizeof other);
  expect("matrix");

  w = world_new(ball(), matrices(500), NULL);
  frame(&w);
  old = t3_retain(w.im->instance_matrix);
  set_attr(&w.im->instance_matrix, matrices(0.2f));
  finish(&w, px);
  t3_release(old);
  expect("matrixcul");

  w = world_new(ball(), matrices(1.5f), colors(0));
  finish(&w, other);
  w = world_new(ball(), matrices(1.5f), colors(1));
  finish(&w, ref);
  w = world_new(ball(), matrices(1.5f), colors(0));
  frame(&w);
  old = t3_retain(w.im->instance_color);
  set_attr(&w.im->instance_color, colors(1));
  finish(&w, px);
  t3_release(old);
  expect("color");

  /* freed, and another at the address */
  w = world_new(ball(), matrices(1.5f), colors(0));
  frame(&w);
  old = w.im->instance_color;
  t3_release(w.im->instance_color);
  w.im->instance_color = colors(1);
  check(w.im->instance_color == old, "(the instance colours' address reused)");
  finish(&w, px);
  expect("reusedcol");

  t3_geometry *near_g = box(), *far_g = far_box();
  for (int plain = 1; plain >= 0; plain--) {
    for (int way = 0; way < 2; way++) {   /* the reference, then the case */
      w = world_new(late(way ? far_g : near_g), matrices(1.5f), NULL);
      w.im->mesh.base.cast_shadow = false;
      t3_mesh *m = &w.im->mesh;
      if (plain) {
        m = t3_mesh_new(w.im->mesh.geometry, w.m);
        t3_object_set_position(m, 0, 1.5f, 0);
        t3_object_remove(&w.s->base, w.im);
        t3_object_add(&w.s->base, m);
        t3_release(m);
      }
      frame(&w);
      if (way) {
        read_frame(w.r, other);
        t3_geometry *was = m->geometry;
        t3_release(was);
        m->geometry = late(near_g);
        check(m->geometry == was, "(the geometry's address reused)");
      }
      finish(&w, way ? px : ref);
    }
    expect(plain ? "plain" : "reused");
  }
#ifdef T3_WGPU
  check(errors == 0, "no WebGPU error");
#endif
  if (!fails) puts("test_instance_geometry (" BACKEND "): ok");
  return fails ? 1 : 0;
}
