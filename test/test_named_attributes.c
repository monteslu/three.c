/* Geometry attributes read by name (r187's TSL attribute( name )), per vertex and per instance
 * (InstancedBufferAttribute), on GLES and WebGPU.
 *
 * The extension test/extensions/named.mjs (table namedtab: basic+xnamed, basic+inst+xnamed) colours a surface by
 * attribute('aTint', 'vec3') and shifts it sideways by attribute('aShift', 'float'). An orthographic view of x -2..2:
 *   - a Mesh whose plane carries both per vertex (t3_geometry_set_named_attribute): red, shifted from x 0 to x -1;
 *   - an InstancedMesh of two such planes at x 0.25 and x 1.25 whose geometry carries both as
 *     InstancedBufferAttributes (t3_instanced_buffer_attribute_new): the first green and not shifted, the second
 *     blue and shifted by +0.5 (to x 1.75), so x 1.25 is black.
 * The control (T3_TEST_CONTROL=1) gives the instanced geometry per-vertex attributes instead (every vertex green,
 * no shift): both instances come out green and unshifted, and the test must fail. Before 0.187.27 three.c refused
 * these programs on GLES ("attribute 'aTint' has no fixed location") and r187's capture compiled the constant 0 in
 * place of an attribute the capture geometry lacked.
 *
 * GLES:   cc ... test/test_named_attributes.c build/test/namedtab/namedtab_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU: cc -DT3_WGPU ... test/test_named_attributes.c build/test/namedtab/namedtab_wgpu.c build/native-wgpu/libthree.a ...
 * Exits 0 on success, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

/* (built against a three.c without InstancedBufferAttribute, to show it failing: the attributes are then plain) */
#ifndef T3_HAS_INSTANCED_BUFFER_ATTRIBUTE
#define t3_instanced_buffer_attribute_new t3_attribute_new
#endif

#define W 64
#define H 32

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
extern const t3_gen_table namedtab_wgpu;
static WGPUInstance inst;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static int wgpu_errors;
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static WGPUDevice dev;
static WGPUQueue queue;
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Compatibility };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  t3_register_program_table(NULL, &namedtab_wgpu);
  return 0;
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, px); }
/* the WebGPU canvas is stored top row first */
static int row(int y_up) { return H - 1 - y_up; }
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
extern const t3_gen_table namedtab_gl;
static int setup(void) {
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;
  t3_register_program_table(&namedtab_gl, NULL);
  return 0;
}
static t3_renderer *renderer(void) { return t3_renderer_new(W, H); }
static void read_frame(t3_renderer *r, uint8_t *px) { (void)r; glBindFramebuffer(GL_FRAMEBUFFER, 0); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); }
static int row(int y_up) { return y_up; }
#define BACKEND "gles"
#endif

static void fill(t3_extension_ctx *c, void *u) { (void)c; (void)u; } /* the extension has no values of its own */

static uint8_t px[W * H * 4];
/* the pixel at world x (the view spans -2..2), on the middle row */
static const uint8_t *at(double x) {
  int col = (int)((x + 2) / 4 * W);
  return &px[(row(H / 2) * W + col) * 4];
}
static int check(const char *what, double x, int r, int g, int b) {
  const uint8_t *p = at(x);
  bool ok = abs(p[0] - r) < 24 && abs(p[1] - g) < 24 && abs(p[2] - b) < 24;
  printf("%s %s: x %.2f is %d %d %d (want %d %d %d)\n", ok ? "ok  " : "FAIL", what, x, p[0], p[1], p[2], r, g, b);
  return ok ? 0 : 1;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_named_attributes (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  bool control = getenv("T3_TEST_CONTROL") != NULL;
  t3_renderer *r = renderer();
  t3_renderer_set_extension(r, "named", fill, NULL);
  t3_renderer_set_clear_color(r, 0x000000, 1);
  t3_camera *cam = t3_orthographic_camera_new(-2, 2, 1, -1, 0.1f, 10);
  t3_object_set_position(cam, 0, 0, 5);
  t3_scene *scene = t3_scene_new();
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  if (!t3_material_set_extension(m, "named")) return fprintf(stderr, "no extension named\n"), 2;

  /* a Mesh: both attributes per vertex */
  t3_geometry *g = t3_plane_geometry_new(1, 1, 1, 1);
  const float red[4 * 3] = { 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0 }, left[4] = { -1, -1, -1, -1 };
  t3_geometry_set_named_attribute(g, "aTint", t3_attribute_new(T3_FLOAT32, red, 4, 3));
  t3_geometry_set_named_attribute(g, "aShift", t3_attribute_new(T3_FLOAT32, left, 4, 1));
  t3_mesh *mesh = t3_mesh_new(g, m);
  t3_object_add(&scene->base, mesh);

  /* an InstancedMesh: both per instance */
  t3_geometry *gi = t3_plane_geometry_new(1, 1, 1, 1);
  if (!control) {
    const float tint[2 * 3] = { 0, 1, 0, 0, 0, 1 }, shift[2] = { 0, 0.5f };
    t3_geometry_set_named_attribute(gi, "aTint", t3_instanced_buffer_attribute_new(T3_FLOAT32, tint, 2, 3));
    t3_geometry_set_named_attribute(gi, "aShift", t3_instanced_buffer_attribute_new(T3_FLOAT32, shift, 2, 1));
  } else {
    const float green[4 * 3] = { 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 }, none[4] = { 0, 0, 0, 0 };
    t3_geometry_set_named_attribute(gi, "aTint", t3_attribute_new(T3_FLOAT32, green, 4, 3));
    t3_geometry_set_named_attribute(gi, "aShift", t3_attribute_new(T3_FLOAT32, none, 4, 1));
  }
  t3_instanced_mesh *im = t3_instanced_mesh_new(gi, m, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 mx;
    t3_mat4_identity(&mx);
    mx.e[12] = i ? 1.25f : 0.25f;
    t3_instanced_mesh_set_matrix_at(im, i, &mx);
  }
  t3_object_add(&scene->base, im);

  t3_renderer_render(r, scene, cam);
  read_frame(r, px);
  if (t3_renderer_info(r)->skipped)
    fprintf(stderr, "renderer skipped %d: %s\n", t3_renderer_info(r)->skipped, t3_renderer_last_error(r) ? t3_renderer_last_error(r) : "");
  int fails = 0;
  fails += check("mesh, per vertex: red, shifted to x -1", -1.0, 255, 0, 0);
  fails += check("mesh, per vertex: nothing at x -0.4 (unshifted it would cover it)", -0.4, 0, 0, 0);
  fails += check("instance 0: green at x 0.25", 0.25, 0, 255, 0);
  fails += check("instance 1: blue, shifted to x 1.75", 1.75, 0, 0, 255);
  fails += check("instance 1: nothing left at x 1.1", 1.1, 0, 0, 0);

  /* the InstancedMesh given another geometry of the same version: that one's attributes (the GLES control
   * T3_TEST_INSTANCE_VAO=1 draws the first one's). Then one without aShift: skipped */
  if (!control) {
    const float yellow[2 * 3] = { 1, 1, 0, 1, 1, 0 }, still[2] = { 0, 0 };
    t3_geometry *g2 = t3_plane_geometry_new(1, 1, 1, 1);
    t3_geometry_set_named_attribute(g2, "aTint", t3_instanced_buffer_attribute_new(T3_FLOAT32, yellow, 2, 3));
    t3_geometry *g3 = t3_plane_geometry_new(1, 1, 1, 1);
    t3_geometry_set_named_attribute(g3, "aTint", g2->named[0].attribute);
    t3_geometry_set_named_attribute(g2, "aShift", t3_instanced_buffer_attribute_new(T3_FLOAT32, still, 2, 1));
    g2->version = g3->version = gi->version;
    im->mesh.geometry = g2;
    t3_renderer_render(r, scene, cam);
    read_frame(r, px);
    fails += check("another geometry, instance 0: yellow at x 0.25", 0.25, 255, 255, 0);
    fails += check("another geometry, instance 1: yellow, not shifted, at x 1.1", 1.1, 255, 255, 0);
    im->mesh.geometry = g3;
    t3_renderer_render(r, scene, cam);
    read_frame(r, px);
    fails += check("a geometry without aShift: not drawn", 0.25, 0, 0, 0);
    im->mesh.geometry = gi;
  }

  /* a mesh whose geometry lacks one of them (aShift): its draw is skipped and reported, on both backends (WebGPU
   * dropped it silently before 0.187.28) */
  {
    t3_scene *s2 = t3_scene_new();
    t3_geometry *gm = t3_plane_geometry_new(1, 1, 1, 1);
    t3_geometry_set_named_attribute(gm, "aTint", t3_attribute_new(T3_FLOAT32, red, 4, 3));
    t3_object_add(&s2->base, t3_mesh_new(gm, m));
    t3_renderer_render(r, s2, cam);
    read_frame(r, px);
    const char *why = t3_renderer_last_error(r);
    bool ok = t3_renderer_info(r)->skipped == 1 && why && strstr(why, "by name");
    printf("%s a geometry without aShift: %d draw(s) skipped (want 1), reported as \"%s\"\n", ok ? "ok  " : "FAIL",
           t3_renderer_info(r)->skipped, why ? why : "");
    fails += !ok;
  }
  printf("test_named_attributes (" BACKEND "): %s\n", fails ? "FAIL" : "ok");
  return fails ? 1 : 0;
}
