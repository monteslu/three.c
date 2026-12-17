/* Texture update ranges (t3_texture_add_update_range, r187's Texture.addUpdateRange): after a texture's first upload,
 * texels written and their ranges added before a version bump reach the GPU texture alone, and the picture is the one
 * the same pixels in a texture of their own draw, byte for byte, on GLES and WebGPU: an RGBA8 DataTexture and a half float
 * one (a pose texture's kind), each drawn texel for texel over the picture, through four rounds of writes (part of a
 * row, rows whole, a range over several rows starting and ending mid-row, overlapping and adjacent ranges added out of
 * order, more ranges than the texture keeps), each sent as ranges (counted). The ranges are cleared by the upload: a
 * version bump with none sends the whole texture.
 * The control (T3_TEST_CONTROL=1) writes one texel outside the ranges as well, which the range upload must not send,
 * so its picture differs from the reference's and the test fails. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

#define W 64
#define H 48

extern unsigned t3__tex_range_uploads;
#ifdef T3_WGPU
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

static t3_scene *scene_of(t3_texture *tex, t3_camera **cam) {
  t3_scene *s = t3_scene_new();
  *cam = t3_orthographic_camera_new(-1, 1, 1, -1, 0.1f, 10);
  t3_object_set_position(*cam, 0, 0, 5);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_material_set_map(m, tex);
  t3_geometry *g = t3_plane_geometry_new(2, 2, 1, 1);
  t3_mesh *q = t3_mesh_new(g, m);
  t3_object_add(&s->base, q);
  t3_release(q); t3_release(g); t3_release(m);
  return s;
}
static void draw(t3_renderer *r, t3_scene *s, t3_camera *cam, uint8_t *px) {
  t3_renderer_render(r, s, cam);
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
static uint16_t half_of(float f) {   /* (0..1, exact enough for a test pattern) */
  if (f <= 0) return 0;
  int e; float m = frexpf(f, &e);
  return (uint16_t)(((e + 14) << 10) | ((int)((m * 2 - 1) * 1024) & 1023));
}
/* texel i's component c, round r */
static float value(int i, int c, int r) { return (float)((i * 7 + c * 13 + r * 29) % 61) / 64.0f + 0.03f; }
static void put(t3_texture *t, int i, int r) {
  for (int c = 0; c < 4; c++) {
    float v = c == 3 ? 1 : value(i, c, r);
    if (t->type == T3_HALF_FLOAT_TYPE) ((uint16_t *)t->pixels)[i * 4 + c] = half_of(v);
    else t->pixels[i * 4 + c] = (uint8_t)(v * 255);
  }
}

/* the same pixels in a texture of their own, uploaded whole, drawn by the same renderer */
static void reference(t3_renderer *r, const t3_texture *tex, uint8_t *px) {
  t3_texture *copy = t3_data_texture_new_format(W, H, tex->pixels, T3_RGBA_FORMAT, tex->type);
  t3_camera *cam;
  t3_scene *s = scene_of(copy, &cam);
  draw(r, s, cam, px);
  t3_release(cam); t3_release(s); t3_release(copy);
}

int main(void) {
  bool control = getenv("T3_TEST_CONTROL") != NULL;
  int st = setup();
  if (st == 77) { puts("test_texture_ranges (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  static uint8_t a[W * H * 4], b[W * H * 4];
  for (int kind = 0; kind < 2; kind++) {
    t3_texture *tex = t3_data_texture_new_format(W, H, NULL, T3_RGBA_FORMAT, kind ? T3_HALF_FLOAT_TYPE : T3_UNSIGNED_BYTE_TYPE);
    for (int i = 0; i < W * H; i++) put(tex, i, 0);
    tex->version++;
    t3_camera *cam;
    t3_scene *s = scene_of(tex, &cam);
    t3_renderer *r = renderer();
    t3_renderer_set_output_color_space(r, T3_LINEAR_SRGB_COLOR_SPACE);
    draw(r, s, cam, a);
    /* the rounds: [start texel, texel count] ranges (in components, as three.js counts them, when added) */
    static const int rounds[4][20][2] = {
      { { 5, 9 }, { -1, 0 } },                                        /* part of a row */
      { { W * 3, W * 2 }, { W * 10 + 7, W * 3 + 5 }, { -1, 0 } },     /* rows whole; mid-row to mid-row */
      { { W * 20 + 30, 40 }, { W * 20 + 2, 30 }, { W * 20 + 60, 10 }, { W * 40, 3 }, { W * 40 + 3, 4 }, { -1, 0 } },   /* out of order, overlapping, adjacent */
      { { 0, 1 }, { 2, 1 }, { 4, 1 }, { 6, 1 }, { 8, 1 }, { 10, 1 }, { 12, 1 }, { 14, 1 }, { 16, 1 }, { 18, 1 }, { 20, 1 },
        { 22, 1 }, { 24, 1 }, { 26, 1 }, { 28, 1 }, { 30, 1 }, { 32, 1 }, { 34, 1 }, { W * 47, W }, { -1, 0 } },   /* past the kept count */
    };
    for (int rd = 0; rd < 4; rd++) {
      for (int k = 0; rounds[rd][k][0] >= 0; k++) {
        int s0 = rounds[rd][k][0], n = rounds[rd][k][1];
        for (int i = s0; i < s0 + n; i++) put(tex, i, rd + 1);
        t3_texture_add_update_range(tex, s0 * 4, n * 4);
      }
      /* round 3's skipped texels (odd ones in the first row) are covered by the last range grown past the kept count */
      if (control) put(tex, W * 30 + 1, rd + 7);   /* (outside every range: not sent) */
      tex->version++;
      unsigned before = t3__tex_range_uploads;
      draw(r, s, cam, a);
      unsigned sent = t3__tex_range_uploads - before;
      reference(r, tex, b);
      int d = differ(a, b);
      CHECK(d == 0, "%s texture, round %d: the ranges drawn differ from a whole upload at %d bytes", kind ? "half" : "rgba8", rd, d);
      CHECK(sent > 0, "%s texture, round %d: no range was sent (the whole texture went)", kind ? "half" : "rgba8", rd);
      CHECK(tex->update_range_n == 0, "the ranges were not cleared by the upload");
    }
    CHECK(!t3_texture_add_update_rect(tex, W-1, 0, 2, 1), "accepted a tile past the right edge");
    CHECK(!t3_texture_add_update_rect(tex, 0, -1, 1, 1), "accepted a negative position");
    for (int rd = 0; rd < 3; rd++) {
      int tiles = rd == 2 ? 17 : 1;
      for (int k = 0; k < tiles; k++) {
        int x = 5 + 2*k;
        for (int v = 7; v < 30; v++)
          for (int u = x; u < x + 11; u++) put(tex, v*W + u, 11 + rd);
        CHECK(t3_texture_add_update_rect(tex, x, 7, 11, 23), "tile rejected");
      }
      if (rd == 1) {
        put(tex, 1, 15);
        t3_texture_add_update_range(tex, 4, 4);
      }
      tex->version++;
      unsigned before = t3__tex_range_uploads;
      draw(r, s, cam, a);
      unsigned sent = t3__tex_range_uploads - before;
      reference(r, tex, b);
      CHECK(!differ(a,b), "atlas tile mismatch, round %d", rd);
      CHECK(sent == (rd == 2 ? 0u : 1u + rd), "unexpected upload count %u", sent);
      CHECK(!tex->update_rect_n, "tiles left after upload");
    }
    /* a version bump with no range: the whole texture (nothing counted as ranges) */
    for (int i = 0; i < W * H; i++) put(tex, i, 9);
    tex->version++;
    unsigned before = t3__tex_range_uploads;
    draw(r, s, cam, a);
    reference(r, tex, b);
    CHECK(t3__tex_range_uploads == before && differ(a, b) == 0, "%s texture: a version bump with no range sends the whole texture", kind ? "half" : "rgba8");
    t3_renderer_destroy(r);
    t3_release(cam); t3_release(s); t3_release(tex);
  }
  printf("test_texture_ranges (" BACKEND "): %s\n", failures ? "FAILED" : "ok");
  return failures ? 1 : 0;
}
