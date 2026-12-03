/* The material hook (t3_renderer_set_material_hook): called for each draw a render collects, before anything of the
 * material is read for it, with the pass that collects it. A table of the tests' own (build/test/exttab: the tint
 * example, plain and instanced). Five boxes (one an InstancedMesh) under materials of their own with no extension and
 * a floor, a sun casting PCF shadows. The hook gives two of the materials the tint extension in the colour pass and
 * takes it away in the shadow pass (the casters draw plain), and hides a third material in every pass. The picture must
 * be the same byte for byte as a renderer drawing the same scene with those materials set that way beforehand (tinted,
 * hidden) and no hook, over three frames; the hook must have been called in the colour pass for each colour draw and in
 * the shadow pass, and (GLES) in a depth render with T3_MATERIAL_PASS_DEPTH.
 * The control (T3_TEST_MATERIAL_HOOK_ONCE=1) skips the hook's second call for the colour draws after the shadow pass
 * (which took the extension away), so the colour pass draws them plain and must fail.
 *
 * GLES: cc -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_material_hook.c build/test/exttab/exttab_gl.c \
 *         build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU: the same with -DT3_WGPU, build/test/exttab/exttab_wgpu.c too, against build/native-wgpu/libthree.a and Dawn.
 * Exits 0 on success, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 128
#define H 96

extern const t3_gen_table exttab_gl;
#ifdef T3_WGPU
extern const t3_gen_table exttab_wgpu;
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

static const float tint[3] = { 1, 0.45f, 0.3f };
static t3_texture *tint_map;
static void fill(t3_extension_ctx *c, void *user) {
  (void)user;
  float s = 1.2f;
  t3_extension_set_uniform(c, "tint", tint, 3);
  t3_extension_set_uniform(c, "tintScale", &s, 1);
  t3_extension_set_texture(c, "tintMap", tint_map);
}

static t3_material *mats[4];
static int calls[4];
/* tinted in the colour passes, plain in the shadow and depth passes: mats[1] and mats[3]; mats[2] hidden in every pass */
static void hook(t3_material *m, t3_object *o, t3_material_pass pass, void *user) {
  (void)o; (void)user;
  if ((int)pass >= 0 && (int)pass < 4) calls[pass]++;
  if (m == mats[1] || m == mats[3])
    t3_material_set_extension(m, pass == T3_MATERIAL_PASS_COLOR || pass == T3_MATERIAL_PASS_PREPASS ? "tint" : NULL);
  if (m == mats[2]) m->visible = false;
}

static t3_scene *scene;
static t3_camera *cam;
static void render(t3_renderer *r, uint8_t *px) {
  t3_renderer_render(r, scene, cam);
#ifdef T3_WGPU
  t3_renderer_wgpu_submit(r);
#endif
  read_frame(r, px);
}
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_material_hook (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
#ifdef T3_WGPU
  t3_register_program_table(&exttab_gl, &exttab_wgpu);
#else
  t3_register_program_table(&exttab_gl, NULL);
#endif
  uint8_t white[4 * 4 * 4], checker[8 * 8 * 4];
  memset(white, 255, sizeof white);
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    checker[i * 4] = on ? 230 : 40; checker[i * 4 + 1] = on ? 200 : 90; checker[i * 4 + 2] = on ? 120 : 220; checker[i * 4 + 3] = 255;
  }
  tint_map = t3_data_texture_new(4, 4, white);
  t3_texture *map = t3_data_texture_new(8, 8, checker);
  t3_texture *texs[2] = { tint_map, map };
  for (int i = 0; i < 2; i++) { texs[i]->mag_filter = T3_LINEAR; texs[i]->min_filter = T3_LINEAR_MIPMAP_LINEAR; texs[i]->generate_mipmaps = true; }

  scene = t3_scene_new();
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0, 5, 8);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_geometry *g = t3_box_geometry_new(0.9f, 0.9f, 0.9f, 1, 1, 1);
  for (int i = 0; i < 4; i++) {
    mats[i] = t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030);
    mats[i]->roughness = 0.5f;
    t3_material_set_map(mats[i], map);
  }
  t3_material *floor_m = t3_mesh_standard_material_new(0xb0b0b0);
  t3_geometry *pg = t3_plane_geometry_new(10, 10, 1, 1);
  t3_mesh *floor = t3_mesh_new(pg, floor_m);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  for (int i = 0; i < 4; i++) {
    t3_mesh *b = t3_mesh_new(g, mats[i]);
    t3_object_set_position(b, -3 + 2 * (float)i, 0.5f, 0);
    t3_object_set_rotation(b, 0, 0.4f * (float)i, 0);
    b->base.cast_shadow = true;
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, mats[3], 2);   /* (the instanced kind, under a hooked material) */
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -1.5f + 3 * (float)i; m.e[13] = 0.5f; m.e[14] = 2;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&scene->base, im);
  t3_release(im);

  static uint8_t hooked[3][W * H * 4], ref[3][W * H * 4];
  /* the reference: the materials set that way beforehand, no hook */
  t3_renderer *rr = renderer();
  t3_renderer_set_shadow_map(rr, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_extension(rr, "tint", fill, NULL);
  t3_material_set_extension(mats[1], "tint");
  t3_material_set_extension(mats[3], "tint");
  mats[2]->visible = false;
  for (int f = 0; f < 3; f++) render(rr, ref[f]);
  unsigned ref_skipped = t3_renderer_info(rr)->skipped;
  t3_material_set_extension(mats[1], NULL);
  t3_material_set_extension(mats[3], NULL);
  mats[2]->visible = true;
  /* the hook */
  t3_renderer *r = renderer();
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_extension(r, "tint", fill, NULL);
  t3_renderer_set_material_hook(r, hook, NULL);
  for (int f = 0; f < 3; f++) {
    memset(calls, 0, sizeof calls);
    render(r, hooked[f]);
    int d = differ(hooked[f], ref[f]);
    CHECK(d == 0, "frame %d: the hooked materials draw %d bytes apart from the materials set beforehand", f, d);
    /* (6 colour draws are collected: the floor, 4 boxes, the InstancedMesh; each again after the shadow pass) */
    CHECK(calls[T3_MATERIAL_PASS_COLOR] >= 6, "frame %d: the hook ran %d times for the colour pass", f, calls[T3_MATERIAL_PASS_COLOR]);
    CHECK(calls[T3_MATERIAL_PASS_SHADOW] >= 5, "frame %d: the hook ran %d times for the shadow pass", f, calls[T3_MATERIAL_PASS_SHADOW]);
    CHECK(calls[T3_MATERIAL_PASS_DEPTH] == 0, "frame %d: a depth pass call in a render", f);
  }
  CHECK(t3_renderer_info(r)->skipped == ref_skipped, "%u draws skipped with the hook, %u without", t3_renderer_info(r)->skipped, ref_skipped);
#ifndef T3_WGPU
  memset(calls, 0, sizeof calls);
  t3_renderer_render_depth(r, scene, cam);
  CHECK(calls[T3_MATERIAL_PASS_DEPTH] >= 5 && calls[T3_MATERIAL_PASS_COLOR] == 0, "a depth render: %d depth and %d colour calls",
        calls[T3_MATERIAL_PASS_DEPTH], calls[T3_MATERIAL_PASS_COLOR]);
#endif
  printf("test_material_hook (" BACKEND "): 3 frames%s\n", failures ? "" : ", the hooked materials draw the set ones' pictures, ok");
  return failures ? 1 : 0;
}
