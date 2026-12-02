/* MRT: a program generated with an extension's MRT output (r187's mrt(), t3_gen_program.outputs) writes a second
 * colour attachment beside the colour, on GLES (t3_renderer_set_mrt over the bound framebuffer's attachments) and
 * WebGPU (t3_external_target's mrt fields).
 *
 * The extension test/extensions/mrt.mjs (table mrttab: basic, basic+xmrt) writes "gbuf": the material colour with red
 * and blue swapped. An orthographic view of x -2..2 holds three quads:
 *   - x -1.25: red, basic+xmrt, opaque: the colour red, gbuf blue;
 *   - x 0: green, basic (no MRT output), opaque: gbuf left as cleared (0);
 *   - x 1.25: blue, basic+xmrt, blended at opacity 0.5: gbuf left as cleared (blended draws write no MRT output
 *     unless mrt_blended);
 * and the colour attachment holds what a render without MRT draws, bit for bit.
 * The control (T3_TEST_CONTROL=1) renders with no MRT attachment declared (count 0): the red quad's gbuf stays 0 and
 * the test must fail.
 *
 * GLES:   cc ... test/test_mrt.c build/test/mrttab/mrttab_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU: cc -DT3_WGPU ... test/test_mrt.c build/test/mrttab/mrttab_wgpu.c build/native-wgpu/libthree.a ...
 * Exits 0 on success, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 64
#define H 32

static bool control;
static void fill(t3_extension_ctx *c, void *u) { (void)c; (void)u; } /* the extension has no values of its own */
static uint8_t col[W * H * 4], gbuf[W * H * 4], plain[W * H * 4];

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
extern const t3_gen_table mrttab_wgpu;
static WGPUInstance inst;
static WGPUDevice dev;
static WGPUQueue queue;
static int wgpu_errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static void map_cb(WGPUMapAsyncStatus st, WGPUStringView m, void *u1, void *u2) { (void)m; (void)u2; *(int *)u1 = st == WGPUMapAsyncStatus_Success ? 1 : -1; }
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  /* (a core device: MRT is refused in compatibility mode, checked at the end) */
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Core };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUFeatureName core = WGPUFeatureName_CoreFeaturesAndLimits;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb }, .requiredFeatureCount = 1, .requiredFeatures = &core };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  t3_register_program_table(NULL, &mrttab_wgpu);
  return 0;
}
static WGPUTexture texture_ms(WGPUTextureFormat f, int samples) {
  WGPUTextureDescriptor d = { .usage = WGPUTextureUsage_RenderAttachment | (samples > 1 ? 0 : WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding),
                              .dimension = WGPUTextureDimension_2D, .size = { W, H, 1 }, .format = f, .mipLevelCount = 1, .sampleCount = (uint32_t)samples };
  return wgpuDeviceCreateTexture(dev, &d);
}
static WGPUTexture texture(WGPUTextureFormat f) { return texture_ms(f, 1); }
/* rows top first (WebGPU's order), 4 bytes a texel */
static void read_back(WGPUTexture t, uint8_t *out) {
  WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead, .size = 256 * H };
  WGPUBuffer b = wgpuDeviceCreateBuffer(dev, &bd);
  WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(dev, NULL);
  WGPUTexelCopyTextureInfo src = { .texture = t, .aspect = WGPUTextureAspect_All };
  WGPUTexelCopyBufferInfo dst = { .buffer = b, .layout = { .bytesPerRow = 256, .rowsPerImage = H } };
  WGPUExtent3D ext = { W, H, 1 };
  wgpuCommandEncoderCopyTextureToBuffer(e, &src, &dst, &ext);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
  wgpuQueueSubmit(queue, 1, &cb);
  int done = 0;
  WGPUBufferMapCallbackInfo mi = { .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_cb, .userdata1 = &done };
  wgpuBufferMapAsync(b, WGPUMapMode_Read, 0, 256 * H, mi);
  while (!done) wgpuInstanceProcessEvents(inst);
  const uint8_t *m = wgpuBufferGetConstMappedRange(b, 0, 256 * H);
  for (int y = 0; y < H; y++) memcpy(out + (size_t)y * W * 4, m + (size_t)y * 256, W * 4);
  wgpuBufferUnmap(b);
  wgpuBufferRelease(b);
}
/* one render of scene into a colour texture, with a gbuf attachment beside it when mrt (multisampled with samples,
 * both resolved into the read textures) */
static int samples = 1;
static void draw(t3_scene *scene, t3_camera *cam, bool mrt, uint8_t *c_out, uint8_t *g_out) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_extension(r, "mrt", fill, NULL);
  /* (drawn straight into the target: a linear output, no tone mapping, as an embedder that converts in its own pass) */
  t3_renderer_set_output_color_space(r, T3_LINEAR_SRGB_COLOR_SPACE);
  WGPUTexture c = texture(WGPUTextureFormat_RGBA8Unorm), g = texture(WGPUTextureFormat_RGBA8Unorm), d = texture_ms(WGPUTextureFormat_Depth32Float, samples);
  WGPUTexture cm = samples > 1 ? texture_ms(WGPUTextureFormat_RGBA8Unorm, samples) : c, gm = samples > 1 ? texture_ms(WGPUTextureFormat_RGBA8Unorm, samples) : g;
  t3_external_target et = { .color = (uintptr_t)wgpuTextureCreateView(cm, NULL), .depth = (uintptr_t)wgpuTextureCreateView(d, NULL),
                            .color_resolve = samples > 1 ? (uintptr_t)wgpuTextureCreateView(c, NULL) : 0,
                            .color_format = WGPUTextureFormat_RGBA8Unorm, .depth_format = WGPUTextureFormat_Depth32Float, .samples = samples,
                            .clear_rgba = { 0, 0, 0, 1 }, .clear_depth = 1, .x = 0, .y = 0, .w = W, .h = H };
  if (mrt) {
    et.mrt_count = 1;
    et.mrt[0] = (uintptr_t)wgpuTextureCreateView(gm, NULL);
    if (samples > 1) et.mrt_resolve[0] = (uintptr_t)wgpuTextureCreateView(g, NULL);
    et.mrt_format[0] = WGPUTextureFormat_RGBA8Unorm;
  }
  t3_renderer_set_external_target(r, &et);
  t3_renderer_render(r, scene, cam);
  t3_renderer_set_external_target(r, NULL);
  t3_renderer_wgpu_submit(r);
  read_back(c, c_out);
  if (g_out) {
    if (mrt) read_back(g, g_out);
    else memset(g_out, 0, W * H * 4);
  }
  t3_renderer_destroy(r);
}
static int row(int y_up) { return H - 1 - y_up; }
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
extern const t3_gen_table mrttab_gl;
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
  t3_register_program_table(&mrttab_gl, NULL);
  return 0;
}
static GLuint tex(void) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  return t;
}
static void draw(t3_scene *scene, t3_camera *cam, bool mrt, uint8_t *c_out, uint8_t *g_out) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_extension(r, "mrt", fill, NULL);
  /* (drawn straight into the target: a linear output, no tone mapping, as an embedder that converts in its own pass) */
  t3_renderer_set_output_color_space(r, T3_LINEAR_SRGB_COLOR_SPACE);
  t3_renderer_set_clear_color(r, 0x000000, 1);
  GLuint fbo, c = tex(), g = tex(), rb;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, g, 0);
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb);
  /* the embedder clears its MRT attachment (three.c's clear is the colour's) */
  GLenum both[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
  glDrawBuffers(2, both);
  const float zero[4] = { 0, 0, 0, 0 };
  glClearBufferfv(GL_COLOR, 1, zero);
  GLenum one[1] = { GL_COLOR_ATTACHMENT0 };
  glDrawBuffers(1, one);
  t3_renderer_set_framebuffer(r, fbo);
  t3_renderer_set_mrt(r, mrt ? 1 : 0, false);
  t3_renderer_render(r, scene, cam);
  t3_renderer_set_mrt(r, 0, false);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, c_out);
  if (g_out) {
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, g_out);
  }
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  t3_renderer_destroy(r);
}
static int row(int y_up) { return y_up; }
#define BACKEND "gles"
#endif

static const uint8_t *at(const uint8_t *px, double x) {
  int c = (int)((x + 2) / 4 * W);
  return &px[(row(H / 2) * W + c) * 4];
}
static int check(const char *what, const uint8_t *px, double x, int r, int g, int b) {
  const uint8_t *p = at(px, x);
  bool ok = abs(p[0] - r) < 24 && abs(p[1] - g) < 24 && abs(p[2] - b) < 24;
  printf("%s %s: x %.2f is %d %d %d (want %d %d %d)\n", ok ? "ok  " : "FAIL", what, x, p[0], p[1], p[2], r, g, b);
  return ok ? 0 : 1;
}

static t3_mesh *quad(t3_scene *sc, uint32_t color, const char *ext, float x, bool blended) {
  t3_material *m = t3_mesh_basic_material_new(color);
  if (ext && !t3_material_set_extension(m, ext)) { fprintf(stderr, "no extension %s\n", ext); exit(2); }
  if (blended) m->transparent = true, m->opacity = 0.5f;
  t3_mesh *q = t3_mesh_new(t3_plane_geometry_new(1, 1, 1, 1), m);
  t3_object_set_position(q, x, 0, 0);
  t3_object_add(&sc->base, q);
  return q;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_mrt (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  control = getenv("T3_TEST_CONTROL") != NULL;
  t3_camera *cam = t3_orthographic_camera_new(-2, 2, 1, -1, 0.1f, 10);
  t3_object_set_position(cam, 0, 0, 5);
  t3_scene *scene = t3_scene_new();
  quad(scene, 0xff0000, "mrt", -1.25f, false);
  quad(scene, 0x00ff00, NULL, 0, false);
  quad(scene, 0x0000ff, "mrt", 1.25f, true);

  draw(scene, cam, !control, col, gbuf);
  draw(scene, cam, false, plain, NULL);
  int fails = 0;
  fails += check("red quad (MRT program, opaque): colour red", col, -1.25, 255, 0, 0);
  fails += check("red quad: gbuf blue (red and blue swapped)", gbuf, -1.25, 0, 0, 255);
  fails += check("green quad (no MRT output): gbuf left clear", gbuf, 0, 0, 0, 0);
  fails += check("blue quad (blended): gbuf left clear", gbuf, 1.25, 0, 0, 0);
#ifdef T3_WGPU
  if (wgpu_errors) printf("FAIL %d WebGPU errors\n", wgpu_errors), fails++;
#endif
  bool same = !memcmp(col, plain, sizeof col);
  printf("%s the colour attachment equals a render without MRT\n", same ? "ok  " : "FAIL");
  fails += !same;
#ifdef T3_WGPU
  /* multisampled (4x): both attachments resolved at the pass's end */
  samples = 4;
  draw(scene, cam, !control, col, gbuf);
  fails += check("4x MSAA: red quad colour red", col, -1.25, 255, 0, 0);
  fails += check("4x MSAA: red quad gbuf blue, resolved", gbuf, -1.25, 0, 0, 255);
  fails += check("4x MSAA: green quad gbuf left clear", gbuf, 0, 0, 0, 0);
  if (wgpu_errors) printf("FAIL %d WebGPU errors (4x MSAA)\n", wgpu_errors), fails++;
#endif
  printf("test_mrt (" BACKEND "): %s\n", fails ? "FAIL" : "ok");
  return fails ? 1 : 0;
}
