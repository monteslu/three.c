/* Colour draws over a depth prepass tested depth EQUAL (renderer_gen.inc pp_equal_pick), on GLES and WebGPU.
 *
 * A floor; three crossed double-sided cards cut by an alpha-tested checker map (table peqtab: standard+map+nearest+
 * atest+ds+l1000), overlapping one another and the floor; two coplanar cards with complementary cuts; and a plane cut by
 * r187's alphaToCoverage program (the a2c extension of test/test_alpha_coverage.c: basic+atest+ds+xa2c, its alpha
 * ramping across it) with alpha to coverage on. The prepass draws the cut meshes with their colour programs (no depth
 * program has their discards), so the depth it leaves is theirs exactly where their discards kept a fragment. Their
 * colour draws then test depth EQUAL (t3_render_info.prepass_equal: the six cut meshes), so the cut-out parts fail
 * the depth test before the fragment program runs. The picture must be the one without a prepass byte for byte over
 * two frames, single sampled and with 4x multisampling (GLES: the canvas, t3_renderer_set_antialias; WebGPU: a 4x
 * render target shown on the canvas), with the prepass inside the colour render (t3_renderer_set_prepass_layers) and,
 * on GLES, as a render of its own (t3_renderer_render_prepass, then t3_renderer_set_prepass_loaded).
 * Controls (each must fail): T3_TEST_PREPASS_EQUAL=2 drops the discards and keeps the materials' depth test, so the
 * cut-out parts are drawn over what lies behind them; T3_TEST_PREPASS_EQUAL=3 drops the discards under EQUAL, so the
 * later coplanar card is drawn over both; T3_TEST_PREPASS_EQUAL=0 draws as before (no draw counted).
 *
 * GLES:   cc ... test/test_prepass_equal.c build/test/peqtab/peqtab_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU: cc -DT3_WGPU ... test/test_prepass_equal.c build/test/peqtab/peqtab_wgpu.c build/native-wgpu/libthree.a ...
 * Exits 0 on success, 77 when no WebGPU adapter is available. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 160
#define H 120

static int failures;

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
extern const t3_gen_table peqtab_wgpu;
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
  t3_register_program_table(NULL, &peqtab_wgpu);
  return 0;
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
extern const t3_gen_table peqtab_gl;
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
  t3_register_program_table(&peqtab_gl, NULL);
  return 0;
}
static t3_renderer *renderer(void) { return t3_renderer_new(W, H); }
#define BACKEND "gles"
#endif
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL (" BACKEND "): "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *scene;
static t3_camera *cam;
static unsigned n_equal;   /* the scene render's t3_render_info.prepass_equal (before a render that shows it) */
static void a2c_fill(t3_extension_ctx *c, void *u) { (void)c; (void)u; }

/* one frame into px. samples 4: multisampled (GLES the canvas; WebGPU a 4x target shown on the canvas). own_prepass
 * (GLES): the prepass as a render of its own, the colour render over its depth */
static void frame(t3_renderer *r, int samples, bool own_prepass, uint8_t *px) {
#ifdef T3_WGPU
  (void)own_prepass;
  static t3_render_target *rt;
  static t3_scene *show;
  static t3_camera *ortho;
  if (samples > 1) {
    if (!rt) {
      t3_render_target_options o = t3_render_target_options_default();
      o.samples = 4;
      o.min_filter = o.mag_filter = T3_NEAREST;
      rt = t3_render_target_new(W, H, &o);
      show = t3_scene_new();
      t3_material *sm = t3_mesh_basic_material_new(0xffffff);
      t3_material_set_map(sm, rt->texture);
      t3_mesh *q = t3_mesh_new(t3_plane_geometry_new(2, 2, 1, 1), sm);
      t3_object_add(&show->base, q);
      ortho = t3_orthographic_camera_new(-1, 1, 1, -1, 0.1f, 10);
      t3_object_set_position(ortho, 0, 0, 5);
    }
    t3_renderer_set_render_target(r, rt);
    t3_renderer_render(r, scene, cam);
    n_equal = t3_renderer_info(r)->prepass_equal;
    t3_renderer_set_render_target(r, NULL);
    uint32_t layers = t3_renderer_get_prepass_layers(r);
    t3_renderer_set_prepass_layers(r, 0);
    t3_renderer_render(r, show, ortho);
    t3_renderer_set_prepass_layers(r, layers);
  } else {
    t3_renderer_render(r, scene, cam);
    n_equal = t3_renderer_info(r)->prepass_equal;
  }
  t3_renderer_wgpu_submit(r);
  t3_renderer_wgpu_read(r, px);
#else
  (void)samples;
  if (own_prepass) {
    t3_renderer_render_prepass(r, scene, cam);
    t3_renderer_set_auto_clear(r, false);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    t3_renderer_set_prepass_loaded(r, true);
    t3_renderer_render(r, scene, cam);
    t3_renderer_set_prepass_loaded(r, false);
    t3_renderer_set_auto_clear(r, true);
  } else {
    t3_renderer_render(r, scene, cam);
  }
  n_equal = t3_renderer_info(r)->prepass_equal;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
#endif
}
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_prepass_equal (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  /* the cards' map: a checker of opaque and cut-out squares */
  uint8_t cut[8 * 8 * 4];
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    cut[i * 4] = 90 + (uint8_t)(i * 2); cut[i * 4 + 1] = 200; cut[i * 4 + 2] = 70; cut[i * 4 + 3] = on ? 255 : 0;
  }
  t3_texture *holes = t3_data_texture_new(8, 8, cut);
  /* the complement (opaque where the first is cut out), bluish */
  uint8_t cut2[8 * 8 * 4];
  for (int i = 0; i < 64; i++) { cut2[i * 4] = 60; cut2[i * 4 + 1] = 110; cut2[i * 4 + 2] = 230; cut2[i * 4 + 3] = 255 - cut[i * 4 + 3]; }
  t3_texture *holes2 = t3_data_texture_new(8, 8, cut2);
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.7f, 2.6f, 5);
  t3_object_look_at(cam, 0, 0.8f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(10, 10, 1, 1), t3_mesh_standard_material_new(0xb0b0b0));
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  t3_material *card_m = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_map(card_m, holes);
  card_m->alpha_test = 0.5f;
  card_m->side = T3_DOUBLE_SIDE;
  card_m->roughness = 0.6f;
  for (int i = 0; i < 3; i++) {
    /* (a geometry each: three meshes of one geometry and material would be drawn as one auto-instanced batch) */
    t3_mesh *c = t3_mesh_new(t3_plane_geometry_new(1.8f, 1.8f, 1, 1), card_m);
    t3_object_set_position(c, -0.5f + 0.5f * (float)i, 0.95f, -0.4f * (float)i);
    t3_object_set_rotation(c, 0.15f * (float)i, 0.9f * (float)i - 0.4f, 0);
    t3_object_add(&scene->base, c);
    t3_release(c);
  }
  /* two coplanar cards (one geometry, one place) with complementary cuts: each depth the prepass wrote over them is
   * both cards' depth, and only each card's discard keeps it to its own squares (the control T3_TEST_PREPASS_EQUAL=3,
   * EQUAL without the discards, draws the later card over both, and the picture changes) */
  {
    t3_geometry *pg = t3_plane_geometry_new(1.1f, 1.1f, 1, 1);
    t3_material *pm[2] = { t3_mesh_standard_material_new(0xffffff), t3_mesh_standard_material_new(0xffffff) };
    for (int k = 0; k < 2; k++) {
      t3_material_set_map(pm[k], k ? holes2 : holes);
      pm[k]->alpha_test = 0.5f;
      pm[k]->side = T3_DOUBLE_SIDE;
      t3_mesh *c = t3_mesh_new(pg, pm[k]);
      t3_object_set_position(c, -1.7f, 0.7f, 1.1f);
      t3_object_set_rotation(c, -0.2f, 0.35f, 0);
      t3_object_add(&scene->base, c);
      t3_release(c);
    }
  }
  t3_material *a2c_m = t3_mesh_basic_material_new(0xff40c0);
  a2c_m->alpha_test = 0.5f;
  a2c_m->alpha_to_coverage = true;
  a2c_m->side = T3_DOUBLE_SIDE;
  t3_mesh *ramp = t3_mesh_new(t3_plane_geometry_new(2.4f, 1.2f, 1, 1), a2c_m);
  t3_object_set_position(ramp, 0.6f, 1.2f, 0.9f);
  t3_object_set_rotation(ramp, 0, -0.3f, 0);
  t3_object_add(&scene->base, ramp);
  t3_release(ramp);

  static uint8_t ref[2][W * H * 4], pre[W * H * 4];
  for (int samples = 1; samples <= 4; samples += 3) {
#ifdef T3_WGPU
    const int modes = 1;
#else
    const int modes = samples > 1 ? 1 : 2;   /* (GLES multisampled: the inline prepass) */
#endif
    t3_renderer *rr = renderer();
    t3_renderer_set_extension(rr, "a2c", a2c_fill, NULL);
    CHECK(t3_material_set_extension(a2c_m, "a2c"), "no extension a2c");
    a2c_m->version++;
#ifndef T3_WGPU
    if (samples > 1) t3_renderer_set_antialias(rr, 4);
#endif
    t3_renderer_set_clear_color(rr, 0x203040, 1);
    frame(rr, samples, false, ref[0]);   /* (a first frame each, before the frames compared) */
    for (int f = 0; f < 2; f++) frame(rr, samples, false, ref[f]);
    CHECK(differ(ref[0], ref[1]) == 0, "%dx: the reference changes between frames", samples);
    CHECK(t3_renderer_info(rr)->skipped == 0, "%dx: %u draws skipped (missing: %s)", samples, t3_renderer_info(rr)->skipped,
          t3_renderer_generated_missing(rr) ? t3_renderer_generated_missing(rr) : "");
    CHECK(n_equal == 0, "%dx: %u EQUAL draws with no prepass", samples, n_equal);
    /* the cards show their holes (the floor and the clear colour seen through them) */
    int card_px = 0, floor_px = 0, ramp_px = 0;
    for (int i = 0; i < W * H; i++) {
      const uint8_t *p = ref[0] + i * 4;
      if (p[1] > p[0] + 20 && p[1] > p[2] + 25) card_px++;
      else if (p[0] > p[1] + 60 && p[2] > p[1] + 30) ramp_px++;
      else if (p[0] > 40 && abs(p[0] - p[2]) < 14 && abs(p[0] - p[1]) < 14) floor_px++;
    }
    CHECK(card_px > 100 && floor_px > W * H / 10 && ramp_px > W * H / 100, "%dx: the reference lacks the cards, the floor or the ramp (%d, %d, %d pixels)", samples, card_px, floor_px, ramp_px);
    for (int mode = 0; mode < modes; mode++) {
      t3_renderer *r = renderer();
      t3_renderer_set_extension(r, "a2c", a2c_fill, NULL);
#ifndef T3_WGPU
      if (samples > 1) t3_renderer_set_antialias(r, 4);
#endif
      t3_renderer_set_clear_color(r, 0x203040, 1);
      if (mode == 0) t3_renderer_set_prepass_layers(r, 1);
      frame(r, samples, mode == 1, pre);
      for (int f = 0; f < 2; f++) {
        frame(r, samples, mode == 1, pre);
        int d = differ(pre, ref[f]);
        unsigned eq = n_equal, ld = t3_renderer_info(r)->prepass_loaded;
        if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "%dx %s frame %d: %d bytes apart, %u EQUAL draws, %u loaded\n", samples, mode ? "own prepass" : "inline", f, d, eq, ld);
        if (d && getenv("T3_TEST_VERBOSE")) {
          int x0 = W, x1 = -1, y0 = H, y1 = -1, shown = 0;
          for (int i = 0; i < W * H; i++) if (memcmp(pre + i * 4, ref[f] + i * 4, 4)) {
            int x = i % W, y = i / W;
            x0 = x < x0 ? x : x0; x1 = x > x1 ? x : x1; y0 = y < y0 ? y : y0; y1 = y > y1 ? y : y1;
            if (shown++ < 6) fprintf(stderr, "  (%d,%d) ref %d %d %d %d, prepass %d %d %d %d\n", x, y, ref[f][i * 4], ref[f][i * 4 + 1], ref[f][i * 4 + 2], ref[f][i * 4 + 3], pre[i * 4], pre[i * 4 + 1], pre[i * 4 + 2], pre[i * 4 + 3]);
          }
          fprintf(stderr, "  %d pixels apart in x %d..%d, y %d..%d\n", shown, x0, x1, y0, y1);
        }
        CHECK(d == 0, "%dx, prepass %s, frame %d: %d bytes apart from no prepass", samples, mode ? "of its own" : "inline", f, d);
        CHECK(eq == 6, "%dx, prepass %s, frame %d: %u colour draws tested EQUAL, 6 expected (the five cards, the ramp)", samples, mode ? "of its own" : "inline", f, eq);
      }
      t3_renderer_destroy(r);
    }
    t3_renderer_destroy(rr);
  }
#ifdef T3_WGPU
  CHECK(!wgpu_errors, "%d WebGPU errors", wgpu_errors);
#else
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
#endif
  if (failures) { fprintf(stderr, "test_prepass_equal (" BACKEND "): %d failure(s)\n", failures); return 1; }
  puts("test_prepass_equal (" BACKEND "): ok");
  return 0;
}
