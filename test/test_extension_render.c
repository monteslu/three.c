/* An extension's render hook (t3_renderer_set_extension_render, r187's onRenderUpdate): values the same for every draw
 * of a render set once a render for each program, the rest by the draw hook, draw what every value set by the draw hook
 * draws, byte for byte. The tint example's table (build/test/exttabr): twelve boxes and two InstancedMeshes under tint,
 * casting and receiving a directional light's shadow (the shadow pass draws the casters with the light's camera before
 * the colour pass: the render hook runs again for the colour pass), and a second render of the same scene from another
 * camera into the same frame's renderer. tint and tintMap come from the render's camera and the frame number (render
 * hook on one renderer, draw hook on the other), tintScale from each object (draw hook on both), over four frames.
 * Also: the render hook ran at most once a program for each pass, and at least once a frame.
 * The control (T3_TEST_EXT_RENDER_ONCE=1: the render hook runs once a program and never again) must fail.
 * GLES and, built with -DT3_WGPU (and exttabr_wgpu.c), WebGPU; exits 77 without an adapter. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 128
#define H 96

extern const t3_gen_table exttabr_gl;
#ifdef T3_WGPU
extern const t3_gen_table exttabr_wgpu;
#include <webgpu/webgpu.h>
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
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_HighPerformance };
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
static void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_read(r, px); }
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
static void read_frame(t3_renderer *r, uint8_t *px) { (void)r; glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); }
#define BACKEND "gles"
#endif

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL (" BACKEND "): "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_texture *maps[2];
static int frame;
static unsigned render_calls, draw_calls;
static float scale_of(const t3_object *o) { return o && o->user_data ? *(const float *)o->user_data : 1; }
/* the per-render values: from the render's camera (a shadow pass's is the light's) and the frame */
static void render_values(t3_extension_ctx *c) {
  const t3_camera *cam = t3_extension_camera(c);
  float x = cam ? cam->base.matrix_world.e[12] : 0;
  float tint[3] = { 0.7f + 0.3f * sinf(x + (float)frame), 0.8f, 0.6f + 0.1f * (float)frame };
  t3_extension_set_uniform(c, "tint", tint, 3);
  t3_extension_set_texture(c, "tintMap", maps[frame & 1]);
}
static void fill_all(t3_extension_ctx *c, void *user) {
  (void)user;
  render_values(c);
  float s = scale_of(t3_extension_object(c));
  t3_extension_set_uniform(c, "tintScale", &s, 1);
}
static void fill_object(t3_extension_ctx *c, void *user) {
  (void)user;
  draw_calls++;
  float s = scale_of(t3_extension_object(c));
  t3_extension_set_uniform(c, "tintScale", &s, 1);
}
static void fill_render(t3_extension_ctx *c, void *user) {
  (void)user;
  render_calls++;
  CHECK(t3_extension_object(c) == NULL && t3_extension_material(c) == NULL, "the render hook was handed an object or material");
  render_values(c);
}

static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_extension_render (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
#ifdef T3_WGPU
  t3_register_program_table(&exttabr_gl, &exttabr_wgpu);
#else
  t3_register_program_table(&exttabr_gl, NULL);
#endif
  uint8_t px[2][4 * 4 * 4], checker[8 * 8 * 4];
  for (int i = 0; i < 16; i++) { px[0][i * 4] = 255; px[0][i * 4 + 1] = 255; px[0][i * 4 + 2] = 255; px[0][i * 4 + 3] = 255;
                                 px[1][i * 4] = 120; px[1][i * 4 + 1] = 255; px[1][i * 4 + 2] = 200; px[1][i * 4 + 3] = 255; }
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    checker[i * 4] = on ? 230 : 40; checker[i * 4 + 1] = on ? 200 : 90; checker[i * 4 + 2] = on ? 120 : 220; checker[i * 4 + 3] = 255;
  }
  maps[0] = t3_data_texture_new(4, 4, px[0]);
  maps[1] = t3_data_texture_new(4, 4, px[1]);
  t3_texture *map = t3_data_texture_new(8, 8, checker);
  map->mag_filter = T3_LINEAR; map->min_filter = T3_LINEAR_MIPMAP_LINEAR; map->generate_mipmaps = true;

  t3_scene *scene = t3_scene_new();
  t3_camera *cams[2] = { t3_perspective_camera_new(40, (float)W / H, 0.1f, 50), t3_perspective_camera_new(50, (float)W / H, 0.1f, 50) };
  t3_object_set_position(cams[0], 0, 4, 9);
  t3_object_look_at(cams[0], 0, 0, 0);
  t3_object_set_position(cams[1], -5, 6, 6);
  t3_object_look_at(cams[1], 0, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 2, 6, 3);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_material *mat = t3_mesh_standard_material_new(0xffffff);
  mat->roughness = 0.6f;
  t3_material_set_map(mat, map);
  CHECK(t3_material_set_extension(mat, "tint"), "set_extension(tint)");
  t3_geometry *g = t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1), *pg = t3_plane_geometry_new(12, 12, 1, 1);
  t3_mesh *ground = t3_mesh_new(pg, mat);
  t3_object_set_rotation(ground, -1.5708f, 0, 0);
  t3_object_set_position(ground, 0, -0.6f, 0);
  ground->base.receive_shadow = true;
  static float scales[16];
  scales[15] = 1;
  ground->base.user_data = &scales[15];
  t3_object_add(&scene->base, ground);
  for (int i = 0; i < 12; i++) {
    t3_mesh *b = t3_mesh_new(g, mat);
    scales[i] = 0.5f + 0.1f * (float)i;
    b->base.user_data = &scales[i];
    b->base.cast_shadow = b->base.receive_shadow = true;
    t3_object_set_position(b, (float)(i % 4) * 1.6f - 2.4f, 0, (float)(i / 4) * 1.6f - 2.4f);
    t3_object_set_rotation(b, 0.3f * (float)i, 0.5f, 0);
    t3_object_add(&scene->base, b);
  }
  for (int k = 0; k < 2; k++) {
    t3_instanced_mesh *im = t3_instanced_mesh_new(g, mat, 3);
    scales[12 + k] = 0.7f + 0.4f * (float)k;
    im->mesh.base.user_data = &scales[12 + k];
    im->mesh.base.cast_shadow = true;
    for (int i = 0; i < 3; i++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = (float)i * 1.2f - 1.2f; m.e[13] = 1.2f + (float)k; m.e[14] = 1;
      t3_instanced_mesh_set_matrix_at(im, i, &m);
    }
    t3_object_add(&scene->base, im);
  }

  static uint8_t a[W * H * 4], b[W * H * 4];
  t3_renderer *ra = renderer(), *rb = renderer();
  t3_renderer_set_shadow_map(ra, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_shadow_map(rb, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_extension(ra, "tint", fill_all, NULL);
  t3_renderer_set_extension(rb, "tint", fill_object, NULL);
  t3_renderer_set_extension_render(rb, "tint", fill_render, NULL);
  int total = 0;
  for (frame = 0; frame < 4; frame++) {
    for (int v = 0; v < 2; v++) {
      render_calls = draw_calls = 0;
      t3_renderer_render(ra, scene, cams[v]);
#ifdef T3_WGPU
      t3_renderer_wgpu_submit(ra);
#endif
      read_frame(ra, a);
      t3_renderer_render(rb, scene, cams[v]);
#ifdef T3_WGPU
      t3_renderer_wgpu_submit(rb);
#endif
      read_frame(rb, b);
      int d = differ(a, b);
      total += d;
      CHECK(d == 0, "frame %d, camera %d: the render hook's values draw %d bytes apart from the draw hook's", frame, v, d);
      CHECK(t3_renderer_info(rb)->skipped == 0, "draws skipped (%s)", t3_renderer_last_error(rb) ? t3_renderer_last_error(rb) : "");
      /* (two programs, plain and instanced, in two passes: the shadow pass and the colour pass) */
      CHECK(render_calls >= 2 && render_calls <= 4 && render_calls < draw_calls, "frame %d, camera %d: the render hook ran %u times for %u draws", frame, v, render_calls, draw_calls);
    }
  }
  if (getenv("T3_TEST_PRINT_MISSING")) printf("missing:\n%s\n", t3_renderer_generated_missing(rb) ? t3_renderer_generated_missing(rb) : "");
  printf("test_extension_render (" BACKEND "): %d draws a picture, %u render hook calls in the last, %d bytes differ%s\n",
         (int)t3_renderer_info(rb)->calls, render_calls, total, failures ? "" : ", ok");
  return failures ? 1 : 0;
}
