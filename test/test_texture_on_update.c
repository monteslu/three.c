/* texture.onUpdate and renderer.initTexture on GLES and WebGPU: a texture uploaded by t3_renderer_init_texture before
 * any draw, whose on_update frees its pixels, draws the picture of the same texture with its pixels kept, byte for
 * byte, frame after frame (the callback runs once per upload: the texture is not uploaded again). After the drop:
 *  - a sampler change (wrap clamped, anisotropy, a non-mipmap min filter, then the mipmap one back) draws as the same
 *    texture made with those fields (GL keeps its mip chain's filters: __maxMipLevel is set at the upload);
 *  - a colour space change (sRGB to none, then back) draws as the texture uploaded in that colour space (the texels
 *    go to the other format on the GPU, the mip chain is made again), and differs from the picture before it.
 * WebGPU runs on a core and on a compatibility-mode device (as wasmcart gives carts).
 *
 * T3_TEST_CONTROL=1 (must fail): the pixels are freed before t3_renderer_init_texture (nothing to upload), so the
 * texture never reaches the GPU and the dropped case draws without it.
 *
 * Build after WGPU=1 ./build.sh (test/run.sh does this when Dawn is there):
 *   cc -std=c99 -O2 -DT3_WGPU -I include -I src -I <dawn>/include test/test_texture_on_update.c \
 *     build/native-wgpu/libthree.a -L <dawn>/lib -lwebgpu_dawn -Wl,-rpath,<dawn>/lib -lEGL -lGLESv2 -lz -lm
 * Exits 0 on success, 77 when no GLES context or WebGPU adapter is available. */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 256
#define H 160
#define TN 128

static WGPUInstance inst;
static int errors, fails, updates;
static bool control;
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

/* one-texel lines and speckle in colour: a grazing floor shows every mip level */
static uint8_t pattern[TN * TN * 4];
static void make_pattern(void) {
  for (int y = 0; y < TN; y++)
    for (int x = 0; x < TN; x++) {
      uint32_t h = (uint32_t)(y * TN + x) * 2654435761u;
      h ^= h >> 15;
      bool line = (x & 15) == 0 || (y & 15) == 0;
      uint8_t v = line ? 20 : (uint8_t)(120 + (h & 127));
      uint8_t *p = pattern + (y * TN + x) * 4;
      p[0] = v, p[1] = (uint8_t)(v * 3 / 4), p[2] = ((x >> 4) + (y >> 4)) & 1 ? 230 : 60, p[3] = 255;
    }
}
static void drop_pixels(t3_texture *t) {
  updates++;
  free(t->pixels);
  t->pixels = NULL;
}

typedef struct { t3_scene *s; t3_camera *cam; t3_texture *tex; } scene_t;
/* the floor; the texture as three.js's Texture makes it (flipY, mipmaps) in a colour space, with a sampler */
static scene_t make_scene(bool srgb, bool clamp, t3_filter min, float aniso) {
  scene_t sc;
  sc.s = t3_scene_new();
  sc.tex = t3_texture_new(TN, TN, pattern);
  sc.tex->wrap_s = sc.tex->wrap_t = clamp ? T3_CLAMP_TO_EDGE : T3_REPEAT;
  sc.tex->min_filter = min;
  sc.tex->anisotropy = aniso;
  sc.tex->color_space = srgb ? T3_SRGB_COLOR_SPACE : T3_NO_COLOR_SPACE;
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_material_set_texture(m, T3_MAP, sc.tex);
  t3_geometry *g = t3_plane_geometry_new(40, 40, 1, 1);
  float *uv = g->attributes[T3_ATTR_UV]->array;
  for (int i = 0; i < 8; i++) uv[i] = uv[i] * 24 - 4;
  t3_mesh *floor = t3_mesh_new(g, m);
  t3_object_set_rotation(floor, -1.5707963f, 0, 0);
  t3_object_add(&sc.s->base, floor);
  t3_release(floor), t3_release(g), t3_release(m);
  sc.cam = t3_perspective_camera_new(60, (float)W / H, 0.1f, 100);
  t3_object_set_position(sc.cam, 0, 0.6f, 4);
  t3_object_look_at(sc.cam, 0, 0.3f, -20);
  return sc;
}
static void free_scene(scene_t *sc) { t3_release(sc->tex), t3_release(sc->cam), t3_release(sc->s); }

static void draw(t3_renderer *r, bool wgpu, scene_t *sc, uint8_t *out) {
  t3_renderer_render(r, sc->s, sc->cam);
  if (wgpu) t3_renderer_wgpu_read(r, out);
  else {
    static uint8_t tmp[W * H * 4];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    for (int y = 0; y < H; y++) memcpy(out + y * W * 4, tmp + (H - 1 - y) * W * 4, W * 4);   /* top row first */
  }
}
/* share of pixels whose largest channel difference is over 2 */
static double differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H; i++) {
    int d = 0;
    for (int c = 0; c < 3; c++) { int e = abs(a[i * 4 + c] - b[i * 4 + c]); if (e > d) d = e; }
    n += d > 2;
  }
  return (double)n / (W * H);
}
static void check(bool ok, const char *api, const char *what, double v) {
  printf("%s  %s: %s (%.3f%%)\n", ok ? "ok  " : "FAIL", api, what, v * 100);
  if (!ok) fails++;
}

static void run(t3_renderer *r, bool wgpu, const char *api) {
  static uint8_t kept[W * H * 4], dropped[W * H * 4], again[W * H * 4], made[W * H * 4], live[W * H * 4];
  /* the reference: pixels kept, uploaded at the first draw */
  scene_t a = make_scene(true, false, T3_LINEAR_MIPMAP_LINEAR, 4);
  draw(r, wgpu, &a, kept);
  free_scene(&a);

  /* uploaded at once, the pixels dropped by on_update */
  scene_t b = make_scene(true, false, T3_LINEAR_MIPMAP_LINEAR, 4);
  b.tex->on_update = drop_pixels;
  updates = 0;
  if (control) { free(b.tex->pixels); b.tex->pixels = NULL; }
  t3_renderer_init_texture(r, b.tex);
  check(updates == 1 && !b.tex->pixels, api, "t3_renderer_init_texture uploaded and ran on_update, which dropped the pixels", updates);
  draw(r, wgpu, &b, dropped);
  draw(r, wgpu, &b, again);
  check(updates == 1, api, "no upload at the draws after it", updates);
  check(differ(kept, dropped) == 0, api, "the dropped texture draws the kept texture's picture", differ(kept, dropped));
  check(differ(kept, again) == 0, api, "and so does the next frame", differ(kept, again));

  /* sampler changes after the drop */
  b.tex->wrap_s = b.tex->wrap_t = T3_CLAMP_TO_EDGE;
  b.tex->anisotropy = 1;
  b.tex->min_filter = T3_LINEAR;
  draw(r, wgpu, &b, live);
  scene_t c = make_scene(true, true, T3_LINEAR, 1);
  draw(r, wgpu, &c, made);
  free_scene(&c);
  check(differ(live, made) < 0.001, api, "wrap, anisotropy and a plain min filter set after the drop apply", differ(live, made));
  check(differ(live, kept) > 0.03, api, "(and change the picture)", differ(live, kept));
  b.tex->min_filter = T3_LINEAR_MIPMAP_LINEAR;
  draw(r, wgpu, &b, live);
  c = make_scene(true, true, T3_LINEAR_MIPMAP_LINEAR, 1);
  draw(r, wgpu, &c, made);
  free_scene(&c);
  check(differ(live, made) < 0.001, api, "the mipmap min filter set back samples the mip chain again", differ(live, made));

  /* colour space changes after the drop */
  b.tex->color_space = T3_NO_COLOR_SPACE;
  draw(r, wgpu, &b, live);
  c = make_scene(false, true, T3_LINEAR_MIPMAP_LINEAR, 1);
  draw(r, wgpu, &c, made);
  free_scene(&c);
  check(differ(live, made) < 0.001, api, "sRGB to none after the drop draws as the texture uploaded as none", differ(live, made));
  check(differ(live, kept) > 0.03, api, "(and changes the picture)", differ(live, kept));
  b.tex->color_space = T3_SRGB_COLOR_SPACE;
  draw(r, wgpu, &b, live);
  c = make_scene(true, true, T3_LINEAR_MIPMAP_LINEAR, 1);
  draw(r, wgpu, &c, made);
  free_scene(&c);
  check(differ(live, made) < 0.001, api, "and back to sRGB draws as the texture uploaded as sRGB", differ(live, made));
  /* the same with a new version (three.js code sets needsUpdate after changing colorSpace): nothing to upload, the
   * colour space still followed */
  b.tex->color_space = T3_NO_COLOR_SPACE;
  b.tex->version++;
  draw(r, wgpu, &b, live);
  c = make_scene(false, true, T3_LINEAR_MIPMAP_LINEAR, 1);
  draw(r, wgpu, &c, made);
  free_scene(&c);
  check(differ(live, made) < 0.001, api, "sRGB to none with a new version after the drop draws as the texture uploaded as none",
        differ(live, made));
  check(differ(live, kept) > 0.03, api, "(and changes the picture)", differ(live, kept));
  b.tex->color_space = T3_SRGB_COLOR_SPACE;
  b.tex->version++;
  draw(r, wgpu, &b, live);
  c = make_scene(true, true, T3_LINEAR_MIPMAP_LINEAR, 1);
  draw(r, wgpu, &c, made);
  free_scene(&c);
  check(differ(live, made) < 0.001, api, "and back to sRGB with a new version", differ(live, made));
  check(updates == 1, api, "no upload for any of it", updates);
  free_scene(&b);
}

static int run_wgpu(bool compat) {
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower,
                                   .featureLevel = compat ? WGPUFeatureLevel_Compatibility : WGPUFeatureLevel_Core };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDevice dev = NULL;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  t3_renderer *w = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(w, dev, wgpuDeviceGetQueue(dev), WGPUTextureFormat_RGBA8Unorm);
  run(w, true, compat ? "WebGPU compat" : "WebGPU");
  t3_renderer_destroy(w);
  return 0;
}

int main(void) {
  control = getenv("T3_TEST_CONTROL") && atoi(getenv("T3_TEST_CONTROL"));
  make_pattern();
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) { puts("test_texture_on_update: no EGL, skipped"); return 77; }
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) { puts("test_texture_on_update: no EGL config, skipped"); return 77; }
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) { puts("test_texture_on_update: no GLES context, skipped"); return 77; }
  t3_renderer *r = t3_renderer_new(W, H);
  run(r, false, "GLES");
  t3_renderer_destroy(r);

  inst = wgpuCreateInstance(NULL);
  if (run_wgpu(false) == 77 || run_wgpu(true) == 77) { puts("test_texture_on_update: no WebGPU adapter, skipped"); return 77; }
  check(errors == 0, "WebGPU", "no WebGPU errors", errors);
  printf("test_texture_on_update: %s\n", fails ? "FAILED" : "ok");
  return fails ? 1 : 0;
}
